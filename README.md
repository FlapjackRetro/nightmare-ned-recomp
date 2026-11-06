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
- **Recomp:** Phase 1 not started ([docs/PLAN.md](docs/PLAN.md)).

## Layout

| Path | What |
|---|---|
| `tools/is3extract.py` | InstallShield 3 `.Z` extractor (PKWARE DCL implode) |
| `tools/ned_install.py` | disc -> game folder, `ned.ini`, `rdx_effects.reg` |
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
