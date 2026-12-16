"""gen_glue.py - path-free dispatch table, header, and identifier renaming for a lift.

Reads `<gen>/recomp_part.c` (address -> `sub_XXXXXXXX`), optionally applies
C-safe recovered identifiers from `--names` (`merged_<label>.json`) and drops
conflicting names on catalog fragments from `--fragments` (`*.fragments.tsv`),
writes `<gen>/recomp_funcs.h` and `<gen>/recomp_dispatch.c`, and renames every
`sub_XXXXXXXX` reference across `<gen>/recomp_*.c` (skipping `recomp_part.c`
and `recomp_dispatch.c`).

Contains zero hardcoded paths and zero game-specific patches (shared-epilogue
unwinding and guest SEH live in pcrecomp's lifter and win32hle runtime).

Usage:
    python -I tools/gen_glue.py --gen build/base/gen \\
        [--names build/names/merged_Battlegrounds.json] \\
        [--fragments build/names/work/base_fixed.fragments.tsv]
"""
import argparse
import csv
import json
import os
import re
import sys

PART_ENTRY_RE = re.compile(
    r'\{\s*0x([0-9A-Fa-f]{8})u,\s*(sub_[0-9A-Fa-f]{8})\s*\}'
)
IDENT_RE = re.compile(r'[A-Za-z_][A-Za-z0-9_]*')
SUB_RE = re.compile(r'\bsub_([0-9A-Fa-f]{8})\b')

# Reserved C11/C++ keywords and runtime macros that cannot serve as plain C
# function names in generated recomp_*.c files.
RESERVED_C_WORDS = frozenset({
    'auto', 'break', 'case', 'char', 'const', 'continue', 'default', 'do',
    'double', 'else', 'enum', 'extern', 'float', 'for', 'goto', 'if',
    'inline', 'int', 'long', 'register', 'restrict', 'return', 'short',
    'signed', 'sizeof', 'static', 'struct', 'switch', 'typedef', 'union',
    'unsigned', 'void', 'volatile', 'while',
    'eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi',
    'main',
})


def parse_part_entries(part_text):
    """Parse `{ 0xXXXXXXXXu, sub_XXXXXXXX }` entries from `recomp_part.c`.

    Returns a sorted, address-deduplicated list of `(addr_int, sub_name)` pairs.
    """
    seen = {}
    for hex_addr, sub in PART_ENTRY_RE.findall(part_text):
        addr = int(hex_addr, 16)
        seen.setdefault(addr, 'sub_%08X' % addr)
    if not seen:
        raise ValueError('no dispatch entries found in recomp_part.c')
    return sorted(seen.items())


def load_names(names_path):
    """Load address -> identifier mapping from `merged_<label>.json`.

    Accepts either `{"0x00401000": {"name": "Foo"}}` or `{"0x00401000": "Foo"}`.
    Keys are normalized to integer addresses.
    """
    if not names_path:
        return {}
    raw = json.load(open(names_path, 'r', encoding='utf-8'))
    out = {}
    for k, v in raw.items():
        addr = int(k, 16) if isinstance(k, str) else int(k)
        if isinstance(v, dict):
            name = v.get('name', '')
        elif isinstance(v, str):
            name = v
        else:
            continue
        if name:
            out[addr] = name
    return out


def load_fragments(fragments_path):
    """Load catalog fragment addresses from `fixups.py`'s `*.fragments.tsv`.

    Returns `{fragment_va: inside_va}`. Supports `fragment`/`inside` headers
    from `fixups.py` as well as `pc_address` if present.
    """
    if not fragments_path:
        return {}
    frags = {}
    with open(fragments_path, 'r', encoding='utf-8') as f:
        reader = csv.DictReader(f, delimiter='\t')
        for row in reader:
            raw_a = (row.get('fragment') or row.get('pc_address') or '').strip()
            raw_in = (row.get('inside') or '').strip()
            if not raw_a:
                continue
            a = int(raw_a, 16)
            frags[a] = int(raw_in, 16) if raw_in else 0
    return frags


def _sanitize_identifier(name, addr):
    """Coerce `name` into a valid, non-reserved C identifier."""
    clean = re.sub(r'[^A-Za-z0-9_]', '_', name)
    if not clean or clean[0].isdigit():
        clean = '_' + clean
    if clean in RESERVED_C_WORDS:
        clean = '%s_%08X' % (clean, addr)
    return clean


