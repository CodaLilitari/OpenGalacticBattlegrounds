"""Synthetic checks for tools/fixups.py (no game files)."""
import os, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
from fixups import (find_fragments, describe_need, find_operator_delete,  # noqa: E402
                    mac_overload_index, strong_enough, apply_fixups)


def test_describe_need_threads_the_free_convention():
    assert describe_need('A::f(int, int)') == '8'
    assert describe_need('g(int, int, int)', 'fastcall') == '4'
    assert describe_need('g(int, int, int)', 'cdecl') == '0'
    assert describe_need('not a signature') == '?'


def test_find_operator_delete():
    by_addr = {0x401000: dict(demangled="A::`scalar deleting destructor'(unsigned int)"),
               0x401010: dict(demangled="B::`scalar deleting destructor'(unsigned int)"),
               0x401020: dict(demangled='C::f()')}
    fx = {0x401000: dict(calls=[0x409000, 0x401100]), 0x401010: dict(calls=[0x409000, 0x401110])}
    assert find_operator_delete(by_addr, fx) == 0x409000
    tied = {0x401000: dict(calls=[0x409000]), 0x401010: dict(calls=[0x409100])}
    assert find_operator_delete(by_addr, tied) is None
    assert find_operator_delete({}, fx) is None


def test_mac_overload_index():
    mac = {0x100: dict(name='go__4SoloFi', demangled='Solo::go(int)'),
           0x110: dict(name='.go__4SoloFii', demangled='Solo::go(int, int)'),
           0x120: dict(name='plain', demangled='plain'),
           0x130: dict(name='hm__4SoloFv')}
    idx = mac_overload_index(mac, demangle=lambda m: 'Solo::hm()')
    assert idx['Solo::go'] == [('Solo::go(int)', 'go__4SoloFi'), ('Solo::go(int, int)', '.go__4SoloFii')]
    assert idx['Solo::hm'] == [('Solo::hm()', 'hm__4SoloFv')]
    assert 'plain' not in idx


def test_strong_enough_thresholds():
    assert strong_enough(10, 40, 0, 0, 0, 0, 9.0)          # many shared callers
    assert strong_enough(5, 10, 0, 0, 0, 0, 9.0)           # at least half of them
    assert not strong_enough(5, 12, 0, 0, 0, 0, 1.0)
    assert strong_enough(0, 0, 0, 0, 0, 2, 2.0)            # shared strings, plausible size
    assert not strong_enough(0, 0, 0, 0, 0, 2, 4.0)
    assert strong_enough(0, 0, 3, 4, 6, 0, 1.0)            # most callees shared
    assert not strong_enough(0, 0, 3, 8, 8, 0, 1.0)


def tup(a, *mns):
    out = []
    for mn, ops, sz in mns:
        out.append((a, sz, mn, ops))
        a += sz
    return out


def test_find_fragments():
    bodies = {
        0x401000: tup(0x401000, ('push', 'esi', 1), ('jne', '0x40100a', 2), ('mov', 'eax, ebx', 7)),
        0x40100A: tup(0x40100A, ('ret', '', 1)),
        0x401020: tup(0x401020, ('ret', '0x8', 3)),
        0x401030: tup(0x401030, ('call', '0x401020', 5), ('ret', '', 1)),
    }
    starts = [(0x401000, 0x40100A), (0x40100A, 0x401020), (0x401020, 0x401030), (0x401030, 0x401040)]
    frags = find_fragments(starts, lambda a, e: bodies[a])
    # 0x40100A starts unaligned where a mov ends: a fragment. The aligned
    # starts, and the one after a return, are not.
    assert frags == [(0x40100A, 0x401000, 'mov eax, ebx')]


def test_find_fragments_from_hand_written_bytes():
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    img = bytearray(0x40)
    img[0x00:0x03] = b'\x89\xd8\x90'          # mov eax, ebx; nop  (falls through)
    img[0x03] = 0xC3                          # ret                (the fragment's body)
    img[0x10:0x13] = b'\xc2\x08\x00'          # ret 8
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    starts = [(0x401000, 0x401003), (0x401003, 0x401010), (0x401010, 0x401020)]
    frags = find_fragments(starts, lambda a, e: list(md.disasm_lite(bytes(img[a - 0x401000:e - 0x401000]), a)))
    assert [f[0] for f in frags] == [0x401003]


