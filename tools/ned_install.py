#!/usr/bin/env python3
"""
Build a playable Nightmare Ned game folder from the original disc, without
running its 16-bit InstallShield 3 setup (which cannot start on 64-bit Windows).

    python ned_install.py DISC_DIR GAME_DIR [--exe PATH\\TO\\nedrecomp.exe]

DISC_DIR is the CD (e.g. D:\\) or a copy of it. GAME_DIR is created. The script:

  * extracts data\\DATA32.Z  (game exe, Smacker DLL, level scripts, .wav, .smk)
  * extracts rdx\\RDXDATA.Z  (the Intel RDX DLLs the game links against)
  * copies the disc's loose data\\data\\*.NAF, data\\video\\*.SMK, data\\sound\\*
  * lays them out as GAME_DIR\\{Data,Sound,Video,Save}
  * writes ned.ini and rdx_effects.reg into GAME_DIR
  * copies nedrecomp.exe in (from --exe, or this project's build\\Release)

Then run GAME_DIR\\nedrecomp.exe. That is all the recompiled build needs.

It does NOT touch the registry or C:\\Windows. The recompiled build
(nedrecomp.exe) needs neither: it reads ned.ini from its own folder and keeps
the RDX effect registrations in HKCU itself. Only the retail NITENED.EXE needs
ned.ini copied to %WINDIR% and rdx_effects.reg imported (both admin).

Every extracted file is checked against the size recorded in its archive.
"""
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import is3extract  # noqa: E402

# Where each file type goes, relative to the game folder. Anything not listed
# goes in the game folder itself.
LAYOUT = {".naf": "Data", ".sst": "Data", ".wav": "Sound", ".smk": "Video"}

# The RDX members the game needs. RDXDATA.Z also carries ActiveX/Java
# components and redistributable MFC/CRT that the game never loads.
RDX_DLLS = {"dino2d.dll", "dinoav.dll", "dmix.dll", "rdxam.dll",
            "rdxmmx.dll", "rdxp5.dll"}

# Intel RDX effect registrations, taken from the disc's SETUP.INS. dmix.dll
# finds each effect's module under HKLM\SOFTWARE\Intel\RDX\Effects\{GUID}\Intel.
RDX_EFFECTS = [
    ("04D591C0-1DC2-11cf-95D6-00AA006D7CE1", "FX_FULL_SCREEN", "dino2d.dll"),
    ("04D591C2-1DC2-11cf-95D6-00AA006D7CE1", "FX_MODEX_DISPLAY", "dmix.dll"),
    ("78B22760-0F77-11cf-95D6-00AA006D7CE1", "FX_SMORPH", "dino2d.dll"),
    ("78B22761-0F77-11cf-95D6-00AA006D7CE1", "FX_HORIZ_SHEAR", "dino2d.dll"),
    ("78B22762-0F77-11cf-95D6-00AA006D7CE1", "FX_VERT_SHEAR", "dino2d.dll"),
    ("78B22763-0F77-11cf-95D6-00AA006D7CE1", "FX_HORIZ_FLIP", "dino2d.dll"),
    ("78B22764-0F77-11cf-95D6-00AA006D7CE1", "FX_VERT_FLIP", "dino2d.dll"),
    ("F601BD60-FF41-11cf-9B66-00AA006D7CE1", "FX_MAP_RGB16BIT", "dmix.dll"),
    ("FE576D81-6C5B-11cf-95D6-00AA006D7CE1", "FX_MAP_CLUT8", "dino2d.dll"),
]


def find(root, *parts):
    """Case-insensitive path lookup (the disc's case varies by file)."""
    cur = root
    for part in parts:
        try:
            match = next(e for e in os.listdir(cur) if e.lower() == part.lower())
        except (StopIteration, FileNotFoundError):
            return None
        cur = os.path.join(cur, match)
    return cur


def place(game, name):
    sub = LAYOUT.get(os.path.splitext(name)[1].lower())
    return os.path.join(game, sub, name) if sub else os.path.join(game, name)


