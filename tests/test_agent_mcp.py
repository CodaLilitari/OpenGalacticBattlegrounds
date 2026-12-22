"""End-to-end MCP checks with the synthetic 8x4 host and the official client."""
import asyncio
import base64
from datetime import timedelta
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

import pytest

import test_launcher_and_assets as assets
from test_agent_host import agent_host, game_data  # noqa: F401 (shared fixtures)

if sys.version_info < (3, 11):
    pytest.skip("The optional MCP server needs Python 3.11+", allow_module_level=True)
pytest.importorskip("mcp")
pytest.importorskip("PIL")
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client
from PIL import Image, ImageChops

import ogb_mcp


def test_client_plays_both_editions(agent_host, game_data, tmp_path):
    cc = tmp_path / ("swgb_cc" + agent_host.suffix)
    shutil.copy2(agent_host, cc)
    params = StdioServerParameters(
        command=sys.executable,
        args=["-I", "-B", str(Path(ogb_mcp.__file__).resolve()), "--game-dir", str(game_data),
              "--base-host", str(agent_host), "--cc-host", str(cc)])

    async def exercise():
        async with stdio_client(params) as streams:
            async with ClientSession(*streams, read_timeout_seconds=timedelta(seconds=30)) as session:
                await session.initialize()
                names = {tool.name for tool in (await session.list_tools()).tools}
                assert names == {"ogb_start", "ogb_state", "ogb_observe", "ogb_act", "ogb_stop"}

                async def call(name, fail=False, **args):
                    result = await session.call_tool("ogb_" + name, args)
                    assert result.isError == fail, result.content[:1]
                    return result

                assert (await call("state")).structuredContent["available"] == ["base", "cc"]
                await call("observe", fail=True)
                await call("start", edition="base", host="other", fail=True)
                for edition in ("base", "cc"):
                    first = (await call("start", edition=edition)).structuredContent
                    assert first["edition"] == edition
                    await call("start", edition=edition, fail=True)
                    await call("act", actions=[{"op": "lclick", "x": 5, "y": 2},
                                               {"op": "type", "text": "a\nquit"}], fail=True)
                    assert (await call("state")).structuredContent["cursor_x"] == 0
                    await call("act", actions=[{"op": "snap", "path": "other"}], fail=True)
                    await call("act", actions=[{"op": "key", "key": "0x41"}], fail=True)
                    await call("act", actions=[{"op": "move", "x": 8, "y": 0}], fail=True)
                    batch = await call("act", actions=[
                        {"op": "type", "text": "Ready? [42]"},
                        {"op": "key", "key": "ENTER"},
                        {"op": "wait_ms", "ms": 5},
                        {"op": "drag", "x": 0, "y": 0, "x2": 4, "y2": 2, "steps": 3},
                        {"op": "rclick", "x": 6, "y": 3},
                        {"op": "wait_frames", "frames": 2},
                    ], capture=True)
                    state = batch.structuredContent
                    assert (state["cursor_x"], state["cursor_y"]) == (6, 3)
                    assert state["frame"] >= first["frame"] + 2
                    for reply in (batch, await call("observe")):
                        image = next(c for c in reply.content if c.type == "image")
                        assert image.mimeType == "image/png"
                        with Image.open(io.BytesIO(base64.b64decode(image.data))) as frame:
                            assert frame.size == (8, 4)
                            assert frame.convert("RGB").getpixel((0, 0)) == (17, 34, 51)
                    status = (await call("stop")).structuredContent
                    assert status == {"running": False, "forced": False, "exit_code": 0}
                    assert not (await call("state")).structuredContent["running"]

    asyncio.run(asyncio.wait_for(exercise(), 90))


def test_wrong_host_and_missing_data_close_game(agent_host, tmp_path, game_data):
    async def exercise():
        game = ogb_mcp.Game({"cc": agent_host}, game_data)
        with pytest.raises(RuntimeError, match="wrong edition"):
            await game.start("cc")
        assert game.child is game.workspace is None
        # The error has to say what is wrong, since a client can't see the game's log.
        game = ogb_mcp.Game({"base": agent_host}, tmp_path / "missing")
        with pytest.raises(RuntimeError, match=r"exit code 2.*\n.*Game data: not found.*Not found"):
            await game.start("base")
        assert game.child is game.workspace is None
        (game_data / "Battlegrounds.exe").write_bytes(assets._make_synthetic_pe(section_name=b".bind"))
        game = ogb_mcp.Game({"base": agent_host}, game_data)
        with pytest.raises(RuntimeError, match="Game data: found.*Battlegrounds.exe: SteamStub"):
            await game.start("base")
        assert game.child is game.workspace is None

    asyncio.run(asyncio.wait_for(exercise(), 20))


def test_timeout_discards_session(agent_host, game_data):
    async def exercise():
        game = ogb_mcp.Game({"base": agent_host}, game_data)
        await game.start("base")
        child = game.child
        directory = Path(game.workspace.name)
        try:
            with pytest.raises(RuntimeError, match="timed out"):
                await game.request("state", timeout=0)
            assert game.child is game.workspace is None
            assert child.returncode is not None
            assert not directory.exists()
        finally:
            await game.close()

    asyncio.run(asyncio.wait_for(exercise(), 20))


