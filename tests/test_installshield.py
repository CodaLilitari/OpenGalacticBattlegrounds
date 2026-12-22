"""Imports from InstallShield sets, compared with unshield's where that is installed."""
import random
import shutil
import subprocess

import pytest

from installshield import make_set
from test_launcher_and_assets import _make_synthetic_iso, launcher  # noqa: F401 (fixture)

_rnd = random.Random(7)
FILES = [
    ('Game\\Data', 'GENIE.DAT', bytes(_rnd.choice(b'GALACTIC battlegrounds 0123\n') for _ in range(150000))),
    ('Game', 'language.dll', b'language ' * 300),
    ('Game\\Campaign', 'empty.cpx', b''),
    ('Game\\Sound', 'noise.wav', _rnd.randbytes(70000)),
    ('Game\\Data', 'left out.dat', None),
    ('Game\\Data', 'again.dat', b'language ' * 300),
]
WANT = {(folder + '/' + name).replace('\\', '/')[len('Game/'):]: data
        for folder, name, data in FILES if data is not None}
LAYOUTS = {
    'v5': dict(version=5),
    'v5-no-lengths': dict(version=5, packing='synced'),
    'v5-stored': dict(version=5, packing='stored'),
    'v5-parts': dict(version=5, part_size=40000),
    'v5-stored-parts': dict(version=5, packing='stored', part_size=40000),
    'v6': dict(),
    'v6-stored': dict(packing='stored'),
    'v6-scrambled': dict(scramble=True),
    'v6-parts': dict(part_size=40000),
    'v6-all': dict(packing='stored', scramble=True, part_size=40000),
}


def write(folder, files):
    folder.mkdir(parents=True)
    for name, data in files.items():
        (folder / name).write_bytes(data)
    return folder


def tree(folder):
    return {p.relative_to(folder).as_posix(): p.read_bytes() for p in folder.rglob('*') if p.is_file()}


@pytest.fixture
def run(launcher, tmp_path):  # noqa: F811
    def run(*args, dest='out'):
        out = tmp_path / dest
        res = subprocess.run([launcher, '--config', tmp_path / 'c.ini', *args, '--dest', out],
                             capture_output=True, encoding='utf-8', timeout=30)
        assert res.returncode in (0, 1), res
        assert not list(out.glob('.ogb_cab_tmp*'))
        return (tree(out) if res.returncode == 0 else None), res.stderr.splitlines()[-1]
    return run


@pytest.mark.parametrize('layout', LAYOUTS)
def test_every_layout(run, tmp_path, layout):
    folder = write(tmp_path / 'set', make_set(FILES, **LAYOUTS[layout]))
    if 'parts' in layout or layout == 'v6-all':
        assert (folder / 'data3.cab').exists()
    assert run('--import-folder', folder)[0] == WANT

    unshield = shutil.which('unshield')
    if unshield:
        old = ['-O'] if layout == 'v5-no-lengths' else []
        subprocess.run([unshield, *old, '-d', tmp_path / 'ref', 'x', folder / 'data1.hdr'],
                       check=True, capture_output=True)
        assert tree(tmp_path / 'ref/All/Game') == WANT


def test_set_without_a_header_file(run, tmp_path):
    """The oldest sets keep the header in data1.cab. It comes first there, with its own offsets."""
    whole = make_set(FILES[:2], packing='stored')
    header, body = whole['data1.hdr'], whole['data1.cab'][84:]
    shift = len(header) - 84
    records = header.index(bytes([0, 0]) + len(FILES[0][2]).to_bytes(8, 'little'))
    header = bytearray(header)
    for i in range(2):
        at = records + 0x57 * i + 0x12
        header[at:at + 8] = (int.from_bytes(header[at:at + 8], 'little') + shift).to_bytes(8, 'little')
    folder = write(tmp_path / 'set', {'data1.cab': bytes(header) + body})
    assert run('--import-folder', folder)[0] == {k: WANT[k] for k in ('Data/GENIE.DAT', 'language.dll')}


def test_set_on_several_discs(run, tmp_path):
    files = make_set(FILES, part_size=100000)
    assert sorted(files) == ['data1.cab', 'data1.hdr', 'data2.cab', 'data3.cab'][:len(files)]
    discs = []
    for number, folder in enumerate(('Setup/', 'Setup/', 'Disc3/')[:len(files) - 1], 1):
        contents = {folder + n: d for n, d in files.items() if n[4] == str(number)}
        contents['DirectX/data9.cab'] = b'not ours'
        discs += ['--import-iso', tmp_path / ('%d.iso' % number)]
        discs[-1].write_bytes(_make_synthetic_iso(contents))
    assert run(*discs)[0] == WANT

    got, error = run(*discs[:2], dest='first only')
    assert got is None and 'data2.cab is missing' in error and 'disc' in error
    assert not tree(tmp_path / 'first only')
    got, error = run(*discs[2:4], dest='second only')
    assert got is None and 'later part' in error


def test_names_with_accents(run, tmp_path):
    files = make_set([('Campaign', 'D_fense.cpx', b'text')])
    files['data1.hdr'] = files['data1.hdr'].replace(b'D_fense', 'Défense'.encode('cp1252'))
    assert run('--import-folder', write(tmp_path / 'set', files))[0] == {'Campaign/Défense.cpx': b'text'}


@pytest.mark.parametrize('layout', LAYOUTS)
def test_damaged_cabinets_are_refused(run, tmp_path, layout):
    files = make_set(FILES, **LAYOUTS[layout])
    last = max(n for n in files if n.endswith('.cab'))
    short = write(tmp_path / 'short', dict(files, **{last: files[last][:-1]}))
    got, error = run('--import-folder', short, dest='a')
    assert got is None and last + ' is cut short' in error
    assert not tree(tmp_path / 'a')

    if 'v5' not in layout:          # version 5 has no checksum that can be relied on
        cab = bytearray(files['data1.cab'])
        cab[1000] ^= 0x10
        changed = write(tmp_path / 'changed', dict(files, **{'data1.cab': bytes(cab)}))
        got, error = run('--import-folder', changed, dest='b')
        assert got is None and 'Cannot unpack Game\\Data/GENIE.DAT' in error


@pytest.mark.parametrize('version', [5, 6])
def test_damaged_headers_do_no_harm(run, tmp_path, version):
    files = make_set(FILES[1:], version=version)
    rnd = random.Random(version)
    for i in range(60):
        header = bytearray(files['data1.hdr'])
        for _ in range(rnd.randint(1, 4)):
            header[rnd.choice((rnd.randrange(20), rnd.randrange(0x200, len(header))))] = rnd.randrange(256)
        folder = write(tmp_path / str(i), dict(files, **{'data1.hdr': bytes(header[:rnd.choice((None, None, -40))])}))
        run('--import-folder', folder, dest='out%d' % i)
