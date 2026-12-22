# /// script
# requires-python = ">=3.11"
# dependencies = ["mcp>=1.26,<2", "pillow>=10"]
# ///
"""Local stdio MCP server for one live, headless OpenGalacticBattlegrounds game."""

import argparse
import asyncio
import base64
from contextlib import asynccontextmanager
import io
import json
import os
from pathlib import Path
import subprocess
import tempfile

import anyio
from mcp import types
from mcp.server.lowlevel import Server
from mcp.server.stdio import stdio_server
from PIL import Image, ImageChops

# The version of this server. Raise it when its tools or replies change.
VERSION = "1.0.0"


def fields(**properties):
    return {"type": "object", "properties": properties, "required": list(properties),
            "additionalProperties": False}


def integer(low, high):
    return {"type": "integer", "minimum": low, "maximum": high}


def action(names, **properties):
    return fields(op={"type": "string", "enum": names.split()}, **properties)


# The wire format is private to the child. No raw script, filename, host
# command line, arbitrary key code or unpaired button event is a tool input.
POINT = {"x": integer(0, 16383), "y": integer(0, 16383)}
KEYS = ("ENTER ESC TAB SPACE BACKSPACE DELETE INSERT HOME END PGUP PGDN "
        "LEFT UP RIGHT DOWN SHIFT CTRL ALT").split() + ["F%d" % i for i in range(1, 13)]
