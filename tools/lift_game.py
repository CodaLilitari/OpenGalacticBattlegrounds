"""lift_game.py - path-free lift driver for OpenGalacticBattlegrounds.

Wraps pcrecomp's `disasm32.py` (when no function catalog is provided) and
`drive32.lift_image` to lift a 32-bit PC executable into `<outdir>/recomp_*.c`
and `<outdir>/recomp_part.c`.

All inputs come from CLI arguments; nothing game-specific or path-hardcoded
lives here. Output is derived from the user's own executable and belongs under
a gitignored directory such as `build/`.

Usage:
    python -I tools/lift_game.py --pcrecomp ../pcrecomp \\
        --exe Battlegrounds.exe [--catalog build/work/base_functions.json] \\
        -o build/base/gen [--split 400] [--seeds 0x00401000,0x00402000]
"""
import argparse
import os
import subprocess
import sys
import tempfile


REQUIRED_PCRECOMP_FILES = (
    os.path.join('tools', 'lift', 'drive32.py'),
    os.path.join('tools', 'pe', 'pe_analyze.py'),
    os.path.join('tools', 'disasm', 'disasm32.py'),
)


def validate_pcrecomp(pcrecomp_dir):
    """Ensure `pcrecomp_dir` contains the lifter, PE analyzer, and disassembler."""
    root = os.path.abspath(pcrecomp_dir)
    missing = [rel for rel in REQUIRED_PCRECOMP_FILES
               if not os.path.isfile(os.path.join(root, rel))]
    if missing:
        raise FileNotFoundError(
            '%s: missing required pcrecomp files: %s' % (root, ', '.join(missing)))
    return root


def parse_seeds(values):
    """Parse one or more hex/decimal VA strings (comma-separated or repeated)."""
    out = []
    seen = set()
    for raw in values or ():
        for part in str(raw).split(','):
            tok = part.strip()
            if not tok:
                continue
            va = int(tok, 0) & 0xFFFFFFFF
            if va not in seen:
                seen.add(va)
                out.append(va)
    return out


def _add_pcrecomp_paths(pcrecomp_root):
    for sub in ('lift', 'pe', 'disasm'):
        p = os.path.join(pcrecomp_root, 'tools', sub)
        if p not in sys.path:
            sys.path.insert(0, p)


def _generate_catalog(pcrecomp_root, exe_path, catalog_path, runner=subprocess.run):
    disasm = os.path.join(pcrecomp_root, 'tools', 'disasm', 'disasm32.py')
    os.makedirs(os.path.dirname(os.path.abspath(catalog_path)), exist_ok=True)
    cmd = [sys.executable, '-I', disasm, exe_path, '-o', catalog_path]
    print('+', ' '.join(cmd), flush=True)
    runner(cmd, check=True)
    return catalog_path


def lift_game(pcrecomp_dir, exe_path, out_dir, catalog_path=None, seeds=(),
              split=400, precise_carry=True, allow_errors=False,
              lift_fn=None, runner=subprocess.run):
    """Disassemble (if needed) and lift `exe_path` into `out_dir`.

    When `catalog_path` is omitted, disassembles into a temporary catalog
    outside `out_dir` (since `drive32.lift_image` clears `out_dir` first).
    Returns `(stats, entries)`.
    """
    pr = validate_pcrecomp(pcrecomp_dir)
    exe = os.path.abspath(exe_path)
    if not os.path.isfile(exe):
        raise FileNotFoundError('%s: executable not found' % exe)
    out = os.path.abspath(out_dir)

    if lift_fn is None:
        _add_pcrecomp_paths(pr)
        from drive32 import lift_image  # noqa: E402
        lift_fn = lift_image

    seed_list = parse_seeds(seeds) if not all(isinstance(s, int) for s in seeds) else list(seeds)

    if catalog_path:
        cat = os.path.abspath(catalog_path)
        if not os.path.isfile(cat):
            _generate_catalog(pr, exe, cat, runner=runner)
        stats, entries = lift_fn(exe, cat, out, seeds=seed_list, split=split,
                                 precise_carry=precise_carry)
    else:
        with tempfile.TemporaryDirectory(prefix='ogb-cat-') as td:
            cat = os.path.join(td, 'functions.json')
            _generate_catalog(pr, exe, cat, runner=runner)
            stats, entries = lift_fn(exe, cat, out, seeds=seed_list, split=split,
                                     precise_carry=precise_carry)

    if not allow_errors and stats.get('errors', 0) > 0:
        raise RuntimeError('lift reported %d error(s)' % stats['errors'])
    return stats, entries


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument('--pcrecomp', required=True,
                    help='checkout of CodaLilitari/pcrecomp (pef-tools branch)')
    ap.add_argument('--exe', required=True,
                    help='unwrapped 32-bit PC executable to lift')
    ap.add_argument('--catalog',
                    help='function catalog JSON from disasm32.py (generated if omitted or missing)')
    ap.add_argument('-o', '--outdir', required=True,
                    help='output directory for generated recomp_*.c files')
    ap.add_argument('--split', type=int, default=400,
                    help='functions per generated C chunk (default: 400)')
    ap.add_argument('--seeds', action='append', default=[],
                    help='extra entry VAs to lift (comma-separated or repeated)')
    ap.add_argument('--no-precise-carry', action='store_true',
                    help='disable precise carry tracking in drive32.lift_image')
    ap.add_argument('--allow-errors', action='store_true',
                    help='do not exit non-zero if drive32 reports per-function errors')
    args = ap.parse_args(argv)

    try:
        stats, entries = lift_game(
            args.pcrecomp,
            args.exe,
            args.outdir,
            catalog_path=args.catalog,
            seeds=args.seeds,
            split=args.split,
            precise_carry=not args.no_precise_carry,
            allow_errors=args.allow_errors,
        )
    except (FileNotFoundError, ValueError, RuntimeError) as exc:
        sys.exit(str(exc))

    print('[lift] %d entries (%d lifted, %d alias stubs, %d errors, %d files)' % (
        len(entries), stats.get('lifted', 0), stats.get('alias_stubs', 0),
        stats.get('errors', 0), stats.get('files', 0)), flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
