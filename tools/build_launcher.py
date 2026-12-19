"""build_launcher.py - Build and optionally package the clean-room standalone
OpenGalacticBattlegrounds GUI Launcher & Asset/ISO Importer (`ogb-launcher`).

Requires ZERO game files and ZERO pcrecomp checkout: everything compiled and
packaged here is 100% original Apache-2.0 source from this repository.

Examples:
  # Build for the current host OS (linux64, linux32, win64, or macos)
  python -I tools/build_launcher.py -o build

  # Cross-compile native Windows x86_64 launcher from Linux (MinGW-w64)
  python -I tools/build_launcher.py --target win64 \\
      --sdl2-prefix /path/to/SDL2/x86_64-w64-mingw32 \\
      --sdl2-ttf-prefix /path/to/SDL2_ttf/x86_64-w64-mingw32 \\
      --package build/ogb-launcher-windows-x86_64.zip -o build
"""
import argparse
import os
import shutil
import subprocess
import sys
import tarfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(HERE)
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import build_game  # noqa: E402

LAUNCHER_SOURCES = (
    'ogb_inflate.c',
    'ogb_config.c',
    'ogb_assets.c',
    'ogb_dialog.c',
    'ogb_gui.c',
    'ogb_launcher.c',
)

LAUNCHER_HEADERS = (
    'ogb_inflate.h',
    'ogb_config.h',
    'ogb_assets.h',
    'ogb_dialog.h',
    'ogb_gui.h',
)

RELEASE_ROOT_FILES = (
    'README.md',
    'LICENSE',
    'LICENSE-ADDENDUM.md',
    'NOTICE',
    'requirements.txt',
    'docs/agent.md',
)


def resolve_launcher_toolchain(target, cc_override=None, host_platform=None,
                               sdl2_prefix=None, sdl2_ttf_prefix=None, probe_sdl=True):
    """Return compiler, flags, runtime DLLs, and binary extension for ogb-launcher."""
    if target not in build_game.TARGETS:
        raise ValueError('unknown target %r (expected one of %s)' % (target, ', '.join(build_game.TARGETS)))
    cc = build_game.pick_compiler(target, cc_override=cc_override, host_platform=host_platform)
    arch_flags = ['-m32'] if target == 'linux32' else []
    extra_cflags = []
    link_flags = list(arch_flags)
    sys_libs = []
    exe_ext = ''

    if target == 'win64':
        extra_cflags.append('-DSDL_MAIN_HANDLED')
        exe_ext = '.exe'
        plat = (host_platform or sys.platform).lower()
        if not plat.startswith(('win', 'msys', 'cygwin')):
            sys_libs = ['-static-libgcc', '-lm', '-lcomdlg32', '-lole32', '-lshell32', '-luuid']
        else:
            sys_libs = ['-lm', '-lcomdlg32', '-lole32', '-lshell32', '-luuid']
    elif target == 'linux32':
        link_flags.append('-no-pie')
        sys_libs = ['-lm']
    elif target == 'linux64':
        sys_libs = ['-lm']
    elif target == 'macos':
        sys_libs = ['-lm']

    if probe_sdl:
        sdl_cflags, sdl_ldflags, dlls = build_game.resolve_sdl_flags(
            target, cc, sdl2_prefix=sdl2_prefix, sdl2_ttf_prefix=sdl2_ttf_prefix
        )
    else:
        sdl_cflags, sdl_ldflags, dlls = [], [], []

    cflags = arch_flags + ['-O2', '-Wall', '-Wextra'] + extra_cflags + sdl_cflags
    return {
        'target': target,
        'cc': cc,
        'cflags': cflags,
        'link_flags': link_flags,
        'sdl_ldflags': sdl_ldflags,
        'sys_libs': sys_libs,
        'runtime_dlls': dlls,
        'exe_ext': exe_ext,
    }


def _collect_release_files(repo_root, bin_path, runtime_dlls, extra_dlls):
    """Return list of (src_path, archive_rel_path) for a clean-room launcher bundle."""
    entries = []
    root_name = 'OpenGalacticBattlegrounds'
    entries.append((bin_path, os.path.join(root_name, os.path.basename(bin_path))))
    seen_dlls = set()
    for dll in list(runtime_dlls) + list(extra_dlls):
        if dll and os.path.isfile(dll):
            bn = os.path.basename(dll)
            if bn.lower() not in seen_dlls:
                seen_dlls.add(bn.lower())
                entries.append((dll, os.path.join(root_name, bn)))

    for fn in RELEASE_ROOT_FILES:
        p = os.path.join(repo_root, fn)
        if os.path.isfile(p):
            entries.append((p, os.path.join(root_name, fn)))

    for sub in ('tools', 'host'):
        sdir = os.path.join(repo_root, sub)
        if not os.path.isdir(sdir):
            continue
        for fn in sorted(os.listdir(sdir)):
            if fn.endswith(('.py', '.c', '.h')):
                p = os.path.join(sdir, fn)
                if os.path.isfile(p):
                    entries.append((p, os.path.join(root_name, sub, fn)))
    return entries


