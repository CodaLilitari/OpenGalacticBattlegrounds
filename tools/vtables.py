"""vtables.py - name PC virtual methods from the Mac build's vtables.

Virtual calls are indirect, so the call-graph matcher can't reach most
virtual methods. Vtables can: a class's vtable lists its virtual functions in
declaration order on both compilers.

Mac (CodeWarrior, PEF): a vtable is [type_info*, 0, slot, slot, ...] in the
data section. Each slot points at a transition vector {code, TOC}, and
type_info's first word points at the class name. So every Mac vtable comes
with its class name and the traceback name of every slot.

PC (MSVC 6, no RTTI): a vtable is a bare array of code pointers in .rdata. A
constructor or destructor stores it into the object (`mov dword ptr [reg],
offset vtbl`, or through a register). A run of code pointers is cut at every
address that code loads this way. The class comes from the names already
given to the functions that store the vtable and to its slots.

A PC vtable and the Mac vtable of the same class are aligned slot by slot.
They pair when the slots that both sides already name agree. Then the PC
slots that have no name take the Mac slot's name. Compiler differences:

  * Destructor slot: CodeWarrior points at ~X(); MSVC points at X's scalar
    deleting destructor, which calls ~X(). The PC slot gets the scalar
    deleting destructor's name, and the real destructor is left alone.
  * Folded stubs: MSVC merges identical tiny functions (an empty body,
    `return 0`), so one PC address can sit in several unrelated slots. Slots
    whose PC function is 16 bytes or less don't count for or against a
    pairing, and a function given different names by different slots gets
    none.
  * Adjacent overloads (same method name): MSVC may order them differently,
    so those slots are named only when the PC side already confirms them.
  * A PC run longer than its class's Mac vtable is usually two vtables whose
    boundary no code revealed. The paired prefix is taken, and the rest is
    tried as a vtable of its own.

Output is the add format merge_add.py reads: a unanimous vtable name for a
function the table names differently comes out with replaces set (a
correction), because the slot position is structural where the matcher's
pick is a guess.

Usage:
  python -I vtables.py --pcrecomp DIR MAC_APP EXE FUNCTIONS.json NAMES.tsv -o add.tsv
Also writes add.conflicts.tsv: functions whose existing name a paired
vtable contradicts (likely matcher errors, for review).
"""
import argparse, collections, csv, json, os, re, struct, sys

TINY = 16
ADD_COLS = ['pc_address', 'demangled', 'mac_name', 'confidence', 'evidence', 'replaces', 'script_name']


def _u32be(b, o):
    return struct.unpack_from('>I', b, o)[0]


def parse_mac_vtables(data, rel, toc, start_name, u32=_u32be):
    """Mac vtables in a PEF data section: [{data, cls, primary, slots}].

    rel maps a data offset to its relocation kind: ('S', 0) a word relative
    to the code section, ('S', 1) to the data section. A transition vector
    is a code word followed by a data word holding the TOC; a vtable slot is
    a data-relative word pointing at one. start_name maps a code offset to
    its (bare) mangled name, or None.
    """
    tvset = {o for o, k in rel.items() if k == ('S', 0) and rel.get(o + 4) == ('S', 1) and u32(data, o + 4) == toc}

    def cstr(o):
        e = data.find(b'\0', o)
        return data[o:e].decode('latin1') if 0 <= e - o < 256 else None

    def is_slot(o):
        return rel.get(o) == ('S', 1) and u32(data, o) in tvset

    out = []
    for h, k in rel.items():
        if k != ('S', 1) or h % 4:
            continue
        top = u32(data, h + 4)
        if rel.get(h + 4) is not None or not (top == 0 or top >= 0xFFFF0000):
            continue
        if not is_slot(h + 8):
            continue
        ti = u32(data, h)
        if rel.get(ti) != ('S', 1):
            continue
        cls = cstr(u32(data, ti))
        if not cls or not re.fullmatch(r'[A-Za-z_][\w:<>, ]*', cls):
            continue
        slots = []
        o = h + 8
        while is_slot(o):
            slots.append(start_name.get(u32(data, u32(data, o))))
            o += 4
        out.append(dict(data=h, cls=cls, primary=(top == 0), slots=slots))
    return out


