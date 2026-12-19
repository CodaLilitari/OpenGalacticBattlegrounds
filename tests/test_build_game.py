"""Synthetic unit tests for tools/build_game.py (no game files)."""
import json
import os
import struct
import subprocess
import sys

import pytest

TOOLS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools')
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import build_game  # noqa: E402


def _make_fake_pcrecomp(root, with_eh=False):
    for rel in (
        'runtime/recomp32/recomp_types.h',
        'runtime/win32hle/win32hle.h',
        'runtime/win32hle/host.h',
        'runtime/win32hle/host.c',
        'runtime/win32hle/host_lite.c',
        'runtime/win32hle/win/posix.h',
        'runtime/win32hle/win/posix.c',
        'tools/disasm/disasm32.py',
        'tools/lift/drive32.py',
    ):
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text('/* synthetic */\n')
    if with_eh:
        (root / 'runtime/win32hle/seh.c').write_text('void recomp_eh_push(void *f) { (void)f; }\n')
    return root


def _make_synthetic_pe(path, timestamp, section_name=b'.text\0\0\0', text_bytes=b'\x90' * 512):
    """Minimal valid PE32 header accepted by pefile and build_names.check_exe."""
    buf = bytearray(0x400)
    struct.pack_into('<2s', buf, 0, b'MZ')
    struct.pack_into('<I', buf, 0x3C, 0x40)
    # PE signature + COFF header
    struct.pack_into('<4sHHIIIHH', buf, 0x40, b'PE\0\0', 0x014C, 1, timestamp, 0, 0, 0xE0, 0x010F)
    # Optional header (PE32 magic 0x10B)
    opt = 0x40 + 24
    struct.pack_into('<H', buf, opt, 0x10B)
    struct.pack_into('<I', buf, opt + 28, 0x00400000)  # ImageBase
    struct.pack_into('<I', buf, opt + 32, 0x1000)      # SectionAlignment
    struct.pack_into('<I', buf, opt + 36, 0x200)       # FileAlignment
    struct.pack_into('<I', buf, opt + 56, 0x2000)      # SizeOfImage
    struct.pack_into('<I', buf, opt + 60, 0x200)       # SizeOfHeaders
    struct.pack_into('<I', buf, opt + 92, 16)          # NumberOfRvaAndSizes
    # One section header
    sh = opt + 0xE0
    struct.pack_into('<8sIIIIIIHHI', buf, sh, section_name, len(text_bytes), 0x1000, len(text_bytes), 0x200,
                     0, 0, 0, 0, 0x60000020)
    buf[0x200:0x200 + len(text_bytes)] = text_bytes
    path.write_bytes(buf)
    return path


def test_detect_target():
    assert build_game.detect_target('linux', 'x86_64') == 'linux64'
    assert build_game.detect_target('linux', 'aarch64') == 'linux64'
    assert build_game.detect_target('linux', 'i686') == 'linux32'
    assert build_game.detect_target('win32', 'AMD64') == 'win64'
    assert build_game.detect_target('msys', 'x86_64') == 'win64'
    assert build_game.detect_target('darwin', 'arm64') == 'macos'


def test_normalize_mem_base():
    assert build_game.normalize_mem_base(None) == build_game.DEFAULT_MEM_BASE
    assert build_game.normalize_mem_base('0') is None
    assert build_game.normalize_mem_base('none') is None
    assert build_game.normalize_mem_base('0x200000000000ull') == '0x200000000000ull'
    with pytest.raises(ValueError):
        build_game.normalize_mem_base('not-hex')


def test_compile_cache_tracks_flags_and_compiler(tmp_path, monkeypatch):
    src = tmp_path / 'sample.c'
    obj = tmp_path / 'sample.o'
    src.write_text('int sample;\n')
    obj.write_text('old object without a command record')
    # Simulate a PATH change without installing two actual compilers.
    compiler = tmp_path / 'cc-one'
    compiler.write_text('v1')
    monkeypatch.setattr(build_game.shutil, 'which', lambda name: str(compiler))

    def compile_stub(cmd, **kwargs):
        obj.write_text(compiler.name + ' ' + ' '.join(cmd))
        return subprocess.CompletedProcess(cmd, 0, '', '')

    monkeypatch.setattr(build_game.subprocess, 'run', compile_stub)

    def build(base):
        tc = build_game.resolve_toolchain('linux64', str(tmp_path), mem_base=base, probe_sdl=False)
        cmd = [tc['cc'], *tc['hle_cflags'], '-c', str(src), '-o', str(obj)]
        return build_game.compile_parallel([(str(src), str(obj), cmd, [str(src)])], 1)

    assert build('0x100000000') == 1
    assert '-DRECOMP_MEM_BASE=' in obj.read_text()
    assert build('0x100000000') == 0
    assert build('0') == 1
    assert '-DRECOMP_MEM_BASE=' not in obj.read_text()
    assert build('0') == 0
    compiler = tmp_path / 'cc-two'
    compiler.write_text('v1')
    assert build('0') == 1
    assert obj.read_text().startswith('cc-two ')
    assert build('0') == 0
    # A newer source must still invalidate an otherwise identical command.
    newer = obj.stat().st_mtime + 10
    os.utime(src, (newer, newer))
    assert build('0') == 1


