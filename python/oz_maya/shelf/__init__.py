"""
oz_maya.shelf - Scripts of the Oz Home shelf (shelves/shelf_OzHome.mel).

Each shelf button imports its module at click time, so reload_all() (shelf Reload button) is enough to pick up
an edited script without restarting Maya.

Layout:
    oz/        Oz rig tools (solver, tissue, attachment, fiber / line of action, tets, material, rig edit, inspection)
    paint/     Artisan paint helpers
    modeling/  Mesh / sculpt / cleanup tools (no Oz dependency)
    ui/        Windows (Oz Muscle Builder)
    external   Calls to the libraries outside the package (studio scripts, GoZ)
"""
import importlib
import sys

import maya.api.OpenMaya as om

_PACKAGE = __name__
# Reloaded first: every other shelf module depends on them
_BASE_MODULES = (_PACKAGE + "._common", _PACKAGE + ".external", "oz_maya.tools.fem_actions")


def _ordered_modules():
    """Loaded shelf modules: base modules, then sub-packages, then their modules (dependencies first)."""
    names = [n for n in sys.modules if n.startswith(_PACKAGE + ".") and sys.modules[n] is not None]
    names = [n for n in names if n not in _BASE_MODULES]
    # packages (__init__) before their modules, ui last (it imports the oz modules)
    names.sort(key=lambda n: (".ui" in n, n.count("."), n))
    base = [n for n in _BASE_MODULES if n in sys.modules]
    return base + names


def reload_all():
    """
    Reload every loaded shelf script and the loaded external libraries.
    :return: Names of the reloaded modules.
    """
    from . import external

    reloaded = []
    for name in _ordered_modules():
        importlib.reload(sys.modules[name])
        reloaded.append(name)
    for name in external.EXTERNAL_MODULES:
        if sys.modules.get(name) is not None:
            importlib.reload(sys.modules[name])
            reloaded.append(name)
    importlib.reload(sys.modules[_PACKAGE])
    om.MGlobal.displayInfo("[OzShelf] reloaded {} module(s): {}".format(len(reloaded), ", ".join(reloaded)))
    return reloaded
