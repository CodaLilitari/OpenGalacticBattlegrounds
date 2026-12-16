"""pc_pair.py - pair the functions of two PC builds of the same program.

Battlegrounds.exe (base) and battlegrounds_x1.exe (Clone Campaigns) were both
built with MSVC 6 from nearly the same source, so most functions are the same
instruction stream at a different address, and the link order is nearly the
same. This pairs them, then compares and carries the names that the Mac
matcher gave each exe independently.

Usage:
  python -I pc_pair.py A.exe A_functions.json A_names.tsv \
                       B.exe B_functions.json B_names.tsv -o outdir

Writes outdir/pairs.tsv (every pair with how it was found), outdir/report.txt,
and outdir/carried_{A,B}.tsv (names one side can take from the other).
"""
import argparse, bisect, collections, csv, difflib, hashlib, json, os, re
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

HEX = re.compile(r'0x[0-9a-f]+')
BRANCH = {'call', 'jmp'} | {'j' + c for c in (
    'o no b nb ae nae c nc e z ne nz be nbe a na s ns p np pe po l nl ge nge le nle g ng cxz ecxz'.split())}


def load(exe, funcs_json):
    pe = pefile.PE(exe, fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase
    img = pe.get_memory_mapped_image()
    lo, hi = base, base + pe.OPTIONAL_HEADER.SizeOfImage
    cat = json.load(open(funcs_json))
    fs = sorted((f for f in cat['functions'] if f['entry_kind'] == 'start'), key=lambda f: f['address'])
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    out = []
    for f in fs:
        a, e = f['address'], f['end']
        code = img[a - base:e - base]
        toks_tight, toks_loose, calls = [], [], []
        for (ia, isz, mn, ops) in md.disasm_lite(code, a):
            if mn in BRANCH and HEX.fullmatch(ops or ''):
                t = int(ops, 16)
                if a <= t < e:
                    o = 'L%x' % (t - a)
                else:
                    o = 'X'
                    if mn == 'call':
                        calls.append(t)
                toks_tight.append(mn + ' ' + o)
                toks_loose.append(mn + ' ' + o)
                continue
            def sub_tight(m):
                v = int(m.group(0), 16)
                return 'A' if lo <= v < hi else m.group(0)
            tight = HEX.sub(sub_tight, ops)
            loose = HEX.sub('N', ops)
            toks_tight.append(mn + ' ' + tight)
            toks_loose.append(mn + ' ' + loose)
        th = hashlib.sha1('\n'.join(toks_tight).encode()).hexdigest()[:16]
        lh = hashlib.sha1('\n'.join(toks_loose).encode()).hexdigest()[:16]
        out.append(dict(addr=a, end=e, size=e - a, n=len(toks_tight), tight=th, loose=lh,
                        mn=hashlib.sha1(' '.join(t.split(' ')[0] for t in toks_loose).encode()).hexdigest()[:16],
                        calls=calls))
    return out


def load_names(tsv):
    names = {}
    for r in csv.DictReader(open(tsv), delimiter='\t'):
        names[int(r['pc_address'], 16)] = (r['demangled'], r['how'], r.get('mac_name') or r.get('mangled', ''))
    return names


def unique_pairs(A, B, key):
    ca = collections.Counter(f[key] for f in A)
    cb = collections.Counter(f[key] for f in B)
    ib = {f[key]: f['addr'] for f in B if cb[f[key]] == 1}
    return {f['addr']: ib[f[key]] for f in A if ca[f[key]] == 1 and f[key] in ib}


def pair(A, B):
    ia = {f['addr']: i for i, f in enumerate(A)}
    ib = {f['addr']: i for i, f in enumerate(B)}
    fa = {f['addr']: f for f in A}
    fb = {f['addr']: f for f in B}
    p, how = {}, {}
    taken = set()

    def add(a, b, h):
        if a in p or b in taken:
            return False
        p[a] = b; taken.add(b); how[a] = h
        return True

    for a, b in unique_pairs(A, B, 'tight').items():
        add(a, b, 'identical')
    for a, b in unique_pairs(A, B, 'loose').items():
        add(a, b, 'same-shape')
    # link order: align the loose hashes as sequences
    sm = difflib.SequenceMatcher(None, [f['loose'] for f in A], [f['loose'] for f in B], autojunk=False)
    for blk in sm.get_matching_blocks():
        for k in range(blk.size):
            add(A[blk.a + k]['addr'], B[blk.b + k]['addr'], 'order-aligned')
    # call-graph: callees of a pair, in call order, when both bodies have the same shape
    changed = True
    while changed:
        changed = False
        for a, b in list(p.items()):
            ca, cb = fa[a]['calls'], fb[b]['calls']
            if len(ca) != len(cb) or fa[a]['mn'] != fb[b]['mn']:
                continue
            for x, y in zip(ca, cb):
                if x in fa and y in fb and x not in p and y not in taken:
                    if abs(fa[x]['size'] - fb[y]['size']) <= max(8, 0.2 * fa[x]['size']):
                        changed |= add(x, y, 'callee')
    # gaps of equal length between paired neighbours, paired in order
    changed = True
    while changed:
        changed = False
        anchors = sorted((ia[a], ib[b]) for a, b in p.items())
        for (i0, j0), (i1, j1) in zip(anchors, anchors[1:]):
            if j1 <= j0:
                continue
            ga, gb = i1 - i0 - 1, j1 - j0 - 1
            if ga == gb and 0 < ga <= 64:
                for k in range(1, ga + 1):
                    x, y = A[i0 + k], B[j0 + k]
                    if abs(x['size'] - y['size']) <= max(16, 0.3 * x['size']):
                        changed |= add(x['addr'], y['addr'], 'gap')
    # Tiny bodies (a getter, a bare `ret`) can be unique by hash and still be
    # the wrong partner. Drop a tiny pair whose address delta is far from its
    # neighbours' deltas: the link order says it belongs somewhere else.
    order = sorted(p.items())
    deltas = [b - a for a, b in order]
    dropped = 0
    for i, (a, b) in enumerate(order):
        if fa[a]['size'] >= 32:
            continue
        nb_ = deltas[max(0, i - 10):i] + deltas[i + 1:i + 11]
        if not nb_:
            continue
        med = sorted(nb_)[len(nb_) // 2]
        if abs(deltas[i] - med) > 0x2000:
            taken.discard(p.pop(a)); how.pop(a); dropped += 1
    pair.dropped_tiny = dropped
    return p, how


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('a_exe'); ap.add_argument('a_funcs'); ap.add_argument('a_names')
    ap.add_argument('b_exe'); ap.add_argument('b_funcs'); ap.add_argument('b_names')
    ap.add_argument('-o', '--outdir', required=True)
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)
    A = load(args.a_exe, args.a_funcs)
    B = load(args.b_exe, args.b_funcs)
    na, nb = load_names(args.a_names), load_names(args.b_names)
    p, how = pair(A, B)
    fa = {f['addr']: f for f in A}
    fb = {f['addr']: f for f in B}

    rep = []
    w = rep.append
    w('functions: A %d, B %d; paired %d (%.1f%% of A, %.1f%% of B)' % (
        len(A), len(B), len(p), 100 * len(p) / len(A), 100 * len(p) / len(B)))
    w('pairs by method: ' + ', '.join('%s %d' % kv for kv in collections.Counter(how.values()).most_common()))
    w('tiny pairs dropped as out of link order: %d' % getattr(pair, 'dropped_tiny', 0))

    # name agreement on pairs where both sides were named independently
    agree = collections.Counter(); disagree = collections.Counter(); dis_rows = []
    for a, b in p.items():
        if a in na and b in nb:
            k = how[a]
            if na[a][0] == nb[b][0]:
                agree[k] += 1
            else:
                disagree[k] += 1
                dis_rows.append((a, b, k, na[a][0], na[a][1], nb[b][0], nb[b][1]))
    w('both named: %d; agree %d, disagree %d' % (
        sum(agree.values()) + sum(disagree.values()), sum(agree.values()), sum(disagree.values())))
    for k in sorted(set(agree) | set(disagree)):
        t = agree[k] + disagree[k]
        w('  pair method %-14s %5d both named, %5.1f%% agree' % (k, t, 100 * agree[k] / t))
    # agreement by the Mac matcher's method, on identical bodies only (the surest pairs)
    by_mac = collections.defaultdict(lambda: [0, 0])
    for a, b in p.items():
        if how[a] != 'identical' or a not in na or b not in nb:
            continue
        key = '%s/%s' % (na[a][1], nb[b][1])
        by_mac[key][0 if na[a][0] == nb[b][0] else 1] += 1
    w('on identical bodies, by Mac-match method (A/B): agree, disagree')
    for k, (g, d) in sorted(by_mac.items(), key=lambda kv: -sum(kv[1])):
        w('  %-22s %5d %5d' % (k, g, d))

    # carry names across, but never onto a name the receiving side already uses
    used_a = collections.Counter(v[0] for v in na.values())
    used_b = collections.Counter(v[0] for v in nb.values())
    carry_a, carry_b = [], []
    for a, b in p.items():
        if a in na and b not in nb and used_b[na[a][0]] == 0:
            carry_b.append((b, na[a][0], na[a][2], how[a], a))
        if b in nb and a not in na and used_a[nb[b][0]] == 0:
            carry_a.append((a, nb[b][0], nb[b][2], how[a], b))
    w('names carried: A gains %d (from B), B gains %d (from A)' % (len(carry_a), len(carry_b)))
    w('named after carrying: A %d of %d (%.1f%%), B %d of %d (%.1f%%)' % (
        len(na) + len(carry_a), len(A), 100 * (len(na) + len(carry_a)) / len(A),
        len(nb) + len(carry_b), len(B), 100 * (len(nb) + len(carry_b)) / len(B)))

    with open(os.path.join(args.outdir, 'pairs.tsv'), 'w') as o:
        o.write('a_address\tb_address\thow\ta_size\tb_size\ta_name\tb_name\n')
        for a, b in sorted(p.items()):
            o.write('0x%08X\t0x%08X\t%s\t%d\t%d\t%s\t%s\n' % (
                a, b, how[a], fa[a]['size'], fb[b]['size'], na.get(a, ('',))[0], nb.get(b, ('',))[0]))
    with open(os.path.join(args.outdir, 'disagree.tsv'), 'w') as o:
        o.write('a_address\tb_address\tpair_how\ta_name\ta_mac_how\tb_name\tb_mac_how\n')
        for r in dis_rows:
            o.write('0x%08X\t0x%08X\t%s\t%s\t%s\t%s\t%s\n' % r)
    for fn, rows in (('carried_A.tsv', carry_a), ('carried_B.tsv', carry_b)):
        with open(os.path.join(args.outdir, fn), 'w') as o:
            o.write('pc_address\tdemangled\tmac_name\tpair_how\tsource_address\n')
            for r in sorted(rows):
                o.write('0x%08X\t%s\t%s\t%s\t0x%08X\n' % r)
    open(os.path.join(args.outdir, 'report.txt'), 'w').write('\n'.join(rep) + '\n')
    print('\n'.join(rep))


if __name__ == '__main__':
    main()
