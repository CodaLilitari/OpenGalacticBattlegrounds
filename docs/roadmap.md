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
      headless to the main menu under pcrecomp's own Win32 layer on Linux.
      The generated C uses the names from Goal 1. Done 15 Dec 2026: the
      lift is clean (9,736 functions, no errors), and a headless run
      against our own Steam data draws the main menu at 800x600 and keeps
      running. What it needed from the fork's Win32 layer - a local
      DirectPlay session, a served file version for its DLLs, and a handful
      of single calls - is on the fork's pef-tools branch. The first menu
      frame showed the art without its text: the layer drew GDI text only at
      16 and 32 bits. Fixed on pef-tools (1fa1e6d), with selftests;
      not yet seen in a rerun of the lift. Past the menu (input, starting a game) is still to come.

## Later

- Clone Campaigns' exe through the same lift.
- Replace lifted code with readable C, subsystem by subsystem, checked
  against the original's behaviour.
- A 64-bit host of our own.
