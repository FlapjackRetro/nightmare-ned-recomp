#!/usr/bin/env python3
"""Point a game folder's ned.ini at where the folder is now.

ned_install.py writes absolute paths from the machine that ran it, so a game
folder copied to another machine, or run under Wine/Proton, still names the old
directory and the game finds no data. This rewrites the eight [Ned Directories]
values to the folder given here, and changes nothing else.

    python tools/ned_repath.py GAME_DIR [--drive Z]

A Windows path is kept as it is. Any other path is taken as a path on the
Wine/Proton drive given by --drive (default Z), whose Z: maps to / by default:

    python3 tools/ned_repath.py /home/you/NightmareNed
    # FullAppPath=Z:\\home\\you\\NightmareNed\\

Then run the game from that folder, as usual.
"""
import os
import re
import sys

# Every directory key the game reads, and the folder it means.
SUBDIRS = {
    "fullapppath": "",
    "videodir": "Video",
    "sounddir": "Sound",
    "datadir": "Data",
    "cdvideodir": "Video",
    "cdsounddir": "Sound",
    "cddatadir": "Data",
    "saveloaddir": "Save",
}
SECTION = "[ned directories]"
WIN_PATH = re.compile(r"^[A-Za-z]:[\\/]")


def to_windows(path, drive):
    """A path as the game will see it: a drive letter and backslashes."""
    path = path.rstrip("\\/")
    if WIN_PATH.match(path):
        return path.replace("/", "\\") + "\\"
    return "%s:\\%s\\" % (drive, path.lstrip("/").replace("/", "\\"))


def main(argv):
    drive = "Z"
    args = []
    i = 1
    while i < len(argv):
        if argv[i] == "--drive" and i + 1 < len(argv):
            drive = argv[i + 1].rstrip(":")
            i += 2
            continue
        args.append(argv[i])
        i += 1
    if len(args) != 1:
        print(__doc__.strip())
        return 2
    game = os.path.abspath(args[0])
    ini = os.path.join(game, "ned.ini")
    if not os.path.isfile(ini):
        print("error: %s has no ned.ini (build the folder with tools/ned_install.py first)" % game)
        return 1

    root = to_windows(game, drive)
    out = []
    section = ""
    changed = 0
    for line in open(ini, encoding="latin-1", newline="").read().splitlines():
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            section = stripped.lower()
        elif section == SECTION and "=" in stripped:
            key, _, value = stripped.partition("=")
            if key.strip().lower() in SUBDIRS:
                sub = SUBDIRS[key.strip().lower()]
                line = "%s=%s%s" % (key, root, sub + "\\" if sub else "")
                changed += 1
        out.append(line)

    with open(ini, "w", encoding="latin-1", newline="\r\n") as f:
        f.write("\n".join(out) + "\n")
    print("ned.ini: %d path(s) now under %s" % (changed, root))
    return 0 if changed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
