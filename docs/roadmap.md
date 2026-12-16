# Roadmap

## North star

OpenGalacticBattlegrounds is our own recompilation of Star Wars: Galactic Battlegrounds and
Clone Campaigns. It starts on our [pcrecomp fork](https://github.com/CodaLilitari/pcrecomp),
a 32-bit host, but it isn't tied to it: the longer-term aim is our own lifter on
a 64-bit host. Lifted code then gets replaced, piece by piece, with readable C
under the game's own names, as OpenJKDF2 did for Jedi Knight.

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
      - All 21 `win32hle` selftests pass on Linux 32-bit, Linux 64-bit, and
        Windows 64-bit, backed by GitHub Actions CI in both repositories.
      - One-command build driver (`tools/build_game.py`) automates names
        (optional), lifting, glue generation, and parallel native compilation.

## Goal 3: playable base game and Clone Campaigns

- [ ] **Menus and input.** Interactive windowed host with SDL mouse and keyboard
      driving every menu screen cleanly on Linux and Windows.
- [ ] **In-game rendering and simulation.** Start a random-map skirmish, render
      terrain, units, buildings and HUD through the `THIS_COD` blitters, and
      play a complete match to victory or defeat.
- [ ] **Audio and music.** DirectSound effects and Steam `MUSIC/` playback, with
      clean skipping or playback of intro movies.
- [ ] **Clone Campaigns.** Lift `battlegrounds_x1.exe` with its recovered names
      and verify menus and skirmish gameplay.
- [ ] **Multiplayer.** Real TCP/IP service provider in `win32hle`'s DirectPlay
      layer to host and join LAN games between instances.
- [ ] **Lifter and runtime robustness.** General shared-epilogue unwinding,
      `fnstenv`/`fldenv`, guest SEH in `win32hle`, clean exit path, and
      path-free lift/glue tools in this repository.

## Later

- Replace lifted code with readable C, subsystem by subsystem, checked
  against the original's behaviour.
- A standalone 64-bit host independent of `win32hle`.
