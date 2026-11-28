"""
external.py - Calls to the libraries that live outside the Oz package (studio scripts, GoZ).

They are imported at call time (never at module load): a missing library only disables its own button.
Studio scripts: //soleuNas/work/00_SERVICE/pythonScript/maya (must be on PYTHONPATH).
"""
import importlib

from . import _common

# Loaded on demand, reloaded by the shelf Reload button (see shelf.reload_all).
# zLineOfActionUtils is ported in shelf/oz/line_of_action_utils.py.
EXTERNAL_MODULES = ("intersectionSolver", "quadPatcher", "muscleTool")

GOZ_SCRIPT = "C:/Users/Public/Pixologic/GoZApps/Maya/GoZBrushFromMaya.mel"


def _import(name):
    try:
        return importlib.import_module(name)
    except (ImportError, SyntaxError) as exc:
        # SyntaxError: Python 2 only script loaded in a Python 3 Maya
        _common.error("external library '{}' unavailable: {}".format(name, exc))
        return None


def intersection_solver():
    module = _import("intersectionSolver")
    if module:
        module.intersectionSolver()


def quad_patcher():
    module = _import("quadPatcher")
    if module:
        module.quadPatcherUI()


def muscle_tool():
    module = _import("muscleTool")
    if module:
        module.muscleTool()


def goz():
    """Send the selection to ZBrush (GoZ)."""
    _common.eval_mel('source "{}";'.format(GOZ_SCRIPT))
