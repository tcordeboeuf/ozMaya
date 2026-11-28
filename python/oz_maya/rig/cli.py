"""
cli.py - Batch entry point of the rig commands (mayapy, FEMSolver and Ziva in the environment). ::

    mayapy -m oz_maya.rig.cli save <scene.ma> <rig.json> [--source auto|ziva|fem] [--solver NAME]
                                      [--category C]... [--mesh M]... [--invert] [--no-points]
    mayapy -m oz_maya.rig.cli load <scene.ma> <rig.json> <out.ma> [--namespace NS] [--prefix P] [--suffix S]
                                      [--replace REGEX=REPL]... [--category C]... [--mesh M]... [--skip C]... [--update-only]
                                      [--no-interpolation] [--no-align] [--keep-excitation-drivers]
    mayapy -m oz_maya.rig.cli mirror <scene.ma> <out.ma> [--source-side REGEX] [--target-side REPL] [--axis x]
    mayapy -m oz_maya.rig.cli convert <ziva.ma> <fem.ma> [--category C]... [--invert] [--keep-excitation-drivers]
    mayapy -m oz_maya.rig.cli convert-ma <ziva.ma> <fem.ma> [--category C]... [--invert] [--no-excitation-drivers]
                                      (no Ziva plugin: the rig is read from the .ma text)
    mayapy -m oz_maya.rig.cli diff <a.json> <b.json> [--common-attrs]

Exit code 0 on success, 1 on error (diff: 1 when different).
"""
import argparse
import ctypes
import os
import sys

from ._maya import cmds


def _parser():
    parser = argparse.ArgumentParser(prog="oz_maya.rig.cli", description="Save / load / mirror FEM rigs.")
    commands = parser.add_subparsers(dest="command")
    save = commands.add_parser("save")
    save.add_argument("scene")
    save.add_argument("json")
    save.add_argument("--source", default="auto", choices=("auto", "ziva", "fem"))
    save.add_argument("--solver", action="append")
    save.add_argument("--category", action="append")
    save.add_argument("--mesh", action="append")
    save.add_argument("--invert", action="store_true")
    save.add_argument("--no-points", action="store_true", help="store no mesh points and no curve geometry")
    load = commands.add_parser("load")
    load.add_argument("scene")
    load.add_argument("json")
    load.add_argument("output")
    load.add_argument("--namespace")
    load.add_argument("--prefix", default="")
    load.add_argument("--suffix", default="")
    load.add_argument("--replace", action="append", default=[], metavar="REGEX=REPL")
    load.add_argument("--category", action="append")
    load.add_argument("--mesh", action="append")
    load.add_argument("--skip", action="append", default=[], metavar="C",
                      help="category not built (build flag: bones, fats, tissues...)")
    load.add_argument("--update-only", action="store_true")
    load.add_argument("--no-interpolation", action="store_true")
    load.add_argument("--no-align", action="store_true")
    load.add_argument("--keep-excitation-drivers", action="store_true")
    mirror = commands.add_parser("mirror")
    mirror.add_argument("scene")
    mirror.add_argument("output")
    mirror.add_argument("--source-side", default="_L$")
    mirror.add_argument("--target-side", default="_R")
    mirror.add_argument("--axis", default="x")
    convert = commands.add_parser("convert")
    convert.add_argument("scene")
    convert.add_argument("output")
    convert.add_argument("--category", action="append")
    convert.add_argument("--invert", action="store_true")
    convert.add_argument("--keep-excitation-drivers", action="store_true")
    convert_ma = commands.add_parser("convert-ma")
    convert_ma.add_argument("scene")
    convert_ma.add_argument("output")
    convert_ma.add_argument("--category", action="append")
    convert_ma.add_argument("--invert", action="store_true")
    convert_ma.add_argument("--no-excitation-drivers", action="store_true")
    diff = commands.add_parser("diff")
    diff.add_argument("a")
    diff.add_argument("b")
    diff.add_argument("--common-attrs", action="store_true")
    return parser


