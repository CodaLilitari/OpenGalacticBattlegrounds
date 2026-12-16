"""seeds.py - feed a name table's best names back into the Mac matcher.

The Mac-to-PC matcher (pcrecomp's tools/pef/match.py) accepts seeds: pairs
already known from elsewhere, which anchor its call graph and gap fill like
string anchors but are left alone by its source-order check. Seeding a round
with the high and medium names so far, then keeping only the names the seeded
run newly found, names more functions than any single run. The rounds repeat
until one adds under 1% (build_names.py drives that).

Two jobs:

  seeds TABLE.tsv -o seeds.tsv       the seed file for match.py --seeds:
                                     pc_address, mac_name for every high or
                                     medium row that carries a Mac name
  add MATCH.tsv TABLE.tsv -o add.tsv the seeded run's new names, in the add
                                     format merge_add.py reads

A name enters the add file when the seeded run found it by a method other
than "seed", the function has no name in the table yet, and neither its
demangled nor its mangled name is used anywhere in the table (mangled names
compare without their leading dot: the tables write them both ways).

Confidence follows the matcher's method: a shared unique string is high, a
call-graph match is medium, an order or gap fill is low. Anything else is
medium.

Usage: python -I seeds.py {seeds|add} ... (see --help)
"""
import argparse, csv

ADD_COLS = ['pc_address', 'demangled', 'mac_name', 'confidence', 'evidence', 'replaces', 'script_name']
CONFIDENCE = {'strings': 'high', 'callgraph': 'medium', 'order': 'low', 'gap': 'low'}


def bare(mangled):
    """A Mac mangled name without its leading dot, for comparison."""
    return (mangled or '').lstrip('.')


def make_seeds(rows):
    """Seed rows (pc_address, mac_name) for match.py --seeds, verbatim.

    The mangled name is written as the table holds it (dot or not); match.py
    strips the dot itself, and silently drops a name that matches more than
    one Mac function.
    """
    return [dict(pc_address=r['pc_address'], mac_name=r['mac_name']) for r in rows
            if r.get('confidence') in ('high', 'medium') and (r.get('mac_name') or '')]


def confidence_for(how):
    return CONFIDENCE.get(how, 'medium')


def make_add(match_rows, table_rows):
    """Add rows for the seeded match's new names.

    match_rows are match.py --tsv rows (pc_address, how, mangled, demangled);
    table_rows are the name table's rows. A kept row claims its demangled and
    mangled names, so a later row with either is skipped.
    """
    named = {int(r['pc_address'], 16) for r in table_rows}
    used_dem = {r['demangled'] for r in table_rows}
    used_mac = {bare(r.get('mac_name')) for r in table_rows} - {''}
    out = []
    for r in match_rows:
        mangled = r.get('mangled') or r.get('mac_name', '')
        if (r.get('how') == 'seed' or int(r['pc_address'], 16) in named
                or not r.get('demangled') or r['demangled'] in used_dem
                or bare(mangled) in used_mac):
            continue
        out.append(dict(pc_address=r['pc_address'], demangled=r['demangled'], mac_name=mangled,
                        confidence=confidence_for(r.get('how', '')), evidence='', replaces='',
                        script_name=r.get('how', '')))
        used_dem.add(r['demangled'])
        used_mac.add(bare(mangled))
    return out


def read_tsv(path):
    return list(csv.DictReader(open(path), delimiter='\t'))


def write_tsv(path, cols, rows):
    with open(path, 'w') as o:
        o.write('\t'.join(cols) + '\n')
        for r in rows:
            o.write('\t'.join((r.get(c, '') or '') for c in cols) + '\n')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('seeds'); p.add_argument('table'); p.add_argument('-o', '--out', required=True)
    p = sub.add_parser('add'); p.add_argument('match'); p.add_argument('table'); p.add_argument('-o', '--out', required=True)
    args = ap.parse_args()
    if args.cmd == 'seeds':
        seeds = make_seeds(read_tsv(args.table))
        write_tsv(args.out, ['pc_address', 'mac_name'], seeds)
        print('%d seeds' % len(seeds))
    else:
        add = make_add(read_tsv(args.match), read_tsv(args.table))
        write_tsv(args.out, ADD_COLS, add)
        print('%d new names' % len(add))


if __name__ == '__main__':
    main()
