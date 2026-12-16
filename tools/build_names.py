"""build_names.py - recover function names for the PC exes from the Mac builds.

Runs the whole name-recovery pipeline on your own copies of the game:

  1. pcrecomp's disasm32 catalogs each PC exe's functions
  2. pcrecomp's tools/pef reads each Mac app (PEF) and its CodeWarrior
     traceback names, and matches them onto the PC functions
  3. pc_pair.py pairs the two PC exes with each other and carries names
     across, and merge_pc_names.py writes one table per exe with a confidence
  4. vtables.py names virtual methods from the Mac vtables (merge_add.py
     folds each pass in), aitables.py names the AI script's actions and
     facts from their registration calls
  5. seeded rounds: the high and medium names so far go back into the
     matcher as seeds (seeds.py), and only its new names are kept; the rounds
     repeat until one adds under 1%, then the vtable pass runs once more
  6. clean_library.py drops names in the PC's library code and names the
     import thunks; fixups.py corrects the table with the return check and
     lists the catalog fragments a lift has to merge back
  7. an optional hand-check fix file (--hand-fixes, yours to write) is
     applied last, through apply_hand.py

The final tables are pc_names_Battlegrounds.tsv and
pc_names_battlegrounds_x1.tsv, with names_<label>.json for a lift and, when
the fork has it, merged_<label>.json from its tools/pe/merge_names.py (C-safe
unique identifiers). Intermediate rounds stay in <out>/rounds and the
per-pass files in <out>/work (fixups' fragments lists are there:
work/base_fixed.fragments.tsv, work/cc_fixed.fragments.tsv).

Inputs (none of them ship with this repository):

  --pcrecomp   a checkout of CodaLilitari/pcrecomp with tools/pef
               (branch pef-tools, or main once merged)
  --base-exe   Battlegrounds.exe v1.1 (PE timestamp 0x3C03FD69), without the
               Steam wrapper
  --cc-exe     battlegrounds_x1.exe v1.1 (PE timestamp 0x3CF57142), likewise
  --base-mac   the data fork of the Mac "Galactic Battlegrounds" 1.1.1 app
  --cc-mac     the data fork of the Mac "Clone Campaigns" 1.1.1 app

    python -I tools/build_names.py --pcrecomp ../pcrecomp \
        --base-exe Battlegrounds.exe --cc-exe battlegrounds_x1.exe \
        --base-mac "Galactic Battlegrounds" --cc-mac "Clone Campaigns" \
        -o build/names

Everything it writes is derived from the game. Keep it out of git (build/
is ignored).
"""
import argparse, csv, json, math, os, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
EXPECT = {'base': 0x3C03FD69, 'cc': 0x3CF57142}
LABELS = {'base': 'Battlegrounds', 'cc': 'battlegrounds_x1'}


def entropy(b):
    if not b:
        return 0.0
    c = [0] * 256
    for x in b:
        c[x] += 1
    n = len(b)
    return -sum(v / n * math.log2(v / n) for v in c if v)


