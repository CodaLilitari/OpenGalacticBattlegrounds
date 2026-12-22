# Roadmap

## North star

OpenGalacticBattlegrounds is our own recompilation of Star Wars: Galactic Battlegrounds and
Clone Campaigns. It starts on our [pcrecomp fork](https://github.com/CodaLilitari/pcrecomp),
which runs natively on both 64-bit (`linux64`, `win64`) and 32-bit (`linux32`)
hosts, but it isn't tied to it: the longer-term aim is our own lifter and a
standalone 64-bit host independent of `win32hle`. Lifted code then gets
replaced, piece by piece, with readable C under the game's own names, as
OpenJKDF2 did for Jedi Knight.

## Goal 1: a PC symbol map from the Mac names

Inputs: the PC v1.1 exes (base and Clone Campaigns) and the Mac 1.1.1 apps,
whose CodeWarrior traceback tables name 8,359 and 8,281 functions.

- [x] **M1. PC catalog.** Function starts and extents, string and data
      references, import calls and the call graph for both exes (pcrecomp's
      disasm32: 7,393 and 7,422 functions).
- [x] **M2. Mac catalog.** PEF relocations interpreted, the TOC resolved, then
      each function's string references, calls and imports collected.
- [x] **M3. Anchors.** Functions that share a string used nowhere else are
      paired.
- [x] **M4. Spread the matches.** Call graph and source order, then pairing
      the two PC exes and carrying names between them, with a confidence and
      its evidence for every name; vtables, the AI script's registration
      tables, and call-graph rounds seeded with the names so far, until a
      round adds under 1%. (The Mac build's DirectX stand-ins turned out to
      have nothing to pair with: the PC calls DirectX through COM vtables.)
- [ ] **M5. Outputs.** PC symbol tables (address, name, signature,
      confidence, evidence), a Ghidra script that applies them, and JSON the
      lift can read. The tables and JSON are made locally by
      `tools/build_names.py`, which now runs the later passes too (vtables,
      AI tables, seeded rounds, library cleanup, return-check fixes, and an
      optional hand-fix file) and reproduces the measured tables. Still to
      come: the Ghidra script, once it has been run.
- [x] **M6. Checks.** A return-convention check over every testable name
      and a hand check of 50 random names: about 1 name in 75 was wrong
      before the fixes they led to (see `name-recovery.md`).

## Goal 2: a first lift

- [x] Lift `Battlegrounds.exe` with the pcrecomp fork, build it, and run it
      to the main menu under pcrecomp's `win32hle` layer. The generated C uses
      the names from Goal 1 (9,736 functions, 0 errors).
      - Verified 800x600x8 main menu **with legible button text** (8-bit GDI
        palette text + `DrawTextA`/`DrawTextExA`, `pef-tools` `1fa1e6d`) on
        Linux 32-bit, Linux 64-bit (`HLE_BASED=1`, `RECOMP_MEM_BASE`), and
        native Windows 64-bit (MinGW-w64, native `%WINDIR%/Fonts`).
      - All 24 `win32hle` selftests pass on Linux 32-bit, Linux 64-bit, and
        Windows 64-bit, backed by GitHub Actions CI in both repositories.
      - One-command build driver (`tools/build_game.py`) automates names
        (optional), lifting, glue generation, and parallel native compilation.

## Goal 3: playable base game and Clone Campaigns

- [x] **Menus and input.** Interactive SDL2 windowed/fullscreen host
      (`host/swgb_host.c`), mouse hover/click/double-click, keyboard input and
      Win32 Edit control rendering, virtual CD-ROM (`SWGB_PLAY`), and CP1252
      text verified across every menu screen on Linux and Windows.
- [x] **In-game rendering and simulation.**
      - [x] Random-map skirmish rendering (`THIS_COD` blitters, terrain, units,
            buildings, fog-of-war, HUD, and clickable minimap), the game's own
            mouse pointer, mouse/keyboard unit commands, chat, the original's
            game speed, mid-match `.gax` Save/Load round-trip, Campaign
            briefings and missions, and Scenario Editor (paint, place, save
            `.scx`, playtest).
      - [x] Full single-player skirmish against the AI played through
            end-of-game Victory/Defeat and the post-game Achievements summary
            screen, returning cleanly to the Main Menu.
- [x] **Audio and music.** DirectSound SFX with resampling and bus gains,
      clean-room pure-C Ogg Vorbis I streaming decoder and MCI CD-Audio
      (`MUSIC/TrackNN.ogg`, `.wav`, BIN/CUE), live WinMM Options volume
      sliders, and clean AVI intro skipping.
- [x] **Clone Campaigns.** `battlegrounds_x1.exe` lifted (9,766 functions, 0
      errors), built via `tools/build_game.py --cc-exe` (`swgb_cc` /
      `swgb_cc.exe`), and verified across menus, Republic & Confederacy
      skirmishes, Episode II campaigns, Scenario Editor, and native Windows 64-bit
      boot.
- [x] **Multiplayer.** Portable TCP/IP LAN DirectPlay 4 service provider
      (`dplayx.c`) with UDP discovery, `PCRECOMP_DPLAY_HOST`/`PCRECOMP_DPLAY_PORT`,
      lobby chat, and synced 2-player LAN gameplay verified between two
      instances.
- [x] **Live play for AIs.** A local MCP server (`tools/ogb_mcp.py`) starts
      either game without a window, returns its screen and sends it mouse and
      keyboard input ([guide](agent.md)). Tried in menus, a skirmish and LAN
      matches in both editions. `tools/pack_extension.py` packs it for Claude
      Desktop.
- [x] **Lifter and runtime robustness.** Protected-mode `fnstenv`/`fldenv`,
      general shared-epilogue unwinding, `.rdata` vtable protection in
      `disasm32.py`, coroutine stack save/restore for `>64 KB` streaming
      `GENIE.DAT` reads, portable guest SEH in `win32hle` (`seh.c`), clean
      error-exit handling, and path-free `tools/lift_game.py` and
      `tools/gen_glue.py` with synthetic tests.
- [x] **Build, packaging, CI and docs.** One-command `tools/build_game.py`
      producing `swgb` and `swgb_cc` for `linux64`, `linux32` and `win64`, all
      six built and run (a `macos` target exists but has not been built or
      run), published clean-room `ogb-launcher` binary release (`v0.1.2`:
      `ogb-launcher-windows-x86_64.zip`, `ogb-launcher-linux-x86_64.tar.gz`,
      `SHA256SUMS.txt`) + built-in first-run retail folder / ISO / BIN+CUE /
      InstallShield CAB asset picker in `swgb_host`, 24/24 `win32hle` selftests
      and synthetic regression tests across Linux and Windows, GitHub Actions CI & release
      workflows, and up-to-date Build/Play docs with screenshots.

## Known gaps

- Typing in the game assumes a US keyboard. On other keyboards, names and chat
  get the letters that a US keyboard has in those places, and accented letters
  can't be typed. Names that already have them work.
- `F11` switches our window to full screen, so it can't show the game's clock
  as in the original.
- On Windows the launcher also opens a text window with its log. Closing that
  window closes the launcher and the game.

## Later

- Replace lifted code with readable C, subsystem by subsystem, checked
  against the original's behaviour.
- A standalone 64-bit host independent of `win32hle`.