ACTIONS = {"oneOf": [
    action("move lclick rclick dblclick", **POINT),
    action("drag", **POINT, x2=POINT["x"], y2=POINT["y"], steps=integer(1, 60)),
    action("wheel", delta={**integer(-1200, 1200), "not": {"const": 0}}),
    action("key", key={"type": "string", "enum": KEYS + list(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789")}),
    action("type", text={"type": "string", "minLength": 1, "maxLength": 100, "pattern": "^[ -~]+$"}),
    action("wait_ms", ms=integer(1, 10000)),
    action("wait_frames", frames=integer(1, 300)),
]}


def encode(item):
    """Serialize only fields of a schema-checked action in host order."""
    op = item["op"]
    if op in ("move", "lclick", "rclick", "dblclick", "drag"):
        args = [item["x"], item["y"]]
        if op == "drag":
            args.extend((item["x2"], item["y2"], item["steps"]))
        return op + " " + " ".join(str(int(n)) for n in args)
    name = {"wait_ms": "ms", "wait_frames": "frames", "wheel": "delta",
            "type": "text", "key": "key"}[op]
    value = item[name]
    # Some JSON Schema implementations let $ match before a trailing LF.
    if isinstance(value, str):
        if not value.isascii() or not value.isprintable():
            raise ValueError("Expected printable ASCII input")
    else:
        value = str(int(value))
    return op + " " + value


def png(frame):
    """The frame as a PNG, pixel for pixel. The game draws with 256 colors, and a palette
    makes the file less than half as large. Some clients limit the size of a reply."""
    if frame.getcolors(256):
        indexed = frame.quantize(256, method=Image.Quantize.MAXCOVERAGE, dither=Image.Dither.NONE)
        if ImageChops.difference(indexed.convert("RGB"), frame).getbbox() is None:
            frame = indexed
    buf = io.BytesIO()
    frame.save(buf, format="PNG")
    return buf.getvalue()


class Game:
    # Many clients give up on a call after 60 seconds. One action takes 20 at most.
    ACT_SECONDS = 40

    def __init__(self, hosts, game_dir, verbose=False):
        self.hosts = hosts
        self.game_dir = game_dir
        self.verbose = verbose
        self.child = self.workspace = self.edition = None
        self.owed = 0       # commands sent whose reply nobody has read yet

    async def close(self):
        """Reap just this server's child, also on client disconnect or cancellation."""
        forced = False
        child = self.child
        if child is not None:
            if child.returncode is None:
                child.stdin.close()
                try:
                    await asyncio.wait_for(child.wait(), timeout=3)
                except TimeoutError:
                    forced = True
                    try:
                        child.kill()
                    except ProcessLookupError:
                        pass
                    await child.wait()
            self.child = None
        self.owed = 0
        if self.workspace is not None:
            self.workspace.cleanup()
            self.workspace = None
        return {"running": False, "forced": forced,
                "exit_code": child.returncode if child else None}

    async def start(self, edition):
        if self.child and self.child.returncode is None:
            raise ValueError("A game is already running. Stop it before switching editions.")
        await self.close()
        self.edition = edition
        host = self.hosts[edition]
        self.workspace = tempfile.TemporaryDirectory(prefix="ogb-agent-")
        root = Path(self.workspace.name)
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
                   OGB_CONFIG=str(root / "settings.ini"), OGB_DATA_DIR=str(root))
        for key in ("SWGB_SCRIPT", "HLE_CDAUDIO_PATH"):
            env.pop(key, None)
        try:
            with open(root / "host.log", "wb") as log:
                self.child = await asyncio.create_subprocess_exec(
                    str(host), "--agent", "--game-dir", str(self.game_dir),
                    "--frames-dir", str(root), "--reg", str(root / "game.reg"),
                    cwd=root, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                    stderr=None if self.verbose else log, limit=8192,
                    creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
            return await self.request("state", timeout=90)
        except BaseException:
            with anyio.CancelScope(shield=True):
                await self.close()
            raise

    def last_messages(self):
        """What the game logged last, to explain why it ended. With --verbose it's in the server's log."""
        try:
            log = (Path(self.workspace.name) / "host.log").read_text(encoding="utf-8", errors="replace")
        except OSError:
            return ""
        lines = [line for line in log.splitlines() if line.startswith("[")]
        return " Its last messages:\n" + "\n".join(lines[-5:]) if lines else ""

    async def request(self, command, timeout=120):
        if not self.child:
            raise ValueError("No live game. Use ogb_start first.")
        try:
            if self.child.returncode is not None:
                raise EOFError
            async with asyncio.timeout(timeout):
                self.child.stdin.write(command.encode("ascii") + b"\n")
                self.owed += 1
                await self.child.stdin.drain()
                while self.owed:        # replies to requests that were given up come first
                    line = await self.child.stdout.readline()
                    if not line:
                        raise EOFError
                    self.owed -= 1
            result = json.loads(line)
            if not isinstance(result, dict) or type(result.get("ok")) is not bool:
                raise RuntimeError("Invalid agent reply")
            if result["ok"] and result.get("edition") != self.edition:
                raise RuntimeError("Host reported the wrong edition. Check the configured binary.")
        except asyncio.CancelledError:
            # The client gave up on this request, not on the game. The action goes on, and
            # the next request skips its reply. When the server ends, lifespan closes the game.
            raise
        except BaseException as exc:
            # A late reply must never be mistaken for the next action's result.
            said = self.last_messages()
            with anyio.CancelScope(shield=True):
                code = (await self.close())["exit_code"]
            if isinstance(exc, TimeoutError):
                raise RuntimeError("Host reply timed out. Session closed." + said) from exc
            if isinstance(exc, (EOFError, ConnectionError)):
                # Windows reports a crash as a large number that is only known in hexadecimal.
                code = hex(code) if code and code > 255 else code
                raise RuntimeError(f"The game ended before it replied (exit code {code}).{said}") from exc
            raise
        if not result.pop("ok"):
            raise ValueError(result.get("error", "Host rejected the command"))
        return {"running": True, **result}

    async def act(self, commands):
        """Send the commands in order. Returns the state after the last one."""
        clock = asyncio.get_running_loop().time
        end = clock() + self.ACT_SECONDS
        for index, command in enumerate(commands, 1):
            if index > 1 and clock() > end:
                raise ValueError(f"Stopped after {index - 1} of {len(commands)} actions, because one "
                                 f"request may take {self.ACT_SECONDS} seconds. The game goes on. "
                                 "Send the rest in another request.")
            try:
                state = await self.request(command)
            except Exception as exc:
                raise ValueError(f"Action {index} failed after {index - 1} acknowledgements: {exc}") from exc
        return state

    async def observe(self):
        if not self.workspace:
            raise ValueError("No live game. Use ogb_start first.")
        path = Path(self.workspace.name) / "agent.ppm"
        path.unlink(missing_ok=True)
        state = await self.request("snap")
        if not path.is_file():
            raise RuntimeError("The host returned no new frame")
        with Image.open(path, formats=["PPM"]) as frame:
            if frame.width * frame.height > 16_777_216:
                raise ValueError("Capture exceeds 16 megapixels")
            state["image_width"], state["image_height"] = frame.size
            picture = png(frame)
        return types.CallToolResult(structuredContent=state, content=[
            types.TextContent(type="text", text=json.dumps(state)),
            types.ImageContent(type="image", mimeType="image/png",
                               data=base64.b64encode(picture).decode("ascii")),
        ])


def make_server(game):
    @asynccontextmanager
    async def lifespan(server):
        try:
            yield
        finally:
            with anyio.CancelScope(shield=True):
                await game.close()

    server = Server("opengalacticbattlegrounds", version=VERSION, lifespan=lifespan,
                    instructions="One live headless game. Start, observe the framebuffer, "
                                 "act in game pixels and observe again. Stop when finished.")
    lock = asyncio.Lock()

    @server.list_tools()
    async def tools():
        def tool(name, description, schema=None):
            return types.Tool(name=name, description=description,
                              inputSchema=schema or fields(),
                              annotations=types.ToolAnnotations(
                                  readOnlyHint=name in ("ogb_state", "ogb_observe"),
                                  openWorldHint=False))

        return [
            tool("ogb_start", "Start one configured edition. Use ogb_observe to check readiness.",
                 fields(edition={"type": "string", "enum": sorted(game.hosts)})),
            tool("ogb_state", "Read session status, edition, frame counter, display and cursor state."),
            tool("ogb_observe", "Return a PNG of the current game framebuffer and its state. "
                 "Coordinates start at the top left. No desktop capture."),
            tool("ogb_act", "Send 1–32 ordered inputs to the current game. Mouse coordinates are "
                 "game pixels. Frame waits are relative. Actions run in real time, for "
                 f"{game.ACT_SECONDS} seconds at most. Use capture to inspect the result. "
                 "A failed batch may already have applied earlier actions.",
                 {**fields(actions={"type": "array", "minItems": 1, "maxItems": 32, "items": ACTIONS},
                           capture={"type": "boolean", "default": False}), "required": ["actions"]}),
            tool("ogb_stop", "End this server's game without saving. Unsaved progress will be lost."),
        ]

    @server.call_tool(validate_input=True)
    async def call(name, arguments):
        async with lock:
            if name == "ogb_start":
                return await game.start(arguments["edition"])
            if name == "ogb_stop":
                with anyio.CancelScope(shield=True):
                    return await game.close()
            if name == "ogb_state":
                if not game.child or game.child.returncode is not None:
                    return {**await game.close(), "available": sorted(game.hosts)}
                return await game.request("state")
            if name == "ogb_observe":
                return await game.observe()
            if name == "ogb_act":
                state = await game.act([encode(item) for item in arguments["actions"]])
                if arguments.get("capture"):
                    try:
                        return await game.observe()
                    except Exception as exc:
                        raise ValueError(f"All actions acknowledged, but capture failed: {exc}") from exc
                return state
            raise ValueError("Unknown tool")

    return server


async def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-dir", type=Path, required=True, help="Installed Game folder for the configured editions")
    parser.add_argument("--base-host", type=Path, help="Path to the locally built swgb executable")
    parser.add_argument("--cc-host", type=Path, help="Path to the locally built swgb_cc executable")
    parser.add_argument("--verbose", action="store_true", help="Forward game diagnostics to stderr")
    args = parser.parse_args()
    hosts = {edition: path.resolve() for edition, path in
             [("base", args.base_host), ("cc", args.cc_host)] if path}
    if not hosts or not all(p.is_file() for p in hosts.values()):
        parser.error("Supply at least one existing --base-host or --cc-host executable")
    if not args.game_dir.is_dir():
        parser.error("The game directory does not exist")
    server = make_server(Game(hosts, args.game_dir.resolve(), args.verbose))
    async with stdio_server() as (read, write):
        await server.run(read, write, server.create_initialization_options())


if __name__ == "__main__":
    asyncio.run(main())
