"""
mesh_tools.py - Sculpt tools, border selection, remesh, geometry cache and camera shortcuts (reference shelf MEL buttons).
"""
import maya.cmds as cmds
import maya.mel as mel


def sculpt_tool(tool):
    """
    Activate a sculpt runtime command.
    :param tool: Runtime command name, e.g. "SetMeshGrabTool", "SculptMeshUnfreezeAll", "ConvertToFrozen".
    """
    mel.eval(tool)


def select_border():
    """Constrain the selection to the border vertices (double click: reset_select_constraint)."""
    mel.eval("resetPolySelectConstraint;")
    cmds.polySelectConstraint(where=1, mode=2, border=True, shell=False)


def reset_select_constraint():
    mel.eval("resetPolySelectConstraint;")


def remesh():
    mel.eval("PolyRemesh;")


def retopo():
    mel.eval("PolyRetopo;")


def clear_geometry_cache():
    """Delete the geometry cache of the selection (cache files kept)."""
    mel.eval('deleteCacheFile 3 { "keep", "", "geometry" };')


def set_persp_focal_length(value):
    cmds.setAttr("perspShape.focalLength", value)
