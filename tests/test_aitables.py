"""Synthetic checks for tools/aitables.py (no game files)."""
import os, struct, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
from aitables import camel, read_cstring, index_mac_ai, find_definers, sites_from_insns, assign_names  # noqa: E402

DEFS = {0x500000: 'TA', 0x500100: 'TF'}
STRINGS = {0x600000: 'acknowledge-event', 0x600100: 'unit-type-count', 0x600200: 'hold-koh-ruin'}


def test_camel_and_cstring():
    assert camel('acknowledge-event') == 'AcknowledgeEvent'
    assert camel('can_build gate') == 'CanBuildGate'
    assert camel('--leading') == 'Leading'
    img = bytearray(0x200)
    img[0x40:0x48] = b'build\0xx'
    img[0x80:0x83] = b'a\x01b'
    img[0xC0:0xC0 + 90] = b'x' * 90
    assert read_cstring(bytes(img), 0x400000, 0x400040) == 'build'
    assert read_cstring(bytes(img), 0x400000, 0x400080) is None      # control bytes
    assert read_cstring(bytes(img), 0x400000, 0x4000C0) is None      # too long
    assert read_cstring(bytes(img), 0x400000, 0x500000) is None      # outside the image


def test_mac_index_and_definers():
    mac, mac_ci = index_mac_ai(['.TAAcknowledgeEvent__Fv', 'TFHoldKOHRuin__Fv', 'TA1__Fv', 'Other__Fv'])
    assert mac == {'TAAcknowledgeEvent': 'TAAcknowledgeEvent__Fv', 'TFHoldKOHRuin': 'TFHoldKOHRuin__Fv'}
    assert mac_ci['tfholdkohruin'] == 'TFHoldKOHRuin__Fv'
    rows = [dict(pc_address='0x00500000', demangled='AIExpert::defAction(char*, int)'),
            dict(pc_address='0x00500100', demangled='AIExpert::defFact(char*)')]
    assert find_definers(rows) == DEFS
    assert find_definers(rows[:1]) is None


def ins(*ops):
    out, a = [], 0x401000
    for mn, op in ops:
        out.append((a, 1, mn, op))
        a += 1
    return out


def sites(ops, caller=0x401000):
    return sites_from_insns(ins(*ops), caller, DEFS, STRINGS.get)


def test_sites_read_the_pushes_positionally():
    # defAction("acknowledge-event", 2, fn): pushes are fn, 2, name in that order on x86
    s = sites([('push', '0x402000'), ('push', '2'), ('push', '0x600000'), ('call', '0x500000')])
    assert s == [('TA', 'acknowledge-event', 0x402000, 0x401000)]
    # defFact takes one more argument: the function is four pushes back
    s = sites([('push', '0x403000'), ('push', 'eax'), ('push', '1'), ('push', '0x600100'), ('call', '0x500100')])
    assert s == [('TF', 'unit-type-count', 0x403000, 0x401000)]
    # too few pushes for a fact records no function; any call clears the pushes
    s = sites([('push', '0x403000'), ('push', '1'), ('push', '0x600100'), ('call', '0x500100')])
    assert s == [('TF', 'unit-type-count', None, 0x401000)]
    s = sites([('push', '0x402000'), ('call', 'eax'), ('push', '2'), ('push', '0x600000'), ('call', '0x500000')])
    assert s == []                                        # only two pushes left before the definer


def test_sites_from_hand_written_bytes():
    # push 0x402000 (68 ..), push 2 (6A 02), push 0x600000 (68 ..), call +0 (E8 00000000 -> next insn)
    code = (b'\x68' + struct.pack('<I', 0x402000) + b'\x6a\x02'
            + b'\x68' + struct.pack('<I', 0x600000) + b'\xe8' + struct.pack('<i', 0x500000 - (0x401000 + 17)))
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    got = sites_from_insns(Cs(CS_ARCH_X86, CS_MODE_32).disasm_lite(code, 0x401000), 0x401000, DEFS, STRINGS.get)
    assert got == [('TA', 'acknowledge-event', 0x402000, 0x401000)]


def test_assign_names_conflicts_folds_and_case():
    mac, mac_ci = index_mac_ai(['TAAcknowledgeEvent__Fv', 'TFUnitTypeCount__Fv', 'TFHoldKOHRuin__Fv'])
    known = {0x402000: 'TAWrong__Fv'}
    all_sites = [('TA', 'acknowledge-event', 0x402000, 0x401000),   # already named, differently
                 ('TF', 'unit-type-count', 0x403000, 0x401000),
                 ('TF', 'hold-koh-ruin', 0x404000, 0x401000),       # case differs on the Mac side
                 ('TA', 'acknowledge-event', 0x405000, 0x401000),   # same stub, two scripts...
                 ('TF', 'unit-type-count', 0x405000, 0x401000),
                 ('TA', 'no-such-command', 0x406000, 0x401000)]
    out, stats = assign_names(all_sites, mac, mac_ci, known, lambda m: 'D:' + m)
    by_addr = {r['pc_address']: r for r in out}
    assert by_addr['0x00402000']['confidence'] == 'conflict: currently TAWrong__Fv'
    assert by_addr['0x00402000']['replaces'] == 'TAWrong__Fv'
    assert by_addr['0x00403000']['demangled'] == 'D:TFUnitTypeCount__Fv'
    assert by_addr['0x00404000']['mac_name'] == 'TFHoldKOHRuin__Fv'
    assert '0x00405000' not in by_addr                              # folded stub gets neither name
    assert by_addr['0x00406000']['demangled'] == '' and by_addr['0x00406000']['confidence'] == 'unmatched'
    assert stats['named'] == 2 and stats['folded stub registered under several names'] == 2
