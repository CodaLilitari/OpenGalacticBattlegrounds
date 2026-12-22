# OpenGalacticBattlegrounds

Our own recompilation of **Star Wars: Galactic Battlegrounds** (LucasArts, 2001)
and its expansion **Clone Campaigns** (2002). The aim is to run them natively on
modern PCs, then replace the lifted code piece by piece with readable C under
the game's own function names, in the spirit of
[OpenJKDF2](https://github.com/shinyquagsire23/OpenJKDF2).

## Project status

Playable native recompilation of both **Star Wars: Galactic Battlegrounds**
(`Battlegrounds.exe`) and **Clone Campaigns** (`battlegrounds_x1.exe`), built
in one command from your own copies and running natively on **Linux (64-bit and
32-bit)** and **Windows (64-bit)**.

- **Function names (Goal 1, done).** The PC exes carry no symbols. The
  2003 Mac release (version 1.1.1, ported by Westlake Interactive) kept the C++
  name of nearly every function in CodeWarrior's traceback tables: 8,359 in the
  base game and 8,281 in Clone Campaigns. The tools here carry those names onto
  the PC v1.1 exes by the programs' shape (shared strings, the call graph and
  source order), then pair the two PC exes with each other and carry names
  across. Later passes align the vtables, read the AI script's registration
  calls, and feed the best names back into the matcher as seeds; a
  return-convention check then corrects what it can test. Result, rebuilt
  from our own copies by the pipeline below:

  | PC exe | own functions | named | share |
  | --- | ---: | ---: | ---: |
  | `Battlegrounds.exe` v1.1 | 6,522 | 5,120 | 78.5% |
  | `battlegrounds_x1.exe` v1.1 | 6,538 | 5,118 | 78.3% |

  (Own functions leave out the C runtime, the import thunks and the catalog
  fragments; the tables hold 5,151 and 5,148 rows in all.) Every name comes
  with a confidence level and the evidence behind it. Two measurements put
  the error rate before fixes at about 1 name in 75. Details:
  [docs/name-recovery.md](docs/name-recovery.md).
- **Playable native builds (Goals 2–3, verified across Linux and Windows).**
  Both `Battlegrounds.exe` (9,736 lifted functions, 0 errors) and
  `battlegrounds_x1.exe` (9,766 lifted functions, 0 errors) lift cleanly with
  [our pcrecomp fork](https://github.com/CodaLilitari/pcrecomp) (`pef-tools`
  branch) using general lifter/runtime fixes (x87 `fnstenv`/`fldenv`, general
  shared-epilogue unwinding, `.rdata` vtable protection, coroutine stack
  save/restore for `GENIE.DAT` streaming reads, portable guest SEH, and
  CP1252 text) with zero per-game hacks:
  - **Menus & input:** interactive SDL2 windowed and fullscreen modes, mouse
    hover/clicks/double-clicks, keyboard typing in Win32 Edit controls, virtual
    CD-ROM (`SWGB_PLAY`), and all menu screens verified.
  - **In-game, Save/Load, Campaigns & Scenario Editor:** isometric terrain,
    units, buildings, fog-of-war, working minimap with click-to-jump, the
    original's game speed ([measured](docs/builds.md#game-speed)), full
    single-player skirmishes played through
    end-of-game Victory/Defeat and the post-game Achievements summary screen
    (returning cleanly to the Main Menu), mid-match `.gax` Save/Load
    round-trips, Campaign briefings and live missions, and Scenario Editor
    creation/saving/playtesting all verified.
  - **Audio & video:** DirectSound SFX, clean-room pure-C Ogg Vorbis I
    streaming music via MCI CD-Audio (`MUSIC/TrackNN.ogg`, `TrackNN.wav`, or
    BIN/CUE), working Options Sound/Music mixer sliders, and clean AVI intro
    skipping.
  - **Clone Campaigns:** full lift, native `swgb_cc` / `swgb_cc.exe` builds,
    Republic and Confederacy skirmishes, Episode II campaigns, and Scenario
    Editor verified.
  - **LAN Multiplayer:** real TCP/IP DirectPlay 4 provider (`dplayx.c`)
    verified across two instances hosting, discovering, chatting in lobby, and
    playing a synced 2-player LAN match.
  - **GUI Setup, Retail Folder / ISO Importer & Clean-Room Launcher:**
    standalone `ogb-launcher` (`ogb-launcher.exe` on Windows) plus a built-in
    first-run GUI picker in `swgb` / `swgb.exe` lets you select a Steam/GOG/
    retail install folder or import disc images (`.iso` / `.bin`+`.cue`, with
    their InstallShield sets, also across discs), verify executable
    DRM/timestamps, build locally, and launch.
  - **Testing & CI:** 24/24 `win32hle` selftests pass on Linux 32-bit, Linux
    64-bit, and Windows 64-bit. GitHub Actions runs synthetic Linux and Windows
    checks for the launcher, imports, GUI, and compiler cache. Linux CI also
    runs `audit_repo.py`.

