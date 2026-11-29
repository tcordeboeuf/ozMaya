# ozMaya

Oz in Maya: the plug-in `femSolver.mll` (the Oz nodes, the `fem` / `femExport` / `femCache` commands, the VP2 draw), the Python side
`oz_maya` (rig builder and rig commands, `.ozscene` export, Oz Editor host, menus, shelf tools), the attribute-editor templates,
the shelf and the Maya-only icons. The plug-in is thin: it collects the Maya data and writes the results back; every law and
every file format is in the solver package (`OzSim.dll`, the Python layer `oz`).

## Layout

| Folder | Content |
|---|---|
| `cpp/` | `femSolver.mll` sources (`src/`, `include/`), `cmake/FindMaya.cmake`, `tests/` (`test_oz_draw_renderer`), `build.py` |
| `python/oz_maya/` | rig builder (`rig/`), `scene_export`, `ui/`, `tools/`, `shelf/`, `utils/` |
| `python/fem_solver/` | the former module names, kept for one version (`fem_solver.X` is `oz.X` or `oz_maya.X`) |
| `scripts/` | MEL attribute-editor templates (`AEt*Template.mel`) |
| `shelves/`, `icons/` | the OzHome shelf and the Maya-only icons (`out_*`, shelf buttons); the Oz node icons come from the solver |
| `plug-ins/<maya>/` | the built `femSolver.mll`, one folder per Maya version (not versioned) |
| `femSolver.mod` | Maya module file: picks `plug-ins/<MAYAVERSION>` |

## Dependencies

| Dependency | Version | Used for |
|---|---|---|
| **Oz solver** (rez package `ozSolver`) | dev (OzSim 0.43 or later, same major) | at build: its SDK (`<solver>/lib/cmake/OzSolver`: headers, `OzMeshTools.lib`, `OzHostCommon.lib`); at run time: `<OZ_SOLVER_ROOT>/bin` (OzSim.dll and the DLLs), the Python layer `oz`, the Oz node icons |
| Autodesk Maya + devkit | 2023 and 2026 (one `.mll` per version) | `femSolver.mll` (Maya libraries and the Qt of Maya) |
| Visual Studio 2022 (MSVC v143) | 17.x | build |
| CMake | 3.26 or later | build |
| Python | the one of Maya (mayapy 3.9 / 3.11) | `oz_maya`, run time; any Python 3.9+ for `cpp/build.py` |

The plug-in links Maya only: the solver DLLs are loaded at run time (`LoadLibraryExW`), found in `<OZ_SOLVER_ROOT>/bin`, and their
version is checked (minimum `OzSim 0.43`, same major). Nothing of the solver sources is read by the build.

**Rez package:** `requires = ["ozSolver-dev"]` (a release requires `ozSolver-<min>+<max>`, never dev). It adds `MAYA_MODULE_PATH`,
`MAYA_SHELF_PATH`, `XBMLANGPATH` (its icons, then `$OZ_SOLVER_ROOT/icons`) and `PYTHONPATH` (`python`, `scripts`).

**Extensions:** another package extends the Maya side (a section of the FEM Transfer menu, a rig source) by appending one of its
modules to the shared list `OZ_MAYA_EXTENSIONS` in its `package.py`; `oz_maya.extensions.load()` imports each one and calls its
`install()` when the plug-in builds its menus and before a rig save picks its source. Never a `userSetup.py`: Maya runs only the
first one of `sys.path`.

## Build and test

```bash
python cpp/build.py --maya-version 2026        # then 2023: plug-ins/<maya>/femSolver.mll (cpp/build/build.<maya>)
python tools/run_tests.py                      # test_oz_draw_renderer (no Maya needed to run it)
```

Run Maya with `rez env maya-2026_plugin maya_local-2026 ozSolver-dev ozMaya-dev -- maya`. The Maya harness and the rig tests live
in the solver package (`tools/oz_sim_harness/run_harness.py --maya 2026`). The documentation is the site of the solver package.
