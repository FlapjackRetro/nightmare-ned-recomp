# Nightmare Ned: what the retail build does, and where it breaks

Findings from taking the retail Windows release apart (Disney Interactive,
1997; `NITENED.EXE` PE timestamp `0x341EE58E`). Addresses are virtual
addresses in the retail image (base `0x00400000`) unless a module is named.

## The disc

| Path | What it is |
|---|---|
| `setup.exe` | 16-bit InstallShield 3 launcher. Cannot run on 64-bit Windows. |
| `_INST32I.EX_` | The InstallShield 3 32-bit engine, compressed. |
| `SETUP.INS` | Compiled install script. Source of the registry and INI layout below. |
| `data\DATA32.Z` | Minimal install: exe, `SMACKW32.DLL`, `.SST` level scripts, `.wav`, a few `.SMK`. |
| `data\DATA32_2.Z` | Full install: the same exe and DLLs plus the ten `.NAF` archives. |
| `data\data\*.NAF`, `data\video\*.SMK` | The same assets loose on the disc, read from CD by a minimal install. |
| `rdx\RDXDATA.Z` | Intel RDX 3.0 runtime (`dmix.dll`, `Dino2d.dll`, ...), plus ActiveX/Java pieces the game never loads. |

The `.Z` archives are InstallShield 3 single-file archives; members are PKWARE
DCL implode streams. `tools/is3extract.py` reads them.

## Startup

`WinMain` is at `0x445F70`. Its checks, in order. Any failure jumps to
`0x446413` and exits with no message.

| Gate | Branch | Check |
|---|---|---|
| A | `0x445FCF` | `0x430AF0`: read `ned.ini` and run the CD check |
| B | `0x446052` | `RegisterClassA` |
| C | `0x4460EF` | `CreateWindowExA` |
| D | `0x4461AB` | `0x4468F0`: DirectInput keyboard |
| E | `0x4461C3` | `0x488690`: Intel RDX surface and display setup |
| F-I | `0x4461DA`...`0x446258` | later subsystem init |

### `ned.ini`

`0x430AF0` (and `0x45DB53`, for `SaveLoadDir`) pass the bare file name
`"ned.ini"` (`0x4B09A4`) to `GetPrivateProfileStringA` / `GetPrivateProfileIntA`
/ `WritePrivateProfileStringA`. Windows resolves a bare INI name to the
Windows folder, so the retail exe reads `C:\Windows\ned.ini` and never looks
in its own folder. `GetWindowsDirectoryA` (one call, `0x45DB53`) only
supplies the default `SaveLoadDir`. Keys:

- `[Ned Directories]`: `FullAppPath`, `VideoDir`, `SoundDir`, `DataDir`,
  `CDVideoDir`, `CdSoundDir`, `CdDataDir`, `SaveLoadDir`
- `[Ned Prefs]`: `Install_Level`, `RequireCD`, `video_full` (default 1),
  `PosWindow`, `Orgx`, `Orgy`

With `RequireCD=0` and the directories filled in, no disc is needed.

### Intel RDX setup (`0x488690`)

| Step | Call | Fails when |
|---|---|---|
| E1 | `srfCreate(640, 480, 0 /* 8-bit */)` | |
| E2 | DirectDraw render effect | |
| E3 | `FX_FULL_SCREEN` (only if `video_full=1`) | full-screen mode switch fails on a modern desktop |
| E4 | `srfSetDestWindow` | the window's pixel format is not the surface's: `-34` (`0xFFFFFFDE`) |
| E5 | prepare | |

`dmix.dll` gets each effect's module from
`HKLM\SOFTWARE\Intel\RDX\Effects\{GUID}\Intel` (default value = DLL name).
The nine GUIDs are in `tools/ned_install.py`.

The E4 failure is the 8-bit assumption. The game's back surface is 8-bit
(RDX colour type 0). `srfSetDestWindow` (`dmix.dll` `0x100095A0`) maps the
desktop format through `0x10002C40` (8bpp -> 0, 16 -> by mask, 24 -> 3,
32 -> 4) and refuses a destination whose type differs from the surface's
(`0x10009D69`), except for the conversions RDX ships (`FX_MAP_CLUT8`,
`FX_MAP_RGB16BIT`). There is no 8 -> 32 path. RDX learns the desktop format
from `IDirectDraw::GetDisplayMode`, so a DirectDraw wrapper that reports an
8-bit mode (cnc-ddraw `fake_mode=640x480x8`) gets past it.

### Presenters and the palette

