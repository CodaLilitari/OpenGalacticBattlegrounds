"""pack_extension.py - Pack the live game server as an extension for Claude Desktop.

The .mcpb file holds ogb_mcp.py and the paths given here, and nothing from the
game. It works only on the computer that has these paths. Open it with a
double-click and press Install. Pack a new one when the server or a path changes.

Example, run with the Python that has the server's dependencies:
  /path/to/ogb-env/bin/python tools/pack_extension.py \\
      --game-dir "/path/to/Test Game" \\
      --base-host /path/to/bin/linux64/swgb --cc-host /path/to/bin/linux64/swgb_cc \\
      -o build/ogb.mcpb
"""
import argparse
import json
from pathlib import Path, PurePosixPath, PureWindowsPath
import re
import sys
import zipfile

ROOT = Path(__file__).resolve().parent.parent
REPO = "https://github.com/CodaLilitari/OpenGalacticBattlegrounds"
TOOLS = {
    "ogb_start": "Start the base game or Clone Campaigns",
    "ogb_state": "Read which game is running and where its pointer is",
    "ogb_observe": "See the game's picture",
    "ogb_act": "Send mouse and keyboard input to the game",
    "ogb_stop": "End the game without saving",
}


def absolute(path):
    """Claude starts the server in a folder of its own. Paths of another system stay as given."""
    if PureWindowsPath(path).is_absolute() or PurePosixPath(path).is_absolute():
        return path
    return str(Path(path).resolve())


def manifest(python, game_dir, base_host=None, cc_host=None):
    source = (ROOT / "tools" / "ogb_mcp.py").read_text(encoding="utf-8")
    args = ["-I", "-B", "${__dirname}/server/ogb_mcp.py", "--game-dir", absolute(game_dir)]
    for option, path in (("--base-host", base_host), ("--cc-host", cc_host)):
        if path:
            args += [option, absolute(path)]
    return {
        "manifest_version": "0.3",
        "name": "ogb",
        "display_name": "Galactic Battlegrounds",
        "version": re.search(r'^VERSION = "(.+)"$', source, re.M)[1],
        "description": "Lets Claude play the recompiled game on this computer, alone or in a LAN match with you.",
        "long_description": "Claude gets one game of its own, without a window or sound. It sees that "
                            "game's picture and sends mouse and keyboard input to that game only.",
        "author": {"name": "OpenGalacticBattlegrounds", "url": REPO},
        "repository": {"type": "git", "url": REPO},
        "documentation": REPO + "/blob/main/docs/agent.md",
        "license": "Apache-2.0",
        "server": {"type": "python", "entry_point": "server/ogb_mcp.py",
                   "mcp_config": {"command": absolute(python), "args": args, "env": {}}},
        "tools": [{"name": name, "description": text} for name, text in TOOLS.items()],
    }


def pack(out, about):
    files = {"manifest.json": json.dumps(about, indent=2).encode() + b"\n",
             "server/ogb_mcp.py": (ROOT / "tools" / "ogb_mcp.py").read_bytes()}
    for name in ("LICENSE", "LICENSE-ADDENDUM.md", "NOTICE"):
        files[name] = (ROOT / name).read_bytes()
    out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out, "w") as package:
        for name, data in files.items():
            # A ZipInfo has a fixed date, so the same input gives the same file.
            package.writestr(zipfile.ZipInfo(name), data, zipfile.ZIP_DEFLATED)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--python", default=sys.executable,
                        help="Python 3.11+ with the server's dependencies (default: the one running this)")
    parser.add_argument("--game-dir", required=True, help="Writable copy of the installed Game folder")
    parser.add_argument("--base-host", help="Path to the locally built swgb executable")
    parser.add_argument("--cc-host", help="Path to the locally built swgb_cc executable")
    parser.add_argument("-o", "--out", type=Path, default=ROOT / "build" / "ogb.mcpb")
    args = parser.parse_args()
    if not args.base_host and not args.cc_host:
        parser.error("Supply --base-host, --cc-host or both")
    pack(args.out, manifest(args.python, args.game_dir, args.base_host, args.cc_host))
    print(f"Packed {args.out}")


if __name__ == "__main__":
    main()
