#!/usr/bin/env python3
"""
Lift NITENED.EXE with pcrecomp, then post-process the output for this project.

    python tools/run_lift.py PCRECOMP_DIR GAME_DIR\\NITENED.EXE
    python tools/run_lift.py --post-only            (re-run step 2 only)

Step 1 runs pcrecomp's translator (`python -m tools EXE --all`) into
src/recomp/gen. Step 2 edits the generated C in place:

  * Back-edge yields. native32 runs lifted code under one machine lock and
    hands it over only at native calls. A lifted spin-wait makes none, so a
    thread waiting on another guest thread's flag never lets that thread run.
    pcrecomp's generate.py emits RECOMP_BACKEDGE() before every backward
    branch for exactly this; the translator path does not, so we add it here.
  * Overrides. Each VA in src/overrides.txt has its lifted body renamed to
    sub_XXXXXXXX_lifted. Our hand-written sub_XXXXXXXX (src/fixes.c) then
    takes every direct call and the dispatch-table entry, and can still call
    the lifted original.

Step 2 is idempotent: a file already processed is left alone.
src/recomp/gen is git-ignored -- lifted code is a derivative of the game.
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(ROOT, "src", "recomp", "gen")
OVERRIDES = os.path.join(ROOT, "src", "overrides.txt")
MARK = "/* postlift: backedges + overrides applied */\n"

# `if (...) goto L_X; /* 0xA: ... */` and `goto L_X; /* 0xA: ... */`
BRANCH = re.compile(r"^(\s*)(?:if \(.*\) )?goto L_([0-9A-F]{8}); /\* 0x([0-9A-F]{8}):")
DEFN = re.compile(r"^void sub_([0-9A-F]{8})\(void\) \{$")


def read_overrides():
    vas = set()
    if os.path.exists(OVERRIDES):
        for line in open(OVERRIDES):
            line = line.split("#", 1)[0].strip()
            if line:
                vas.add(int(line, 16))
    return vas


TYPES_INC = '#include "recomp_types.h"\n'
FUNCS_INC = '#include "recomp_funcs.h"\n'


def add_funcs_include(lines):
    """The translator's chunks call functions defined later in the same file,
    or in another chunk, but include only recomp_types.h. Without prototypes
    C assumes `int sub_X()` at the first call and the later `void` definition
    is MSVC error C2371. Returns True if the include was added."""
    if FUNCS_INC in lines or TYPES_INC not in lines:
        return False
    lines.insert(lines.index(TYPES_INC) + 1, FUNCS_INC)
    return True


def postprocess(overrides):
    found = set()
    edges = 0
    for name in sorted(os.listdir(GEN)):
        if not re.match(r"recomp_\d{4}\.c$", name):
            continue
        path = os.path.join(GEN, name)
        src = open(path).read().splitlines(keepends=True)
        if src and src[0] == MARK:
            # Already has its yields. Still apply any override added since,
            # and the include an older run_lift.py did not write.
            changed = add_funcs_include(src)
            for i, line in enumerate(src):
                m = re.match(r"^void sub_([0-9A-F]{8})_lifted\(void\) \{$", line)
                if m:
                    found.add(int(m.group(1), 16))
                    continue
                m = DEFN.match(line)
                if m and int(m.group(1), 16) in overrides:
                    found.add(int(m.group(1), 16))
                    src[i] = "void sub_%s_lifted(void) {\n" % m.group(1)
                    changed = True
            if changed:
                open(path, "w").writelines(src)
            continue
        add_funcs_include(src)
        out = [MARK]
        for line in src:
            m = DEFN.match(line)
            if m and int(m.group(1), 16) in overrides:
                found.add(int(m.group(1), 16))
                line = "void sub_%s_lifted(void) {\n" % m.group(1)
            m = BRANCH.match(line)
            if m and int(m.group(2), 16) <= int(m.group(3), 16):
                out.append(m.group(1) + "RECOMP_BACKEDGE();\n")
                edges += 1
            out.append(line)
        open(path, "w").writelines(out)

    hdr = os.path.join(GEN, "recomp_funcs.h")
    text = open(hdr).read()
    extra = "".join("void sub_%08X_lifted(void);\n" % va for va in sorted(found)
                    if ("sub_%08X_lifted" % va) not in text)
    if extra:
        open(hdr, "a").write("\n/* lifted originals of overridden functions */\n" + extra)

    missing = overrides - found
    print("[postlift] %d back-edge yields added, %d override(s) applied"
          % (edges, len(found)))
    for va in sorted(missing):
        print("[postlift] WARNING: override 0x%08X has no lifted function" % va)
    return 1 if missing else 0


def main(argv):
    if argv[1:] == ["--post-only"]:
        return postprocess(read_overrides())
    if len(argv) != 3:
        print(__doc__.strip())
        return 2
    pcrecomp, exe = os.path.abspath(argv[1]), os.path.abspath(argv[2])
    os.makedirs(GEN, exist_ok=True)
    r = subprocess.call([sys.executable, "-m", "tools", exe, "--all", "-o", GEN],
                        cwd=pcrecomp)
    if r:
        return r
    return postprocess(read_overrides())


if __name__ == "__main__":
    sys.exit(main(sys.argv))
