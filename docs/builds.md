# Builds

## PC: Steam, *Star Wars - Galactic Battlegrounds Saga*

Steam app 356500, build 1834920.

| | `Battlegrounds.exe` | `battlegrounds_x1.exe` (Clone Campaigns) |
| --- | --- | --- |
| Size | 3,208,720 | 3,216,912 |
| PE timestamp | `0x3C03FD69` (27 Nov 2001), FileVersion 1.10 | `0x3CF57142` (30 May 2002), FileVersion 1.1 |
| Compiler | MSVC 6 | MSVC 6 |
| SHA-256 | `6d500750133aadbab20bb12d6279aa9abbdf3c7b0592b7fc1189b72c88e9899a` | `bbc13b1fa05cafe824ab023e5ab4409c01ced576a071eb0e4eb93da4be748e28` |

- Both exes are wrapped in Valve's SteamStub DRM (variant 3.0). A `.bind`
  section holds the entry point, and `.text` is encrypted: entropy 8.0, with no
  readable code or strings. Without the wrapper the exes are 2,805,760 and
  2,813,952 bytes, the code reads as normal x86 (entropy 6.5), and the PE
  timestamps are unchanged.
- The base exe's timestamp is the one the US two-disc retail release's v1.1 exe
  carries, so the code under the wrapper is that build at the same addresses.
  Its `THIS_COD` section starts with the sprite blitters' jump tables at
  `0x0064C300`.
- Steam edited the Clone Campaigns exe's import table to load `WIN32.dll`
  instead of `WINMM.dll`. That `win32.dll` is a CD-audio replacement that plays
  the `MUSIC` folder's Ogg files.
- Steam also installs a compatibility shim database and DirectDraw
  compatibility keys, and turns on DirectPlay on Windows 10.

## Mac: version 1.1.1 (Aspyr, 2003)

Ported by Westlake Interactive, built with CodeWarrior Pro 8 as PEF (classic Mac
OS PowerPC) apps. The version history dates 1.1.1 to September 2003.

| App (data fork) | Size | SHA-256 | Named functions |
| --- | ---: | --- | ---: |
| `Galactic Battlegrounds` | 3,847,900 | `08971425641b4cca892acfae03a6e1ae47f90592a10755f1b56b34d36b23b3e4` | 8,359 |
| `Clone Campaigns` | 3,863,075 | `1d320d43a6fc99fffb6c5257d23c85cf1d09f24d0a0f2e99a0e2d067cd369d14` | 8,281 |

## Data: Steam against the Mac release

- 21 of the 24 data files are byte-identical, including every graphics, sound,
  interface and terrain DRS.
- `GENIE.DAT` differs a lot. Both are format `VER 5.9`, but Steam's
  decompresses to 4,236,072 bytes with 7 civilizations (Gaia plus the original
  six), while the Mac base game's decompresses to 6,528,681 bytes with 9: a
  Clone Campaigns-era data set. For the base game's original behaviour,
  Steam's file is the reference.
- `genie_x1.dat` is nearly the same: 6,825,674 against 6,825,729 bytes
  decompressed, both with 9 civilizations.
- `gamedata_x1.drs` differs in one entry, 54229: the random-map picker script,
  where the Mac version lowers some `percent_chance` values from 5 to 4.
- SWGB's DRS archives use a 60-byte copyright header and the type `swbg`.
- The Mac release keeps its text in resource files (`Language`, `Language_2`,
  `Language_3`). Steam uses `language.dll` and `language_x1.dll`.

Hashes of the Steam data files that differ:

```
2a2b21ab1ae860f0385d6115b29f34fa0338df92d7ebe3fab71780311754a2d9  Data/GENIE.DAT
9d2917c6c67e9df7af656459486f8e102406ad4a7299e7d0a85daac75c9c4b7d  Data/genie_x1.dat
7b34f1cf872b35d0b0c921a066eebafb5b5def99021567ab25da5d87f1ea1fd6  Data/gamedata_x1.drs
```

## Native build targets (`tools/build_game.py`)

