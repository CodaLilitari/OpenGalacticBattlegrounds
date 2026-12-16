"""fixups.py - correct a name table with the return check and the catalog's own boundaries.

Four fixes, in order:
  1. fragments: a catalog "function" that the previous function falls into
     (its last instruction is neither a return, a jump nor a call) is a block
     inside that function, not a function. Names on fragments are dropped and
     the fragments are listed for the lifter, which has to merge them.
  2. overloads: when two or more overloads of one method contradict the
     return check and a reassignment among them makes them all agree, they are
     reassigned.
     When only one name contradicts the check and exactly one other Mac
     overload of the same method fits and is not used yet, it takes that one.
  3. destructors: a ~X() name on a function that pops 4 and calls operator
     delete is X's scalar deleting destructor; it is renamed, and its other
     callee, if unnamed, becomes ~X().
  4. contradictions: a name the return check still contradicts stays only
     when the evidence apart from the check is strong (many shared callers,
     shared strings at a plausible size, or most callees shared), because the
     Westlake port did change some signatures (rge_read and rge_write gained
     a byte-swap argument on the Mac); it is then noted as a signature
     difference. Any other contradicted name moves to a side file.
Names the check leaves ambiguous stay, with a note in the evidence column.

The return check itself is retcheck.py's, with the free-function convention
detected from the table (--free auto). Operator delete is found by itself,
as the callee most shared by the functions already named as scalar deleting
destructors; --op-delete overrides the search. Mac overloads take their
demangled form from the Mac xrefs file, or from the pcrecomp fork's
pef.demangle when --pcrecomp is given.

Usage: python -I fixups.py EXE NAMES.tsv XREFS.json CATALOG.json MAC_XREFS.json [-o OUT.tsv]
Also writes OUT.dropped.tsv and OUT.fragments.tsv.
"""
import argparse, collections, csv, itertools, json, os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from retcheck import sig, verdict, ret_pops, detect_free  # noqa: E402

COLS = ['pc_address', 'demangled', 'mac_name', 'how', 'confidence', 'other_exe_name', 'evidence']
TERMINATORS = ('ret', 'retn', 'jmp', 'int3', 'hlt', 'ud2')
AMBIGUOUS = ('static?', 'struct-return?', 'convention?', 'sdd?')


def find_fragments(starts, insns_fn):
    """Catalog fragments: [(fragment, inside, last instruction before it)].

    starts are sorted (address, end) pairs; insns_fn(address, end) disassembles
    a body to (address, size, mnemonic, operands). A function starting at an
    unaligned address exactly where the previous function's last instruction
    ends, when that instruction is no terminator and no call, is a block the
    previous function falls into.
    """
    fragments = []
    for (pa, pe), (a, _e) in zip(starts, starts[1:]):
        if pe != a or a % 16 == 0:
            continue
        body = insns_fn(pa, pe)
        if not body:
            continue
        last = body[-1]
        if last[0] + last[1] != a:
            continue
        mn = last[2]
        if mn in TERMINATORS or mn == 'call':
            continue
        fragments.append((a, pa, '%s %s' % (mn, last[3])))
    return fragments


def describe_need(name, free='fastcall'):
    """Stack bytes a name says its function pops, as text ('?' when unknowable)."""
    s = sig(name)
    if not s or s[2] is None:
        return '?'
    return str(s[2] if s[0] or s[1] else (s[3] if free == 'fastcall' else 0))


def find_operator_delete(by_addr, fx):
    """Operator delete's address: the callee most shared by scalar deleting
    destructors already in the table, or None when there is no unique one."""
    sdd = [a for a, r in by_addr.items() if "`scalar deleting destructor'" in r['demangled']]
    shared = collections.Counter(c for a in sdd for c in fx.get(a, {}).get('calls', []))
    if not shared:
        return None
    (best, n), *rest = shared.most_common(2)
    return best if not rest or rest[0][1] < n else None