def package_release(archive_path, repo_root, bin_path, runtime_dlls, extra_dlls=()):
    """Write a clean-room .zip or .tar.gz release bundle of ogb-launcher."""
    archive_path = os.path.abspath(archive_path)
    os.makedirs(os.path.dirname(archive_path), exist_ok=True)
    entries = _collect_release_files(repo_root, bin_path, runtime_dlls, extra_dlls)

    if archive_path.endswith('.zip'):
        with zipfile.ZipFile(archive_path, 'w', compression=zipfile.ZIP_DEFLATED) as zf:
            for src, arc in entries:
                zf.write(src, arc.replace(os.sep, '/'))
    elif archive_path.endswith(('.tar.gz', '.tgz')):
        with tarfile.open(archive_path, 'w:gz') as tf:
            for src, arc in entries:
                tf.add(src, arcname=arc.replace(os.sep, '/'))
    else:
        raise ValueError('unsupported archive extension for %r (use .zip or .tar.gz)' % archive_path)
    return archive_path


def build_launcher(target='auto', outdir='build', cc=None, sdl2_prefix=None,
                   sdl2_ttf_prefix=None, jobs=None, package_path=None,
                   extra_dlls=(), repo_root=REPO_ROOT):
    """Compile host/ogb_launcher.c + shared modules into <outdir>/bin/<target>/ogb-launcher[.exe]."""
    resolved_target = build_game.detect_target() if target == 'auto' else target
    tc = resolve_launcher_toolchain(
        resolved_target, cc_override=cc,
        sdl2_prefix=sdl2_prefix, sdl2_ttf_prefix=sdl2_ttf_prefix,
        probe_sdl=True,
    )
    out = os.path.abspath(outdir)
    host_dir = os.path.join(repo_root, 'host')
    obj_dir = os.path.join(out, 'obj', resolved_target, 'launcher')
    bin_dir = os.path.join(out, 'bin', resolved_target)
    os.makedirs(obj_dir, exist_ok=True)
    os.makedirs(bin_dir, exist_ok=True)

    headers = [os.path.join(host_dir, h) for h in LAUNCHER_HEADERS]
    tasks = []
    objs = []
    for fn in LAUNCHER_SOURCES:
        src = os.path.join(host_dir, fn)
        obj = os.path.join(obj_dir, os.path.splitext(fn)[0] + '.o')
        objs.append(obj)
        cmd = [tc['cc']] + tc['cflags'] + ['-I' + host_dir, '-c', src, '-o', obj]
        tasks.append((src, obj, cmd, [src] + headers))

    njobs = max(1, int(jobs or os.cpu_count() or 4))
    built = build_game.compile_parallel(tasks, njobs)
    print('[launcher] (%s): compiled %d/%d objects' % (resolved_target, built, len(objs)), flush=True)

    out_bin = os.path.join(bin_dir, 'ogb-launcher' + tc['exe_ext'])
    link_cmd = [tc['cc']] + tc['link_flags'] + objs + tc['sdl_ldflags'] + tc['sys_libs'] + ['-o', out_bin]
    subprocess.run(link_cmd, check=True)
    print('[launcher] linked %s' % out_bin, flush=True)

    staged_dlls = []
    for dll in list(tc['runtime_dlls']) + list(extra_dlls):
        if dll and os.path.isfile(dll):
            dst = os.path.join(bin_dir, os.path.basename(dll))
            if not os.path.exists(dst) or os.path.getmtime(dll) > os.path.getmtime(dst):
                shutil.copy2(dll, dst)
            staged_dlls.append(dst)

    if package_path:
        pkg = package_release(package_path, repo_root, out_bin, tc['runtime_dlls'], extra_dlls)
        print('[launcher] packaged %s' % pkg, flush=True)

    return out_bin


def build_arg_parser():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--target', choices=('auto',) + build_game.TARGETS, default='auto')
    ap.add_argument('--cc', help='C compiler override')
    ap.add_argument('--sdl2-prefix', help='SDL2 prefix directory (include/, lib/, bin/)')
    ap.add_argument('--sdl2-ttf-prefix', help='SDL2_ttf prefix directory (include/, lib/, bin/)')
    ap.add_argument('--extra-dll', action='append', default=[],
                    help='extra runtime DLL to stage alongside win64 binary (repeatable)')
    ap.add_argument('--package', help='optional .zip or .tar.gz clean-room release archive path')
    ap.add_argument('-j', '--jobs', type=int, default=os.cpu_count() or 4)
    ap.add_argument('-o', '--outdir', default='build', help='output directory (default: build/)')
    return ap


def main(argv=None):
    ap = build_arg_parser()
    args = ap.parse_args(argv)
    build_launcher(
        target=args.target,
        outdir=args.outdir,
        cc=args.cc,
        sdl2_prefix=args.sdl2_prefix,
        sdl2_ttf_prefix=args.sdl2_ttf_prefix,
        jobs=args.jobs,
        package_path=args.package,
        extra_dlls=args.extra_dll,
    )


if __name__ == '__main__':
    main()
