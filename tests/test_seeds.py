"""Synthetic checks for tools/seeds.py (no game files)."""
import os, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
from seeds import make_seeds, make_add, confidence_for  # noqa: E402


def row(addr, dem, mac='', conf='high', how='strings'):
    return dict(pc_address='0x%08X' % addr, demangled=dem, mac_name=mac, how=how,
                confidence=conf, other_exe_name='', evidence='')


def mrow(addr, dem, mangled, how):
    return dict(pc_address='0x%08X' % addr, mac_start='0x000100', how=how, score='1',
                mangled=mangled, demangled=dem, pc_size='10', mac_size='15')


def test_make_seeds_keeps_high_and_medium_with_a_mac_name():
    rows = [row(0x401000, 'A::f()', '.f__1AFv', 'high'),
            row(0x401010, 'A::g()', 'g__1AFv', 'medium'),
            row(0x401020, 'A::h()', 'h__1AFv', 'low'),
            row(0x401030, "A::`scalar deleting destructor'(unsigned int)", '', 'high')]
    assert make_seeds(rows) == [dict(pc_address='0x00401000', mac_name='.f__1AFv'),
                                dict(pc_address='0x00401010', mac_name='g__1AFv')]


def test_confidence_by_match_method():
    assert confidence_for('strings') == 'high'
    assert confidence_for('callgraph') == 'medium'
    assert confidence_for('order') == 'low'
    assert confidence_for('gap') == 'low'
    assert confidence_for('something-else') == 'medium'


def test_make_add_takes_only_new_non_seed_names():
    table = [row(0x401000, 'A::f()', '.f__1AFv'),
             row(0x401010, 'A::g()', 'g__1AFv', 'medium')]
    match = [mrow(0x401000, 'A::f()', '.f__1AFv', 'seed'),        # a seed, and already named
             mrow(0x401020, 'A::h()', 'h__1AFv', 'callgraph'),    # new
             mrow(0x401030, 'A::i()', '.h__1AFv', 'order'),       # mangled name just claimed (dot aside)
             mrow(0x401040, 'A::g()', 'x__1AFv', 'order'),        # demangled name already in the table
             mrow(0x401050, '', 'y__1AFv', 'order'),              # no demangled name
             mrow(0x401060, 'A::j()', 'j__1AFv', 'strings')]      # new
    add = make_add(match, table)
    assert [(r['pc_address'], r['confidence'], r['script_name']) for r in add] == [
        ('0x00401020', 'medium', 'callgraph'), ('0x00401060', 'high', 'strings')]
    assert add[0]['mac_name'] == 'h__1AFv' and add[0]['replaces'] == ''
