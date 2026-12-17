# Working on OpenGalacticBattlegrounds

Notes for anyone, human or AI, who works in this repository.

## Never commit the game

- No game files: executables, DLLs, data (`.dat`, `.drs`), art, sound, music,
  movies or text, and no disc or archive images.
- Nothing derived from them either: lifted C, disassembly listings, Ghidra or
  IDA databases, extracted function bytes, or the name tables the tools write.
  Tool output goes in `build/`, which git ignores.
- Documentation may hold addresses, counts, hashes, class and function names,
  and a few instructions of illustration. It never holds bulk disassembly or
  decompiled code. Screenshots of our own running port or launcher belong only
  in `docs/screenshots/` (reviewed by eye; never raw ripped game assets).
- Tests run on synthetic data that we wrote ourselves, so they pass without a
  copy of the game.

## Credits

`NOTICE` credits the project's AI collaborators by name, and the
[addendum](LICENSE-ADDENDUM.md) keeps those credits in every copy. If you
contribute substantial work, add a credit line with Andrei's OK.

## Other projects

Other people's code is read and learned from, not copied, unless its license
allows it and the copy keeps their notices. Contact with other projects
(issues, pull requests, messages) goes through Andrei.

## Checks

```sh
python -I -m pytest tests
python ../pcrecomp/tools/audit_repo.py .
```
