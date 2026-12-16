"""Synthetic checks for tools/vtables.py (no game files)."""
import os, struct, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
from vtables import (parse_mac_vtables, store_targets, cut_pc_runs, cls_of_mangled, msvc_order,  # noqa: E402
                     load_known, score_slots, pair_vtables, resolve_proposals, find_operator_delete)


def mac_fixture():
    data = bytearray(0x200)
    w = lambda o, v: struct.pack_into('>I', data, o, v)  # noqa: E731
    toc = 0x80
    w(0x40, 0x10); w(0x44, toc)          # transition vector -> code 0x10
    w(0x48, 0x20); w(0x4C, toc)          # transition vector -> code 0x20
    w(0x60, 0x70)                        # type_info -> class name at 0x70
    data[0x70:0x77] = b'Widget\0'
    w(0x90, 0x60); w(0x94, 0)            # vtable header [type_info*, 0, slots...]
    w(0x98, 0x40); w(0x9C, 0x48)
    rel = {0x40: ('S', 0), 0x44: ('S', 1), 0x48: ('S', 0), 0x4C: ('S', 1),
           0x60: ('S', 1), 0x90: ('S', 1), 0x98: ('S', 1), 0x9C: ('S', 1)}
    start = {0x10: 'f__6WidgetFv', 0x20: 'g__6WidgetFi'}
    return bytes(data), rel, toc, start


def test_parse_mac_vtables():
    data, rel, toc, start = mac_fixture()
    out = parse_mac_vtables(data, rel, toc, start)
    assert out == [dict(data=0x90, cls='Widget', primary=True, slots=['f__6WidgetFv', 'g__6WidgetFi'])]
    # without the slot relocations there is no vtable at all
    assert parse_mac_vtables(data, {k: v for k, v in rel.items() if k < 0x98}, toc, start) == []


def test_pc_stores_and_runs():
    insns = [(0x401000, 7, 'mov', 'dword ptr [eax], 0x650000'),
             (0x401007, 5, 'mov', 'ecx, 0x650000'),
             (0x40100C, 5, 'mov', 'ecx, 0x1234'),
             (0x401011, 2, 'call', '0x402000')]
    assert store_targets(insns, lambda v: v == 0x650000) == [0x650000, 0x650000]
    words = {0x650000: 0x401000, 0x650004: 0x401010, 0x650008: 0x402000, 0x65000C: 7}
    runs = cut_pc_runs({0x650000: [0x400000], 0x650008: [0x400100]}, words.__getitem__,
                       (0x650000, 0x651000), lambda v: 0x400000 <= v < 0x500000)
    assert runs[0]['slots'] == [0x401000, 0x401010]      # cut at the next stored address
    assert runs[1]['slots'] == [0x402000]                # a non-code word ends the run


def test_mangled_helpers_and_msvc_order():
    assert cls_of_mangled('setup__10RGE_MasterFv') == 'RGE_Master'
    assert cls_of_mangled('.__ct__6WidgetFv') == 'Widget'
    assert cls_of_mangled('plain') is None
    slots = ['f__6WidgetFv', 'g__6WidgetFi', 'g__6WidgetFd', 'h__6WidgetFv']
    out, group = msvc_order(slots)
    assert out == ['f__6WidgetFv', 'g__6WidgetFd', 'g__6WidgetFi', 'h__6WidgetFv']
    assert group == [None, 1, 1, None]


def test_load_known_and_score():
    rows = [dict(pc_address='0x00401000', demangled='Widget::f()', mac_name='.f__6WidgetFv'),
            dict(pc_address='0x00401010', demangled="Widget::`scalar deleting destructor'(unsigned int)", mac_name='')]
    assert load_known(rows) == {0x401000: 'f__6WidgetFv', 0x401010: 'SDD:Widget'}
    known = {0x401000: 'f__6WidgetFv', 0x401010: 'x__6WidgetFv', 0x401020: 'y__6WidgetFv'}
    size = {0x401000: 100, 0x401010: 100, 0x401020: 8}
    # agree on f; x vs g conflicts; the tiny third slot counts neither way
    assert score_slots([0x401000, 0x401010, 0x401020],
                       ['f__6WidgetFv', 'g__6WidgetFi', 'h__6WidgetFv'], known, size) == (1, 1)