def check_exe(path, tag):
    import pefile
    pe = pefile.PE(path, fast_load=True)
    stamp = pe.FILE_HEADER.TimeDateStamp
    if stamp != EXPECT[tag]:
        sys.exit('%s: PE timestamp 0x%08X, expected 0x%08X (v1.1)' % (path, stamp, EXPECT[tag]))
    names = [s.Name.rstrip(b'\0') for s in pe.sections]
    text = next((s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text'), None)
    if b'.bind' in names or (text and entropy(text.get_data()) > 7.5):
        sys.exit('%s: the code is still wrapped (Steam DRM); the tools need the unwrapped exe' % path)


def check_mac(path):
    with open(path, 'rb') as f:
        if f.read(12) != b'Joy!peffpwpc':
            sys.exit('%s: not a PowerPC PEF container (use the app\'s data fork)' % path)


def run(cmd):
    print('+', ' '.join(cmd), flush=True)
    subprocess.run(cmd, check=True)


def count_rows(path):
    with open(path) as f:
        return sum(1 for _ in f) - 1


def rematch_label(n):
    """The how label of seeded round n (1-based): rematch, rematch2, ..."""
    return 'rematch' if n == 1 else 'rematch%d' % n


def round_converged(added, rows_before):
    """A seeded round has converged for one exe when its add file names under
    1% of the names that exe already had (names carried across the pairing
    don't count: they follow from the other exe's adds)."""
    return added < 0.01 * max(1, rows_before)


def names_json(rows):
    """{address: {name, mangled, how, confidence}} for a lift, in address order."""
    out = {}
    for r in sorted(rows, key=lambda r: int(r['pc_address'], 16)):
        out[r['pc_address']] = dict(name=r['demangled'], mangled=r.get('mac_name', ''),
                                    how=r['how'], confidence=r['confidence'])
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--pcrecomp', required=True)
    ap.add_argument('--base-exe', required=True); ap.add_argument('--cc-exe', required=True)
    ap.add_argument('--base-mac', required=True); ap.add_argument('--cc-mac', required=True)
    ap.add_argument('--hand-fixes', help='a hand-check fix file for apply_hand.py (written against the base exe)')
    ap.add_argument('--max-rounds', type=int, default=8, help='safety cap on seeded rounds')
    ap.add_argument('-o', '--outdir', required=True)
    args = ap.parse_args()

    pr = os.path.abspath(args.pcrecomp)
    for rel in ('tools/disasm/disasm32.py', 'tools/pef/xrefs.py', 'tools/pef/pe_xrefs.py', 'tools/pef/match.py'):
        if not os.path.exists(os.path.join(pr, rel)):
            sys.exit('%s: no %s (use the pef-tools branch)' % (pr, rel))
    check_exe(args.base_exe, 'base'); check_exe(args.cc_exe, 'cc')
    check_mac(args.base_mac); check_mac(args.cc_mac)
    if args.hand_fixes and not os.path.exists(args.hand_fixes):
        sys.exit('%s: no such hand-fix file' % args.hand_fixes)

    out = os.path.abspath(args.outdir)
    work = os.path.join(out, 'work')
    rounds = os.path.join(out, 'rounds')
    os.makedirs(work, exist_ok=True)
    os.makedirs(rounds, exist_ok=True)
    py = [sys.executable, '-I']
    exe = {'base': args.base_exe, 'cc': args.cc_exe}
    mac = {'base': args.base_mac, 'cc': args.cc_mac}
    w = lambda tag, name: os.path.join(work, '%s_%s' % (tag, name))  # noqa: E731
    pairs = os.path.join(out, 'pair_base_cc', 'pairs.tsv')

    for tag in ('base', 'cc'):
        if not os.path.exists(w(tag, 'functions.json')):
            run(py + [os.path.join(pr, 'tools/disasm/disasm32.py'), exe[tag], '-o', w(tag, 'functions.json')])
        run(py + [os.path.join(pr, 'tools/pef/pe_xrefs.py'), exe[tag], w(tag, 'functions.json'),
                  '-o', w(tag, 'pc_xrefs.json')])
        run(py + [os.path.join(pr, 'tools/pef/xrefs.py'), mac[tag], '-o', w(tag, 'mac_xrefs.json')])
        run(py + [os.path.join(pr, 'tools/pef/match.py'), w(tag, 'pc_xrefs.json'), w(tag, 'mac_xrefs.json'),
                  '--tsv', w(tag, 'match.tsv'), '--names-json', w(tag, 'names.json')])
    run(py + [os.path.join(HERE, 'pc_pair.py'), exe['base'], w('base', 'functions.json'), w('base', 'match.tsv'),
              exe['cc'], w('cc', 'functions.json'), w('cc', 'match.tsv'), '-o', os.path.join(out, 'pair_base_cc')])
    run(py + [os.path.join(HERE, 'merge_pc_names.py'), w('base', 'match.tsv'), w('cc', 'match.tsv'),
              os.path.join(out, 'pair_base_cc'), '--a-label', LABELS['base'], '--b-label', LABELS['cc'], '-o', out])
    cur = {tag: os.path.join(out, 'pc_names_%s.tsv' % LABELS[tag]) for tag in ('base', 'cc')}

    def merge_pass(how, rev, add):
        run(py + [os.path.join(HERE, 'merge_add.py'), '--how', how, '--rev', rev,
                  '--a-label', LABELS['base'], '--b-label', LABELS['cc'],
                  cur['base'], cur['cc'], add['base'], add['cc'],
                  w('base', 'functions.json'), w('cc', 'functions.json'), pairs, '-o', rounds])
        for tag in ('base', 'cc'):
            cur[tag] = os.path.join(rounds, 'pc_names_%s_v1.1_%s.tsv' % (LABELS[tag], rev))

    def vtable_pass(how, rev):
        add = {}
        for tag in ('base', 'cc'):
            add[tag] = w(tag, '%s.tsv' % how)
            run(py + [os.path.join(HERE, 'vtables.py'), '--pcrecomp', pr, mac[tag], exe[tag],
                      w(tag, 'functions.json'), cur[tag], '-o', add[tag]])
        merge_pass(how, rev, add)

    vtable_pass('vtable', 'r3')
    add = {}
    for tag in ('base', 'cc'):
        add[tag] = w(tag, 'ai.tsv')
        run(py + [os.path.join(HERE, 'aitables.py'), '--pcrecomp', pr, mac[tag], exe[tag],
                  w(tag, 'functions.json'), cur[tag], '-o', add[tag]])
    merge_pass('ai-registration', 'r4', add)

    rev = 4
    for n in range(1, args.max_rounds + 1):
        rev += 1
        before = {tag: count_rows(cur[tag]) for tag in ('base', 'cc')}
        add, added = {}, {}
        for tag in ('base', 'cc'):
            run(py + [os.path.join(HERE, 'seeds.py'), 'seeds', cur[tag], '-o', w(tag, 'seeds.tsv')])
            run(py + [os.path.join(pr, 'tools/pef/match.py'), w(tag, 'pc_xrefs.json'), w(tag, 'mac_xrefs.json'),
                      '--seeds', w(tag, 'seeds.tsv'), '--tsv', w(tag, 'rematch.tsv')])
            add[tag] = w(tag, 'rematch_add.tsv')
            run(py + [os.path.join(HERE, 'seeds.py'), 'add', w(tag, 'rematch.tsv'), cur[tag], '-o', add[tag]])
            added[tag] = count_rows(add[tag])
        merge_pass(rematch_label(n), 'r%d' % rev, add)
        print('seeded round %d: +%s names' % (n, ', '.join('%d of %d (%s)' % (added[t], before[t], t) for t in ('base', 'cc'))))
        if all(round_converged(added[t], before[t]) for t in ('base', 'cc')):
            break
    rev += 1
    vtable_pass('vtable2', 'r%d' % rev)

    for tag in ('base', 'cc'):
        run(py + [os.path.join(HERE, 'clean_library.py'), exe[tag], cur[tag], '-o', w(tag, 'clean.tsv')])
        cur[tag] = w(tag, 'clean.tsv')
    for tag in ('base', 'cc'):
        run(py + [os.path.join(HERE, 'fixups.py'), exe[tag], cur[tag], w(tag, 'pc_xrefs.json'),
                  w(tag, 'functions.json'), w(tag, 'mac_xrefs.json'), '--pcrecomp', pr, '-o', w(tag, 'fixed.tsv')])
        cur[tag] = w(tag, 'fixed.tsv')

    if args.hand_fixes:
        rev += 1
        run(py + [os.path.join(HERE, 'apply_hand.py'), args.hand_fixes, cur['base'], cur['cc'], pairs,
                  '--rev', 'r%d' % rev, '--a-label', LABELS['base'], '--b-label', LABELS['cc'], '-o', rounds])
        for tag in ('base', 'cc'):
            cur[tag] = os.path.join(rounds, 'pc_names_%s_v1.1_r%d.tsv' % (LABELS[tag], rev))

    merge_names = os.path.join(pr, 'tools/pe/merge_names.py')
    for tag in ('base', 'cc'):
        final = os.path.join(out, 'pc_names_%s.tsv' % LABELS[tag])
        shutil.copyfile(cur[tag], final)
        rows = list(csv.DictReader(open(final), delimiter='\t'))
        names_path = os.path.join(out, 'names_%s.json' % LABELS[tag])
        json.dump(names_json(rows), open(names_path, 'w'), indent=1)
        print('%s: %d names -> %s' % (LABELS[tag], len(rows), final))
        if os.path.exists(merge_names):
            run(py + [merge_names, '--source', 'mac=' + names_path,
                      '-o', os.path.join(out, 'merged_%s.json' % LABELS[tag])])
    print('done: %s' % out)


if __name__ == '__main__':
    main()