The full plan is in [docs/roadmap.md](docs/roadmap.md).

## Screenshots

### Clean-room GUI Launcher & Built-in Asset/ISO Setup

| Standalone Launcher & Importer (`ogb-launcher`) | Built-in First-Run Picker (`swgb --setup`) |
| :---: | :---: |
| ![OpenGalacticBattlegrounds Launcher](docs/screenshots/launcher.png) | ![Built-in Asset and ISO Setup](docs/screenshots/setup.png) |

### Native Gameplay (Linux & Windows)

| Base Game — Main Menu | Base Game — Random-Map Skirmish |
| :---: | :---: |
| ![Main Menu](docs/screenshots/main_menu.png) | ![Random-Map Skirmish](docs/screenshots/skirmish.png) |

| Clone Campaigns — Republic vs Confederacy | TCP/IP LAN Multiplayer (2 Players) |
| :---: | :---: |
| ![Clone Campaigns Skirmish](docs/screenshots/clone_campaigns.png) | ![TCP/IP LAN Multiplayer](docs/screenshots/multiplayer.png) |

| Post-Game Victory & Achievements |
| :---: |
| ![Victory Achievements Screen](docs/screenshots/victory.png) |

## Bring your own copy

This repository holds **code and documentation only**. It never ships the
game's executables, data, art, sound, music, movies or text. It doesn't ship
anything derived from them either, such as lifted code, disassembly or the
name tables: the tools rebuild those from your own copies. Only the
screenshots above show any of the game's artwork.

| Build | Notes |
| --- | --- |
| Steam, *Star Wars - Galactic Battlegrounds Saga* (app 356500) | `Battlegrounds.exe` and `battlegrounds_x1.exe` v1.1, built with MSVC 6 (PE timestamps `0x3C03FD69` and `0x3CF57142`). Steam wraps both exes in its SteamStub DRM, and the tools need the code underneath. |
| US two-disc retail release, v1.1 | Its base exe has the same timestamp as Steam's. |
| Mac 1.1.1 (Aspyr, 2003) | Where the names come from. The tools read the data forks of the `Galactic Battlegrounds` and `Clone Campaigns` apps. |

Hashes and the differences between the builds are in
[docs/builds.md](docs/builds.md).

## Build it

You need Python 3.10+, a C compiler, SDL2 + SDL2_ttf development packages,
[our pcrecomp fork](https://github.com/CodaLilitari/pcrecomp) (`pef-tools`
branch), and your own unwrapped PC v1.1 executable(s).

### Prerequisites

- **Linux 64-bit (default, recommended):**
  ```sh
  sudo apt install gcc pkgconf libsdl2-dev libsdl2-ttf-dev fonts-liberation
  ```
- **Linux 32-bit (flat `-m32`, optional):**
  ```sh
  sudo dpkg --add-architecture i386 && sudo apt update
  sudo apt install gcc-multilib pkgconf libsdl2-dev:i386 libsdl2-ttf-dev:i386 fonts-liberation
  ```
- **Windows 64-bit (native MSYS2 UCRT64):**
  ```sh
  pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf \
      mingw-w64-ucrt-x86_64-sdl2 mingw-w64-ucrt-x86_64-sdl2-ttf
  ```
  (You can also cross-compile Windows 64-bit binaries from Linux using
  `gcc-mingw-w64-x86-64-posix` and the official SDL2 / SDL2_ttf MinGW
  development archives passed via `--sdl2-prefix` and `--sdl2-ttf-prefix`.)
- **macOS (64-bit, Apple Silicon or Intel):**
  ```sh
  brew install sdl2 sdl2_ttf pkg-config
  ```
  `build_game.py` has a `macos` target, but no Mac build has been made or
  run yet: Linux (32- and 64-bit) and native Windows 11 are the tested
  platforms.