def test_compile_cache_retries_after_failed_overwrite(tmp_path):
    src = tmp_path / 'sample.c'
    obj = tmp_path / 'sample.o'
    src.write_text('int sample;\n')

    def build(mode):
        # A compiler can write a partial object before reporting an error.
        stub = ('import pathlib, sys; pathlib.Path(sys.argv[1]).write_text(sys.argv[2]); '
                'sys.exit(int(sys.argv[2] == "partial"))')
        cmd = [sys.executable, '-I', '-c', stub, str(obj), mode]
        return build_game.compile_parallel([(str(src), str(obj), cmd, [str(src)])], 1)

    assert build('valid') == 1
    with pytest.raises(RuntimeError, match='compile failed'):
        build('partial')
    assert build('valid') == 1
    assert obj.read_text() == 'valid'
    assert build('valid') == 0


def test_validate_pcrecomp(tmp_path):
    with pytest.raises(ValueError, match='incomplete pcrecomp'):
        build_game.validate_pcrecomp(str(tmp_path))
    pr = _make_fake_pcrecomp(tmp_path / 'pr')
    assert build_game.validate_pcrecomp(str(pr)) == str(pr)


def test_windows_sdl_flag_filter_and_toolchain(tmp_path):
    pr = _make_fake_pcrecomp(tmp_path / 'pr')
    filtered = build_game.filter_sdl_flags_for_windows(
        ['-I/x/include', '-Dmain=SDL_main', '-lmingw32', '-lSDL2main', '-lSDL2',
         '-mwindows', '-Wl,-subsystem,windows', '-Wl,--subsystem,windows']
    )
    assert filtered == ['-I/x/include', '-lmingw32', '-lSDL2']

    sdl = tmp_path / 'sdl2'
    ttf = tmp_path / 'sdl2_ttf'
    for d, dll in ((sdl, 'SDL2.dll'), (ttf, 'SDL2_ttf.dll')):
        (d / 'include' / 'SDL2').mkdir(parents=True)
        (d / 'lib').mkdir(parents=True)
        (d / 'bin').mkdir(parents=True)
        (d / 'bin' / dll).write_bytes(b'MZ')

    tc = build_game.resolve_toolchain(
        'win64', str(pr), host_platform='linux',
        sdl2_prefix=str(sdl), sdl2_ttf_prefix=str(ttf), probe_sdl=True
    )
    assert tc['exe_ext'] == '.exe'
    assert '-DRECOMP_MEM_BASE=0x100000000000ull' in tc['hle_cflags']
    assert '-DSDL_MAIN_HANDLED' in tc['hle_cflags']
    assert '-Wl,--stack,8388608' in tc['link_flags']
    for req_lib in ('-lm', '-lws2_32', '-lwinmm', '-lcomdlg32', '-lole32', '-lshell32', '-luuid'):
        assert req_lib in tc['sys_libs']
    assert any(p.endswith('win/posix.c') or p.endswith('win\\posix.c') for p in tc['extra_hle_sources'])
    assert sorted(os.path.basename(d) for d in tc['runtime_dlls']) == ['SDL2.dll', 'SDL2_ttf.dll']

    tc_win_native = build_game.resolve_toolchain('win64', str(pr), host_platform='msys', probe_sdl=False)
    assert tc_win_native['cc'] == 'gcc'
    for req_lib in ('-lpthread', '-lm', '-lws2_32', '-lwinmm', '-lcomdlg32', '-lole32', '-lshell32', '-luuid'):
        assert req_lib in tc_win_native['sys_libs']

    tc32 = build_game.resolve_toolchain('linux32', str(pr), probe_sdl=False)
    assert '-m32' in tc32['hle_cflags']
    assert '-no-pie' in tc32['link_flags']
    assert all('RECOMP_MEM_BASE' not in f for f in tc32['hle_cflags'])

    tc_mac = build_game.resolve_toolchain('macos', str(pr), probe_sdl=False)
    assert tc_mac['cc'] == 'cc'
    assert '-DRECOMP_MEM_BASE=0x100000000000ull' in tc_mac['gen_cflags']