def mac_overload_index(mac_all, demangle=None):
    """{qualified method: [(demangled, mangled)]} over the Mac functions.

    mac_all is {start: {name, demangled, ...}} from the Mac xrefs file; the
    demangled form comes from the entry itself when present, else from the
    demangle callable. Names that fail to demangle or carry no parameter
    list are skipped.
    """
    out = collections.defaultdict(list)
    for v in mac_all.values():
        d = v.get('demangled')
        if not d and demangle is not None:
            try:
                d = demangle(v['name'].lstrip('.'))
            except Exception:
                continue
        if d and '(' in d:
            out[d.split('(')[0]].append((d, v['name']))
    return out


def strong_enough(shared_callers, mac_callers, shared_callees, pc_callees, mac_callees,
                  shared_strings, ratio):
    """Evidence for a contradicted name strong enough to keep it anyway."""
    if shared_callers >= 10 or (shared_callers >= 5 and shared_callers >= mac_callers / 2):
        return True
    if shared_strings >= 2 and 0.5 <= ratio <= 3.0:
        return True
    return shared_callees >= 3 and shared_callees >= min(pc_callees, mac_callees) / 2 and 0.5 <= ratio <= 3.0


def swap_overloads(by_addr, check, log):
    """Reassign names among one method's overloads when a unique permutation
    makes every contradicted one consistent with the return check."""
    groups = collections.defaultdict(list)
    for a, r in by_addr.items():
        if r['how'] == 'import-thunk':
            continue
        groups[r['demangled'].split('(')[0]].append(a)
    for addrs in groups.values():
        if len(addrs) < 2 or len(addrs) > 6:
            continue
        bad = [a for a in addrs if check(a, by_addr[a]['demangled'])[0] in ('contradicted', 'static?', 'struct-return?')]
        if len(bad) < 2:
            continue
        names = [by_addr[a] for a in bad]
        best = None
        for perm in itertools.permutations(names):
            if all(check(a, r['demangled']) == ('consistent', True) for a, r in zip(bad, perm)):
                if best is not None:
                    best = 'ambiguous'
                    break
                best = perm
        if best and best != 'ambiguous':
            moved = [(a, dict(r)) for a, r in zip(bad, best)]
            for a, r in moved:
                if r['pc_address'] != '0x%08X' % a:
                    r['evidence'] = (r.get('evidence') or '') + '; overload moved from %s by the return check' % r['pc_address']
                    r['pc_address'] = '0x%08X' % a
                    r['how'] = 'retcheck-overload'
                    log['overload names moved'] += 1
                by_addr[a] = r


def move_to_fitting(by_addr, mac_overloads, check, log):
    """Move a contradicted name to the one unused Mac overload that fits."""
    used = {r['demangled'] for r in by_addr.values()}
    for a, r in list(by_addr.items()):
        if r['how'] == 'import-thunk' or check(a, r['demangled'])[0] != 'contradicted':
            continue
        fits = [(d, m) for d, m in dict.fromkeys(mac_overloads.get(r['demangled'].split('(')[0], []))
                if d != r['demangled'] and d not in used and check(a, d) == ('consistent', True)]
        if len(fits) == 1:
            d, m = fits[0]
            r = dict(r)
            r['evidence'] = (r.get('evidence') or '') + '; was %s, which the return check contradicts' % r['demangled']
            r['demangled'], r['mac_name'], r['how'] = d, m, 'retcheck-overload'
            by_addr[a] = r
            used.add(d)
            log['names moved to another Mac overload'] += 1


