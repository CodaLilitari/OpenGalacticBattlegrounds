"""Synthetic checks for tools/retcheck.py (no game files)."""
import os, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import retcheck  # noqa: E402
from retcheck import sig, verdict, ret_pops  # noqa: E402


def test_sig_sizes():
    assert sig('A::f(int, char*)') == (True, False, 8, 0, False)
    # fastcall: float goes on the stack and leaves the registers for the ints
    assert sig('g(float, int, int)') == (False, False, 12, 4, False)
    assert sig('h(double, int)') == (False, False, 12, 8, False)
    assert sig('Log(const char*, ...)') == (False, True, 4, 0, False)
    assert sig('A::~A()') == (True, False, 0, 0, True)
    assert sig('k(Point)')[2] is None                 # a class by value: size unknown
    assert sig('not a signature') is None


def test_verdicts():
    m = sig('A::f(int, char*)')                       # needs 8
    assert verdict(m, 8) == ('consistent', True)
    assert verdict(m, 12) == ('struct-return?', True)
    assert verdict(m, 0) == ('static?', True)
    assert verdict(m, 4) == ('contradicted', True)
    assert verdict(sig('A::~A()'), 4) == ('sdd?', True)
    f = sig('g(int, int, int)')                       # fastcall pops 4
    assert verdict(f, 4) == ('consistent', True)
    assert verdict(f, 0) == ('convention?', True)
    assert verdict(f, 12) == ('convention?', True)
    assert verdict(f, 8) == ('contradicted', True)
    assert verdict(f, 0, free='cdecl') == ('consistent', False)
    v = sig('Log(const char*, ...)')
    assert verdict(v, 0) == ('consistent', False)     # cdecl pops nothing: no test
    assert verdict(v, 4) == ('contradicted', True)


def ins(*mns):
    return [(0x1000 + i, 1, m.split(' ')[0], m.split(' ', 1)[1] if ' ' in m else '') for i, m in enumerate(mns)]


def test_ret_pops():
    assert ret_pops(ins('push esi', 'ret 0x8')) == 8
    assert ret_pops(ins('je 0x1010', 'ret 0x8', 'xor eax, eax', 'ret 0x8')) == 8
    assert ret_pops(ins('je 0x1010', 'ret 0x8', 'ret')) is None
    # an int3 after a conditional jump is an inline breakpoint, not padding
    assert ret_pops(ins('jg 0x1020', 'int3', 'pop esi', 'ret 0x4')) == 4
    # an int3 after a return is padding: what follows is the next function
    assert ret_pops(ins('ret 0x4', 'int3', 'ret 0xc')) == 4


def test_detect_free_and_chance():
    names = ['f%d(int, int, int, int)' % i for i in range(10)] + ['A::m%d(int)' % i for i in range(10)]
    rows = [dict(pc_address='0x%08X' % (0x401000 + 16 * i), demangled=n, confidence='high', how='callgraph')
            for i, n in enumerate(names)]
    pops = {0x401000 + 16 * i: (8 if i < 10 else 4) for i in range(20)}
    out, per, chance, free = retcheck.check(rows, pops)
    assert free == 'fastcall'
    assert per['high']['consistent'] == 20 and per['high']['contradicted'] == 0
    assert 0 <= chance <= 1