def write_ned_ini(game):
    g = os.path.abspath(game).rstrip("\\/") + "\\"
    lines = [
        "[Ned Directories]",
        "FullAppPath=" + g,
        "VideoDir=" + g + "Video\\",
        "SoundDir=" + g + "Sound\\",
        "DataDir=" + g + "Data\\",
        "CDVideoDir=" + g + "Video\\",
        "CdSoundDir=" + g + "Sound\\",
        "CdDataDir=" + g + "Data\\",
        "SaveLoadDir=" + g + "Save\\",
        "[Ned Prefs]",
        "Install_Level=1",
        "RequireCD=0",
        # 0 = the game's own windowed mode. Needs an 8-bit display, which
        # cnc-ddraw's fake_mode=640x480x8 provides on a modern desktop.
        "video_full=0",
        # Read only by the recompiled build (nedrecomp.exe): the shortest time
        # between two frames, in ms. 40 = 25 fps, where frame-driven animation
        # matches the clock-driven motion; 0 turns pacing off.
        "[nedrecomp]",
        "FrameMs=40",
        # gdi: present through RDX's GDI path with the game's palette -- no
        # DirectDraw, no 8-bit desktop, no cnc-ddraw. ddraw: the original
        # DirectDraw path (then cnc-ddraw with fake_mode=640x480x8 is needed).
        "Display=gdi",
        # Window size as a multiple of 640x480, and whether it can be resized
        # or maximized (the picture keeps 4:3 with black bars). GDI only.
        "Scale=2",
        "Resizable=1",
        # 1: draw in-between frames so scrolling and movement are smooth at
        # the display's rate (the game logic stays at FrameMs). Off by
        # default: the default is the game's own behaviour.
        "Interpolate=0",
    ]
    with open(os.path.join(game, "ned.ini"), "w", newline="\r\n") as f:
        f.write("\n".join(lines) + "\n")


def write_reg(game):
    base = r"HKEY_LOCAL_MACHINE\SOFTWARE\WOW6432Node\Intel\RDX\Effects"
    out = ["Windows Registry Editor Version 5.00", "",
           "; Intel RDX effect registrations for Disney's Nightmare Ned,",
           "; recreated from SETUP.INS on the game disc. 32-bit view (WOW6432Node).",
           ""]
    for guid, name, module in RDX_EFFECTS:
        out += ["[%s\\%s]" % (base, guid), '@="%s"' % name, "",
                "[%s\\%s\\Intel]" % (base, guid), '@="%s"' % module, ""]
    with open(os.path.join(game, "rdx_effects.reg"), "w", newline="\r\n") as f:
        f.write("\n".join(out))


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main(argv):
    exe = None
    if "--exe" in argv:
        i = argv.index("--exe")
        if i + 1 >= len(argv):
            print(__doc__.strip())
            return 2
        exe = argv[i + 1]
        argv = argv[:i] + argv[i + 2:]
    if len(argv) != 3:
        print(__doc__.strip())
        return 2
    disc, game = argv[1], argv[2]
    if exe is None:
        built = os.path.join(ROOT, "build", "Release", "nedrecomp.exe")
        exe = built if os.path.exists(built) else None
    elif not os.path.exists(exe):
        print("error: %s not found" % exe)
        return 1
    data32 = find(disc, "data", "data32.z")
    rdxdata = find(disc, "rdx", "rdxdata.z")
    if not data32 or not rdxdata:
        print("error: %s does not look like the Nightmare Ned disc "
              "(need data\\DATA32.Z and rdx\\RDXDATA.Z)" % disc)
        return 1
    for sub in ("Data", "Sound", "Video", "Save"):
        os.makedirs(os.path.join(game, sub), exist_ok=True)

    failures = 0
    staging = os.path.join(game, ".staging")
    for archive, keep in ((data32, None),
                          (rdxdata, lambda n: n.lower() in RDX_DLLS)):
        print("extracting", archive)
        for name, ok, msg in is3extract.extract(archive, staging, keep):
            if not ok:
                print("  FAIL", name, msg)
                failures += 1
                continue
            os.replace(os.path.join(staging, name), place(game, name))
    shutil.rmtree(staging, ignore_errors=True)

    for sub in ("data", "video", "sound"):
        src = find(disc, "data", sub)
        if not src:
            continue
        print("copying", src)
        for root, _, files in os.walk(src):
            for name in files:
                dst = place(game, name)
                if not os.path.exists(dst) or os.path.getsize(dst) != os.path.getsize(os.path.join(root, name)):
                    shutil.copyfile(os.path.join(root, name), dst)

    write_ned_ini(game)
    write_reg(game)
    if exe:
        shutil.copyfile(exe, os.path.join(game, "nedrecomp.exe"))
    print()
    print("game folder:", os.path.abspath(game))
    if failures:
        print("%d file(s) failed to extract" % failures)
        return 1
    if exe:
        print("run:", os.path.join(os.path.abspath(game), "nedrecomp.exe"))
    else:
        print("nedrecomp.exe not found: build it (docs/PLAN.md, Building), then")
        print("copy build\\Release\\nedrecomp.exe into the game folder, or re-run with --exe.")
    print("(The retail NITENED.EXE instead needs docs/RETAIL.md.)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
