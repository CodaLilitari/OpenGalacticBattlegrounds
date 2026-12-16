# OpenGalacticBattlegrounds

Our own recompilation of **Star Wars: Galactic Battlegrounds** (LucasArts, 2001)
and its expansion **Clone Campaigns** (2002). The aim is to run them natively on
modern PCs, then replace the lifted code piece by piece with readable C under
the game's own function names, in the spirit of
[OpenJKDF2](https://github.com/shinyquagsire23/OpenJKDF2).

## Project status

Early. There's no playable build yet.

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
- **First lift (Goal 2, done).** `Battlegrounds.exe` lifted with
  [our pcrecomp fork](https://github.com/CodaLilitari/pcrecomp) runs headless
  on Linux to its main menu, with the recovered names in the generated C.
  The Win32-layer pieces that took (a local DirectPlay, a served file
  version, a few single calls, and GDI text on 8-bit surfaces, which the
  menu's labels need) are on the fork's `pef-tools` branch. Past the menu
  is next.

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

## Recovering the names

The Mac side (the PEF reader, traceback names and the Mac-to-PC matcher) lives
in our pcrecomp fork under `tools/pef`, on the `pef-tools` branch. This
repository adds the PC pairing, the merged tables and a script that runs the
whole thing.

```sh
git clone -b pef-tools https://github.com/CodaLilitari/pcrecomp ../pcrecomp
pip install -r requirements.txt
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
| `tools/build_names.py` | Runs the whole pipeline and checks the inputs first. |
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