POPS = {0x401100: 8, 0x401110: 4, 0x401120: 4, 0x401200: 4, 0x401210: 4, 0x401220: 4,
        0x401230: 0, 0x401300: 12, 0x401310: 12, 0x401320: 12}


def row(addr, dem, mac='', how='callgraph', conf='medium'):
    return dict(pc_address='0x%08X' % addr, demangled=dem, mac_name=mac, how=how,
                confidence=conf, other_exe_name='', evidence='e')


def build_e2e():
    rows = [row(0x40100A, 'Frag::x()', 'x__4FragFv'),
            row(0x401100, 'Qual::setup(int)', 'setup__4QualFi'),
            row(0x401110, 'Qual::setup(int, int)', 'setup__4QualFii'),
            row(0x401120, 'Solo::go(int, int)', 'go__4SoloFii'),
            row(0x401200, "Widget::`scalar deleting destructor'(unsigned int)", '', 'vtable', 'high'),
            row(0x401210, "Gadget::`scalar deleting destructor'(unsigned int)", '', 'vtable', 'high'),
            row(0x401220, 'Tool::~Tool()', '__dt__4ToolFv'),
            row(0x401300, 'Bad::f(int)', 'f__3BadFi'),
            row(0x401310, 'Kept::g(int)', 'g__4KeptFi'),
            row(0x401320, 'ExitProcess (import thunk, KERNEL32)', '', 'import-thunk', 'high')]
    fx = {}
    for a in list(POPS) + [0x40100A]:
        fx[a] = dict(end=a + 100, calls=[], strings=[])
    fx[0x401200]['calls'] = [0x409000]
    fx[0x401210]['calls'] = [0x409000]
    fx[0x401220]['calls'] = [0x409000, 0x401230]
    fx[0x401310]['strings'] = ['s1', 's2']
    mac = {0x800: dict(name='go__4SoloFi', demangled='Solo::go(int)', end=0x864, calls=[], strings=[]),
           0x810: dict(name='go__4SoloFii', demangled='Solo::go(int, int)', end=0x874, calls=[], strings=[]),
           0x820: dict(name='go__4SoloFd', demangled='Solo::go(double)', end=0x884, calls=[], strings=[]),
           0x830: dict(name='f__3BadFi', demangled='Bad::f(int)', end=0x894, calls=[], strings=[]),
           0x840: dict(name='g__4KeptFi', demangled='Kept::g(int)', end=0x8A4, calls=[], strings=['s1', 's2'])}
    starts = [(0x401000, 0x40100A), (0x40100A, 0x401020)] + [(a, a + 100) for a in sorted(POPS)]

    def insns_fn(a, e):
        if a == 0x401000:
            return tup(a, ('mov', 'eax, ebx', 10))
        p = POPS.get(a, 0)
        return tup(a, ('push', 'esi', 1), ('ret', '0x%x' % p if p else '', 3))

    return rows, starts, insns_fn, fx, mac


def test_apply_fixups_end_to_end():
    rows, starts, insns_fn, fx, mac = build_e2e()
    out, dropped, fragments, log, free = apply_fixups(rows, starts, insns_fn, fx, mac, free='fastcall')
    by_addr = {int(r['pc_address'], 16): r for r in out}
    assert fragments == [(0x40100A, 0x401000, 'mov eax, ebx')]
    assert 0x40100A not in by_addr                                   # fragment name dropped
    assert by_addr[0x401100]['demangled'] == 'Qual::setup(int, int)'  # swapped overloads
    assert by_addr[0x401110]['demangled'] == 'Qual::setup(int)'
    assert by_addr[0x401100]['how'] == 'retcheck-overload'
    assert by_addr[0x401120]['demangled'] == 'Solo::go(int)'          # moved to the fitting overload
    assert by_addr[0x401220]['demangled'] == "Tool::`scalar deleting destructor'(unsigned int)"
    assert by_addr[0x401230]['demangled'] == 'Tool::~Tool()'          # named from its deleting destructor
    assert 0x401300 not in by_addr                                   # contradicted, nothing else supports it
    assert 'signature differs on PC' in by_addr[0x401310]['evidence']  # contradicted but strongly supported
    assert by_addr[0x401320]['how'] == 'import-thunk'                # untouched
    assert [r['demangled'] for r, _w in dropped] == ['Frag::x()', 'Bad::f(int)']
    assert log['overload names moved'] == 2 and log['names moved to another Mac overload'] == 1
    assert free == 'fastcall'
