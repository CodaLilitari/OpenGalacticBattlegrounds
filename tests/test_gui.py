"""Synthetic SDL clicks, picker results and launch arguments. No desktop needed."""
import os
from pathlib import Path
import shutil
import subprocess
import time

import pytest

from installshield import make_set
import test_launcher_and_assets as assets

GAME = "Gáme дата"      # letters that share no Windows code page but UTF-8
CAB_FILES = [("Game\\Data", "GENIE.DAT", b"new data", "stored"), ("Game", "language.dll", b"new language", "stored")]


@pytest.fixture(scope="module")
def driver(tmp_path_factory):
    prebuilt = assets._prebuilt("driver")
    if prebuilt:
        return prebuilt
    if not assets._has_sdl2_ttf():
        pytest.skip("SDL2 and SDL2_ttf development packages required")
    build = assets.build_launcher
    tc = build.resolve_launcher_toolchain(build.build_game.detect_target())
    out = tmp_path_factory.mktemp("gui-driver") / ("driver" + tc["exe_ext"])
    host = Path(assets.HOST_DIR)
    sources = [host / name for name in build.LAUNCHER_SOURCES
               if name not in ("ogb_launcher.c", "ogb_dialog.c")]
    if tc["exe_ext"]:
        _, res, cmd, _ = build.build_game.windows_resource_task(tc["cc"], str(host), str(out) + ".res.o")
        subprocess.run(cmd, check=True)
        sources.append(res)
    subprocess.run([
        tc["cc"], *tc["cflags"], "-I" + str(host), Path(__file__).with_name("test_gui_driver.c"),
        *sources, *tc["link_flags"], *tc["sdl_ldflags"], *tc["sys_libs"], "-o", out,
    ], check=True, cwd=out.parent)
    return out


