"""Synthetic checks for tools/clean_library.py (no game files)."""
import os, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
from clean_library import find_thunks, library_start, clean  # noqa: E402

LO = 0x401000
IAT = {0x500000: ('KERNEL32', 'ExitProcess'), 0x500004: ('USER32', 'MessageBoxA'), 0x500008: ('GDI32', 'BitBlt')}


def thunk(slot):
    return b'\xff\x25' + slot.to_bytes(4, 'little')


def build():
    code = bytearray(b'\x90' * 0x40)                 # the program's own code
    code[0x10:0x16] = thunk(0x500000)                # one indirect jump in it: not the block
    code += thunk(0x500000) + thunk(0x500004) + thunk(0x500008)   # the thunk block at 0x40
    code += b'\xcc' * 6 + b'\x90' * 0x40             # then the library
    return bytes(code)


def test_thunk_block():
    t = find_thunks(build(), LO, IAT)
    assert set(t) == {LO + 0x10, LO + 0x40, LO + 0x46, LO + 0x4C}
    assert library_start(t) == LO + 0x40


def test_clean_drops_library_names_and_names_thunks():
    t = find_thunks(build(), LO, IAT)
    rows = [dict(pc_address='0x%08X' % (LO + 0x20), demangled='Game::run()', mac_name='', how='callgraph',
                 confidence='high', other_exe_name='', evidence=''),
            dict(pc_address='0x%08X' % (LO + 0x58), demangled='fopen', mac_name='', how='callgraph',
                 confidence='medium', other_exe_name='', evidence='')]
    kept, dropped = clean(rows, t, LO + 0x40, LO + 0x100)
    names = {r['pc_address']: r['demangled'] for r in kept}
    assert names['0x%08X' % (LO + 0x20)] == 'Game::run()'
    assert [r['demangled'] for r in dropped] == ['fopen']
    assert names['0x%08X' % (LO + 0x46)] == 'MessageBoxA (import thunk, USER32)'
    assert '0x%08X' % (LO + 0x10) not in names       # the stray jump in game code stays unnamed
