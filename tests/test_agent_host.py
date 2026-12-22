"""Exercise the real host and pipe protocol using a tiny synthetic screen."""
import json
import os
from pathlib import Path
import shutil
import subprocess

import pytest

import test_launcher_and_assets as assets


@pytest.fixture(scope="session")
def agent_host(tmp_path_factory):
    prebuilt = assets._prebuilt("agent-host")
    if prebuilt:
        return prebuilt
    cc = shutil.which("gcc") or shutil.which("cc")
    if not cc:
        pytest.skip("no C compiler on PATH")
    host = Path(assets.HOST_DIR)
    stubs = Path(__file__).with_name("agent_host")
    out = tmp_path_factory.mktemp("agent") / ("agent-host.exe" if os.name == "nt" else "agent-host")
    subprocess.run([
        cc, "-O1", "-Wall", "-Wextra", "-I" + str(stubs), "-I" + str(host),
        host / "swgb_host.c", host / "ogb_config.c", host / "ogb_assets.c",
        host / "ogb_inflate.c", host / "ogb_cab.c", "-o", out,
    ], cwd=out.parent, timeout=60, check=True)
    return out


@pytest.fixture
def game_data(tmp_path):
    game = tmp_path / "Game data"
    (game / "Data").mkdir(parents=True)
    (game / "Battlegrounds.exe").write_bytes(assets._make_synthetic_pe())
    (game / "battlegrounds_x1.exe").write_bytes(assets._make_synthetic_pe(0x3CF57142))
    for name in ["Data/GENIE.DAT", "Data/genie_x1.dat", "language.dll", "language_x1.dll"]:
        (game / name).write_bytes(b"fixture")
    return game


@pytest.fixture
def launch(agent_host, game_data, tmp_path):
    game = game_data
    (tmp_path / "frames").mkdir()
    # Only the filename should select the edition.
    folder = tmp_path / "folder_cc"
    folder.mkdir()

    def run(commands, *, cc=False, stall=False, options=("--agent",)):
        exe = folder / (("swgb_cc" if cc else "swgb") + agent_host.suffix)
        if not exe.exists():
            shutil.copyfile(agent_host, exe)
            exe.chmod(0o755)
        env = dict(os.environ, OGB_CONFIG=str(tmp_path / "profile.ini"))
        for name in ["SWGB_SCRIPT", "HLE_CDAUDIO_PATH", "OGB_TEST_STALL"]:
            env.pop(name, None)
        if stall:
            env["OGB_TEST_STALL"] = "1"
        p = subprocess.run([
            exe, "--game-dir", game.name, "--frames-dir", "frames", *options,
        ], cwd=tmp_path, input=commands, capture_output=True, timeout=8, env=env)
        if "--script" in options:
            return p
        assert p.returncode == 0, p.stderr
        replies = [json.loads(line) for line in p.stdout.splitlines()]
        assert len(replies) == commands.count(b"\n"), p.stdout
        return replies, p.stderr
    return run


@pytest.mark.parametrize("cc", [False, True])
def test_live_input_and_capture(launch, tmp_path, cc):
    replies, log = launch(
        b"state\nwait_frames 10\nwait_ms 200\nlclick 7 3\ndrag 0 0 6 2 4\n"
        b"rclick 1 3\nwheel -120\nkey F1\ntype A b\nsnap\nquit\n", cc=cc)
    assert all(reply["ok"] for reply in replies)
    state = replies[0]
    assert state["edition"] == ("cc" if cc else "base")
    assert (state["width"], state["height"], state["bpp"]) == (8, 4, 8)
    assert state["cursor_visible"] and state["focus"] == 2
    assert replies[1]["frame"] - state["frame"] >= 10
    assert replies[2]["frame"] - replies[1]["frame"] >= 10
    assert (replies[4]["cursor_x"], replies[4]["cursor_y"]) == (6, 2)
    for event in (b"mouse 201 7 3", b"mouse 202 6 2", b"mouse 204 1 3", b"mouse 205 1 3",
                  b"wheel -120", b"key 1 112", b"key 0 112", b"key 1 32", b"key 1 66"):
        assert event in log
    ppm = (tmp_path / "frames/agent.ppm").read_bytes()
    assert ppm == b"P6\n8 4\n255\n\x11\x22\x33\x44\x55\x66" + bytes(90)


def test_typing_covers_a_us_keyboard(launch):
    every = bytes(range(32, 127))
    replies, log = launch(b"type " + every + b"\nquit\n")
    assert replies[0]["ok"]
    assert len([line for line in log.splitlines()
                if line.startswith(b"key 1 ") and line != b"key 1 16"]) == len(every)    # 16 is Shift
    replies, log = launch(b"type ?\nquit\n")
    assert [line for line in log.splitlines() if line.startswith(b"key ")] == [
        b"key 1 16", b"key 1 191", b"key 0 191", b"key 0 16"]


def test_malformed_commands_and_closed_pipe(launch, tmp_path):
    bad = [b"snap ../bad.ppm", b"move -1 1", b"rclick 8 0", b"drag 1 1 2 2 61",
           b"key F1x", b"wait_ms 10001", b"wait_frames 0", b"wheel 0", b"quit now",
           b"move 999999999999999999999 1", b"key 0x1B", b"type abc\xe9", b"type xyz\x00",
           b"type " + b"a" * 1024]
    replies, log = launch(b"\n".join(bad + [b"state\n"]))  # EOF without quit
    assert all(not r["ok"] and r["error"] for r in replies[:-1])
    assert replies[-1]["ok"]
    assert b"mouse " not in log and b"key " not in log
    assert not list(tmp_path.rglob("*.ppm"))


def test_capture_failure_and_stalled_frame_wait(launch, tmp_path):
    (tmp_path / "frames/agent.ppm").mkdir()
    replies, _ = launch(b"snap\nstate\nquit\n")
    assert not replies[0]["ok"] and replies[1]["ok"]
    replies, _ = launch(b"wait_frames 2\nstate\nquit\n", stall=True)
    assert not replies[0]["ok"] and replies[1]["ok"]


def test_script_and_agent_are_exclusive(launch, tmp_path):
    (tmp_path / "batch").write_text("dblclick 2 3\nkey ENTER\nsnap old.ppm\nquit\n")
    script = ("--headless", "--no-confine", "--script", "batch")
    assert launch(b"", options=("--agent", *script)).returncode == 2
    p = launch(b"", options=script)
    assert p.returncode == 0, p.stderr
    assert p.stderr.count(b"mouse 201 2 3") == p.stderr.count(b"mouse 202 2 3") == 2
    assert b"key 0 13" in p.stderr
    assert (tmp_path / "frames/old.ppm").read_bytes().startswith(b"P6\n8 4\n")