def mac_vtables(path, pcrecomp):
    sys.path.insert(0, os.path.join(pcrecomp, 'tools', 'pef'))
    from pef import Pef, names, u32
    pef = Pef(open(path, 'rb').read())
    start_name = {s: m.lstrip('.') for (s, _tb, _sz, _lang, m, _d) in names(pef) if s is not None}
    return parse_mac_vtables(pef.sections[1]['data'], pef.relocations(1), pef.toc(), start_name, u32)


STORE_MEM = re.compile(r'^dword ptr \[[^\]]+\], (0x[0-9a-f]+)$')
LOAD_REG = re.compile(r'^e[a-z]{2}, (0x[0-9a-f]+)$')


def store_targets(insns, is_vtable_addr):
    """Vtable addresses one function's mov instructions load or store."""
    out = []
    for (_a, _sz, mn, ops) in insns:
        if mn != 'mov':
            continue
        m = STORE_MEM.match(ops) or LOAD_REG.match(ops)
        if m:
            v = int(m.group(1), 16)
            if is_vtable_addr(v):
                out.append(v)
    return out


def cut_pc_runs(stores, u32_at, rdata, in_text):
    """PC vtables: runs of code pointers in .rdata, cut at every stored address.

    stores maps a vtable address to the functions that store it; u32_at reads
    a little-endian word at an address; rdata is (lo, hi).
    """
    tops = sorted(stores)
    topset = set(tops)
    out = []
    for v in tops:
        slots = []
        o = v
        while rdata[0] <= o < rdata[1] and in_text(u32_at(o)) and (o == v or o not in topset):
            slots.append(u32_at(o))
            o += 4
        out.append(dict(va=v, slots=slots, stored_by=sorted(set(stores[v]))))
    return out


