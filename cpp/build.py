"""
build.py - Configure, build and install femSolver.mll of one Maya version into <ozMaya>/plug-ins/<version>.

    python cpp/build.py --maya-version 2026 [--solver-root DIR] [--keep]

Built against the installed solver SDK (<solver>/lib/cmake/OzSolver: headers, OzMeshTools.lib, OzHostCommon.lib), never against
the solver sources: --solver-root, else OZ_SOLVER_ROOT (set by the solver rez package), else FEMSolver dev. The build folder
cpp/build/build.<version> is emptied first unless --keep (needed after adding or renaming a .cpp: the source list is read at
configure time). The 2026 build also makes the standalone test test_oz_draw_renderer (tools/run_tests.py, Windows).
Linux: Ninja, Release, Maya and its devkit from MAYA_LOCATION / MAYA_DEVKIT_LOCATION (rez packages maya, mayaDevkit); the
plug-in is femSolver.so. --build-dir / --prefix: another build folder / install prefix (the Linux build compiles a copy of the
sources on the Linux disk).
"""
import argparse
import os
import shutil
import subprocess
from pathlib import Path

CPP_DIR = Path(__file__).resolve().parent
DEFAULT_SOLVER = Path("F:/rez_env/packages/soleuProd/ozSolver/dev")


def run(cmd, cwd):
    print("RUN:", " ".join(str(c) for c in cmd), flush=True)
    subprocess.check_call([str(c) for c in cmd], cwd=str(cwd))


def main(maya_version, solver_root=None, keep=False, build_dir=None, prefix=None):
    solver_root = Path(solver_root or os.environ.get("OZ_SOLVER_ROOT") or DEFAULT_SOLVER)
    sdk = solver_root / "lib" / "cmake" / "OzSolver"
    if not (sdk / "OzSolverConfig.cmake").is_file():
        raise SystemExit("%s has no solver SDK (lib/cmake/OzSolver): build and install the solver first" % solver_root)
    build_dir = Path(build_dir) if build_dir else CPP_DIR / "build" / ("build." + maya_version)
    prefix = Path(prefix) if prefix else CPP_DIR.parent
    if build_dir.exists() and not keep:
        shutil.rmtree(build_dir, ignore_errors=True)
    build_dir.mkdir(parents=True, exist_ok=True)
    generator = [] if os.name == "nt" else ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"]
    run(["cmake"] + generator + ["-DMAYA_VERSION=" + maya_version, "-DOzSolver_DIR=" + sdk.as_posix(), CPP_DIR.as_posix()], build_dir)
    run(["cmake", "--build", ".", "--config", "Release", "--parallel"], build_dir)
    run(["cmake", "--install", ".", "--config", "Release", "--prefix", prefix.as_posix()], build_dir)
    print("femSolver.%s installed into" % ("mll" if os.name == "nt" else "so"), prefix / "plug-ins" / maya_version)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--maya-version", required=True, help="2023, 2026")
    parser.add_argument("--solver-root", default=None, help="solver package holding the SDK (default: OZ_SOLVER_ROOT, FEMSolver dev)")
    parser.add_argument("--keep", action="store_true", help="keep the build folder (no reconfigure from scratch)")
    parser.add_argument("--build-dir", default=None, help="build folder (default cpp/build/build.<version>)")
    parser.add_argument("--prefix", default=None, help="install prefix (default: the package folder of these sources)")
    options = parser.parse_args()
    main(options.maya_version, options.solver_root, options.keep, options.build_dir, options.prefix)