| Target | Host ABI | Guest memory model | Status |
| --- | --- | --- | --- |
| `linux64` (default on 64-bit Linux) | x86-64 / arm64 ELF | 64-bit based (`RECOMP_MEM_BASE=0x100000000000ull`) | Verified: 24/24 `win32hle` selftests, one-command `swgb` and `swgb_cc` builds verified end-to-end |
| `linux32` | i386 ELF (`-m32 -no-pie`) | 32-bit flat (`HLE_FLAT`) | Verified: 24/24 `win32hle` selftests, one-command `swgb` and `swgb_cc` builds verified end-to-end |
| `win64` | x86-64 PE32+ (MinGW-w64 / MSYS2 UCRT64) | 64-bit based (`RECOMP_MEM_BASE=0x100000000000ull`, 8 MB stack) | Verified: 24/24 `win32hle` selftests on Windows 11, one-command `swgb.exe` and `swgb_cc.exe` boot cleanly on Windows 11 with Arial text |
| `macos` | arm64 / x86-64 Mach-O | 64-bit based (`RECOMP_MEM_BASE=0x100000000000ull`) | Target exists in `tools/build_game.py` and `win32hle` (`HLE_BASED=1`), but no macOS build has been made or run yet; Linux (32/64-bit) and native Windows 11 x86_64 are the verified platforms |

Notes:

- **Why 64-bit based mode on Windows (`win64`) instead of 32-bit flat (`i686`):**
  on 64-bit Windows (WOW64), 32-bit processes frequently have address space
  reserved around `0x00400000` even with a relocated host image base, causing
  guest PE mapping at `0x00400000` to collide. In 64-bit based mode,
  `win32hle` reserves a clean 4 GB guest address window at `0x100000000000` via
  `VirtualAlloc` with zero WOW64 collision.
- **8 MB Windows stack (`-Wl,--stack,8388608`):** unoptimized (`-O0`) lifted C
  frames exceed Windows' 2 MB default stack during `GENIE.DAT` loading;
  `tools/build_game.py` sets an 8 MB stack automatically on `win64`.

## Game speed

At Normal speed the original's clock runs 1.5 times as fast as real time: 90
seconds on the game's clock (F11) took 60.2 real seconds with the original base
game under Wine. Ours takes 60, in both games. That was measured on Linux,
headless and in a window at 60 frames a second, with the plain view and with a
building selected and the scores shown.

## Clean-room launcher & retail media import (`ogb-launcher`)

`tools/build_launcher.py` compiles and packages the standalone clean-room GUI
launcher (`ogb-launcher` / `ogb-launcher.exe`, released on GitHub Releases as
`ogb-launcher-windows-x86_64.zip` and `ogb-launcher-linux-x86_64.tar.gz`) with
zero game data or `pcrecomp` dependency. Both `ogb-launcher` and the built-in
`swgb --setup` picker support:

- **Retail, Steam, and GOG install folders**: case-insensitive scan (auto-descending
  into `Game/`), PE32 header/timestamp verification (`0x3C03FD69` / `0x3CF57142`),
  and SteamStub `.bind` wrapper detection.
- **Retail disc images (`.iso` and `.bin`+`.cue`)**: pure-C ISO9660 + Joliet
  reader supporting 2048-byte `.iso` and raw 2352-byte Mode-1 / Mode-2 XA
  `.bin`+`.cue`, preserving Red Book CD-Audio `.cue` sheets in config for
  `HLE_CDAUDIO_PATH`.
- **InstallShield sets (`data1.hdr`, `data1.cab`, `data2.cab`, …)** of versions
  5 to 16, in plain C without zlib: stored and compressed files, the oldest
  sets' compression without lengths, scrambled files, files split over
  cabinets, links to repeated files, and sets whose header is in `data1.cab`.
  A set can go on on the next disc. Everything is looked up before the first
  file is written, so a missing or short cabinet is named and leaves nothing
  behind. From version 6 on every file is checked against its MD5 sum. Version
  5 has no sum to rely on, so damage to such a disc can go unnoticed.

We have no retail disc of the game, so nobody has tried one. The tests make
their own discs and a set of every layout above, and compare our results with
`unshield`'s. Of 7,000 sets that we damaged at random, none crashed the
importer, and it never disagreed with `unshield` on a set that both accepted.

On Windows 10 version 1903 and later, the launcher and the game can use
folders with letters of any language (`host/ogb.rc`).

To publish a version, write its text in `docs/releases/<version>.md` on `main`.
Then push the version's tag, or start the Release workflow from the
repository's Actions page. It runs all tests before it publishes anything.