def _open_scene(path, load_ziva):
    # absolute: Maya resolves relative file paths against the current project, not the working directory
    path = os.path.abspath(path)
    if load_ziva:
        try:
            cmds.loadPlugin("ziva", quiet=True)
        except RuntimeError:
            pass
    if not cmds.pluginInfo("femSolver", query=True, loaded=True):
        cmds.loadPlugin("femSolver", quiet=True)
    # open first: the plug-ins the scene requires (Arnold...) are loaded by the scene itself
    cmds.file(path, open=True, force=True)


def _save_scene(path):
    cmds.file(rename=os.path.abspath(path))
    cmds.file(save=True, type="mayaAscii", force=True)
    print("[FemRig] saved " + os.path.abspath(path))


def _print_report(report):
    for kind in ("skipped", "remapped", "warnings"):
        for line in getattr(report, kind):
            print("    {} {}".format(kind, line))
    print("[FemRig] {}".format(report.summary()))


def terminate(status):
    """
    End mayapy without the process cleanup: once femSolver is loaded, Maya crashes in its static cleanup at exit
    (DynSlice TnClothShape::sCleanupClass) and shows its error report. TerminateProcess skips the cleanup and keeps the
    exit code.
    """
    sys.stdout.flush()
    sys.stderr.flush()
    if sys.platform == "win32":
        kernel32 = ctypes.WinDLL("kernel32")
        kernel32.GetCurrentProcess.restype = ctypes.c_void_p
        kernel32.TerminateProcess.argtypes = [ctypes.c_void_p, ctypes.c_uint]
        kernel32.TerminateProcess(kernel32.GetCurrentProcess(), status & 0xFFFFFFFF)
    os._exit(status)


def main(argv):
    from . import commands
    from .builder import Builder
    from oz.rig.naming import NameMapper, SideRule

    args = _parser().parse_args(argv)
    if args.command == "save":
        _open_scene(args.scene, args.source in ("auto", "ziva"))
        _, report = commands.save(os.path.abspath(args.json), solvers=args.solver, meshes=args.mesh,
                                  categories=args.category, invert=args.invert, store_points=not args.no_points,
                                  source=args.source)
        _print_report(report)
    elif args.command == "load":
        _open_scene(args.scene, False)
        mapper = NameMapper(namespace=args.namespace, prefix=args.prefix, suffix=args.suffix,
                            regex=[tuple(r.split("=", 1)) for r in args.replace])
        report = commands.load(os.path.abspath(args.json), categories=args.category, meshes=args.mesh,
                               mapper=None if mapper.is_identity() else mapper, update_only=args.update_only,
                               interpolate=not args.no_interpolation and "auto", align=not args.no_align,
                               keep_drivers=args.keep_excitation_drivers, **dict((flag, False) for flag in args.skip))
        _print_report(report)
        _save_scene(args.output)
    elif args.command == "mirror":
        _open_scene(args.scene, False)
        report = commands.mirror(rule=SideRule(args.source_side, args.target_side), axis=args.axis)
        _print_report(report)
        _save_scene(args.output)
    elif args.command == "convert":
        _open_scene(args.scene, True)
        _, report = commands.convert_ziva(categories=args.category, invert=args.invert,
                                          keep_drivers=args.keep_excitation_drivers)
        _print_report(report)
        _save_scene(args.output)
    elif args.command == "convert-ma":
        _, report = commands.convert_ziva_ma(os.path.abspath(args.scene), categories=args.category, invert=args.invert,
                                             keep_drivers=not args.no_excitation_drivers)
        _print_report(report)
        _save_scene(args.output)
    elif args.command == "diff":
        differences = Builder().read(os.path.abspath(args.a)).diff(Builder().read(os.path.abspath(args.b)),
                                                                   common_attrs_only=args.common_attrs)
        for line in differences:
            print(line)
        print("{} difference(s)".format(len(differences)))
        return 1 if differences else 0
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    import maya.standalone
    maya.standalone.initialize(name="python")
    try:
        status = main(sys.argv[1:])
    except SystemExit as exc:
        status = exc.code or 0
    except RuntimeError as exc:
        print("[FemRig] failed: {}".format(exc))
        status = 1
    terminate(status)