def widget_mac():
    return [dict(cls='Widget', primary=True,
                 slots=['__dt__6WidgetFv', 'f__6WidgetFv', 'g__6WidgetFi', 'g__6WidgetFd'])]


SIZES = {a: 100 for a in (0x400000, 0x401000, 0x401010, 0x401020, 0x401030)}


def test_pairing_votes_and_unconfirmed_overloads():
    pv = [dict(va=0x650000, slots=[0x401000, 0x401010, 0x401020, 0x401030], stored_by=[0x400000])]
    known = {0x400000: '__ct__6WidgetFv', 0x401010: 'f__6WidgetFv'}
    proposals, conflicts, stats = pair_vtables(pv, widget_mac(), known, SIZES)
    assert proposals[0x401000][0][0] == 'SDD:Widget|__dt__6WidgetFv'
    assert proposals[0x401010][0][0] == 'f__6WidgetFv'
    assert 0x401020 not in proposals and 0x401030 not in proposals   # overload group unconfirmed
    assert stats['overload slots skipped'] == 2 and stats['pc vtables paired'] == 1
    assert conflicts == []


def test_pairing_confirmed_overload_group_names_both():
    pv = [dict(va=0x650000, slots=[0x401000, 0x401010, 0x401020, 0x401030], stored_by=[0x400000])]
    # MSVC order is [dtor, f, g(double), g(int)]: name the g(double) slot and the group is trusted
    known = {0x400000: '__ct__6WidgetFv', 0x401010: 'f__6WidgetFv', 0x401020: 'g__6WidgetFd'}
    proposals, _c, _s = pair_vtables(pv, widget_mac(), known, SIZES)
    assert proposals[0x401030][0][0] == 'g__6WidgetFi'


def test_pairing_needs_agreement():
    pv = [dict(va=0x650000, slots=[0x401000, 0x401010, 0x401020, 0x401030], stored_by=[])]
    proposals, _c, stats = pair_vtables(pv, widget_mac(), {}, SIZES)
    assert not proposals and stats['pc vtables unpaired'] == 1


def test_resolve_corrections_sdd_and_divergence():
    proposals = {0x401000: [('SDD:Widget|__dt__6WidgetFv', 'high', 0x650000, 0)],
                 0x402000: [('SDD:Gadget|__dt__6GadgetFv', 'high', 0x651000, 0)],
                 0x401010: [('f__6WidgetFv', 'medium', 0x650000, 1)],
                 0x401020: [('a__6WidgetFv', 'high', 0x650000, 2), ('b__6WidgetFv', 'high', 0x652000, 0)]}
    known = {0x401010: 'wrong__6WidgetFv'}
    size = {0x401000: 40, 0x402000: 40, 0x401010: 100, 0x401020: 100, 0x401080: 60, 0x402080: 60}
    calls = {0x401000: [0x409000, 0x401080], 0x402000: [0x409000, 0x402080]}
    assert find_operator_delete({0x401000: (), 0x402000: ()}, calls) == 0x409000
    new, stats = resolve_proposals(proposals, known, size, calls, lambda m: 'D:' + m)
    by_addr = {r['pc_address']: r for r in new}
    assert by_addr['0x00401000']['demangled'] == "Widget::`scalar deleting destructor'(unsigned int)"
    assert by_addr['0x00401080']['mac_name'] == '__dt__6WidgetFv'      # the real destructor, from the callee
    assert by_addr['0x00401010']['replaces'] == 'wrong__6WidgetFv'     # a correction
    assert by_addr['0x00401010']['evidence'] == 'vtable 0x00650000, 1 slot(s)'
    assert '0x00401020' not in by_addr                                 # divergent proposals: no name
    assert stats['matcher names corrected'] == 1
    assert known == {0x401010: 'wrong__6WidgetFv'}                     # the caller's table is untouched