def pc_vtables(exe, funcs_json):
    """(PC vtables, {address: size}, {address: calls}) from the exe and its catalog."""
    import pefile
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    pe = pefile.PE(exe, fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase
    img = pe.get_memory_mapped_image()
    secs = [(s.Name.rstrip(b'\0'), base + s.VirtualAddress, base + s.VirtualAddress + s.Misc_VirtualSize)
            for s in pe.sections]
    text = next((lo, hi) for n, lo, hi in secs if n.startswith(b'.text'))
    rdata = next((lo, hi) for n, lo, hi in secs if n.startswith(b'.rdata'))
    cat = json.load(open(funcs_json))
    fs = sorted((f for f in cat['functions'] if f['entry_kind'] == 'start'), key=lambda f: f['address'])
    size = {f['address']: f['end'] - f['address'] for f in fs}
    calls = {f['address']: f.get('calls_to', []) for f in cat['functions']}
    u32_at = lambda va: int.from_bytes(img[va - base:va - base + 4], 'little')  # noqa: E731
    in_text = lambda v: text[0] <= v < text[1]  # noqa: E731
    ok = lambda v: rdata[0] <= v < rdata[1] and v % 4 == 0 and in_text(u32_at(v))  # noqa: E731
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    stores = collections.defaultdict(list)
    for f in fs:
        a, e = f['address'], f['end']
        for v in store_targets(md.disasm_lite(img[a - base:e - base], a), ok):
            stores[v].append(a)
    return cut_pc_runs(stores, u32_at, rdata, in_text), size, calls


def cls_of_mangled(m):
    """Class of a CodeWarrior-mangled method: name__<len><Class>F..."""
    if not m:
        return None
    m = m.lstrip('.')
    k = m.find('__', 1)
    while k != -1:
        mm = re.match(r'(\d+)', m[k + 2:])
        if mm:
            n = int(mm.group(1))
            return m[k + 2 + len(mm.group(1)):k + 2 + len(mm.group(1)) + n]
        k = m.find('__', k + 1)
    return None


def method_of_mangled(m):
    m = (m or '').lstrip('.')
    k = m.find('__', 1)
    return m[:k] if k > 0 else m


def msvc_order(slots):
    """The Mac slot list in MSVC's order, and each slot's overload-group id.

    MSVC 6 lays out a run of adjacent overloads (same method name) in reverse
    declaration order; CodeWarrior keeps declaration order. Seen in RGE_Action
    (setup) and TPanel (set_rect, set_positioning, set_fixed_position).
    """
    out, group = list(slots), [None] * len(slots)
    i = 0
    while i < len(slots):
        j = i + 1
        name = method_of_mangled(slots[i]) if slots[i] else None
        while name and j < len(slots) and slots[j] and method_of_mangled(slots[j]) == name:
            j += 1
        if j - i > 1:
            out[i:j] = slots[i:j][::-1]
            for k in range(i, j):
                group[k] = i
        i = j
    return out, group


def load_known(rows):
    """{address: bare mangled name} from a name table's rows.

    A scalar deleting destructor named by an earlier vtable pass carries no
    Mac name; it is keyed "SDD:<class>" so later passes still see it.
    """
    known = {}
    for r in rows:
        m = (r.get('mac_name') or r.get('mangled', '')).lstrip('.')
        if not m and "`scalar deleting destructor'" in r.get('demangled', ''):
            m = 'SDD:' + r['demangled'].split('::`')[0]
        if m:
            known[int(r['pc_address'], 16)] = m
    return known


def score_slots(slots, mac_msvc, known, size):
    """(agree, conflict): named PC slots against the Mac slots in MSVC order.

    Destructor slots and folded stubs (16 bytes or less) count neither way.
    """
    agree = conflict = 0
    for i, s in enumerate(slots[:len(mac_msvc)]):
        k, ms = known.get(s), mac_msvc[i]
        if not k or not ms or ms.startswith('__dt__') or size.get(s, 999) <= TINY:
            continue
        if k == ms:
            agree += 1
        else:
            conflict += 1
    return agree, conflict


def pair_vtables(pv, mv, known, size):
    """Pair PC vtables with Mac vtables and propose names for their slots.

    pv/mv are the PC and Mac vtable lists; known is {address: bare mangled};
    size is {address: bytes}. Returns (proposals, conflicts, stats):
    proposals maps a PC address to [(mangled or "SDD:<cls>|<dtor>",
    confidence, vtable, slot)]; conflicts lists (address, current, vtable
    says, class, vtable, slot) for review. Each Mac vtable gains its MSVC
    slot order in place ('msvc', 'group').
    """
    mac_by_cls = collections.defaultdict(list)
    for v in mv:
        v['msvc'], v['group'] = msvc_order(v['slots'])
        mac_by_cls[v['cls']].append(v)
    tiny = lambda s: size.get(s, 999) <= TINY  # noqa: E731
    score = lambda slots, m: score_slots(slots, m['msvc'], known, size)  # noqa: E731
    proposals = collections.defaultdict(list)
    conflicts = []
    stats = collections.Counter()
    queue = [(v['va'], v['slots'], v['stored_by']) for v in pv]
    while queue:
        va, slots, stored_by = queue.pop(0)
        if not slots:
            continue
        votes = collections.Counter()
        for f in stored_by:
            k = known.get(f, '')
            if k.startswith('__ct__') or k.startswith('__dt__'):
                votes[cls_of_mangled(k)] += 1
        cands = set(votes) | {cls_of_mangled(known.get(s)) for s in slots if known.get(s) and not tiny(s)}
        best = None
        for c in cands:
            for m in mac_by_cls.get(c, []):
                n = len(m['slots'])
                if n > len(slots):
                    continue
                agree, conflict = score(slots, m)
                # a stray disagreement is tolerated when the rest agrees
                # overwhelmingly; it is reported, not overwritten
                if conflict and not (agree >= 4 and conflict * 8 <= agree):
                    continue
                if not (agree >= 2 or (agree >= 1 and votes[c])):
                    continue
                if n < len(slots) and not (votes[c] or agree >= 3):
                    continue
                key = (agree - 8 * conflict + 2 * votes[c] + (n == len(slots)), n)
                if best is None or key > best[0]:
                    best = (key, m, agree, c)
        if not best:
            stats['pc vtables unpaired'] += 1
            continue
        _key, m, agree, c = best
        n = len(m['slots'])
        # A derived class that only overrides has a vtable as long as its
        # base's. If no vote and no named override tells them apart, keep only
        # the slots every tied class names the same way, and no destructor.
        tied = []
        if not votes[c]:
            sc = score(slots, m)
            tied = [m2 for m2 in mv if m2 is not m and m2['cls'] != c and len(m2['slots']) == n
                    and score(slots, m2) == sc]
        agreed = None
        if tied:
            stats['vtables with an undecided class'] += 1
            agreed = {i for i in range(n) if all(t['msvc'][i] == m['msvc'][i] for t in tied)}
        stats['pc vtables paired'] += 1
        if n < len(slots):
            stats['runs split'] += 1
            queue.append((va + 4 * n, slots[n:], []))
        conf = 'high' if agree >= 3 else 'medium'
        # an overload group is trusted when one of its PC slots is already
        # named as MSVC order predicts
        confirmed = set()
        for i, s in enumerate(slots[:n]):
            g = m['group'][i]
            if g is not None and known.get(s) and known[s] == m['msvc'][i]:
                confirmed.add(g)
        for i, s in enumerate(slots[:n]):
            ms = m['msvc'][i]
            if not ms or ms.startswith('__pure_virtual'):
                continue
            if agreed is not None and (i not in agreed or ms.startswith('__dt__')):
                continue
            k = known.get(s)
            if ms.startswith('__dt__'):
                if k and not k.startswith('__dt__') and not tiny(s):
                    conflicts.append((s, k, ms + ' (deleting destructor slot)', c, va, i))
                # the slot belongs to this vtable's class even when the Mac
                # slot shows a base destructor (CodeWarrior emits no implicit
                # one); MSVC gives every class its own deleting destructor
                proposals[s].append(('SDD:' + c + '|' + ms, conf, va, i))
                continue
            if k and k != ms and not tiny(s):
                conflicts.append((s, k, ms, c, va, i))
            g = m['group'][i]
            if g is not None and g not in confirmed and not k:
                stats['overload slots skipped'] += 1
                continue
            proposals[s].append((ms, conf, va, i))
    return proposals, conflicts, stats


def find_operator_delete(sdd, calls):
    """The callee scalar deleting destructors share most: operator delete, or None."""
    shared = collections.Counter(c for f in sdd for c in calls.get(f, [])).most_common(1)
    return shared[0][0] if shared else None


def resolve_proposals(proposals, known, size, calls, demangle):
    """(add rows, stats) from slot proposals.

    A function proposed different names by different slots gets none. A
    unanimous name for a function bigger than a folded stub that the table
    names differently is a correction (replaces set; checked by hand in the
    original pass: 0x004B8DD0 calls TButtonPanel's setters, so it is
    create_button, not create_drop_down). A deleting-destructor slot names
    the class's scalar deleting destructor, and its one callee that is not
    operator delete, when unnamed, is the real destructor. known is not
    modified.
    """
    known = dict(known)
    stats = collections.Counter()
    tiny = lambda s: size.get(s, 999) <= TINY  # noqa: E731
    resolved = {}
    for f, ps in proposals.items():
        ns = {p[0] for p in ps}
        if len(ns) != 1:
            stats['functions given different names by different slots'] += 1
            continue
        resolved[f] = (ns.pop(), 'high' if any(p[1] == 'high' for p in ps) else 'medium', len(ps), ps[0][2])
    sdd = {f: r for f, r in resolved.items() if r[0].startswith('SDD:')}
    opdel = find_operator_delete(sdd, calls)
    for f, (n, conf, k, va) in list(sdd.items()):
        cls, dtor = n[4:].split('|', 1)
        resolved[f] = ('SDD:' + cls, conf, k, va)
        if cls_of_mangled(dtor) != cls:
            continue                              # implicit destructor: nothing to name
        cs = [c for c in calls.get(f, []) if c != opdel and c != f]
        # only an unnamed callee: when MSVC inlined ~X into the deleting
        # destructor, the one remaining call is a base or member destructor
        if len(cs) == 1 and cs[0] not in resolved and cs[0] not in known:
            resolved[cs[0]] = (dtor, conf, k, va)
    corrections = []
    for f, (n, _conf, _k, _va) in resolved.items():
        if f in known and known[f] != n and not tiny(f):
            # the matcher putting ~X on X's deleting destructor still counts
            corrections.append((f, known[f], n))
    used = collections.Counter(known.values())
    for f, old, _n in corrections:
        used[old] -= 1
        del known[f]
    stats['matcher names corrected'] = len(corrections)
    replaced = {f: old for f, old, _n in corrections}
    new = []
    for f, (n, conf, k, va) in sorted(resolved.items()):
        if f in known:
            stats['already named, same' if known[f] == n else 'already named, differs (folded stub)'] += 1
            continue
        if n.startswith('SDD:'):
            dem, mang = "%s::`scalar deleting destructor'(unsigned int)" % n[4:], ''
        else:
            if used[n]:
                stats['name already used elsewhere'] += 1
                continue
            dem, mang = demangle(n), n
        used[n] += 1
        ev = 'vtable 0x%08X, %d slot(s)' % (va, k)
        if f not in size:
            ev += '; not in the disasm32 catalog'
        new.append(dict(pc_address='0x%08X' % f, demangled=dem, mac_name=mang, confidence=conf,
                        evidence=ev, replaces=replaced.get(f, ''), script_name=''))
    return new, stats


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--pcrecomp', required=True)
    ap.add_argument('mac'); ap.add_argument('exe'); ap.add_argument('funcs'); ap.add_argument('names')
    ap.add_argument('-o', '--out', required=True)
    args = ap.parse_args()
    sys.path.insert(0, os.path.join(args.pcrecomp, 'tools', 'pef'))
    from pef import demangle

    mv = mac_vtables(args.mac, args.pcrecomp)
    pv, size, calls = pc_vtables(args.exe, args.funcs)
    known = load_known(csv.DictReader(open(args.names), delimiter='\t'))
    print('Mac vtables %d (%d primary) in %d classes; PC vtable starts %d' % (
        len(mv), sum(v['primary'] for v in mv), len({v['cls'] for v in mv}), len(pv)))
    proposals, conflicts, stats = pair_vtables(pv, mv, known, size)
    new, rstats = resolve_proposals(proposals, known, size, calls, demangle)
    stats.update(rstats)
    with open(args.out, 'w') as o:
        o.write('\t'.join(ADD_COLS) + '\n')
        for r in new:
            o.write('\t'.join(r[c] for c in ADD_COLS) + '\n')
    base, _ext = os.path.splitext(args.out)
    with open(base + '.conflicts.tsv', 'w') as o:
        o.write('pc_address\tcurrent_name\tvtable_says\tclass\tvtable\tslot\n')
        for r in sorted(set(conflicts)):
            o.write('0x%08X\t%s\t%s\t%s\t0x%08X\t%d\n' % r)
    stats['conflicting existing names'] = len({r[0] for r in conflicts})
    for k, n in sorted(stats.items()):
        print('  %s: %d' % (k, n))
    print('new names: %d (%s); new function starts among them: %d' % (
        len(new), ', '.join('%s %d' % kv for kv in collections.Counter(r['confidence'] for r in new).most_common()),
        sum(1 for r in new if int(r['pc_address'], 16) not in size)))


if __name__ == '__main__':
    main()
