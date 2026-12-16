"""apply_hand.py - apply hand-checked fixes to both exes' tables.

The hand check judges a sample of names on evidence no matcher used (the two
builds' code side by side, vtable slots, the return check). Its fixes are a
small TSV, written by hand against the base exe:

  base_address  action  demangled  mac_name  evidence

action is "name" (this function is demangled; any other row holding that
name loses it, so a name still appears at most once) or "drop". The same
fixes replay on the Clone Campaigns table through the exe pairing, with the
evidence noting the carry; a fix whose function has no pair is skipped
there. Fixes apply in file order, so a later fix wins over an earlier one.
There is no folded-stub size gate: a hand fix was judged on the code itself.

Usage: python -I apply_hand.py FIXES.tsv BASE.tsv CC.tsv PAIRS.tsv --rev rN -o OUTDIR
"""
import argparse, csv, os, sys

COLS = ['pc_address', 'demangled', 'mac_name', 'how', 'confidence', 'other_exe_name', 'evidence']


def apply_fixes(rows, fixes, mapper, suffix=''):
    """Replay fixes on one table ({address: row}); returns (named, dropped).

    mapper turns a fix's base-exe address into this table's address (identity
    for the base exe, the pairing for the other, None when unpaired). suffix
    is appended to a "name" fix's evidence (the carry note on the other exe).
    """
    named = dropped = 0
    for f in fixes:
        if f['action'] not in ('name', 'drop'):
            sys.exit('unknown hand-fix action %r at %s' % (f['action'], f.get('base_address', '?')))
        a = mapper(int(f['base_address'], 16))
        if a is None:
            continue
        if f['action'] == 'drop':
            dropped += rows.pop(a, None) is not None
        else:
            for x in [x for x, r in rows.items() if r['demangled'] == f['demangled'] and x != a]:
                del rows[x]
            rows[a] = dict(pc_address='0x%08X' % a, demangled=f['demangled'], mac_name=f.get('mac_name', ''),
                           how='hand', confidence='high', other_exe_name='',
                           evidence=f.get('evidence', '') + suffix(f) if callable(suffix) else f.get('evidence', '') + suffix)
            named += 1
    return named, dropped


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('fixes'); ap.add_argument('base'); ap.add_argument('cc'); ap.add_argument('pairs')
    ap.add_argument('--rev', required=True); ap.add_argument('-o', '--outdir', required=True)
    ap.add_argument('--a-label', default='Battlegrounds'); ap.add_argument('--b-label', default='battlegrounds_x1')
    ap.add_argument('--a-exe-name', default='Battlegrounds.exe',
                    help='the exe the fixes were written against, named in the other table\'s evidence')
    args = ap.parse_args()
    to_cc = {int(r['a_address'], 16): int(r['b_address'], 16)
             for r in csv.DictReader(open(args.pairs), delimiter='\t')}
    fixes = list(csv.DictReader(open(args.fixes), delimiter='\t'))
    carry_note = lambda f: ' (carried from %s 0x%s)' % (args.a_exe_name, f['base_address'][2:])
    os.makedirs(args.outdir, exist_ok=True)
    for label, path, mapper, suffix in ((args.a_label, args.base, lambda a: a, ''),
                                        (args.b_label, args.cc, to_cc.get, carry_note)):
        rows = {int(r['pc_address'], 16): r for r in csv.DictReader(open(path), delimiter='\t')}
        named, dropped = apply_fixes(rows, fixes, mapper, suffix)
        out = os.path.join(args.outdir, 'pc_names_%s_v1.1_%s.tsv' % (label, args.rev))
        with open(out, 'w') as o:
            o.write('\t'.join(COLS) + '\n')
            for a in sorted(rows):
                o.write('\t'.join((rows[a].get(c, '') or '') for c in COLS) + '\n')
        print('%s: %d named, %d dropped, %d names' % (label, named, dropped, len(rows)))


if __name__ == '__main__':
    main()
