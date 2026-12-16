"""Synthetic checks for tools/apply_hand.py (no game files)."""
import os, sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
from apply_hand import apply_fixes  # noqa: E402


def row(addr, dem):
    return dict(pc_address='0x%08X' % addr, demangled=dem, mac_name='', how='callgraph',
                confidence='low', other_exe_name='', evidence='old')


def fix(addr, action, dem='', mac='', ev='by hand'):
    return dict(base_address='0x%08X' % addr, action=action, demangled=dem, mac_name=mac, evidence=ev)


def test_name_steals_the_name_and_drop_removes():
    rows = {0x401000: row(0x401000, 'A::right()'), 0x401010: row(0x401010, 'A::wrong()'),
            0x401020: row(0x401020, 'A::gone()')}
    named, dropped = apply_fixes(rows, [fix(0x401010, 'name', 'A::right()', 'right__1AFv'),
                                        fix(0x401020, 'drop')], lambda a: a)
    assert 0x401000 not in rows                       # the name was stolen from here
    assert rows[0x401010]['demangled'] == 'A::right()' and rows[0x401010]['how'] == 'hand'
    assert rows[0x401010]['confidence'] == 'high' and rows[0x401010]['evidence'] == 'by hand'
    assert 0x401020 not in rows
    assert (named, dropped) == (1, 1)


def test_unpaired_fix_skips_and_later_fix_wins():
    rows = {0x402000: row(0x402000, 'A::old()')}
    to_cc = {0x401000: 0x402000}.get
    fixes = [fix(0x401099, 'name', 'A::nowhere()'),               # no pair: skipped
             fix(0x401000, 'name', 'A::first()'),
             fix(0x401000, 'name', 'A::second()')]                # later fix wins
    named, _ = apply_fixes(rows, fixes, to_cc, lambda f: ' (carried from Base.exe %s)' % f['base_address'])
    assert rows[0x402000]['demangled'] == 'A::second()'
    assert rows[0x402000]['evidence'] == 'by hand (carried from Base.exe 0x00401000)'
    assert named == 2


def test_drop_of_an_absent_row_counts_nothing():
    rows = {}
    assert apply_fixes(rows, [fix(0x401000, 'drop')], lambda a: a) == (0, 0)


def test_unknown_action_is_refused():
    with pytest.raises(SystemExit):
        apply_fixes({}, [fix(0x401000, 'rename', 'A::f()')], lambda a: a)