def fix_destructors(by_addr, pops_of, fx, op_delete, dropped, log):
    """Rename ~X() names that sit on X's scalar deleting destructor, and name
    the real destructor it calls. pops_of answers for unnamed addresses too."""
    if op_delete is None:
        return
    named_set = {r['demangled'] for r in by_addr.values()}
    for a, r in list(by_addr.items()):
        m = re.match(r'^(.*)::~(\w+)\(\)$', r['demangled'])
        if not m or pops_of(a) != 4 or a not in fx or op_delete not in fx[a]['calls']:
            continue
        cls = m.group(1)
        sdd = "%s::`scalar deleting destructor'(unsigned int)" % cls
        others = [c for c in dict.fromkeys(fx[a]['calls']) if c != op_delete]
        r = dict(r)
        r['evidence'] = (r.get('evidence') or '') + '; was named %s, but pops 4 and calls operator delete' % r['demangled']
        r['demangled'], r['how'] = sdd, 'retcheck-sdd'
        if sdd in named_set:
            dropped.append((r, 'second scalar deleting destructor for the class'))
            del by_addr[a]
            continue
        by_addr[a] = r
        log['destructor names moved to the deleting destructor'] += 1
        if len(others) == 1 and others[0] not in by_addr and pops_of(others[0]) == 0:
            d = others[0]
            by_addr[d] = dict(pc_address='0x%08X' % d, demangled='%s::~%s()' % (cls, m.group(2)),
                              mac_name=r['mac_name'], how='retcheck-sdd', confidence=r['confidence'],
                              other_exe_name='',
                              evidence='called by %s::`scalar deleting destructor\' 0x%08X' % (cls, a))
            log['destructors named from their deleting destructor'] += 1


