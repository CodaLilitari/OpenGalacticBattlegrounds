"""merge_add.py - fold one pass's names into both exes' tables, carry them across.

Every later naming pass (vtables, the AI registration tables, the seeded
re-matching rounds) writes an add file: one row per function it wants to
name, with columns pc_address, demangled, mac_name, confidence, evidence,
replaces, and optionally script_name (the matcher's method, or an AI script
name). This is the one merger for all of them.

An add row is a correction when its replaces column is set (the pass found
the current name is wrong, and says which Mac name it had) or its confidence
starts with "conflict:". A correction replaces the current name only when
the function is bigger than a folded stub (16 bytes; MSVC merges identical
tiny bodies into one address, which may honestly carry several names) and
the new name is not used elsewhere in the table. Any other row names only a
function that has no name yet, and only under a name used nowhere else: a
demangled name never appears twice in one table.

After both tables take their own pass's names, names whose how starts with
this pass's name are carried across the exe pairing to a still-unnamed
partner function.

Usage:
  python -I merge_add.py --how NAME --rev rN \
      base.tsv cc.tsv base_add.tsv cc_add.tsv \
      base_functions.json cc_functions.json pairs.tsv -o outdir
"""
import argparse, collections, csv, json, os

TINY = 16
COLS = ['pc_address', 'demangled', 'mac_name', 'how', 'confidence', 'other_exe_name', 'evidence']


def rd(p):
    return list(csv.DictReader(open(p), delimiter='\t'))


def load_sizes(catalog):
    return {f['address']: f['end'] - f['address'] for f in catalog['functions'] if f['entry_kind'] == 'start'}


def is_correction(row):
    return bool((row.get('replaces') or '')) or (row.get('confidence') or '').startswith('conflict:')


def evidence_for(row, how):
    if row.get('evidence'):
        return row['evidence']
    return how + (': ' + row['script_name'] if row.get('script_name') else '')


def merge_one(tab, add_rows, sizes, how):
    """Apply one pass's add rows to one exe's table ({address: row}); returns stats."""
    used = collections.Counter(r['demangled'] for r in tab.values())
    st = collections.Counter()
    for r in add_rows:
        if not r.get('demangled'):
            st['skipped, no name'] += 1
            continue
        a = int(r['pc_address'], 16)
        if is_correction(r):
            if sizes.get(a, 999) <= TINY:
                st['kept (folded stub)'] += 1
                continue
            old = tab.get(a, {})
            if used[r['demangled']] - (1 if old.get('demangled') == r['demangled'] else 0):
                st['skipped, name used elsewhere'] += 1
                continue
            ev = evidence_for(r, how)
            if old:
                ev += '; replaces %s (%s)' % (old.get('demangled', '?'), old.get('how', '?'))
                used[old['demangled']] -= 1
            conf = 'high' if (r.get('confidence') or '').startswith('conflict:') else r['confidence']
            tab[a] = dict(pc_address='0x%08X' % a, demangled=r['demangled'], mac_name=r.get('mac_name', ''),
                          how=how + '-corrected', confidence=conf, other_exe_name='', evidence=ev)
            used[r['demangled']] += 1
            st['corrected'] += 1
            continue
        if a in tab or used[r['demangled']]:
            st['skipped'] += 1
            continue
        tab[a] = dict(pc_address='0x%08X' % a, demangled=r['demangled'], mac_name=r.get('mac_name', ''),
                      how=how, confidence=r['confidence'], other_exe_name='', evidence=evidence_for(r, how))
        used[r['demangled']] += 1
        st['added'] += 1
    return st


def carry(tables, pairs, how):
    """Carry this pass's names across the pairing; returns {(src, dst): count}.

    tables is {'base': {address: row}, 'cc': {...}}; pairs are
    (base_address, cc_address, pair_how). A source row counts as this pass's
    when its how starts with the pass name, so "vtable" also carries
    "vtable-corrected" rows.
    """
    counts = {}
    for src, dst, rev in (('base', 'cc', False), ('cc', 'base', True)):
        used = collections.Counter(r['demangled'] for r in tables[dst].values())
        n = 0
        for a, b, pair_how in pairs:
            s, d = (b, a) if rev else (a, b)
            r = tables[src].get(s)
            if not r or not r['how'].startswith(how) or d in tables[dst] or used[r['demangled']]:
                continue
            tables[dst][d] = dict(pc_address='0x%08X' % d, demangled=r['demangled'], mac_name=r['mac_name'],
                                  how='carried', confidence='medium' if pair_how == 'identical' else 'low',
                                  other_exe_name='',
                                  evidence='%s name from the other exe 0x%08X (pair %s)' % (how, s, pair_how))
            used[r['demangled']] += 1
            n += 1
        counts[(src, dst)] = n
    return counts


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--how', required=True); ap.add_argument('--rev', required=True)
    ap.add_argument('--a-label', default='Battlegrounds'); ap.add_argument('--b-label', default='battlegrounds_x1')
    ap.add_argument('base'); ap.add_argument('cc'); ap.add_argument('base_add'); ap.add_argument('cc_add')
    ap.add_argument('base_funcs'); ap.add_argument('cc_funcs'); ap.add_argument('pairs')
    ap.add_argument('-o', '--outdir', required=True)
    args = ap.parse_args()
    tables, sizes = {}, {}
    for tag, t, add, fj in (('base', args.base, args.base_add, args.base_funcs),
                            ('cc', args.cc, args.cc_add, args.cc_funcs)):
        sizes[tag] = load_sizes(json.load(open(fj)))
        tables[tag] = {int(r['pc_address'], 16): dict(r) for r in rd(t)}
        print(tag, dict(merge_one(tables[tag], rd(add), sizes[tag], args.how)))
    pairs = [(int(r['a_address'], 16), int(r['b_address'], 16), r['how']) for r in rd(args.pairs)]
    for (src, dst), n in carry(tables, pairs, args.how).items():
        print('carried %s -> %s: %d' % (src, dst, n))
    agree = differ = 0
    for a, b, _how in pairs:
        ra, rb = tables['base'].get(a), tables['cc'].get(b)
        if ra and rb:
            agree += ra['demangled'] == rb['demangled']
            differ += ra['demangled'] != rb['demangled']
    print('paired functions named on both sides: %d agree, %d differ (%.1f%%)' % (
        agree, differ, 100 * agree / max(1, agree + differ)))
    os.makedirs(args.outdir, exist_ok=True)
    for tag, label in (('base', args.a_label), ('cc', args.b_label)):
        t = tables[tag]
        dup = sum(1 for v in collections.Counter(r['demangled'] for r in t.values()).values() if v > 1)
        cnt = collections.Counter(r['confidence'] for r in t.values())
        print('%s: %d named (%.1f%% of %d), high %d, medium %d, low %d; duplicate names %d' % (
            label, len(t), 100 * len(t) / max(1, len(sizes[tag])), len(sizes[tag]),
            cnt['high'], cnt['medium'], cnt['low'], dup))
        with open(os.path.join(args.outdir, 'pc_names_%s_v1.1_%s.tsv' % (label, args.rev)), 'w') as o:
            o.write('\t'.join(COLS) + '\n')
            for a in sorted(t):
                o.write('\t'.join(t[a].get(c, '') or '' for c in COLS) + '\n')


if __name__ == '__main__':
    main()
