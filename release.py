"""
release.py - Copy ozMaya (dev) into <package>/<version> as one movable Maya module (release.bat calls it).

    python release.py [version] [--dest DIR] [--yes]

Layout of the release::

    <version>/oz.mod        the Maya module file: one entry per built Maya version, pointing at the subfolder oz
    <version>/oz/           plug-ins/<maya>/femSolver.mll, python/ (oz_maya, fem_solver), scripts/, shelves/, icons/
    <version>/package.py    rez package: MAYA_MODULE_PATH = the folder of oz.mod, requires the solver release
    <version>/RELEASE.txt

The folder moves as a block (the .mod paths are relative). icons/ holds the Maya icons of this package and a copy of the node
icons of the solver package (shared by every host, read from its dev icons/), so the release reads nothing of another package for
its icons. version: read from dev/package.py when not given. It is 0.<major>.<minor> of the oldest OzSim.dll the plug-in
accepts (kMinMajor / kMinMinor of its loader), then 0.0.43a, 0.0.43b... while that minimum stays; the release requires
<solver>-0.<major>.<minor>+<0.<major + 1>, and a solver release that satisfies it must exist (docs/dev/decisions.rst).
"""
import argparse
import datetime
import os
import re
import subprocess
import sys

DEV = os.path.dirname(os.path.abspath(__file__))
NAME = "ozMaya"
SOLVER = "ozSolver"   # the solver package (ozSolver after its rename)
SOLVER_DEV = os.path.join(os.path.dirname(os.path.dirname(DEV)), SOLVER, "dev")
# the oldest OzSim.dll this package accepts (kMinMajor / kMinMinor): it gives the version of the release
MINIMUM_SOURCE = os.path.join(DEV, "cpp", "src", "dll_loader", "OzSimLoader.cpp")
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


def contract_minimum():
    """(major, minor) of the oldest OzSim.dll this package accepts (kMinMajor / kMinMinor of MINIMUM_SOURCE), or None."""
    text = open(MINIMUM_SOURCE, encoding="utf-8").read()
    major, minor = re.search(r"kMinMajor\s*=\s*(\d+)", text), re.search(r"kMinMinor\s*=\s*(\d+)", text)
    return (int(major.group(1)), int(minor.group(1))) if major and minor else None


def solver_releases(minimum):
    """The releases of the solver package (folders next to its dev) that accept this minimum: 0.<major>.<minor >= m>[letters]."""
    root = os.path.dirname(os.path.abspath(SOLVER_DEV))
    pattern = re.compile(r"^0\.%d\.(\d+)[a-z]*$" % minimum[0])
    names = os.listdir(root) if os.path.isdir(root) else []
    return sorted(n for n in names if pattern.match(n) and int(pattern.match(n).group(1)) >= minimum[1]
                  and os.path.isfile(os.path.join(root, n, "package.py")))


def check_versions(version, has_dest):
    """The requires of this release, after checking the version rule (docs/dev/decisions.rst, package versions); None if refused."""
    minimum = contract_minimum()
    if not minimum:
        print("[release] ERROR: no kMinMajor / kMinMinor in %s" % MINIMUM_SOURCE)
        return None
    base = "0.%d.%d" % minimum
    if not re.match(r"^%s[a-z]*$" % re.escape(base), version):
        print("[release] ERROR: %s does not follow the minimum OzSim %d.%d of this package: release %s, or %sa, %sb... while the "
              "minimum stays" % (version, minimum[0], minimum[1], base, base, base))
        return None
    if not solver_releases(minimum):
        text = "no release of %s %s or later next to %s: release the solver first" % (SOLVER, base, SOLVER_DEV)
        if not has_dest:
            print("[release] ERROR: " + text)
            return None
        print("[release] WARNING: " + text + " (test release with --dest)")
    return "%s-%s+<0.%d" % (SOLVER, base, minimum[0] + 1)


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


def package_py(version, requires):
    return '''name = "%s"
version = "%s"
authors = ["Tristan Cordeboeuf"]
description = "Oz in Maya: femSolver.mll, the Oz Editor host, shelves, AE templates (release: oz.mod + oz/)."
requires = ["%s"]

path = "{root}"


def commands():
    global env
    # oz.mod (at the root of the release) declares the module folder oz: plug-ins, scripts, icons, python, shelves
    env.MAYA_MODULE_PATH.append("{root}")
    # the Python side for a mayapy or a tool that imports oz_maya before Maya loads the modules
    env.PYTHONPATH.append("{root}/oz/python")
''' % (NAME, version, requires)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("version", nargs="?")
    parser.add_argument("--dest", default=None)
    parser.add_argument("--yes", action="store_true")
    args = parser.parse_args()
    version = args.version or dev_version()
    if not version or version == "dev":
        print("[release] ERROR: give a release version (never dev)")
        return 1
    requires = check_versions(version, bool(args.dest))
    if not requires:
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
    print("[release] %s %s (Maya %s) -> %s, requires %s (git %s%s)" % (NAME, version, ", ".join(mayas), dst, requires, sha,
                                                                     ", dirty" if dirty else ""))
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
    open(os.path.join(dst, "package.py"), "w", encoding="utf-8", newline="").write(package_py(version, requires))
    with open(os.path.join(dst, "RELEASE.txt"), "w", encoding="utf-8") as out:
        out.write("%s %s\ndate   : %s\nsource : %s\ngit    : %s%s\nmaya   : %s\nsolver : %s\n" % (
            NAME, version, datetime.datetime.now().strftime("%Y-%m-%d %H:%M"), DEV, sha,
            "\ndirty  : uncommitted changes released" if dirty else "", " ".join(mayas), requires))
    if not ok:
        print("[release] FAILED - see the robocopy errors above (Maya still running?)")
        return 1
    print("[release] %s %s done: %s (rez env %s-%s)" % (NAME, version, dst, NAME, version))
    return 0


if __name__ == "__main__":
    sys.exit(main())
