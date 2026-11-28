"""
solver.py - Solver on / off, reset, tet display (reference shelf: solver activation, cache clear, show tets).
"""
import maya.cmds as cmds

from .. import _common


def toggle_enable():
    """Toggle tSolverTransform.enable on every solver (off: nothing simulated)."""
    solvers = _common.solvers()
    if not solvers:
        _common.warn("No solver in the scene.")
        return
    state = not cmds.getAttr(solvers[0] + ".enable")
    for solver in solvers:
        cmds.setAttr(solver + ".enable", state)
    _common.in_view("solver enable" if state else "solver disable")


def reset():
    """
    Go back to the solver start frame: the SOFA scene is released and rebuilt on the next step.
    Oz keeps no cache (equivalent of a cache clear).
    """
    solvers = _common.solvers()
    if not solvers:
        _common.warn("No solver in the scene.")
        return
    start = cmds.getAttr(solvers[0] + ".startFrame")
    cmds.currentTime(start)
    _common.in_view("solver reset (frame {})".format(start))


def toggle_tets_display():
    """Toggle tSolverDraw.showTets (reference solver showTetMeshes)."""
    draws = _common.draw_nodes()
    if not draws:
        _common.warn("No tSolverDraw in the scene.")
        return
    state = not cmds.getAttr(draws[0] + ".showTets")
    for draw in draws:
        cmds.setAttr(draw + ".showTets", state)
    _common.in_view("tets enable" if state else "tets disable")
