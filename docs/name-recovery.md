# Recovering function names from the Mac builds

## Why the Mac builds have names

The PC exes were built with MSVC 6 and carry no symbols. The Mac version
(1.1.1, 2003) was built with CodeWarrior, which leaves a traceback table after
nearly every function. With CodeWarrior's default settings, that table holds
the function's mangled C++ name. So the Mac apps are named builds of the same
engine:

| Mac app | named functions | classes |
| --- | ---: | ---: |
| Galactic Battlegrounds 1.1.1 | 8,359 | 366 |
| Clone Campaigns 1.1.1 | 8,281 | 361 |

The names cover the whole engine: the `RGE_*` core, the `TRIBE_*` game layer,
the AI modules (`Tribe*AIModule`), the UI panels (`TPanel` and its
subclasses), and Westlake's stand-ins for Win32 and DirectX
(`IDirectDraw_Mac`, `IDirectDrawSurface_Mac`, `IDirectSound*_Mac`,
`IDirectPlay4_Mac`, `HDC_Mac`, `HWND_Mac` and more).

## Mac to PC

The two builds share no bytes: different compiler, different CPU. What they
share is the program's shape. pcrecomp's `tools/pef/match.py` (branch
`pef-tools`) pairs functions in four steps:

1. **Anchors.** A string used by exactly one function on each side pairs those
   two functions.
2. **Call graph.** From every pair, callees and callers that are one-to-one on
   both sides pair up.
3. **Source order.** Both builds emit a source file's functions in order, so a
   pair whose position disagrees with its neighbours' is dropped.
4. **Gap fill.** Between two trusted neighbours, equal numbers of unmatched
   functions on both sides pair in order, if their sizes are plausible.

Things that weren't obvious:

- The Mac code reaches data through a table of contents in `r2`, so string
  references come from the loader's relocations, not from the code itself.
- CodeWarrior pools a source file's strings and walks them from one base
  register, so references have to be followed through registers.
- CodeWarrior writes newlines as CR. Strings are normalised before comparing.
- Within each source file, the Mac Clone Campaigns build lays its functions
  out in reverse order, and the base game doesn't. Order checks accept either
  direction. Before that fix, Clone Campaigns got 608 names; after it, 2,931.

On their own, these steps name 3,308 of the base exe's 7,393 functions (44.7%,
from 339 string anchors) and 2,931 of Clone Campaigns' 7,422 (39.5%).

## PC to PC

The two PC exes were built by the same compiler from nearly the same source,
so most functions are the same instruction stream at a different address.
`tools/pc_pair.py` pairs them:

| method | pairs |
| --- | ---: |
| identical once addresses are masked | 5,241 |
| same shape, different constants | 852 |
| aligned in link order | 716 |
| callee of a paired function | 141 |
| equal-sized gap between pairs | 102 |
| **total** | **7,052** (95.4% of the base exe) |

A tiny function (a getter, a bare `ret`) can have a unique hash and still pair
with the wrong partner. 28 such pairs were dropped because their position
disagreed with their neighbours' in link order.

### How often the independent names agree

Each exe got its names from its own Mac build, so the pairing doubles as a
consistency check. Of 2,564 paired functions named on both sides, 2,546 have
the same name (99.3%). Of the 18 that don't:

- 3 are real changes between the builds: a method that became `const`, or an
  overload whose parameters changed.
- About 15 are matching errors on one side, mostly sibling methods swapped by
  the call-graph step (`create_input` for `create_list`, `rge_open` for
  `rge_write`).

This can't see a mistake made identically on both sides, since the two Mac
builds and the two PC exes are so alike. So 99.3% is a best case for
precision, not a measurement of it.

### Carrying names across

A name found on one side goes to the paired function on the other, unless the
receiving exe already uses that name elsewhere. The base exe gains 276 names
and Clone Campaigns 644:

| PC exe | named | high | medium | low |
| --- | ---: | ---: | ---: | ---: |
| `Battlegrounds.exe` | 3,584 (48.5%) | 2,589 | 878 | 117 |
| `battlegrounds_x1.exe` | 3,575 (48.2%) | 2,576 | 856 | 143 |

Confidence levels:

- **high:** matched on a shared unique string, or the other exe's independent
  match gave the paired function the same name.
- **medium:** a call-graph or order match on its own, or a name carried across
  a body that's identical once addresses are masked.
- **low:** a gap fill, a name carried across a looser pairing, or the two
  exes disagree (both names are listed).

## Against Age of Empires II

The Mac Age of Empires II Gold Edition (1.0.6, 2008, also Westlake) keeps its
names the same way: 8,282 functions. 7,877 of SWGB's 8,359 names appear there
too, so SWGB is about 95% the Age of Empires II engine by function count.
What's only in SWGB (481 names) shows where its own code is:
`RGE_Airspace_Manager` (44 functions, for air units), the Jedi and medic unit
AI, and more of the information and tactical AI. What's only in Age of
Empires II (405) includes the monk AI (`TribePriestUnitAIModule`), which SWGB
replaced. `tools/compare_names.py` makes this comparison.