### Clean-room GUI Launcher & Asset/ISO Importer (`ogb-launcher`)

Pre-built clean-room binary archives are published on
[GitHub Releases](https://github.com/CodaLilitari/OpenGalacticBattlegrounds/releases)
(`ogb-launcher-windows-x86_64.zip`, `ogb-launcher-linux-x86_64.tar.gz`, and
`SHA256SUMS.txt`). Public releases ship **only** the clean-room `ogb-launcher`
(`ogb-launcher.exe` on Windows) and the source tools — never pre-lifted game
binaries or game data. The Windows one brings SDL's own builds of SDL and
SDL_ttf, with [their licences](licenses/README.md). The Linux one uses your
system's SDL2 and SDL2_ttf and needs Ubuntu 22.04, Debian 12 or newer.

You can also build or package `ogb-launcher` yourself with zero game files or
`pcrecomp` checkout needed:

```sh
# Build standalone GUI launcher for the current host
python -I tools/build_launcher.py -o build

# Build and package a clean-room release archive (.tar.gz or .zip)
python -I tools/build_launcher.py --package build/ogb-launcher-linux-x86_64.tar.gz -o build
```

Launch `build/bin/<target>/ogb-launcher` (or `ogb-launcher.exe`) to:
- **Select your retail / Steam / GOG install folder** (auto-detects `Game/`, validates `Data/GENIE.DAT`, `Data/genie_x1.dat`, `language*.dll`, `Sound/`, `MUSIC/`, and checks PE timestamps / SteamStub `.bind` DRM).
- **Import from `.iso` or `.bin`+`.cue` disc images**: reads ISO9660/Joliet (2048-byte ISO and 2352-byte Mode-1 / Mode-2 XA BIN/CUE), unpacks the InstallShield sets (`data1.hdr`, `data1.cab`, `data2.cab`, …) on them, asks for the next disc if a set goes on there, stages assets into your user data folder, and remembers Red Book CD-Audio `.cue` sheets for `HLE_CDAUDIO_PATH`. We have only tried this on discs and sets that we made ourselves, not on a retail disc of the game: see [what it reads](docs/builds.md#clean-room-launcher--retail-media-import-ogb-launcher).
- **Build & Play**: invokes `tools/build_game.py` locally against your unwrapped v1.1 exes and launches Base Game or Clone Campaigns with saved display and LAN multiplayer settings.

#### Import destinations and existing files

The GUI and CLI use a fresh user data folder for each import. If the default
`Game` folder already exists, the importer reserves `Game-1`, `Game-2`, and
so on. Selecting an installation never makes it the default output. When
adding supplemental media, the importer reports the staged location and
keeps the existing base installation selected.

```sh
ogb-launcher --inspect "/path/to/Game"
ogb-launcher --import-folder "/path/to/retail" --dest "/path/to/new-copy"
ogb-launcher --import-iso "/path/to/disc.cue"
ogb-launcher --import-iso "/path/to/disc1.iso" --import-iso "/path/to/disc2.iso"
```

An explicit `--dest` must be new or empty. To add another disc later to a
**backed-up working copy**, specify both `--dest` and `--merge` on subsequent
imports. This allows replacement of matching files, including saved games.
Folder imports reject overlapping source and destination roots even with
`--merge`. A failed import leaves the previous profile selected. Individual
files are replaced only after a successful write and close. Files already
copied before a later failure remain in the destination.

Use `--config <file>` to keep a separate launcher profile. Settings are saved
to that file with absolute paths so they work from other directories.

### One-command build

Clone the `pcrecomp` fork beside this repository and install the Python
requirements:

```sh
git clone -b pef-tools https://github.com/CodaLilitari/pcrecomp ../pcrecomp
pip install -r requirements.txt
```

Build the base game (and optionally Clone Campaigns) into `build/` (which git
ignores):

```sh
# Base game only (auto-detects linux64, win64, or macos)
python -I tools/build_game.py --pcrecomp ../pcrecomp \
    --base-exe /path/to/Battlegrounds.exe \
    -o build

# Base + Clone Campaigns with recovered Mac function names
python -I tools/build_game.py --pcrecomp ../pcrecomp \
    --base-exe /path/to/Battlegrounds.exe \
    --cc-exe /path/to/battlegrounds_x1.exe \
    --base-mac "/path/to/Galactic Battlegrounds" \
    --cc-mac "/path/to/Clone Campaigns" \
    -o build

# Cross-compile native Windows x86_64 from Linux (MinGW-w64)
python -I tools/build_game.py --pcrecomp ../pcrecomp \
    --base-exe /path/to/Battlegrounds.exe \
    --target win64 \
    --sdl2-prefix /path/to/SDL2/x86_64-w64-mingw32 \
    --sdl2-ttf-prefix /path/to/SDL2_ttf/x86_64-w64-mingw32 \
    -o build
```

`tools/build_game.py` validates the executables, runs `tools/build_names.py` if
Mac apps were supplied, disassembles and lifts each exe via `tools/lift_game.py`
into `build/<variant>/gen/`, generates the dispatch glue and applies recovered
identifiers via `tools/gen_glue.py`, compiles `win32hle`, `host/swgb_host.c`,
and the lifted C in parallel, and writes the native binaries to
`build/bin/<target>/swgb` (`swgb.exe` on Windows) and `swgb_cc` (`swgb_cc.exe`
for Clone Campaigns). Pass `--base-names`/`--cc-names` (and optional
`--base-fragments`/`--cc-fragments`) to reuse pre-computed name tables,
`--skip-lift` to rebuild quickly after runtime or host changes, `--target
linux32` for a 32-bit flat Linux build, or `--dry-run` to inspect the resolved
build plan without executing it.

## Play it

### Game assets (GUI importer or manual folder)

You can point **`ogb-launcher`** (from
[GitHub Releases](https://github.com/CodaLilitari/OpenGalacticBattlegrounds/releases))
or **`swgb --setup`** directly at your retail / Steam / GOG install folder or
import a retail `.iso` or `.bin`+`.cue` disc image into a writable user folder.

If you prefer to stage your *Star Wars - Galactic Battlegrounds Saga* install
(Steam app 356500) manually, copy it to a writable working directory so saves
and config files stay separate from your Steam folder, keeping the standard
layout intact (replacing the SteamStub-wrapped exes with your unwrapped v1.1
executables):

```text
<game-dir>/
  Battlegrounds.exe        (unwrapped v1.1 PE)
  battlegrounds_x1.exe     (unwrapped Clone Campaigns v1.1 PE, optional)
  language.dll
  language_x1.dll          (Clone Campaigns)
  Data/                    (GENIE.DAT, genie_x1.dat, graphics/interfac/terrain/sounds DRS)
  Sound/
  MUSIC/                   (Track02.ogg for in-game CD-Audio music)
  Campaign/
  Random/
  SaveGame/
  Scenario/
  AI/
  History/
```

Run the built binary directly — double-clicking `swgb` / `swgb.exe` (or `swgb_cc` / `swgb_cc.exe`) with no arguments opens the saved install or the built-in **GUI Asset & ISO Setup** dialog to pick your retail folder or `.iso` / `.bin`+`.cue`. You can also launch from `<game-dir>` on the CLI (on Windows, keep `SDL2.dll` and `SDL2_ttf.dll` beside `swgb.exe` / `swgb_cc.exe`, which `tools/build_game.py` stages automatically when `--sdl2-prefix` / `--sdl2-ttf-prefix` are passed):

```sh
cd /path/to/writable-swgb-copy
/path/to/OpenGalacticBattlegrounds/build/bin/linux64/swgb ./Battlegrounds.exe
```

Useful `swgb` / `swgb_cc` host options (`host/swgb_host.c`):

- `--setup`: open the built-in GUI retail folder / ISO picker before launching.
- `--game-dir <dir>`: launch using the specified `Game/` directory.
- `--fullscreen`: start fullscreen (default is windowed).
- `--no-confine`: disable mouse confinement in windowed mode.
- `--cursor <auto|game|system>`: cursor display policy (default `auto`).
- `--reg <file>`: persist the emulated Win32 registry to a file.
- `--cdrom <label>`: override the virtual `D:` CD-ROM volume label (defaults to
  `SWGB_PLAY` for both base and Clone Campaigns).
- `--headless --script <file> --frames-dir <dir>`: deterministic headless
  scripted input and PPM frame capture for testing.
- `--agent` enables live headless control over a local pipe. The optional
  [MCP server](docs/agent.md) starts either edition, reads game state,
  returns PNG frames and sends mouse and keyboard actions to that game.
  Rebuild your game host before using it.

### Controls and window hotkeys (`win32hle`)

- Standard mouse and keyboard controls match the original PC release (`H`
  centers on your Command Center, `F4` toggles scores, `F10` opens the game
  menu).
- `F11` (or `Option+Return` on macOS) / `--fullscreen`: toggle fullscreen /
  windowed mode (`win32hle` handles `F11` at the host layer).
- `F12`: cycle display scaling mode (`sharp`, `smooth`, `crt`, `nearest`, `integer`).
- `Ctrl+Super` (Linux), `Ctrl+Win` (Windows), `Ctrl+Cmd` (macOS): release the
  confined mouse pointer from the game window (click inside the window to
  recapture).

### Audio and music

Sound effects play through `win32hle`'s DirectSound mixer on SDL2 audio, and
music streams from `MUSIC/Track02.ogg` (or `.wav` / BIN+CUE via optional
`HLE_CDAUDIO_PATH=<dir-or-cue>`) through a clean-room built-in Ogg Vorbis I
decoder and MCI CD-Audio layer with zero extra runtime dependencies. The
in-game Options sliders control the Sound and Music buses live through the
WinMM mixer. Intro AVI movies are skipped cleanly so the game goes straight to
the main menu.

### Clone Campaigns

Run `swgb_cc` (`swgb_cc.exe` on Windows) with `battlegrounds_x1.exe` in the
same data directory:

```sh
cd /path/to/writable-swgb-copy
/path/to/OpenGalacticBattlegrounds/build/bin/linux64/swgb_cc ./battlegrounds_x1.exe
```

The host mounts the game folder as virtual CD `D:` (`SWGB_PLAY`), sets the
Clone Campaigns window title, and loads `language_x1.dll`, `Data/genie_x1.dat`,
and `MUSIC/` (Steam's `win32.dll` CD-audio import wrapper is served directly by
`win32hle`; see [docs/builds.md](docs/builds.md)).

### Multiplayer (TCP/IP LAN)

`win32hle` implements a real TCP/IP DirectPlay 4 service provider (`dplayx.c`,
default TCP/UDP port `47700`):

1. **Host player:** launch `swgb ./Battlegrounds.exe` (or `swgb_cc`), open
   **Multiplayer -> Internet TCP/IP Connection for DirectPlay -> Create**,
   configure the match, and wait in the lobby. Override the port with
   `PCRECOMP_DPLAY_PORT=<port>` if needed.
2. **Joining player:** on the same LAN, UDP broadcast discovery finds the host
   automatically; across subnets or on loopback (two instances on one machine),
   point the client at the host before launching:
   ```sh
   PCRECOMP_DPLAY_HOST=192.168.1.10 ./swgb ./Battlegrounds.exe
   # or with a custom port / multiple targets:
   PCRECOMP_DPLAY_HOST=127.0.0.1:47700 ./swgb ./Battlegrounds.exe
   ```
   Open **Multiplayer -> Internet TCP/IP Connection for DirectPlay -> Join**,
   select the hosted game, click **I'm Ready**, and launch. Set `HLE_DPTRACE=1`
   to log DirectPlay network traffic to stderr when debugging.

## Recovering the names

If you only want the recovered symbol tables and JSON without building a binary,
run `tools/build_names.py` directly. The Mac side (the PEF reader, traceback
names and the Mac-to-PC matcher) lives in our pcrecomp fork under `tools/pef`,
on the `pef-tools` branch.

```sh
python -I tools/build_names.py --pcrecomp ../pcrecomp \
    --base-exe Battlegrounds.exe --cc-exe battlegrounds_x1.exe \
    --base-mac "Galactic Battlegrounds" --cc-mac "Clone Campaigns" \
    -o build/names
```

It writes `build/names/pc_names_Battlegrounds.tsv` and
`pc_names_battlegrounds_x1.tsv`, the pairing between the two exes, and
`names_<label>.json` (plus `merged_<label>.json`, C-safe identifiers from the
fork's `merge_names.py`) for a lift. `build/` is ignored by git, so keep the
output there. An optional `--hand-fixes` file applies hand-checked fixes at
the end.

| Tool | What it does |
| --- | --- |
| `tools/build_game.py` | One-command build driver: names (optional), lift, glue, parallel compile and link for Linux, Windows and macOS. |
| `tools/lift_game.py` | Path-free lift driver wrapping `disasm32.py` and `drive32.lift_image`. |
| `tools/gen_glue.py` | Generates `recomp_funcs.h` and `recomp_dispatch.c`, drops conflicting fragment names, and applies recovered identifiers. |
| `tools/build_launcher.py` | Builds and packages the clean-room standalone GUI launcher & retail folder/ISO importer (`ogb-launcher`). |
| `host/ogb_launcher.c` | Standalone clean-room GUI Launcher, Retail Folder / ISO / BIN+CUE / InstallShield CAB Importer, and local builder. |
| `host/ogb_cab.c` | Reads InstallShield sets. The layout was learned from [unshield](https://github.com/twogood/unshield) (MIT); the code is ours. |
| `host/swgb_host.c` | Playable SDL2 windowed/fullscreen host with built-in first-run GUI asset/ISO picker and deterministic scripted-input mode. |
| `tools/ogb_mcp.py` | Local MCP server for live observation and input through `host/ogb_agent.h`. |
| `tools/pack_extension.py` | Packs that server as an extension for Claude Desktop. |
| `tools/build_names.py` | Runs the whole name-recovery pipeline and checks the inputs first. |
| `tools/pc_pair.py` | Pairs two PC builds' functions (address-masked instruction hashes, link order, call graph, gaps) and compares and carries their names. |
| `tools/merge_pc_names.py` | Writes one name table per exe, with confidence and evidence. |
| `tools/vtables.py` | Names virtual methods by aligning Mac and PC vtables slot by slot. |
| `tools/aitables.py` | Names the AI script's actions and facts from their registration calls. |
| `tools/seeds.py` | Feeds the best names back into the matcher as seeds, and collects its new names. |
| `tools/merge_add.py` | Folds one pass's names into both tables, carries them across, applies corrections. |
| `tools/clean_library.py` | Drops names in the PC's library code and names the import thunks. |
| `tools/retcheck.py` | Tests every name it can against how its function returns. |
| `tools/fixups.py` | Corrects a table with the return check; lists the catalog fragments for the lift. |
| `tools/apply_hand.py` | Applies a hand-check fix file to both tables. |
| `tools/compare_names.py` | Compares the name sets of two Mac builds. |
| `tools/peinfo.py` | PE headers, section entropy and hashes. |

Run the synthetic suite with `python -I -m pytest tests`. SDL tests use a
dummy driver and simulated events. No installed game or desktop is required.
For cross-built testing, `OGB_TEST_BIN_DIR` can point at the native test
binaries `ogb-launcher`, `test_host_assets` and `driver` (with `.exe` on
Windows). Build the driver from `tests/test_gui_driver.c` and the launcher's
sources other than `ogb_launcher.c` and `ogb_dialog.c`. It supplies its own
test picker and includes the launcher entry point. Where `unshield` is
installed, the InstallShield tests compare our results with its.

## What we know so far

| | |
| --- | --- |
| Engine | Ensemble Studios' Genie engine, as in Age of Empires II: The Conquerors. 7,877 of the 8,359 function names in SWGB's Mac build also appear in the Mac Age of Empires II Gold Edition. |
| PC compiler | MSVC 6, for both exes |
| Mac build | PEF (classic Mac OS PowerPC), CodeWarrior Pro 8, version 1.1.1 (September 2003) |
| Data | 21 of the 24 data files are identical between Steam and the Mac release. The Mac base game ships a Clone Campaigns-era `GENIE.DAT`. |

## Credits and license

OpenGalacticBattlegrounds is developed by Andrei Kiralv with AI collaborators, credited by name
in [NOTICE](NOTICE). It's licensed under the
[Apache License 2.0](LICENSE) with the
[OpenGalacticBattlegrounds AI Attribution Addendum](LICENSE-ADDENDUM.md), which asks anyone
redistributing it to keep those credits.

Star Wars: Galactic Battlegrounds was developed and published by LucasArts. This
project is not affiliated with or endorsed by Lucasfilm, LucasArts, Disney,
Ensemble Studios, Microsoft, Aspyr or Westlake Interactive. All trademarks
belong to their respective owners.