def apply_fixups(rows, starts, insns_fn, fx, mac_all, demangle=None, free='auto', op_delete=None):
    """Run the four fixes over a name table; returns (out, dropped, fragments, log, free).

    rows are the table's rows; starts are sorted (address, end) catalog pairs;
    insns_fn(address, end) disassembles a body; fx is {address: {end, calls,
    strings}} for the PC exe and mac_all {start: {name, demangled, end,
    calls, strings}} for the Mac build. dropped entries are (row, why).
    """
    fragments = find_fragments(starts, insns_fn)
    frag_set = {a for a, _pa, _li in fragments}
    by_addr = {int(r['pc_address'], 16): dict(r) for r in rows}
    log = collections.Counter()
    dropped = []
    for a in list(by_addr):
        if a in frag_set:
            dropped.append((by_addr.pop(a), 'fragment: the function before falls through into it'))
            log['fragment names dropped'] += 1

    pops_cache = {}

    def pops_of(a):
        if a not in pops_cache:
            pops_cache[a] = ret_pops(insns_fn(a, fx[a]['end'] if a in fx else a + 0x400))
        return pops_cache[a]

    if free == 'auto':
        free = detect_free((sig(r['demangled']), pops_of(a)) for a, r in by_addr.items()
                           if pops_of(a) is not None)

    def check(a, name):
        p = pops_of(a)
        if p is None:
            return None, False
        return verdict(sig(name), p, free)

    pc_callers = collections.defaultdict(set)
    for f, v in fx.items():
        for t in set(v['calls']):
            pc_callers[t].add(f)
    mac_by_name = collections.defaultdict(list)
    mac_callers = collections.defaultdict(set)
    for k, v in mac_all.items():
        mac_by_name[v['name'].lstrip('.')].append(k)
        for t in set(v['calls']):
            mac_callers[t].add(k)

    def strong_support(a, r):
        ms = mac_by_name.get((r.get('mac_name') or '').lstrip('.'), [])
        if len(ms) != 1 or a not in fx:
            return False
        m = ms[0]
        mac_name_of = lambda x: mac_all[x]['name'].lstrip('.') if x in mac_all else None  # noqa: E731
        pc_name_of = lambda x: (by_addr[x].get('mac_name') or '').lstrip('.') if x in by_addr else None  # noqa: E731
        pcr = {pc_name_of(x) for x in pc_callers[a]} - {None, ''}
        mcr = {mac_name_of(x) for x in mac_callers[m]} - {None}
        pcc = {pc_name_of(x) for x in fx[a]['calls']} - {None, ''}
        mcc = {mac_name_of(x) for x in mac_all[m]['calls']} - {None}
        ratio = (mac_all[m]['end'] - m) / max(1, fx[a]['end'] - a)
        strings = len(set(fx[a]['strings']) & set(mac_all[m]['strings']))
        return strong_enough(len(pcr & mcr), len(mcr), len(pcc & mcc), len(pcc), len(mcc), strings, ratio)

    swap_overloads(by_addr, check, log)
    move_to_fitting(by_addr, mac_overload_index(mac_all, demangle), check, log)
    if op_delete is None:
        op_delete = find_operator_delete(by_addr, fx)
    fix_destructors(by_addr, pops_of, fx, op_delete, dropped, log)

    for a, r in list(by_addr.items()):
        if r['how'] == 'import-thunk':
            continue
        v, _inf = check(a, r['demangled'])
        if v == 'contradicted':
            why = 'return check: pops %s, name needs %s' % (pops_of(a), describe_need(r['demangled'], free))
            if strong_support(a, r):
                r = dict(r)
                r['evidence'] = (r.get('evidence') or '') + '; signature differs on PC: ' + why
                by_addr[a] = r
                log['contradicted names kept as signature differences'] += 1
                continue
            dropped.append((r, why))
            del by_addr[a]
            log['contradicted names dropped'] += 1
        elif v in AMBIGUOUS:
            r = dict(r)
            r['evidence'] = (r.get('evidence') or '') + '; return check %s (pops %s)' % (v, pops_of(a))
            by_addr[a] = r
            log['ambiguous names noted'] += 1

    out = sorted(by_addr.values(), key=lambda r: int(r['pc_address'], 16))
    return out, dropped, fragments, log, free


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('exe'); ap.add_argument('names'); ap.add_argument('xrefs'); ap.add_argument('catalog')
    ap.add_argument('mac_xrefs')
    ap.add_argument('--pcrecomp', help='fork checkout, for pef.demangle')
    ap.add_argument('--op-delete', help='address of operator delete (default: found from the table)')
    ap.add_argument('--free', default='auto', choices=('auto', 'fastcall', 'cdecl'))
    ap.add_argument('-o', '--out', required=True)
    args = ap.parse_args()
    import pefile
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    demangle = None
    if args.pcrecomp:
        sys.path.insert(0, os.path.join(args.pcrecomp, 'tools', 'pef'))
        from pef import demangle as demangle

    pe = pefile.PE(args.exe)
    base = pe.OPTIONAL_HEADER.ImageBase
    img = pe.get_memory_mapped_image()
    md = Cs(CS_ARCH_X86, CS_MODE_32)

    def insns_fn(a, e):
        return list(md.disasm_lite(img[a - base:e - base], a))

    fx = {int(k): v for k, v in json.load(open(args.xrefs))['functions'].items()}
    cat = json.load(open(args.catalog))
    starts = sorted((f['address'], f['end']) for f in cat['functions'] if f['entry_kind'] == 'start')
    mac_all = {int(k): v for k, v in json.load(open(args.mac_xrefs))['functions'].items()}
    rows = list(csv.DictReader(open(args.names), delimiter='\t'))
    out, dropped, fragments, log, free = apply_fixups(
        rows, starts, insns_fn, fx, mac_all, demangle=demangle, free=args.free,
        op_delete=int(args.op_delete, 16) if args.op_delete else None)

    def clean(r, cols):
        return '\t'.join((r.get(c, '') or '').replace('\t', ' ') for c in cols)

    with open(args.out, 'w') as o:
        o.write('\t'.join(COLS) + '\n')
        for r in out:
            o.write(clean(r, COLS) + '\n')
    with open(args.out.replace('.tsv', '.dropped.tsv'), 'w') as o:
        o.write('\t'.join(COLS + ['why_dropped']) + '\n')
        for r, why in dropped:
            o.write(clean(r, COLS) + '\t' + why + '\n')
    with open(args.out.replace('.tsv', '.fragments.tsv'), 'w') as o:
        o.write('fragment\tinside\tlast_instruction_before\n')
        for a, pa, li in fragments:
            o.write('0x%08X\t0x%08X\t%s\n' % (a, pa, li))
    dup = sum(1 for v in collections.Counter(r['demangled'] for r in out).values() if v > 1)
    print('%d catalog fragments found; free functions are %s; %s; %d names now, %d duplicates' % (
        len(fragments), free, dict(log), len(out), dup))


if __name__ == '__main__':
    main()
