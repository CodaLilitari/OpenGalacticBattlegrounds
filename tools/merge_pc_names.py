"""merge_pc_names.py - one name table per PC exe, with a confidence column.

Inputs: each exe's Mac-matched names (match_*.tsv) and pc_pair.py's output
(pairs.tsv, carried_A.tsv, carried_B.tsv). Confidence:

  high    matched on a shared unique string, or the other exe's independent
          match gave the same name to the paired function
  medium  call-graph or order match on its own, or a name carried from the
          other exe across a byte-identical (address-masked) body
  low     gap fill, a name carried across a looser pairing, or the two exes'
          matches disagree for this function (both names are listed)

Usage: python -I merge_pc_names.py base_match.tsv cc_match.tsv pairdir -o outdir
"""
import argparse, csv, os, collections


def rd(p):
    return list(csv.DictReader(open(p), delimiter='\t'))


def fix(r):
    # match.py calls the Mac name `mangled`; older tables call it `mac_name`
    r.setdefault('mac_name', r.get('mangled', ''))
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('a_names'); ap.add_argument('b_names'); ap.add_argument('pairdir')
    ap.add_argument('-o', '--outdir', required=True)
    ap.add_argument('--a-label', default='Battlegrounds'); ap.add_argument('--b-label', default='battlegrounds_x1')
    args = ap.parse_args()
    na = {int(r['pc_address'], 16): fix(r) for r in rd(args.a_names)}
    nb = {int(r['pc_address'], 16): fix(r) for r in rd(args.b_names)}
    pairs = {int(r['a_address'], 16): (int(r['b_address'], 16), r['how']) for r in rd(os.path.join(args.pairdir, 'pairs.tsv'))}
    rev = {b: (a, h) for a, (b, h) in pairs.items()}
    carried = {}
    for side, fn in (('A', 'carried_A.tsv'), ('B', 'carried_B.tsv')):
        carried[side] = {int(r['pc_address'], 16): r for r in rd(os.path.join(args.pairdir, fn))}

    def build(own, other, partner, side, other_label):
        rows = []
        for addr, r in own.items():
            how = r['how']
            ev = ['mac:%s score %s' % (how, r['score'])]
            conf = 'high' if how == 'strings' else ('low' if how == 'gap' else 'medium')
            alt = ''
            if addr in partner:
                o, ph = partner[addr]
                ev.append('paired %s 0x%08X (%s)' % (other_label, o, ph))
                if o in other:
                    if other[o]['demangled'] == r['demangled']:
                        conf = 'high'; ev.append('same name there')
                    else:
                        conf = 'low'; alt = other[o]['demangled']; ev.append('different name there')
            rows.append((addr, r['demangled'], r['mac_name'], how, conf, alt, '; '.join(ev)))
        for addr, c in carried[side].items():
            ph = c['pair_how']
            conf = 'medium' if ph == 'identical' else 'low'
            rows.append((addr, c['demangled'], c['mac_name'], 'carried', conf, '',
                         'from %s 0x%s (pair %s)' % (other_label, c['source_address'][2:], ph)))
        return sorted(rows)

    os.makedirs(args.outdir, exist_ok=True)
    for label, own, other, partner, side, other_label in (
            (args.a_label, na, nb, {a: v for a, v in pairs.items()}, 'A', args.b_label),
            (args.b_label, nb, na, rev, 'B', args.a_label)):
        rows = build(own, other, partner, side, other_label)
        path = os.path.join(args.outdir, 'pc_names_%s.tsv' % label)
        with open(path, 'w') as o:
            o.write('pc_address\tdemangled\tmac_name\thow\tconfidence\tother_exe_name\tevidence\n')
            for a, d, m, h, c, alt, ev in rows:
                o.write('0x%08X\t%s\t%s\t%s\t%s\t%s\t%s\n' % (a, d, m, h, c, alt, ev))
        cnt = collections.Counter(r[4] for r in rows)
        print('%s: %d names (%s)' % (label, len(rows), ', '.join('%s %d' % (k, cnt[k]) for k in ('high', 'medium', 'low'))))


if __name__ == '__main__':
    main()
