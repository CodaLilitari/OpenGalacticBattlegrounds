"""Synthetic checks for tools/merge_add.py (no game files)."""
import os, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
from merge_add import merge_one, carry, is_correction, load_sizes  # noqa: E402


def row(addr, dem, mac='', how='callgraph', conf='medium', ev=''):
    return dict(pc_address='0x%08X' % addr, demangled=dem, mac_name=mac, how=how,
                confidence=conf, other_exe_name='', evidence=ev)


def add(addr, dem, mac='', conf='high', ev='', replaces='', script=''):
    return dict(pc_address='0x%08X' % addr, demangled=dem, mac_name=mac, confidence=conf,
                evidence=ev, replaces=replaces, script_name=script)


SIZES = {0x401000: 16, 0x401010: 17, 0x401020: 100, 0x401030: 100, 0x401040: 100}


def test_correction_markers():
    assert is_correction(add(0x401000, 'A::f()', replaces='g__1AFv'))
    assert is_correction(add(0x401000, 'A::f()', conf='conflict: currently g__1AFv'))
    assert not is_correction(add(0x401000, 'A::f()'))


def test_plain_add_names_only_unnamed_with_an_unused_name():
    tab = {0x401020: row(0x401020, 'A::old()')}
    st = merge_one(tab, [add(0x401030, 'A::new()', 'new__1AFv', script='callgraph'),
                         add(0x401020, 'A::other()'),          # already named
                         add(0x401040, 'A::old()')], SIZES, 'rematch')   # name used elsewhere
    assert tab[0x401030]['how'] == 'rematch'
    assert tab[0x401030]['evidence'] == 'rematch: callgraph'
    assert 0x401040 not in tab
    assert st['added'] == 1 and st['skipped'] == 2


def test_correction_respects_the_folded_stub_boundary():
    tab = {0x401000: row(0x401000, 'A::wrong16()'), 0x401010: row(0x401010, 'A::wrong17()')}
    st = merge_one(tab, [add(0x401000, 'A::right()', replaces='wrong16__1AFv'),   # 16 bytes: kept
                         add(0x401010, 'A::right()', replaces='wrong17__1AFv'),   # 17 bytes: replaced
                         add(0x401099, 'A::new()', conf='conflict: currently z__1AFv')], SIZES, 'vtable')
    assert tab[0x401000]['demangled'] == 'A::wrong16()'
    assert tab[0x401010]['demangled'] == 'A::right()' and tab[0x401010]['how'] == 'vtable-corrected'
    assert tab[0x401010]['evidence'].endswith('; replaces A::wrong17() (callgraph)')
    # an address outside the catalog defaults to a big size and takes the correction
    assert tab[0x401099]['demangled'] == 'A::new()' and tab[0x401099]['confidence'] == 'high'
    assert st['kept (folded stub)'] == 1 and st['corrected'] == 2


def test_correction_to_a_name_used_elsewhere_keeps_the_old_row():
    tab = {0x401020: row(0x401020, 'A::wrong()'), 0x401030: row(0x401030, 'A::taken()')}
    st = merge_one(tab, [add(0x401020, 'A::taken()', replaces='wrong__1AFv')], SIZES, 'vtable')
    assert tab[0x401020]['demangled'] == 'A::wrong()'      # the old name survives the refused correction
    assert st['skipped, name used elsewhere'] == 1
    # and the refused correction must not have freed the old name for reuse
    st = merge_one(tab, [add(0x401040, 'A::wrong()')], SIZES, 'vtable')
    assert 0x401040 not in tab and st['skipped'] == 1


def test_carry_only_this_pass_and_never_a_duplicate():
    tables = {'base': {0x401000: row(0x401000, 'A::f()', 'f__1AFv', how='vtable'),
                       0x401010: row(0x401010, 'A::g()', 'g__1AFv', how='vtable-corrected'),
                       0x401020: row(0x401020, 'A::h()', 'h__1AFv', how='callgraph')},
              'cc': {0x402010: row(0x402010, 'A::other()', 'o__1AFv')}}
    pairs = [(0x401000, 0x402000, 'identical'), (0x401010, 0x402010, 'same-shape'),
             (0x401020, 0x402020, 'identical')]
    counts = carry(tables, pairs, 'vtable')
    assert tables['cc'][0x402000]['demangled'] == 'A::f()'
    assert tables['cc'][0x402000]['how'] == 'carried' and tables['cc'][0x402000]['confidence'] == 'medium'
    assert tables['cc'][0x402010]['demangled'] == 'A::other()'   # partner already named
    assert 0x402020 not in tables['cc']                          # not this pass's name
    assert counts[('base', 'cc')] == 1


def test_load_sizes_counts_only_function_starts():
    cat = {'functions': [dict(address=0x1000, end=0x1010, entry_kind='start'),
                         dict(address=0x1008, end=0x1010, entry_kind='mid')]}
    assert load_sizes(cat) == {0x1000: 16}
