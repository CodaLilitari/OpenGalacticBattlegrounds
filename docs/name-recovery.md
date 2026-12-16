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

## The later passes

Three more passes, each folded in by `tools/merge_add.py` (which also carries
each pass's names across the pairing, and applies a correction only to a
function bigger than a folded stub, 16 bytes):

- **Vtables** (`tools/vtables.py`). Virtual calls are indirect, so the call
  graph can't reach most virtual methods. A Mac vtable carries its class name
  and every slot's name; a PC vtable is a bare run of code pointers, cut
  wherever code stores it into an object. Aligned slot by slot, the first
  pass paired 165 of the base exe's 228 PC vtables and added 699 names (711
  in Clone Campaigns). MSVC reverses runs of adjacent overloads, folds
  identical tiny stubs into one address, and puts a scalar deleting
  destructor where CodeWarrior puts the destructor itself; a derived class
  that only overrides a few slots can tie with its base, and then only the
  slots every tied class agrees on are named.
- **The AI script's tables** (`tools/aitables.py`). The PC build registers
  each AI script command by name: `AIExpert::defAction("acknowledge-event",
  2, TAAcknowledgeEvent)`. The script name maps onto the Mac build's TA*/TF*
  function names. That named 146 more functions (145 in Clone Campaigns).
- **Seeded rounds** (`tools/seeds.py`). The high and medium names go back
  into the matcher as seeds, and only the names it newly finds are kept. The
  first round added about 620 names to the base exe; the second added 28,
  under 1%, so the rounds stop there. A second vtable pass on the bigger
  table then paired 189 base vtables.

After those passes the base exe had 5,190 names and Clone Campaigns 5,194,
before the checks below removed the library names, the fragment names and
the names the return check contradicts.

`tools/build_names.py` now runs all of this. Rebuilt from our own copies, it
reproduces the final tables address for address: no name added, none
missing, and the same confidence for every name. Twenty demangled spellings
per exe differ, all of them the fork demangler's doing — it writes plain C
names without the leading dot the first demangler kept, writes
function-pointer parameters in the usual `int (__cdecl *)(int)` form, and
leaves one name (`AIExpert::loadRules`) mangled.

## Against Age of Empires II

The Mac Age of Empires II Gold Edition (1.0.6, 2008, also Westlake) keeps its
names the same way: 8,282 functions. 7,877 of SWGB's 8,359 names appear there
too, so SWGB is about 95% the Age of Empires II engine by function count.
What's only in SWGB (481 names) shows where its own code is:
`RGE_Airspace_Manager` (44 functions, for air units), the Jedi and medic unit
AI, and more of the information and tactical AI. What's only in Age of
Empires II (405) includes the monk AI (`TribePriestUnitAIModule`), which SWGB
replaced. `tools/compare_names.py` makes this comparison.

## Checking the names

Two checks that the matchers don't use measure how often a name is wrong.

**The return check** (`tools/retcheck.py`). MSVC compiles member functions
as `__thiscall`: the function pops its own stack arguments with `ret N`, so a
name says how many bytes its function should pop (4,589 of 4,678 member
names in the base exe fit exactly). The PC build also used `/Gr`, which makes
free functions `__fastcall`: the first two integer or pointer arguments come
in registers and the rest are popped; all 142 testable AI script callbacks
fit. A random name passes by chance 13.6% of the time, which turns the rate
of contradictions into an estimate of wrong names. After the vtable, AI-table
and seeded call-graph passes, before any fixes, the estimate for the base exe
was 0.7% wrong at high confidence, 1.8% at medium and 3.8% at low (1.3%
overall), for the two names in three the check can test.

**A hand check.** 50 names drawn at random (20 high, 20 medium, 10 low),
each judged on evidence the matchers didn't use: the PC code read side by
side with the Mac code, the name's slot in the Mac class's vtable, the vtable
a constructor stores, and the return check. 49 were right; the wrong one was
a low-confidence name for a logging stub that the PC build compiles to a
shared bare `ret`.

What the checks found:

- **Library code.** MSVC links the program's code, then the import thunks,
  then the C runtime. 15 Mac names had landed in the runtime: `__ftol` was
  called `SetFilePointer`, and `free` was named as a destructor. Both PC exes
  link the same runtime bytes, so pairing them had seemed to confirm these.
  `tools/clean_library.py` drops names past the import thunks and names the
  thunks after their imports.
- **Signatures the port changed.** `rge_read` and `rge_write` take a fourth
  argument on the Mac (the size to byte-swap); on the PC, 1,979 of the 2,050
  calls to `rge_read` push one argument besides the two in registers. A name
  the return check contradicts can still be right when other evidence for it
  is overwhelming.
- **Catalog fragments.** 249 entries in the base exe's function catalog (246
  in Clone Campaigns) are blocks inside the function before them: they start
  at unaligned addresses that the previous function falls into. A lift has
  to merge them back.

After the fixes, the base exe has 5,151 names: 78.5% of its own 6,522
functions, leaving out the runtime, the thunks and the fragments.
