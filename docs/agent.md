# Live control of OpenGalacticBattlegrounds

An MCP client can play one headless base game or Clone Campaigns session at
a time. The host sends input through the same game callbacks as `--script`.
The game advances between calls. Captures come from its framebuffer. The
server has no desktop capture, system input or shell, and it doesn't listen
on the network. The game that it runs can. See [Play with people](#play-with-people).

## Connect a client

1. [Build the hosts](../README.md) from this revision. The launcher's
   `ogb-launcher` and the original game executables cannot serve as hosts.
   Run `swgb --help` or `swgb_cc --help` and check for `--agent`.
2. Choose a **writable test copy** of the installed Game directory.
   Both editions can use the same directory if it has the expansion.
   The server uses a temporary registry, configuration and capture directory.
   The game can still write profiles or saves in its working copy and inputs
   can trigger in-game actions. Keep personal saves elsewhere.
   In a copy of the Steam version, replace `Battlegrounds.exe` and
   `battlegrounds_x1.exe` with the unwrapped files that you built from.
3. Use Python 3.11+ with the [MCP Python SDK](https://github.com/modelcontextprotocol/python-sdk)
   and Pillow. For an isolated environment outside the checkout, run
   `python -m venv /path/to/ogb-env`, then
   `/path/to/ogb-env/bin/python -m pip install "mcp>=1.26,<2" "pillow>=10"`.
   On Windows use the environment's `Scripts/python.exe`. These dependencies
   are optional for building and playing normally.
4. Add a stdio server to your client's configuration. Substitute absolute
   paths and omit an edition's host argument if you only built one.

```json
{
  "mcpServers": {
    "ogb": {
      "command": "/path/to/ogb-env/bin/python",
      "args": [
        "-I", "-B", "/path/to/OpenGalacticBattlegrounds/tools/ogb_mcp.py",
        "--game-dir", "/path/to/Test Game",
        "--base-host", "/path/to/bin/linux64/swgb",
        "--cc-host", "/path/to/bin/linux64/swgb_cc"
      ]
    }
  }
}
```

On Windows use paths such as `D:/Games/Test Game`, `D:/Build/bin/win64/swgb.exe`
and `D:/Build/bin/win64/swgb_cc.exe`. Keep the SDL DLLs beside the hosts.
Preserve the host filenames since they select the edition. With `uv`, the
equivalent command is `uv run --script /path/to/tools/ogb_mcp.py` followed
by the three path options. If the game ends on its own, the error has its
exit code and last messages. Add `--verbose` to send all host diagnostics to
stderr instead. Both can include local paths.

For Claude Desktop, pack the server as an extension. Run this with the
environment's Python. Then open `build/ogb.mcpb` with a double-click and
press Install.

```sh
/path/to/ogb-env/bin/python tools/pack_extension.py \
  --game-dir "/path/to/Test Game" \
  --base-host /path/to/bin/linux64/swgb --cc-host /path/to/bin/linux64/swgb_cc \
  -o build/ogb.mcpb
```

The file holds the server and these paths, and nothing from the game. It
works only on that computer. Pack it again when the server or a path changes.

For [Codex](https://developers.openai.com/codex/mcp/), the equivalent
project-local configuration goes in `.codex/config.toml` in a trusted
checkout. Keep machine-specific paths out of commits.

```toml
[mcp_servers.ogb]
command = "D:/Tools/ogb-env/Scripts/python.exe"
args = [
  "-I", "-B", "D:/OpenGalacticBattlegrounds/tools/ogb_mcp.py",
  "--game-dir", "D:/Games/Test Game",
  "--base-host", "D:/Build/bin/win64/swgb.exe",
  "--cc-host", "D:/Build/bin/win64/swgb_cc.exe"
]
startup_timeout_sec = 45
tool_timeout_sec = 150
```

## Observe, act and verify

| Tool | Behavior |
| --- | --- |
| `ogb_state` | Shows available editions when stopped. During play, returns the edition, presented frame count, display mode, cursor position and visibility, and emulated focus handle. |
| `ogb_start` | Starts `{"edition":"base"}` or `{"edition":"cc"}`. The first reply may precede the first displayed frame. |
| `ogb_observe` | Returns a fresh PNG with the exact pixels and the corresponding state with image dimensions. |
| `ogb_act` | Runs 1–32 actions in order. Set `"capture":true` for an observation at the end. |
| `ogb_stop` | Ends the server's own game without saving. Reports the exit code and whether termination was forced. |

For example, start the base game. Wait for the first few frames and check
the menu with this `ogb_act` call.

```json
{"actions":[{"op":"wait_frames","frames":12},{"op":"wait_ms","ms":600}],"capture":true}
```

Use the observed image to choose a target. The origin is the top left,
with X increasing rightward and Y downward. In a match at 800×600, this
example selects a group and waits for the selection panel to update.

```json
{
  "actions": [
    {"op":"drag","x":260,"y":150,"x2":540,"y2":380,"steps":5},
    {"op":"wait_frames","frames":4}
  ],
  "capture": true
}
```

Inspect the returned frame before issuing an order. An acknowledgement
means input reached the host. The game may ignore a click while loading
or respond differently depending on the selection. Unit identities,
resources and mission objectives are visible through the game UI only.

| Action `op` | Other fields |
| --- | --- |
| `move`, `lclick`, `rclick`, `dblclick` | `x`, `y` inside the current display |
| `drag` | `x`, `y`, `x2`, `y2` and `steps` from 1 to 60 |
| `wheel` | Nonzero `delta` from −1200 to 1200 |
| `key` | `key` such as `H`, `ENTER`, `ESC`, `LEFT` or `F4`. See the tool schema for all named keys. |
| `type` | `text` of 1–100 characters that a US keyboard has |
| `wait_ms` | `ms` from 1 to 10000 |
| `wait_frames` | `frames` from 1 to 300 relative to the start of that wait |

The server validates the batch shape before sending it. A later host
error can leave earlier actions in effect. Inspect the result before
retrying. A frame wait times out after 20 seconds of host polling time.
During long loads, use short time waits and check `ogb_state`.

One request may take 40 seconds. After that the server sends no more of its
actions and reports how many it sent. If the client gives up on a request,
the action under way still finishes, the rest are dropped and the game goes
on. A game that doesn't answer for two minutes is closed. Disconnecting the
client also ends its game.

## Play with people

The client can host or join a LAN match through the game's own Multiplayer
menu. One side creates the game. The other finds it under "Local (LAN) TCP/IP
Connection". On one computer it finds the other without an address. So far
that is how it has been tried, with chat both ways: on Linux, and with the
Windows builds of both editions under Wine. If the client leaves, the other
side can play on or save the match.

A game that hosts listens on port 47700 (TCP and UDP) on all of the
computer's addresses until it ends. Let a client host only on a network that
you trust.

## Native pipe for other controllers

Launch the built game with `--agent --game-dir <copy> --frames-dir <scratch>`
and, optionally, `--reg <scratch>/game.reg`. Use a fresh private directory
for scratch. Set `SDL_VIDEODRIVER=dummy` and `SDL_AUDIODRIVER=dummy`
for silent testing. Use pipes for stdin and stdout and drain stderr
separately. Send one printable ASCII command per LF (maximum 255 bytes
before LF). Wait for a single JSON line before sending the next command.
A failed command returns `{"ok":false,"error":"..."}`.

```text
state
wait_frames 12
move 350 280
lclick 350 280
wait_ms 750
type Test
snap
quit
```

The action names match the table. For example, `drag 260 150 540 380 5`
uses the two points followed by step count. `snap` always writes
`agent.ppm` under the frame directory. Only consume that file after a
successful reply. `quit` and EOF end the process. Agent mode rejects
script playback and setup dialogs.

## Regression checks

From the project root, run the following with a C compiler, pytest and
the optional Python dependencies installed. Both tests use a synthetic
8×4 framebuffer and fake game data.

```sh
python -I -B -m pytest tests/test_agent_host.py tests/test_agent_mcp.py
```
