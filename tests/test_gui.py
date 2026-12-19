"""Synthetic SDL clicks, picker results and launch arguments. No desktop needed."""
import os
from pathlib import Path
import subprocess
import time

import pytest

import test_launcher_and_assets as assets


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
    subprocess.run([
        tc["cc"], *tc["cflags"], "-I" + str(host), Path(__file__).with_name("test_gui_driver.c"),
        *sources, *tc["link_flags"], *tc["sdl_ldflags"], *tc["sys_libs"], "-o", out,
    ], check=True, cwd=out.parent)
    return out


@pytest.fixture
def launch(driver, tmp_path):
    game = tmp_path / "Game data"
    (game / "Data").mkdir(parents=True)
    (game / "Data/GENIE.DAT").write_bytes(b"original data")
    (game / "language.dll").write_bytes(b"original language")
    (game / "Battlegrounds.exe").write_bytes(assets._make_synthetic_pe())
    (tmp_path / "audio.cue").write_bytes(b"synthetic cue")
    alt = tmp_path / "alternate.ini"
    # A prebuilt Windows driver can be on a different drive from pytest's temp directory.
    binary = os.path.relpath(driver, tmp_path) if driver.drive == tmp_path.drive else str(driver)
    alt.write_text("game_dir=Game data\nfullscreen=0\ncd_cue=audio.cue\n"
                   f"base_bin={binary}\n")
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
                                capture_output=True, text=True, env=env, timeout=10, check=check)
        assert default.read_bytes() == marker
        return result
    return run


def profile(tmp_path):
    lines = (tmp_path / "alternate.ini").read_text().splitlines()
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
    game = tmp_path / "Game data"
    launch("play", "--game-dir", game if absolute else game.name)
    # Windows CreateProcess returns before the recorder has necessarily run.
    record = game / "record.txt"
    deadline = time.monotonic() + 5
    while not record.exists() and time.monotonic() < deadline:
        time.sleep(0.02)
    exe, cue = map(Path, record.read_text().splitlines())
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
        hdr, cab = assets._make_synthetic_is6_cab([
            ("Game\\Data", "GENIE.DAT", b"new data", False),
            ("Game", "language.dll", b"new language", False),
        ])
        (folder / "data1.hdr").write_bytes(hdr)
        (folder / "data1.cab").write_bytes(cab)
    before = (tmp_path / "alternate.ini").read_bytes()
    result = launch(action, setup=setup)
    if setup:
        assert (tmp_path / "alternate.ini").read_bytes() == before
        staged = Path(result.stdout.strip())
    else:
        staged = Path(profile(tmp_path)["game_dir"])
    game = tmp_path / "Game data"
    assert (game / "Data/GENIE.DAT").read_bytes() == b"original data"
    assert (game / "language.dll").read_bytes() == b"original language"
    assert staged.is_absolute() and not staged.samefile(game)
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
    assert Path(profile(tmp_path)["game_dir"]) == tmp_path / "Game data"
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