def test_plan_build_validation_and_wiring(tmp_path):
    pr = _make_fake_pcrecomp(tmp_path / 'pr')
    ap = build_game.build_arg_parser()

    # Must supply at least one PC exe
    with pytest.raises(ValueError, match='at least one'):
        build_game.plan_build(ap.parse_args(['--pcrecomp', str(pr)]))

    # Only one Mac app is rejected
    with pytest.raises(ValueError, match='together'):
        build_game.plan_build(ap.parse_args([
            '--pcrecomp', str(pr), '--base-exe', 'b.exe', '--base-mac', 'mac1'
        ]))

    # Mac apps require both PC exes
    with pytest.raises(ValueError, match='both --base-exe and --cc-exe'):
        build_game.plan_build(ap.parse_args([
            '--pcrecomp', str(pr), '--base-exe', 'b.exe',
            '--base-mac', 'mac1', '--cc-mac', 'mac2'
        ]))

    # Base-only build without Mac apps -> clean build/ isolation
    out = tmp_path / 'build'
    args = ap.parse_args([
        '--pcrecomp', str(pr), '--base-exe', str(tmp_path / 'Battlegrounds.exe'),
        '--target', 'linux64', '-o', str(out)
    ])
    plan = build_game.plan_build(args, repo_root=str(tmp_path / 'repo'))
    assert not plan['run_names']
    assert len(plan['variants']) == 1
    v = plan['variants'][0]
    assert v['tag'] == 'base'
    assert v['names'] is None
    assert v['gen_dir'].startswith(str(out))
    assert v['obj_gen_dir'].startswith(str(out))
    assert v['output_bin'] == str(out / 'bin' / 'linux64' / 'swgb')

    # Both exes + both Mac apps -> runs names and wires merged JSON + catalogs
    args2 = ap.parse_args([
        '--pcrecomp', str(pr),
        '--base-exe', str(tmp_path / 'Battlegrounds.exe'),
        '--cc-exe', str(tmp_path / 'battlegrounds_x1.exe'),
        '--base-mac', str(tmp_path / 'Galactic Battlegrounds'),
        '--cc-mac', str(tmp_path / 'Clone Campaigns'),
        '--target', 'win64', '-o', str(out)
    ])
    plan2 = build_game.plan_build(args2, repo_root=str(tmp_path / 'repo'))
    assert plan2['run_names']
    assert [x['tag'] for x in plan2['variants']] == ['base', 'cc']
    assert plan2['variants'][0]['names'] == str(out / 'names' / 'merged_Battlegrounds.json')
    assert plan2['variants'][1]['names'] == str(out / 'names' / 'merged_battlegrounds_x1.json')
    assert plan2['variants'][0]['catalog'] == str(out / 'names' / 'work' / 'base_functions.json')
    assert plan2['variants'][0]['output_bin'].endswith('swgb.exe')
    assert plan2['variants'][1]['output_bin'].endswith('swgb_cc.exe')


def test_win32hle_has_eh_detection(tmp_path):
    pr1 = _make_fake_pcrecomp(tmp_path / 'pr1', with_eh=False)
    pr2 = _make_fake_pcrecomp(tmp_path / 'pr2', with_eh=True)
    assert not build_game.win32hle_has_eh(str(pr1 / 'runtime' / 'win32hle'))
    assert build_game.win32hle_has_eh(str(pr2 / 'runtime' / 'win32hle'))


def test_generate_glue_synthetic(tmp_path):
    gen = tmp_path / 'gen'
    gen.mkdir()
    (gen / 'recomp_part.c').write_text(
        'static const recomp_dispatch_entry_t part[] = {\n'
        '    { 0x00401000u, sub_00401000 },\n'
        '    { 0x00402000u, sub_00402000 },\n'
        '};\n'
    )
    (gen / 'recomp_0000.c').write_text(
        'void sub_00401000(void) { sub_00402000(); }\n'
        'void sub_00402000(void) { return; }\n'
    )
    names = tmp_path / 'merged.json'
    names.write_text(json.dumps({
        '0x00401000': {'name': 'Game_Init'},
    }))

    info = build_game.generate_glue(str(gen), names_path=str(names))
    assert info == {'entries': 2, 'named': 1, 'renamed_uses': 1}
    funcs_h = (gen / 'recomp_funcs.h').read_text()
    assert 'void Game_Init(void);' in funcs_h
    assert 'void sub_00402000(void);' in funcs_h
    disp = (gen / 'recomp_dispatch.c').read_text()
    assert '{ 0x00401000u, Game_Init }' in disp
    assert 'recomp_dispatch_count = 2;' in disp
    c0 = (gen / 'recomp_0000.c').read_text()
    assert 'void Game_Init(void) { sub_00402000(); }' in c0

    # Duplicate identifier is rejected
    bad_names = tmp_path / 'bad.json'
    bad_names.write_text(json.dumps({
        '0x00401000': {'name': 'SameName'},
        '0x00402000': {'name': 'SameName'},
    }))
    with pytest.raises(ValueError, match='duplicate C identifier'):
        build_game.generate_glue(str(gen), names_path=str(bad_names))


