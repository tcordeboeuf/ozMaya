"""
build.py - Configure, build and install femSolver.mll of one Maya version into <ozMaya>/plug-ins/<version>.

    python cpp/build.py --maya-version 2026 [--solver-root DIR] [--keep]

Built against the installed solver SDK (<solver>/lib/cmake/OzSolver: headers, OzMeshTools.lib, OzHostCommon.lib), never against
the solver sources: --solver-root, else OZ_SOLVER_ROOT (set by the solver rez package), else FEMSolver dev. The build folder
cpp/build/build.<version> is emptied first unless --keep (needed after adding or renaming a .cpp: the source list is read at
configure time). The 2026 build also makes the standalone test test_oz_draw_renderer (tools/run_tests.py).
"""
import argparse
import os
import shutil
import subprocess
from pathlib import Path

CPP_DIR = Path(__file__).resolve().parent
DEFAULT_SOLVER = Path("F:/rez_env/packages/soleuProd/FEMSolver/dev")


def run(cmd, cwd):
    print("RUN:", " ".join(str(c) for c in cmd), flush=True)
    subprocess.check_call([str(c) for c in cmd], cwd=str(cwd))


def main(maya_version, solver_root=None, keep=False):
    solver_root = Path(solver_root or os.environ.get("OZ_SOLVER_ROOT") or DEFAULT_SOLVER)
    sdk = solver_root / "lib" / "cmake" / "OzSolver"
    if not (sdk / "OzSolverConfig.cmake").is_file():
        raise SystemExit("%s has no solver SDK (lib/cmake/OzSolver): build and install the solver first" % solver_root)
    build_dir = CPP_DIR / "build" / ("build." + maya_version)
    if build_dir.exists() and not keep:
        shutil.rmtree(build_dir, ignore_errors=True)
    build_dir.mkdir(parents=True, exist_ok=True)
    run(["cmake", "-DMAYA_VERSION=" + maya_version, "-DOzSolver_DIR=" + sdk.as_posix(), CPP_DIR.as_posix()], build_dir)
    run(["cmake", "--build", ".", "--config", "Release", "--parallel"], build_dir)
    run(["cmake", "--install", ".", "--config", "Release", "--prefix", CPP_DIR.parent.as_posix()], build_dir)
    print("femSolver.mll installed into", CPP_DIR.parent / "plug-ins" / maya_version)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--maya-version", required=True, help="2023, 2026")
    parser.add_argument("--solver-root", default=None, help="solver package holding the SDK (default: OZ_SOLVER_ROOT, FEMSolver dev)")
    parser.add_argument("--keep", action="store_true", help="keep the build folder (no reconfigure from scratch)")
    options = parser.parse_args()
    main(options.maya_version, options.solver_root, options.keep)
