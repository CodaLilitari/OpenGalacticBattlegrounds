"""clean_library.py - drop names from the PC exe's library code, name its import thunks.

MSVC links the program's own code first, then a block of import thunks
(`jmp dword ptr [IAT slot]`), then the static libraries: the C runtime and
anything else linked in. The Mac build's libraries are different code
(CodeWarrior's runtime, Westlake's stand-ins), so a Mac name that a matcher
put in the PC's library region is wrong. Worse, both PC exes link the same
library bytes, so the same wrong name shows up in both and pairing the two
exes appears to confirm it.

This keeps names below the first run of three or more back-to-back import
thunks and in other code sections, names each thunk after its import, and
drops every other name in the library region.

Usage: python -I clean_library.py EXE NAMES.tsv -o OUT.tsv
"""
import argparse, csv, sys

COLS = ['pc_address', 'demangled', 'mac_name', 'how', 'confidence', 'other_exe_name', 'evidence']


def find_thunks(code, lo, iat):
    """{address: (dll, name)} for every `jmp dword ptr [slot]` (FF 25 slot) in code at address lo
    whose slot is in iat ({slot: (dll, name)})."""
    out = {}
    i = code.find(b'\xff\x25')
    while i != -1:
        if i + 6 <= len(code):
            slot = int.from_bytes(code[i + 2:i + 6], 'little')
            if slot in iat:
                out[lo + i] = iat[slot]
        i = code.find(b'\xff\x25', i + 1)
    return out


def library_start(thunks):
    """Address of the first run of three or more consecutive thunks, or None."""
    for a in sorted(thunks):
        if a + 6 in thunks and a + 12 in thunks:
            return a
    return None


def clean(rows, thunks, first, end):
    """(kept rows with thunks named, dropped rows) for library code in [first, end)."""
    kept, dropped = [], []
    for r in rows:
        a = int(r['pc_address'], 16)
        if a in thunks and a >= first:
            continue                                  # renamed below
        if first <= a < end:
            dropped.append(r)
        else:
            kept.append(r)
    for a, (dll, name) in sorted(thunks.items()):
        if a >= first:
            kept.append(dict(pc_address='0x%08X' % a, demangled='%s (import thunk, %s)' % (name, dll), mac_name='',
                             how='import-thunk', confidence='high', other_exe_name='',
                             evidence='jmp dword ptr [IAT] to %s!%s' % (dll, name)))
    kept.sort(key=lambda r: int(r['pc_address'], 16))
    return kept, dropped


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('exe'); ap.add_argument('names'); ap.add_argument('-o', '--out', required=True)
    args = ap.parse_args()
    import pefile
    pe = pefile.PE(args.exe)
    base = pe.OPTIONAL_HEADER.ImageBase
    img = pe.get_memory_mapped_image()
    iat = {}
    for e in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', []):
        for i in e.imports:
            iat[i.address] = (e.dll.decode().split('.')[0], (i.name or b'').decode() or 'Ordinal_%d' % i.ordinal)
    text = next(s for s in pe.sections if s.Name.startswith(b'.text'))
    lo = base + text.VirtualAddress
    hi = lo + text.Misc_VirtualSize
    thunks = find_thunks(img[lo - base:hi - base], lo, iat)
    first = library_start(thunks)
    if first is None:
        sys.exit('no block of import thunks found')
    rows = list(csv.DictReader(open(args.names), delimiter='\t'))
    kept, dropped = clean(rows, thunks, first, hi)
    with open(args.out, 'w') as o:
        o.write('\t'.join(COLS) + '\n')
        for r in kept:
            o.write('\t'.join((r.get(c, '') or '') for c in COLS) + '\n')
    print('library code 0x%08X-0x%08X: dropped %d names there, named %d import thunks; %d names now' % (
        first, hi, len(dropped), sum(1 for a in thunks if a >= first), len(kept)))
    for r in dropped:
        print('   dropped %s %s/%s %s' % (r['pc_address'], r['how'], r['confidence'], r['demangled'][:70]))


if __name__ == '__main__':
    main()
