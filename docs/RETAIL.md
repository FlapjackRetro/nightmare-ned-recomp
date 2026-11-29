# Running the retail exe on Windows 11 (interim)

Until the recompiled build exists, the retail `NITENED.EXE` runs on Windows 11
like this. It still crashes now and then on level load; see
[ANALYSIS.md](ANALYSIS.md#the-level-load-crash). The recomp fixes that.

1. Build the game folder from your disc (mount the ISO first if that is what
   you have: the installer takes a drive or a folder, not an `.iso`):
   `python tools\ned_install.py D:\ C:\Games\NightmareNed`
2. Copy `C:\Games\NightmareNed\ned.ini` to `C:\Windows\ned.ini` (admin).
3. Import `C:\Games\NightmareNed\rdx_effects.reg` (admin).
4. Put [cnc-ddraw](https://github.com/FunkyFr3sh/cnc-ddraw/releases) in the
   game folder, and add this to its `ddraw.ini`:

   ```ini
   ; Disney's Nightmare Ned
   [NITENED]
   fake_mode=640x480x8
   fix_not_responding=true
   singlecpu=false
   ```

   Turn windowed play on with `windowed=true` / `fullscreen=false` in the
   global `[ddraw]` section, or Alt+Enter in game.
5. Leave every Windows compatibility setting on `NITENED.EXE` off.

Why each piece is needed:

| Piece | Without it |
|---|---|
| `ned.ini` in `C:\Windows` | asks for the CD, then exits silently |
| `rdx_effects.reg` | RDX cannot find its effect modules |
| `video_full=0` (in `ned.ini`) | `FX_FULL_SCREEN` fails, exits silently |
| `fake_mode=640x480x8` | RDX refuses the 32-bit desktop (`-34`), exits silently |
| `fix_not_responding`, `singlecpu=false` | long "Not Responding" stalls on level load |
