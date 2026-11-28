"""
fem_hud.py - Maya heads-up display of the solvers: runup weight and simulation cache (tCache) status.

Installed with the FEM menus on plugin load (visible unless turned off, optionVar femSolverHud) and removed on unload.
Maya stacks the rows itself: no overlap whatever the viewport or the display scaling.
"""
import maya.cmds as cmds

from ..tools import solver_status

OPTION_VAR = "femSolverHud"
SECTION = 4   # top right
# (HUD name, status function), top to bottom
_ROWS = (
    ("femSolverRunupHud", solver_status.runup_status),
    ("femSolverCacheHud", solver_status.cache_status),
)


def is_visible():
    """HUD preference (on by default)."""
    if not cmds.optionVar(exists=OPTION_VAR):
        return True
    return bool(cmds.optionVar(query=OPTION_VAR))


def remove():
    """Remove the solver HUD rows."""
    for name, _ in _ROWS:
        if cmds.headsUpDisplay(name, exists=True):
            cmds.headsUpDisplay(name, remove=True)


def show():
    """(Re)create the solver HUD rows, re-evaluated at every viewport refresh."""
    remove()
    for name, func in _ROWS:
        cmds.headsUpDisplay(
            name,
            section=SECTION,
            block=cmds.headsUpDisplay(nextFreeBlock=SECTION),
            blockSize="small",
            label="",
            dataFontSize="small",
            command=func,
            attachToRefresh=True,
        )


def install():
    """Called with the FEM menus: shows the HUD unless the user turned it off."""
    if is_visible():
        show()


def set_visible(visible):
    """Show / hide the solver HUD and remember the choice."""
    cmds.optionVar(intValue=(OPTION_VAR, int(bool(visible))))
    if visible:
        show()
    else:
        remove()
