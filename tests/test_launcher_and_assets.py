"""Synthetic tests for host C asset/ISO/InstallShield modules and ogb-launcher."""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tarfile
import zipfile
import zlib

import pytest

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST_DIR = os.path.join(REPO_ROOT, 'host')
TOOLS_DIR = os.path.join(REPO_ROOT, 'tools')
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import build_launcher  # noqa: E402


def _make_synthetic_pe(timestamp=0x3C03FD69, section_name=b'.text'):
    buf = bytearray(512)
    buf[0:2] = b'MZ'
    struct.pack_into('<I', buf, 0x3C, 0x80)
    buf[0x80:0x84] = b'PE\x00\x00'
    struct.pack_into('<H', buf, 0x84, 0x014C)  # i386
    struct.pack_into('<H', buf, 0x86, 1)       # 1 section
    struct.pack_into('<I', buf, 0x88, timestamp)
    struct.pack_into('<H', buf, 0x94, 0xE0)    # opt header size
    buf[0x80 + 24 + 0xE0 : 0x80 + 24 + 0xE0 + len(section_name)] = section_name
    return bytes(buf)


def _iso_dir_record(name_bytes, lba, size, is_dir):
    rlen = 33 + len(name_bytes)
    if rlen % 2:
        rlen += 1
    rec = bytearray(rlen)
    rec[0] = rlen
    struct.pack_into('<I', rec, 2, lba)
    struct.pack_into('>I', rec, 6, lba)
    struct.pack_into('<I', rec, 10, size)
    struct.pack_into('>I', rec, 14, size)
    rec[25] = 0x02 if is_dir else 0x00
    struct.pack_into('<H', rec, 28, 1)
    struct.pack_into('>H', rec, 30, 1)
    rec[32] = len(name_bytes)
    rec[33 : 33 + len(name_bytes)] = name_bytes
    return bytes(rec)


def _pack_dir_sector(records):
    sec = bytearray(2048)
    pos = 0
    for r in records:
        assert pos + len(r) <= 2048
        sec[pos : pos + len(r)] = r
        pos += len(r)
    return bytes(sec)