@pytest.fixture
def launch(driver, tmp_path):
    game = tmp_path / GAME
    (game / "Data").mkdir(parents=True)
    (game / "Data/GENIE.DAT").write_bytes(b"original data")
    (game / "language.dll").write_bytes(b"original language")
    (game / "Battlegrounds.exe").write_bytes(assets._make_synthetic_pe())
    (tmp_path / "audio.cue").write_bytes(b"synthetic cue")
    alt = tmp_path / "alternate.ini"
    # A prebuilt Windows driver can be on a different drive from pytest's temp directory.
    binary = os.path.relpath(driver, tmp_path) if driver.drive == tmp_path.drive else str(driver)
    alt.write_text(f"game_dir={GAME}\nfullscreen=0\ncd_cue=audio.cue\n"
                   f"base_bin={binary}\n", encoding="utf-8")
    default = tmp_path / "default.ini"
    marker = b"game_dir=other install\nfullscreen=0\n"
    default.write_bytes(marker)

    def run(action, *args, setup=False, check=True):
        env = dict(os.environ, OGB_TEST_ACTION=action, OGB_CONFIG=str(default),
                   OGB_DATA_DIR=str(game), SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
        env.pop("OGB_TEST_SETUP", None)
        if setup:
            env["OGB_TEST_SETUP"] = "1"
        result = subprocess.run([driver, "--config", alt.name, *args], cwd=tmp_path,
                                capture_output=True, encoding="utf-8", env=env, timeout=10, check=check)
        assert default.read_bytes() == marker
        return result
    return run


def profile(tmp_path):
    lines = (tmp_path / "alternate.ini").read_text("utf-8").splitlines()
    return dict(line.split("=", 1) for line in lines if "=" in line)


def test_gui_alternate_profile(launch, tmp_path):
    launch("display")
    assert profile(tmp_path)["fullscreen"] == "1"
    launch("quit", "--game-dir", "new folder")
    saved = profile(tmp_path)
    assert saved["fullscreen"] == "1"
    assert Path(saved["game_dir"]) == tmp_path / "new folder"


@pytest.mark.parametrize("absolute", [False, True])
def test_gui_launch_paths(launch, driver, tmp_path, absolute):
    game = tmp_path / GAME
    launch("play", "--game-dir", game if absolute else game.name)
    # Windows CreateProcess returns before the recorder has necessarily run.
    record = game / "record.txt"
    deadline = time.monotonic() + 5
    while not record.exists() and time.monotonic() < deadline:
        time.sleep(0.02)
    exe, cue = map(Path, record.read_text("utf-8").splitlines())
    assert exe.is_absolute() and exe.samefile(game / "Battlegrounds.exe")
    assert cue.is_absolute() and cue.samefile(tmp_path / "audio.cue")
    saved = profile(tmp_path)
    assert Path(saved["base_bin"]).is_absolute() and Path(saved["base_bin"]).samefile(driver)
    assert Path(saved["game_dir"]) == game
    assert Path(saved["cd_cue"]) == cue


@pytest.mark.parametrize("setup", [False, True])
@pytest.mark.parametrize("action", ["iso", "folder"])
def test_gui_import_stages_separately(launch, tmp_path, setup, action):
    if action == "iso":
        (tmp_path / "disc.iso").write_bytes(assets._make_synthetic_iso({
            "Game/Data/GENIE.DAT": b"new data", "Game/language.dll": b"new language",
        }))
    else:
        folder = tmp_path / "Cab"
        folder.mkdir()
        for name, data in make_set(CAB_FILES).items():
            (folder / name).write_bytes(data)
    before = (tmp_path / "alternate.ini").read_bytes()
    result = launch(action, setup=setup)
    if setup:
        assert (tmp_path / "alternate.ini").read_bytes() == before
        staged = Path(result.stdout.strip())
    else:
        staged = Path(profile(tmp_path)["game_dir"])
    game = tmp_path / GAME
    assert (game / "Data/GENIE.DAT").read_bytes() == b"original data"
    assert (game / "language.dll").read_bytes() == b"original language"
    assert staged.is_absolute() and not staged.samefile(game)
    assert (staged / "Data/GENIE.DAT").read_bytes() == b"new data"
    assert (staged / "language.dll").read_bytes() == b"new language"


def test_gui_asks_for_the_next_disc(launch, tmp_path):
    files = make_set(CAB_FILES, part_size=90)
    assert len(files) == 5
    for number in range(1, 5):
        contents = {"Setup/" + n: d for n, d in files.items() if n[4] == str(number)}
        image = tmp_path / ("disc.iso" if number == 1 else "disc%d.iso" % number)
        image.write_bytes(assets._make_synthetic_iso(contents))
    launch("iso")
    staged = Path(profile(tmp_path)["game_dir"])
    assert (staged / "Data/GENIE.DAT").read_bytes() == b"new data"
    assert (staged / "language.dll").read_bytes() == b"new language"


def test_gui_failed_import_preserves_profile(launch, tmp_path):
    (tmp_path / "disc.iso").write_bytes(b"incomplete disc")
    before = (tmp_path / "alternate.ini").read_bytes()
    launch("iso")
    assert (tmp_path / "alternate.ini").read_bytes() == before


def test_gui_supplement_keeps_selected_install(launch, tmp_path):
    (tmp_path / "disc.iso").write_bytes(assets._make_synthetic_iso({
        "Game/MUSIC/Track02.ogg": b"synthetic music",
    }))
    result = launch("iso")
    assert Path(profile(tmp_path)["game_dir"]) == tmp_path / GAME
    [staged] = tmp_path.glob("*/MUSIC/Track02.ogg")
    prefix = "[setup] Imported 1 files into "
    reported = next(line[len(prefix):] for line in result.stderr.splitlines() if line.startswith(prefix))
    assert Path(reported) == staged.parents[1]


@pytest.mark.parametrize("setup", [False, True])
def test_gui_capture_reports_write_failures(launch, tmp_path, setup):
    ppm = tmp_path / "capture.ppm"
    launch("dump", "--dump-ui", ppm, setup=setup)
    assert ppm.read_bytes().startswith(b"P6\n")
    bad_path = tmp_path / "absent/capture.ppm"
    assert launch("dump", "--dump-ui", bad_path, setup=setup, check=False).returncode != 0
    assert not bad_path.exists()
    if os.name == "posix" and Path("/dev/full").exists():
        assert launch("dump", "--dump-ui", "/dev/full", setup=setup, check=False).returncode != 0


@pytest.mark.skipif(os.name != "nt", reason="only Windows has a folder of fonts that a test can swap")
def test_gui_regular_and_bold_fonts(launch, tmp_path, monkeypatch):
    real = Path(os.environ["WINDIR"]) / "Fonts"
    fonts = tmp_path / "Windows/Fonts"
    fonts.mkdir(parents=True)
    monkeypatch.setenv("WINDIR", str(fonts.parent))

    def status_line(*names):                        # the bottom 46 rows of the window
        for name in names:
            shutil.copy(real / name, fonts)
        ppm = tmp_path / "ui.ppm"
        launch("dump", "--dump-ui", ppm)
        magic, size, _, pixels = ppm.read_bytes().split(b"\n", 3)
        assert magic == b"P6"
        return pixels[-46 * int(size.split()[0]) * 3:]

    blank = status_line()
    regular = status_line("arial.ttf")
    assert regular != blank
    assert status_line("arialbd.ttf") == regular    # a bold font next to it is for headings only
