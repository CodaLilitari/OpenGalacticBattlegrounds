# OpenGalacticBattlegrounds

Our own recompilation of **Star Wars: Galactic Battlegrounds** (LucasArts, 2001)
and its expansion **Clone Campaigns** (2002). The aim is to run them natively on
modern PCs, then replace the lifted code piece by piece with readable C under
the game's own function names, in the spirit of
[OpenJKDF2](https://github.com/shinyquagsire23/OpenJKDF2).

## Project status

Active bring-up. Both executables lift and `Battlegrounds.exe` boots to its main
menu with text on Linux (32-bit and 64-bit) and native Windows (64-bit);
interactive menu navigation, skirmish gameplay, audio/music, Clone Campaigns
runtime verification, and networked multiplayer are in progress.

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
- **First lift and cross-platform bring-up (Goal 2, done).** `Battlegrounds.exe`
  lifted with [our pcrecomp fork](https://github.com/CodaLilitari/pcrecomp)
  (9,736 functions, 0 errors, using the recovered names) boots to its 800x600x8
  main menu with legible GDI button text on **Linux 32-bit**, **Linux 64-bit
  (`HLE_BASED=1`)**, and **native Windows 64-bit (MinGW-w64)**. All 21
  `win32hle` selftests pass across Linux 32-bit, Linux 64-bit, and Windows
  64-bit, and CI runs both repositories' synthetic checks automatically.
  Interactive input and gameplay past the main menu are next.

The full plan is in [docs/roadmap.md](docs/roadmap.md).

## Bring your own copy

This repository holds **code and documentation only**. It never ships the
game's executables, data, art, sound, music, movies or text. It doesn't ship
anything derived from them either, such as lifted code, disassembly or the
name tables: the tools rebuild those from your own copies.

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
- **Windows 64-bit (native MSYS2 MinGW64):**
  ```sh
  pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-pkgconf \
      mingw-w64-x86_64-SDL2 mingw-w64-x86_64-SDL2_ttf
  ```
  (You can also cross-compile Windows 64-bit binaries from Linux using
  `gcc-mingw-w64-x86-64-posix` and the official SDL2 / SDL2_ttf MinGW
  development archives passed via `--sdl2-prefix` and `--sdl2-ttf-prefix`.)
- **macOS (64-bit, Apple Silicon or Intel):**
  ```sh
  brew install sdl2 sdl2_ttf pkg-config
  ```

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
Mac apps were supplied, disassembles and lifts each exe into
`build/<variant>/gen/`, generates the dispatch glue, compiles `win32hle` and the
lifted C in parallel, and writes the native binaries to
`build/bin/<target>/swgb` (`swgb.exe` on Windows) and `swgb_cc` (`swgb_cc.exe`
for Clone Campaigns). Pass `--host <path>` to compile a custom host C entry
point (defaults to `host/swgb_host.c`), `--skip-lift` to rebuild quickly after
runtime or host changes, `--target linux32` for a 32-bit flat Linux build, or
`--dry-run` to inspect the resolved build plan without executing it.

## Play it

> **Current status:** Today's verified milestone is booting `Battlegrounds.exe`
> to the 800x600 main menu with text on Linux (32-bit and 64-bit) and native
> Windows (64-bit). Interactive menus, in-game skirmishes, audio/music, Clone
> Campaigns runtime verification, and networked multiplayer are actively in
> progress — see [docs/roadmap.md](docs/roadmap.md).

### Steam data layout

Copy your *Star Wars - Galactic Battlegrounds Saga* install (Steam app 356500)
to a writable working directory so saves and config files stay separate from
your Steam folder. Keep the standard layout intact:

```text
<game-dir>/
  Battlegrounds.exe        (unwrapped v1.1 PE)
  battlegrounds_x1.exe     (unwrapped Clone Campaigns v1.1 PE, optional)
  language.dll
  language_x1.dll          (Clone Campaigns)
  Data/                    (GENIE.DAT, genie_x1.dat, graphics/interfac/terrain/sounds DRS)
  Sound/
  MUSIC/
  Campaign/
  Random/
  SaveGame/
  Scenario/
  AI/
  History/
```

Run the built binary from `<game-dir>` (on Windows, keep `SDL2.dll` and
`SDL2_ttf.dll` beside `swgb.exe`, which `tools/build_game.py` stages
automatically when `--sdl2-prefix` / `--sdl2-ttf-prefix` are passed):

```sh
cd /path/to/writable-swgb-copy
/path/to/OpenGalacticBattlegrounds/build/bin/linux64/swgb ./Battlegrounds.exe
```

### Controls and window hotkeys (`win32hle`)

- Standard mouse and keyboard controls match the original PC release.
- `F11`: toggle fullscreen / windowed mode.
- `F12`: cycle display scaling mode (`sharp`, `smooth`, `crt`, `nearest`, `integer`).
- `Ctrl+Super` (Linux), `Ctrl+Win` (Windows), `Ctrl+Cmd` (macOS): release the
  confined mouse pointer from the game window (click inside the window to
  recapture).

### Clone Campaigns

Clone Campaigns uses `battlegrounds_x1.exe` (`swgb_cc` / `swgb_cc.exe`) against
the same data directory (`Data/genie_x1.dat`, `language_x1.dll`, `MUSIC/`). See
[docs/builds.md](docs/builds.md) for the Steam `win32.dll` music import note.

### Multiplayer

`win32hle`'s DirectPlay implementation (`dplayx.c`) currently serves a local
DirectPlay 4 session so startup version checks and menus succeed. Real TCP/IP
LAN hosting and joining between instances is on the roadmap
([docs/roadmap.md](docs/roadmap.md)).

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

Tests use synthetic data only: `python -I -m pytest tests`.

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