def _make_synthetic_iso(files, joliet=True):
    """Build a minimal valid ISO9660 (+ optional Joliet SVD) disc image.

    `files` is a dict mapping 'Dir/Name' (up to 2 levels, e.g. 'Game/Data/GENIE.DAT'
    or 'data1.hdr') -> bytes.
    """
    # Build tree of directories
    tree = {}
    for path, data in files.items():
        parts = [p for p in path.split('/') if p]
        node = tree
        for d in parts[:-1]:
            node = node.setdefault(d, {})
        node[parts[-1]] = data

    # Assign LBAs starting at sector 20 (16=PVD, 17=SVD, 18=terminator)
    sectors = [bytearray(2048) for _ in range(20)]

    def alloc_file(data):
        lba = len(sectors)
        n = max(1, (len(data) + 2047) // 2048)
        for i in range(n):
            chunk = data[i * 2048 : (i + 1) * 2048]
            s = bytearray(2048)
            s[: len(chunk)] = chunk
            sectors.append(s)
        return lba, len(data)

    def build_dir(node, parent_lba, use_joliet):
        my_lba = len(sectors)
        sectors.append(bytearray(2048))
        recs = [
            _iso_dir_record(b'\x00', my_lba, 2048, True),
            _iso_dir_record(b'\x01', parent_lba or my_lba, 2048, True),
        ]
        for name, val in sorted(node.items()):
            enc = (name if isinstance(val, dict) else name + ';1')
            nb = enc.encode('utf-16-be') if use_joliet else enc.upper().encode('ascii')
            if isinstance(val, dict):
                clba, csz = build_dir(val, my_lba, use_joliet)
                recs.append(_iso_dir_record(nb, clba, csz, True))
            else:
                flba, fsz = alloc_file(val)
                recs.append(_iso_dir_record(nb, flba, fsz, False))
        sectors[my_lba][:] = _pack_dir_sector(recs)
        return my_lba, 2048

    root_pvd_lba, root_pvd_sz = build_dir(tree, 0, False)
    if joliet:
        root_svd_lba, root_svd_sz = build_dir(tree, 0, True)

    # PVD at LBA 16
    pvd = sectors[16]
    pvd[0] = 1
    pvd[1:6] = b'CD001'
    pvd[6] = 1
    pvd[40:72] = b'SWGB_PLAY'.ljust(32, b' ')
    pvd[156 : 156 + 34] = _iso_dir_record(b'\x00', root_pvd_lba, root_pvd_sz, True)

    if joliet:
        svd = sectors[17]
        svd[0] = 2
        svd[1:6] = b'CD001'
        svd[6] = 1
        svd[88:91] = b'%/E'
        svd[156 : 156 + 34] = _iso_dir_record(b'\x00', root_svd_lba, root_svd_sz, True)
        term_lba = 18
    else:
        term_lba = 17

    sectors[term_lba][0] = 0xFF
    sectors[term_lba][1:6] = b'CD001'
    sectors[term_lba][6] = 1
    return b''.join(sectors)


def _iso_to_mode1_bin(iso_bytes):
    """Wrap 2048-byte ISO sectors into 2352-byte raw Mode-1 BIN sectors."""
    out = bytearray()
    sync = b'\x00' + b'\xFF' * 10 + b'\x00'
    for off in range(0, len(iso_bytes), 2048):
        sec = bytearray(2352)
        sec[0:12] = sync
        sec[15] = 1  # Mode 1
        sec[16 : 16 + 2048] = iso_bytes[off : off + 2048]
        out.extend(sec)
    # Append 2 dummy audio sectors for Track 2
    out.extend(b'\x00' * (2352 * 2))
    return bytes(out)


def _make_synthetic_is6_cab(entries):
    """Build a synthetic InstallShield v6 (data1.hdr + data1.cab) pair.

    `entries`: list of (dir_name, file_name, payload_bytes, compress_bool).
    """
    # Unique directories
    dirs = []
    dir_idx_map = {}
    for d, _, _, _ in entries:
        if d not in dir_idx_map:
            dir_idx_map[d] = len(dirs)
            dirs.append(d)

    # Build data1.cab payload
    cab = bytearray(0x200)
    struct.pack_into('<I', cab, 0, 0x28635349)   # "ISc("
    struct.pack_into('<I', cab, 4, 0x01006004)   # IS 6

    file_records = []
    for d, fn, payload, do_comp in entries:
        data_off = len(cab)
        if do_comp:
            co = zlib.compressobj(level=6, method=zlib.DEFLATED, wbits=-15)
            comp = co.compress(payload) + co.flush()
            chunked = struct.pack('<H', len(comp)) + comp
            cab.extend(chunked)
            flags = 0x0004
            comp_sz = len(chunked)
        else:
            cab.extend(payload)
            flags = 0x0000
            comp_sz = len(payload)
        file_records.append((dir_idx_map[d], fn, flags, len(payload), comp_sz, data_off))

    # Build file table: [dir_offsets][file_descriptors (0x57 each)][strings]
    ft_off2 = len(dirs) * 4
    strings_start = ft_off2 + len(file_records) * 0x57
    str_blob = bytearray()
    dir_offs = []
    for d in dirs:
        dir_offs.append(strings_start + len(str_blob))
        str_blob.extend(d.encode('ascii') + b'\x00')
    name_offs = []
    for _, fn, _, _, _, _ in file_records:
        name_offs.append(strings_start + len(str_blob))
        str_blob.extend(fn.encode('ascii') + b'\x00')

    ft = bytearray()
    for do in dir_offs:
        ft.extend(struct.pack('<I', do))
    for idx, (didx, _, flags, exp_sz, comp_sz, data_off) in enumerate(file_records):
        rec = bytearray(0x57)
        struct.pack_into('<H', rec, 0x00, flags)
        struct.pack_into('<Q', rec, 0x02, exp_sz)
        struct.pack_into('<Q', rec, 0x0A, comp_sz)
        struct.pack_into('<Q', rec, 0x12, data_off)
        struct.pack_into('<I', rec, 0x3A, name_offs[idx])
        struct.pack_into('<H', rec, 0x3E, didx)
        struct.pack_into('<H', rec, 0x55, 1)  # volume 1 -> data1.cab
        ft.extend(rec)
    ft.extend(str_blob)

    # Build data1.hdr
    cab_desc_off = 0x200
    ft_rel = 0x80
    hdr = bytearray(cab_desc_off + ft_rel + len(ft))
    struct.pack_into('<I', hdr, 0, 0x28635349)
    struct.pack_into('<I', hdr, 4, 0x01006004)
    struct.pack_into('<I', hdr, 12, cab_desc_off)
    struct.pack_into('<I', hdr, 16, ft_rel + len(ft))

    struct.pack_into('<I', hdr, cab_desc_off + 0x0C, ft_rel)
    struct.pack_into('<I', hdr, cab_desc_off + 0x14, len(ft))
    struct.pack_into('<I', hdr, cab_desc_off + 0x1C, len(dirs))
    struct.pack_into('<I', hdr, cab_desc_off + 0x28, len(file_records))
    struct.pack_into('<I', hdr, cab_desc_off + 0x2C, ft_off2)
    hdr[cab_desc_off + ft_rel :] = ft
    return bytes(hdr), bytes(cab)


def _saved_path(config, key):
    # MSYS2 Python prints forward slashes, GetFullPathNameA uses backslashes.
    values = dict(line.split('=', 1) for line in config.read_text().splitlines() if '=' in line)
    return Path(values[key])


def _prebuilt(name):
    directory = os.environ.get('OGB_TEST_BIN_DIR')
    if directory:
        path = Path(directory).resolve() / (name + ('.exe' if os.name == 'nt' else ''))
        assert path.is_file(), path
        return path
    return None


def test_c_host_assets_selftest(tmp_path):
    exe = _prebuilt('test_host_assets')
    if not exe:
        cc = shutil.which('gcc') or shutil.which('cc')
        if not cc:
            pytest.skip('no C compiler on PATH')
        exe = tmp_path / ('test_host_assets.exe' if os.name == 'nt' else 'test_host_assets')
        subprocess.run([
            cc, '-O1', '-Wall', '-Wextra', '-Werror',
            '-I' + HOST_DIR,
            os.path.join(REPO_ROOT, 'tests', 'test_host_assets.c'),
            os.path.join(HOST_DIR, 'ogb_inflate.c'),
            os.path.join(HOST_DIR, 'ogb_config.c'),
            os.path.join(HOST_DIR, 'ogb_assets.c'),
            '-o', str(exe),
        ], check=True)
    res = subprocess.run([str(exe), str(tmp_path / 'work')], capture_output=True, text=True, check=True)
    assert 'test_host_assets: OK' in res.stdout


def _has_sdl2_ttf():
    try:
        subprocess.run(['pkg-config', '--exists', 'sdl2', 'SDL2_ttf'], check=True)
        return True
    except (OSError, subprocess.CalledProcessError):
        return False


@pytest.fixture(scope='module')
def launcher(tmp_path_factory):
    exe = _prebuilt('ogb-launcher')
    if exe:
        return str(exe)
    if not _has_sdl2_ttf():
        pytest.skip('SDL2 + SDL2_ttf dev packages not installed')
    return build_launcher.build_launcher(
        target='auto', outdir=str(tmp_path_factory.mktemp('launcher-build')))


def test_build_launcher_iso_cab_and_gui_smoke(tmp_path, launcher):
    pkg_tgz = tmp_path / 'ogb-launcher-test.tar.gz'
    pkg_zip = tmp_path / 'ogb-launcher-test.zip'
    build_launcher.package_release(str(pkg_tgz), REPO_ROOT, launcher, ())
    assert os.path.isfile(launcher)

    # Also test .zip packaging & audit that archive contains zero game files
    build_launcher.package_release(str(pkg_zip), REPO_ROOT, launcher, ())
    with tarfile.open(pkg_tgz, 'r:gz') as tf:
        names = tf.getnames()
    assert any(n.endswith('/ogb-launcher') or n.endswith('/ogb-launcher.exe') for n in names)
    assert any(n.endswith('/NOTICE') for n in names)
    assert any(n.endswith('/tools/build_game.py') for n in names)
    assert not any(n.lower().endswith(('.dat', '.drs', '.ogg', '.iso')) for n in names)
    with zipfile.ZipFile(pkg_zip, 'r') as zf:
        znames = zf.namelist()
    assert any(n.endswith('/LICENSE') for n in znames)
    for archive in (names, znames):
        for path in ('tools/ogb_mcp.py', 'host/ogb_agent.h', 'docs/agent.md'):
            assert 'OpenGalacticBattlegrounds/' + path in archive

    cfg_path = tmp_path / 'cfg.ini'
    env = dict(os.environ)
    env['OGB_CONFIG'] = str(cfg_path)

    # 1. Synthetic Joliet ISO import
    genie_bytes = b'SYNTHETIC-GENIE-DATA-' * 200
    pe_bytes = _make_synthetic_pe(0x3C03FD69, b'.text')
    iso_bytes = _make_synthetic_iso({
        'Game/Data/GENIE.DAT': genie_bytes,
        'Game/language.dll': b'SYNTH-LANG-DLL',
        'Game/Sound/click.wav': b'RIFF....WAVE',
        'Game/Battlegrounds.exe': pe_bytes,
    }, joliet=True)
    iso_path = tmp_path / 'retail_cd1.iso'
    iso_path.write_bytes(iso_bytes)

    dest1 = tmp_path / 'imported_iso'
    subprocess.run([
        launcher, '--config', str(cfg_path),
        '--import-iso', str(iso_path), '--dest', str(dest1),
    ], check=True, env=env)
    assert (dest1 / 'Data' / 'GENIE.DAT').read_bytes() == genie_bytes
    assert (dest1 / 'Battlegrounds.exe').read_bytes() == pe_bytes

    # Verify --inspect reports Ready (v1.1 unwrapped)
    insp = subprocess.run([
        launcher, '--config', str(cfg_path), '--inspect', str(dest1),
    ], capture_output=True, text=True, check=True, env=env)
    assert 'base_data:    yes' in insp.stdout
    assert 'Ready (v1.1 unwrapped)' in insp.stdout

    # 2. Synthetic raw 2352-byte Mode-1 BIN + CUE (with Track 2 Red Book AUDIO!)
    bin_path = tmp_path / 'swgb_play.bin'
    cue_path = tmp_path / 'swgb_play.cue'
    bin_path.write_bytes(_iso_to_mode1_bin(iso_bytes))
    cue_path.write_text(
        'FILE "swgb_play.bin" BINARY\n'
        '  TRACK 01 MODE1/2352\n'
        '    INDEX 01 00:00:00\n'
        '  TRACK 02 AUDIO\n'
        '    INDEX 01 00:01:00\n'
    )
    dest2 = tmp_path / 'imported_cue'
    res_cue = subprocess.run([
        launcher, '--config', str(cfg_path),
        '--import-iso', str(cue_path), '--dest', str(dest2),
    ], capture_output=True, text=True, check=True, env=env)
    assert (dest2 / 'Data' / 'GENIE.DAT').read_bytes() == genie_bytes
    assert 'CD-Audio CUE:' in res_cue.stdout
    assert _saved_path(cfg_path, 'cd_cue') == cue_path

    # 3. Synthetic InstallShield v6 CAB embedded inside a retail ISO!
    cc_payload = b'SYNTHETIC-CLONE-CAMPAIGNS-DATA-' * 300
    hdr_bytes, cab_bytes = _make_synthetic_is6_cab([
        ('Game\\Data', 'GENIE.DAT', genie_bytes, True),
        ('Game\\Data', 'genie_x1.dat', cc_payload, True),
        ('Game', 'language.dll', b'LANG-BASE', False),
        ('Game', 'language_x1.dll', b'LANG-CC', True),
        ('Game', 'Battlegrounds.exe', pe_bytes, True),
    ])
    cab_iso = _make_synthetic_iso({
        'Setup/data1.hdr': hdr_bytes,
        'Setup/data1.cab': cab_bytes,
    }, joliet=True)
    cab_iso_path = tmp_path / 'retail_is6.iso'
    cab_iso_path.write_bytes(cab_iso)

    dest3 = tmp_path / 'imported_is6'
    subprocess.run([
        launcher, '--config', str(cfg_path),
        '--import-iso', str(cab_iso_path), '--dest', str(dest3),
    ], check=True, env=env)
    assert (dest3 / 'Data' / 'GENIE.DAT').read_bytes() == genie_bytes
    assert (dest3 / 'Data' / 'genie_x1.dat').read_bytes() == cc_payload
    assert (dest3 / 'Battlegrounds.exe').read_bytes() == pe_bytes

    # 4. Headless GUI dump smoke test
    ppm = tmp_path / 'launcher_ui.ppm'
    subprocess.run([
        launcher, '--config', str(cfg_path),
        '--game-dir', str(dest3),
        '--dump-ui', str(ppm),
    ], check=True, env=env)
    raw = ppm.read_bytes()
    assert raw.startswith(b'P6\n920 660\n255\n')
    assert len(raw) > 920 * 660 * 3


def test_launcher_toolchain_resolution():
    tc = build_launcher.resolve_launcher_toolchain('win64', host_platform='linux', probe_sdl=False)
    assert tc['exe_ext'] == '.exe'
    assert '-lcomdlg32' in tc['sys_libs']
    assert '-lole32' in tc['sys_libs']
    assert '-lshell32' in tc['sys_libs']
    assert '-DSDL_MAIN_HANDLED' in tc['cflags']


@pytest.fixture
def importer(tmp_path, launcher):
    src = tmp_path / 'Selected Game'
    files = {'Data/GENIE.DAT': b'original data', 'language.dll': b'language',
             'SaveGame/test.gax': b'test-saved-game'}
    for name, contents in files.items():
        f = src / name
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(contents)
    cfg = tmp_path / 'profile.ini'
    cfg.write_text(f'game_dir={src}\n')
    image = tmp_path / 'input.iso'
    image.write_bytes(_make_synthetic_iso({
        'Game/Data/GENIE.DAT': b'disc data', 'Game/language.dll': b'disc language',
    }))

    def call(*args, ok=True):
        # Deliberately point both remembered and default destinations at the source.
        env = dict(os.environ, OGB_CONFIG=str(cfg), OGB_DATA_DIR=str(src))
        before = cfg.read_bytes()
        res = subprocess.run([launcher, *args], cwd=tmp_path, env=env, timeout=10,
                             capture_output=True, text=True)
        assert (res.returncode == 0) == ok, (res.stdout, res.stderr)
        if not ok:
            assert cfg.read_bytes() == before
        return res.stdout
    yield call, src, cfg, image
    for name, contents in files.items():
        assert (src / name).read_bytes() == contents


@pytest.mark.parametrize('folder', [False, True])
def test_fresh_destination_and_explicit_merge(importer, tmp_path, folder):
    call, src, cfg, image = importer
    args = ['--import-folder', src] if folder else ['--import-iso', image]
    call(*args)
    staged = _saved_path(cfg, 'game_dir')
    assert staged.is_absolute() and not staged.samefile(src)
    assert (staged / 'Data/GENIE.DAT').read_bytes() == (b'original data' if folder else b'disc data')
    if folder:
        # Reproduce the original two-import sequence using the newly saved folder.
        call('--import-folder', staged)
        assert (staged / 'SaveGame/test.gax').read_bytes() == b'test-saved-game'
        call('--import-folder', src, '--merge', '--dest', src, ok=False)
    call(*args, '--dest', src, ok=False)
    call(*args, '--merge', ok=False)
    dest = tmp_path / 'new folder'
    dest.mkdir()
    call(*args, '--dest', dest.name)
    assert _saved_path(cfg, 'game_dir') == dest
    call(*args, '--dest', dest, ok=False)
    call(*args, '--dest', dest, '--merge')


@pytest.mark.parametrize('folder', [False, True])
def test_partial_copy_keeps_profile(importer, tmp_path, folder):
    call, src, cfg, image = importer
    dest = tmp_path / 'partial'
    dest.mkdir()
    (dest / 'Data').write_bytes(b'not a directory')
    args = ['--import-folder', src] if folder else ['--import-iso', image]
    call(*args, '--dest', dest, '--merge', ok=False)
    assert (dest / 'Data').read_bytes() == b'not a directory'
    assert not list(dest.rglob('*.ogb-part-*'))


@pytest.mark.parametrize('failure', ['none', 'bad-header', 'short-volume', 'write-error'])
def test_cab_owns_its_staging_files(importer, tmp_path, failure):
    call, _, cfg, image = importer
    dest = tmp_path / 'output'
    marker = dest / '.ogb_cab_tmp' / 'keep.txt'
    marker.parent.mkdir(parents=True)
    marker.write_bytes(b'from earlier run')
    hdr, cab = _make_synthetic_is6_cab([
        ('Game', 'language.dll', b'first', False),
        ('Game\\Data', 'GENIE.DAT', b'last', True),
    ])
    if failure == 'write-error':
        (dest / 'Data').write_bytes(b'occupied')
    image.write_bytes(_make_synthetic_iso({
        'Game/Sound/test.wav': b'loose',  # must not mask a subsequent failure
        'Setup/data1.hdr': b'broken' if failure == 'bad-header' else hdr,
        'Setup/data1.cab': cab[:-3] if failure == 'short-volume' else cab,
    }))
    call('--import-iso', image, '--dest', dest, '--merge', ok=failure == 'none')
    assert marker.read_bytes() == b'from earlier run'
    assert list(dest.glob('.ogb_cab_tmp*')) == [marker.parent]
    assert not list(dest.rglob('*.ogb-part-*'))
    if failure == 'none':
        assert (dest / 'Data/GENIE.DAT').read_bytes() == b'last'


@pytest.mark.parametrize('ext', ['cue', 'bin'])
@pytest.mark.parametrize('gap', [0, 150])
def test_cue_track_offset(importer, tmp_path, gap, ext):
    call, _, cfg, image = importer
    raw = _iso_to_mode1_bin(image.read_bytes())
    (tmp_path / 'test.bin').write_bytes(bytes(2352 * gap) + raw)
    (tmp_path / 'test.cue').write_text(
        'FILE "test.bin" BINARY\n  TRACK 01 MODE1/2352\n'
        + ('    INDEX 00 00:00:00\n    INDEX 01 00:02:00\n' if gap else '    INDEX 01 00:00:00\n')
        + '  TRACK 02 AUDIO\n    INDEX 01 00:05:00\n')
    dest = tmp_path / 'out'
    call('--import-iso', 'test.' + ext, '--dest', dest)
    assert (dest / 'Data/GENIE.DAT').read_bytes() == b'disc data'
    assert _saved_path(cfg, 'cd_cue') == tmp_path / 'test.cue'



def test_read_error_does_not_replace_existing_file(importer, tmp_path):
    call, _, cfg, image = importer
    dest = tmp_path / 'merge'
    dest.mkdir()
    previous = dest / 'language.dll'
    previous.write_bytes(b'prior language')
    # The final Joliet entry starts in the last sector.
    image.write_bytes(image.read_bytes()[:-2048])
    call('--import-iso', image, '--dest', dest, '--merge', ok=False)
    assert previous.read_bytes() == b'prior language'
    assert not list(dest.rglob('*.ogb-part-*'))
