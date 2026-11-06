# Nightmare Ned recomp

Making Disney's **Nightmare Ned** (Disney Interactive, 1997) run properly on
Windows 11, by statically recompiling the game with
[pcrecomp](https://github.com/sp00nznet/pcrecomp).

**Bring your own disc.** No game files, and no code lifted from them, are in
this repository.

## Status

- **Install:** done. `tools/ned_install.py` builds the game folder straight
  from the disc. The disc's 16-bit InstallShield 3 setup cannot run on 64-bit
  Windows.
- **Retail exe:** runs and plays on Windows 11 with cnc-ddraw and a few
  settings ([docs/RETAIL.md](docs/RETAIL.md)), but crashes now and then on
  level load and its speed is uneven.
- **Recomp:** Phase 1 in progress ([docs/PLAN.md](docs/PLAN.md)). The exe
  lifts (2,197 functions); the native32 host and the first fixes are written
  but not yet built.

## Layout

| Path | What |
|---|---|
| `tools/is3extract.py` | InstallShield 3 `.Z` extractor (PKWARE DCL implode) |
| `tools/ned_install.py` | disc -> game folder, `ned.ini`, `rdx_effects.reg` |
| `tools/run_lift.py` | lift `NITENED.EXE` with pcrecomp into `src/recomp/gen` (git-ignored), then add back-edge yields and apply overrides |
| `src/main.c` | the native32 host (`nedrecomp.exe`) |
| `src/fixes.c`, `src/overrides.txt` | import shims and function overrides |
| `CMakeLists.txt` | MSVC x86 build |
| `docs/ANALYSIS.md` | how the retail exe starts, renders and loads, and why it fails on Windows 11 |
| `docs/RETAIL.md` | interim recipe for the retail exe |
| `docs/PLAN.md` | the recompilation plan and the fix list |
| `patches/` | NASM sources of the diagnostic patches used during analysis |

## Quick start

```
python tools\ned_install.py D:\ C:\Games\NightmareNed
```

Then follow [docs/RETAIL.md](docs/RETAIL.md), until the recompiled build
exists.

## Credits

Nightmare Ned is (c) 1997 Disney Interactive. The Intel RDX runtime is
(c) Intel; Smacker is (c) RAD Game Tools. See [NOTICE](NOTICE).
