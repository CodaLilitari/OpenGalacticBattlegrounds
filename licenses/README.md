# Other people's work in the Windows download

`ogb-launcher-windows-x86_64.zip` carries three libraries. They are SDL's own
builds, unchanged. The Linux download carries none: it uses the SDL2 and
SDL2_ttf that your system has.

| File | What it is | Terms |
| --- | --- | --- |
| `SDL2.dll`, `SDL3.dll` | [sdl2-compat 2.32.76](https://github.com/libsdl-org/sdl2-compat/releases/tag/release-2.32.76): SDL2's functions on top of SDL 3.4.22 | [SDL.txt](SDL.txt) |
| `SDL2_ttf.dll` | [SDL2_ttf 2.24.0](https://github.com/libsdl-org/SDL_ttf/releases/tag/release-2.24.0), with FreeType 2.13.2 and HarfBuzz 8.1.1 inside | [SDL2_ttf.txt](SDL2_ttf.txt), [FreeType.txt](FreeType.txt), [HarfBuzz.txt](HarfBuzz.txt) |
| `ogb-launcher.exe` | Ours, with parts of the MinGW-w64 runtime inside | [MinGW-w64-runtime.txt](MinGW-w64-runtime.txt) |

`tools/build_launcher.py` packs the texts that belong to the files in a
release, and refuses a library that it has no text for.
