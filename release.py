"""
release.py - Copy ozMaya (dev) into <package>/<version> as one movable Maya module (release.bat calls it).

    python release.py --solver-version 0.0.12 [version] [--dest DIR] [--yes]

Layout of the release::

    <version>/oz.mod        the Maya module file: one entry per built Maya version, pointing at the subfolder oz
    <version>/oz/           plug-ins/<maya>/femSolver.mll, python/ (oz_maya, fem_solver), scripts/, shelves/, icons/
    <version>/package.py    rez package: MAYA_MODULE_PATH = the folder of oz.mod, requires the solver release
    <version>/RELEASE.txt

The folder moves as a block (the .mod paths are relative). icons/ holds the Maya icons of this package and a copy of the node
icons of the solver package (shared by every host, read from its dev icons/), so the release reads nothing of another package for
its icons. --solver-version: the solver release this one runs on (requires <solver>-<v>+<next minor>; never dev).
"""
import argparse
import datetime
import os
import re
import subprocess
import sys

DEV = os.path.dirname(os.path.abspath(__file__))
NAME = "ozMaya"
SOLVER = "FEMSolver"   # the solver package (ozSolver after its rename)
SOLVER_DEV = os.path.join(os.path.dirname(os.path.dirname(DEV)), SOLVER, "dev")
ROBOCOPY = ["/MIR", "/R:1", "/W:1", "/NFL", "/NDL", "/NJH", "/NJS", "/NP"]


def dev_version():
    found = re.search(r'^version\s*=\s*"([^"]+)"', open(os.path.join(DEV, "package.py"), encoding="utf-8").read(), re.M)
    return found.group(1) if found else None


def git(*args):
    try:
        return subprocess.check_output(["git", "-C", DEV] + list(args), text=True, stderr=subprocess.DEVNULL).strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


def robocopy(src, dst, options, mirror=True):
    print("[release]", dst)
    flags = ROBOCOPY if mirror else [f for f in ROBOCOPY if f != "/MIR"] + ["/E"]
    return subprocess.call(["robocopy", src, dst] + flags + options) < 8


def next_minor(version):
    parts = [int(p) for p in version.split(".")[:2]] + [0, 0]
    return "%d.%d" % (parts[0], parts[1] + 1)


def module_file(version, mayas):
    lines = []
    for maya in mayas:
        lines += ["+ PLATFORM:win64 MAYAVERSION:%s femSolver %s oz" % (maya, version),
                  "plug-ins: plug-ins/%s" % maya,
                  "MAYA_PLUG_IN_PATH+:=plug-ins",
                  "PYTHONPATH+:=python",
                  "MAYA_SHELF_PATH+:=shelves",
                  ""]
    return "\n".join(lines)


def package_py(version, solver_version):
    return '''name = "%s"
version = "%s"
authors = ["Tristan Cordeboeuf"]
description = "Oz in Maya: femSolver.mll, the Oz Editor host, shelves, AE templates (release: oz.mod + oz/)."
requires = ["%s-%s+<%s"]

path = "{root}"


def commands():
    global env
    # oz.mod (at the root of the release) declares the module folder oz: plug-ins, scripts, icons, python, shelves
    env.MAYA_MODULE_PATH.append("{root}")
    # the Python side for a mayapy or a tool that imports oz_maya before Maya loads the modules
    env.PYTHONPATH.append("{root}/oz/python")
''' % (NAME, version, SOLVER, solver_version, next_minor(solver_version))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("version", nargs="?")
    parser.add_argument("--solver-version", required=True, help="the release of the solver package this one requires")
    parser.add_argument("--dest", default=None)
    parser.add_argument("--yes", action="store_true")
    args = parser.parse_args()
    version = args.version or dev_version()
    if not version or "dev" in (version, args.solver_version):
        print("[release] ERROR: give release versions (never dev)")
        return 1
    mayas = sorted(m for m in os.listdir(os.path.join(DEV, "plug-ins"))
                   if os.path.isfile(os.path.join(DEV, "plug-ins", m, "femSolver.mll")))
    if not mayas:
        print("[release] ERROR: no plug-ins/<maya>/femSolver.mll: build first (python cpp/build.py --maya-version <v>)")
        return 1
    if not os.path.isdir(os.path.join(SOLVER_DEV, "icons")):
        print("[release] ERROR: %s has no icons/ (the shared node icons)" % SOLVER_DEV)
        return 1
    dst = os.path.abspath(args.dest or os.path.join(os.path.dirname(DEV), version))
    sha, dirty = git("rev-parse", "--short", "HEAD") or "unknown", bool(git("status", "--porcelain", "-uno"))
    print("[release] %s %s (Maya %s) -> %s, requires %s-%s (git %s%s)" % (NAME, version, ", ".join(mayas), dst, SOLVER,
                                                                         args.solver_version, sha, ", dirty" if dirty else ""))
    if not args.yes and input("Release %s %s? [y/N] " % (NAME, version)).strip().lower() != "y":
        print("[release] cancelled")
        return 1
    oz = os.path.join(dst, "oz")
    os.makedirs(oz, exist_ok=True)
    ok = robocopy(os.path.join(DEV, "plug-ins"), os.path.join(oz, "plug-ins"), ["/XD", "bin", "/XF", "*.lib", "*.pdb", "*.exp", "*.ilk"])
    ok = robocopy(os.path.join(DEV, "python"), os.path.join(oz, "python"), ["/XD", "__pycache__", "/XF", "*.pyc", "*.pyo"]) and ok
    ok = robocopy(os.path.join(DEV, "scripts"), os.path.join(oz, "scripts"), ["/XF", "reload_plugin.py"]) and ok
    ok = robocopy(os.path.join(DEV, "shelves"), os.path.join(oz, "shelves"), []) and ok
    ok = robocopy(os.path.join(DEV, "icons"), os.path.join(oz, "icons"), ["/XD", "_tmp"]) and ok
    # the shared node icons of the solver, added on top (not mirrored: they join the Maya icons)
    ok = robocopy(os.path.join(SOLVER_DEV, "icons"), os.path.join(oz, "icons"), ["/XD", "_tmp"], mirror=False) and ok
    open(os.path.join(dst, "oz.mod"), "w", encoding="utf-8", newline="\n").write(module_file(version, mayas))
    open(os.path.join(dst, "package.py"), "w", encoding="utf-8", newline="").write(package_py(version, args.solver_version))
    with open(os.path.join(dst, "RELEASE.txt"), "w", encoding="utf-8") as out:
        out.write("%s %s\ndate   : %s\nsource : %s\ngit    : %s%s\nmaya   : %s\nsolver : %s-%s\n" % (
            NAME, version, datetime.datetime.now().strftime("%Y-%m-%d %H:%M"), DEV, sha,
            "\ndirty  : uncommitted changes released" if dirty else "", " ".join(mayas), SOLVER, args.solver_version))
    if not ok:
        print("[release] FAILED - see the robocopy errors above (Maya still running?)")
        return 1
    print("[release] %s %s done: %s (rez env %s-%s)" % (NAME, version, dst, NAME, version))
    return 0


if __name__ == "__main__":
    sys.exit(main())