def test_cli_dry_run_with_synthetic_pe(tmp_path):
    pr = _make_fake_pcrecomp(tmp_path / 'pr')
    exe = _make_synthetic_pe(tmp_path / 'Battlegrounds.exe', 0x3C03FD69)
    host = tmp_path / 'swgb_host.c'
    host.write_text('int main(void) { return 0; }\n')
    out = tmp_path / 'build'

    script = os.path.abspath(build_game.__file__)
    res = subprocess.run(
        [sys.executable, '-I', script,
         '--pcrecomp', str(pr),
         '--base-exe', str(exe),
         '--host', str(host),
         '--target', 'linux64',
         '-o', str(out),
         '--dry-run'],
        capture_output=True, text=True, check=True,
    )
    payload = json.loads(res.stdout)
    assert payload['plan']['target'] == 'linux64'
    assert payload['plan']['variants'][0]['output_bin'] == str(out / 'bin' / 'linux64' / 'swgb')
    assert not out.exists()  # dry-run writes nothing

    # SteamStub-wrapped synthetic PE (.bind section) is rejected cleanly
    wrapped = _make_synthetic_pe(tmp_path / 'wrapped.exe', 0x3C03FD69, section_name=b'.bind\0\0\0')
    bad = subprocess.run(
        [sys.executable, '-I', script,
         '--pcrecomp', str(pr),
         '--base-exe', str(wrapped),
         '--host', str(host),
         '--target', 'linux64',
         '-o', str(out),
         '--dry-run'],
        capture_output=True, text=True,
    )
    assert bad.returncode != 0
    assert 'wrapped' in bad.stderr.lower()


def test_cli_dry_run_cc_variant_with_synthetic_pe(tmp_path):
    pr = _make_fake_pcrecomp(tmp_path / 'pr', with_eh=True)
    cc_exe = _make_synthetic_pe(tmp_path / 'battlegrounds_x1.exe', 0x3CF57142)
    cc_names = tmp_path / 'merged_cc.json'
    cc_names.write_text('{}')
    cc_frags = tmp_path / 'cc_frags.tsv'
    cc_frags.write_text('')
    host = tmp_path / 'swgb_host.c'
    host.write_text('int main(void) { return 0; }\n')
    out = tmp_path / 'build_cc'

    script = os.path.abspath(build_game.__file__)
    res = subprocess.run(
        [sys.executable, '-I', script,
         '--pcrecomp', str(pr),
         '--cc-exe', str(cc_exe),
         '--cc-names', str(cc_names),
         '--cc-fragments', str(cc_frags),
         '--host', str(host),
         '--target', 'linux32',
         '-o', str(out),
         '--dry-run'],
        capture_output=True, text=True, check=True,
    )
    payload = json.loads(res.stdout)
    assert payload['plan']['target'] == 'linux32'
    assert len(payload['plan']['variants']) == 1
    v = payload['plan']['variants'][0]
    assert v['tag'] == 'cc'
    assert v['names'] == str(cc_names)
    assert v['fragments'] == str(cc_frags)
    assert v['output_bin'] == str(out / 'bin' / 'linux32' / 'swgb_cc')
    assert not out.exists()

    # SteamStub-wrapped Clone Campaigns PE is rejected cleanly
    wrapped_cc = _make_synthetic_pe(tmp_path / 'wrapped_x1.exe', 0x3CF57142, section_name=b'.bind\0\0\0')
    bad = subprocess.run(
        [sys.executable, '-I', script,
         '--pcrecomp', str(pr),
         '--cc-exe', str(wrapped_cc),
         '--host', str(host),
         '--target', 'linux64',
         '-o', str(out),
         '--dry-run'],
        capture_output=True, text=True,
    )
    assert bad.returncode != 0
    assert 'wrapped' in bad.stderr.lower()