def test_giving_up_on_a_request_keeps_the_game(agent_host, game_data):
    async def exercise():
        game = ogb_mcp.Game({"base": agent_host}, game_data)
        await game.start("base")
        child = game.child
        try:
            replies, child.stdout = child.stdout, asyncio.StreamReader()    # hold the replies back
            for x in (5, 6):
                request = asyncio.create_task(game.request(f"move {x} 2"))
                await asyncio.sleep(0.05)
                request.cancel()
                with pytest.raises(asyncio.CancelledError):
                    await request
            assert game.child is child and child.returncode is None
            child.stdout = replies
            # Not the replies to the two requests before it.
            assert (await game.request("move 1 1"))["cursor_x"] == 1
            assert (await game.request("state"))["cursor_x"] == 1
        finally:
            await game.close()

    asyncio.run(asyncio.wait_for(exercise(), 20))


def test_one_request_has_a_time_limit(agent_host, game_data, monkeypatch):
    async def exercise():
        game = ogb_mcp.Game({"base": agent_host}, game_data)
        await game.start("base")
        try:
            assert (await game.act(["move 1 1", "move 2 2"]))["cursor_x"] == 2
            monkeypatch.setattr(game, "ACT_SECONDS", -1)
            with pytest.raises(ValueError, match="Stopped after 1 of 3 actions"):
                await game.act(["move 3 3", "move 4 1", "move 5 1"])
            assert (await game.request("state"))["cursor_x"] == 3
        finally:
            await game.close()

    asyncio.run(asyncio.wait_for(exercise(), 20))


def test_missing_new_capture_never_reuses_previous_image(tmp_path, monkeypatch):
    from types import SimpleNamespace
    from unittest.mock import AsyncMock
    game = ogb_mcp.Game({}, tmp_path)
    game.workspace = SimpleNamespace(name=str(tmp_path))
    stale = tmp_path / "agent.ppm"
    stale.write_bytes(b"P6\n1 1\n255\nabc")
    monkeypatch.setattr(game, "request", AsyncMock(return_value={"frame": 9}))
    with pytest.raises(RuntimeError, match="no new frame"):
        asyncio.run(game.observe())
    assert not stale.exists()


@pytest.mark.parametrize("colors, mode", [(1, "P"), (247, "P"), (256, "P"), (257, "RGB"), (4000, "RGB")])
def test_pictures_are_exact_and_use_a_palette_when_it_fits(colors, mode):
    # Neighbors differ by one step in one channel, which a lossy palette would merge.
    frame = Image.new("RGB", (80, 60))
    frame.putdata([(i % colors % 16, i % colors // 16, 200) for i in range(80 * 60)])
    data = ogb_mcp.png(frame)
    with Image.open(io.BytesIO(data)) as picture:
        assert (picture.format, picture.mode) == ("PNG", mode)
        assert ImageChops.difference(picture.convert("RGB"), frame).getbbox() is None


def test_extension_for_claude_desktop_runs(agent_host, game_data, tmp_path):
    out = tmp_path / "ogb.mcpb"
    packer = Path(ogb_mcp.__file__).with_name("pack_extension.py")
    subprocess.run([sys.executable, "-I", "-B", packer, "--game-dir", game_data,
                    "--base-host", agent_host, "-o", out], check=True, stdout=subprocess.DEVNULL)
    # The app unpacks the file and fills in the folder. Spaces and accents are normal there.
    installed = tmp_path / "Claude Extensions" / "é ogb"
    with zipfile.ZipFile(out) as package:
        assert set(package.namelist()) == {"manifest.json", "server/ogb_mcp.py", "LICENSE",
                                           "LICENSE-ADDENDUM.md", "NOTICE"}
        package.extractall(installed)
    about = json.loads((installed / "manifest.json").read_text(encoding="utf-8"))
    start = about["server"]["mcp_config"]
    params = StdioServerParameters(command=start["command"], args=[
        arg.replace("${__dirname}", str(installed)) for arg in start["args"]])

    async def exercise():
        async with stdio_client(params) as streams:
            async with ClientSession(*streams, read_timeout_seconds=timedelta(seconds=30)) as session:
                hello = await session.initialize()
                assert hello.serverInfo.version == about["version"] == ogb_mcp.VERSION
                names = [tool.name for tool in (await session.list_tools()).tools]
                assert names == [tool["name"] for tool in about["tools"]]
                assert not (await session.call_tool("ogb_start", {"edition": "base"})).isError
                assert not (await session.call_tool("ogb_stop", {})).isError

    asyncio.run(asyncio.wait_for(exercise(), 90))


def test_extension_keeps_paths_of_another_system(tmp_path, monkeypatch):
    import pack_extension
    monkeypatch.chdir(tmp_path)
    start = pack_extension.manifest(r"D:\ogb\python\python.exe", "D:/ogb/My Game", cc_host="swgb_cc")
    start = start["server"]["mcp_config"]
    assert start["command"] == r"D:\ogb\python\python.exe"
    assert start["args"][3:] == ["--game-dir", "D:/ogb/My Game", "--cc-host", str(tmp_path / "swgb_cc")]