def build_identifier_map(entries, names=None, fragments=None, strict=False):
    """Build `{sub_XXXXXXXX: c_ident}` for all dispatch `entries`.

    - Entries listed in `fragments` keep their `sub_XXXXXXXX` fallback name so
      fall-through blocks inside another function never claim a real symbol name
      while still remaining dispatchable.
    - When `strict=True`, invalid or duplicate identifiers raise `ValueError`.
      When `strict=False` (default), invalid characters, reserved C words, and
      duplicates are deterministically sanitized/disambiguated with `_XXXXXXXX`.

    Returns `(ident_map, stats)` where `stats` counts named entries and
    fragments encountered.
    """
    names = names or {}
    fragments = fragments or {}
    used = set()
    ident = {}
    named = 0
    frags_seen = 0
    frags_unnamed = 0

    # Reserve default sub_XXXXXXXX names for entries that will remain unnamed
    # so a recovered name can never collide with an unnamed entry's own symbol.
    for addr, sub in entries:
        if addr in fragments or addr not in names:
            used.add(sub)

    for addr, sub in entries:
        is_frag = addr in fragments
        if is_frag:
            frags_seen += 1
            if addr in names:
                frags_unnamed += 1
            ident[sub] = sub
            continue

        cand = names.get(addr)
        if not cand or cand == sub:
            ident[sub] = sub
            continue

        if strict:
            if not IDENT_RE.fullmatch(cand) or cand in RESERVED_C_WORDS:
                raise ValueError('invalid C identifier %r for 0x%08X' % (cand, addr))
            if cand in used:
                raise ValueError('duplicate C identifier %r for 0x%08X' % (cand, addr))
            chosen = cand
        else:
            chosen = _sanitize_identifier(cand, addr)
            if chosen in used:
                chosen = '%s_%08X' % (chosen, addr)
                while chosen in used:
                    chosen += '_'

        used.add(chosen)
        ident[sub] = chosen
        if chosen != sub:
            named += 1

    return ident, {
        'entries': len(entries),
        'named': named,
        'fragments_seen': frags_seen,
        'fragments_unnamed': frags_unnamed,
    }


def render_funcs_header(entries, ident):
    """Render `recomp_funcs.h` declaring every dispatchable lifted function."""
    lines = ['/* generated by gen_glue.py */', '#pragma once']
    for _addr, sub in entries:
        lines.append('void %s(void);' % ident[sub])
    return '\n'.join(lines) + '\n'


def render_dispatch_source(entries, ident):
    """Render `recomp_dispatch.c` mapping sorted guest VAs to lifted functions."""
    lines = [
        '/* generated by gen_glue.py */',
        '#define RECOMP_GENERATED_CODE',
        '#include "recomp_types.h"',
        '#include "recomp_funcs.h"',
        '',
        'const recomp_dispatch_entry_t recomp_dispatch_table[] = {',
    ]
    for addr, sub in entries:
        lines.append('    { 0x%08Xu, %s },' % (addr, ident[sub]))
    lines.append('};')
    lines.append('const uint32_t recomp_dispatch_count = %du;' % len(entries))
    return '\n'.join(lines) + '\n'


def rename_chunk_text(text, ident):
    """Replace `sub_XXXXXXXX` identifiers in one lifted C chunk using `ident`.

    Returns `(new_text, replacement_count)`. Only counts actual changes so
    re-running on an already renamed chunk is a clean no-op.
    """
    count = 0

    def _repl(match):
        nonlocal count
        key = 'sub_' + match.group(1).upper()
        target = ident.get(key)
        if target and target != match.group(0):
            count += 1
            return target
        return match.group(0)

    return SUB_RE.sub(_repl, text), count


def generate_glue(gen_dir, names_path=None, fragments_path=None, strict=False):
    """Generate `recomp_funcs.h` and `recomp_dispatch.c` and rename lifted chunks."""
    gen = os.path.abspath(gen_dir)
    part_path = os.path.join(gen, 'recomp_part.c')
    if not os.path.isfile(part_path):
        raise FileNotFoundError('%s: missing recomp_part.c (run lift_game.py first)' % gen)

    entries = parse_part_entries(open(part_path, 'r', encoding='utf-8').read())
    names = load_names(names_path)
    fragments = load_fragments(fragments_path)
    ident, stats = build_identifier_map(entries, names=names, fragments=fragments, strict=strict)

    with open(os.path.join(gen, 'recomp_funcs.h'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(render_funcs_header(entries, ident))
    with open(os.path.join(gen, 'recomp_dispatch.c'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(render_dispatch_source(entries, ident))

    renamed_uses = 0
    files_updated = 0
    for fn in sorted(os.listdir(gen)):
        if not (fn.startswith('recomp_') and fn.endswith('.c')):
            continue
        if fn in ('recomp_part.c', 'recomp_dispatch.c'):
            continue
        p = os.path.join(gen, fn)
        old_text = open(p, 'r', encoding='utf-8').read()
        new_text, n = rename_chunk_text(old_text, ident)
        if n > 0:
            with open(p, 'w', encoding='utf-8', newline='\n') as f:
                f.write(new_text)
            renamed_uses += n
            files_updated += 1

    stats['renamed_uses'] = renamed_uses
    stats['files_updated'] = files_updated
    return stats


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument('--gen', required=True,
                    help='directory containing lifted recomp_*.c and recomp_part.c')
    ap.add_argument('--names',
                    help='optional C-safe merged names JSON (merged_<label>.json)')
    ap.add_argument('--fragments',
                    help='optional catalog fragments TSV from tools/fixups.py')
    ap.add_argument('--strict', action='store_true',
                    help='fail on invalid/duplicate identifiers instead of disambiguating')
    args = ap.parse_args(argv)

    try:
        stats = generate_glue(
            args.gen,
            names_path=args.names,
            fragments_path=args.fragments,
            strict=args.strict,
        )
    except (FileNotFoundError, ValueError) as exc:
        sys.exit(str(exc))

    print('[glue] %d entries, %d named, %d fragments (%d unnamed), %d identifier uses renamed across %d files' % (
        stats['entries'], stats['named'], stats['fragments_seen'],
        stats['fragments_unnamed'], stats['renamed_uses'], stats['files_updated'],
    ), flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