`0x10002810` picks RDX's presenter: DirectDraw if `LoadLibraryA("DDRAW.DLL")`
works (`0x10004BA0`), else DCI (`DCIMAN32.DLL`, `0x10002950`), else GDI
(`0x10002E60`). The GDI presenter takes the desktop depth from
`GetDeviceCaps(BITSPIXEL)` and draws with `SetDIBitsToDevice` (`0x10004B6C`,
`DIB_RGB_COLORS`); its colour table comes from the surface's own palette if
it has one (flag `0x20`, entries at `+0x84`), else from
`GetSystemPaletteEntries` -- empty on a 32-bit desktop.

The game keeps its palette as 256 `PALETTEENTRY`s at `0x4C3740`, with a
change block at `0x4C3730` (dirty flag, `+4` first entry, `+8` count). It
reaches the screen only through the game's `FX_DDRAW_RENDER_CALLBACK`
(`0x446A40`, installed in setup step E2): `IDirectDraw::CreatePalette`
(`+0x14`, `DDPCAPS_8BIT | DDPCAPS_ALLOW256`), `IDirectDrawSurface::SetPalette`
(`+0x7C`) on both surfaces, later `SetEntries`. `srfSetColor` is the clear
colour, not a palette.

## The level-load crash

Level graphics are loaded by a worker thread.

- `0x4586E0` queues requests in a 500-entry ring (`0x4C6968`, head
  `0x4C6960`, count `0x4C6964`) under critical section `0x4C6940` and
  signals semaphore `0x4C6958`. Each request record is 0x24 bytes; its
  first word holds flags.
- The worker, `0x4588A0`, waits on the semaphore and runs one of several
  loaders (`0x4578D0`, `0x457720`, `0x457A80`, `0x457C40`, ...) that read
  the `.NAF` archives through `mmioSeek` / `mmioGetInfo` / `mmioAdvance`.
  Success clears the request's busy bits (`and word [esi], 0xFFDE`).
  Failure sets bit `0x04` (`or byte [esi], 4`). The flag updates happen
  outside the critical section.
- `0x459170` busy-waits on a request: returns 0 on bit `0x10`, 5 on
  `0x04`/`0x08`.
- Callers ignore that return value. The tile code at `0x41D680` reads the
  tile table at `0x4DDB88` after the wait and uses the entry without a null
  check.

So a failed load becomes a null dereference:

- `NITENED.EXE+0x1D731` when the table entry itself is null.
- `dmix.dll+0x8D09` (inside `objSetDestination`) when the entry exists but
  its RDX object is null.

It is intermittent. The working theory: the worker and the main thread read
the same mmio handle without a lock, which almost never interleaved on a
single-core 1997 machine and does on a modern one. Unconfirmed.

## Timing

`0x445ED0` is the game clock: milliseconds from `QueryPerformanceCounter`.
Where the game paces itself -- scripted sequences at `0x433F07`, `0x4340C6`,
`0x434250` -- it draws (`dmix!srfDraw`) and then sleeps until 83 ms (`0x53`)
have passed since the frame began: 12 frames a second.

The gameplay loop (`0x419FF0`: `objAdjPosition` / `objSetPosition` /
`objSetCurrentImage` per sprite, one `srfDraw` per frame) has no wait at
all, and its animation and camera move a fixed step per frame. On a 1997 PC
the hardware set the pace; on a modern one, camera turns and falling objects
run many times too fast. Between frames the main loop (`0x445F70`) spins on
`QueryPerformanceCounter` and `PeekMessageA`.

### Frame trace: the hospital-hallway autoscroller

F9 in `nedrecomp.exe` writes `nedtrace.log` (`src/trace.c`). 404 frames at
`FrameMs=40` showed every motion in the scene stepping once per frame, and
nothing reading the game clock:

| What | Per frame |
|---|---|
| floor/wall layer, `objAdjView` | 8 px |
| second layer, `objAdjView` | 12 px |
| 12 props riding the first layer, `objAdjPosition` | -8 px; +1936 px when one wraps |
| Ned, `objSetPosition` + `objSetCurrentImage` | 6-cel walk, each cel held 3 frames; 1-2 px per-cel offsets |
| other characters | a cel every 3 frames |

So the frame rate scales the whole scene's speed but not how its parts line
up with each other; it changes how they line up with what runs in real time
(music, voice, Smacker video). 25 fps matched by eye, hence the default.

The main loop passes the time to each scene's update (`0x45A310`, through
`[0x51F760]`; `0x45E060` in its other mode), so other scenes may be
clock-driven.

`0x4887E0` / `0x488770` read DirectInput devices (`0x5222C4`: vtable `+0x24`
`GetDeviceState`, `+0x1C` `Acquire`), retrying until the read succeeds.

## Missing files

`NITENED.EXE` names some `.wav` files (e.g. `87040001.wav`) that exist in no
archive and not on the disc. The original install did not have them either.
