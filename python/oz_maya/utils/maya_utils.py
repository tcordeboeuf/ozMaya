"""
maya_utils.py - Generic Maya utilities for the FEM pipeline.
"""
import os
import sys
import tempfile

import maya.cmds as cmds
import maya.mel as mel


def fem_log_path():
    """Path of the FEM log written by the plug-in: OZ_LOG_FILE when set, else fem_solver_crash.log at the root of this package
    (Windows), else in the temporary folder (the rule of FEMLog.cpp: only Windows finds the package of the loaded module)."""
    if os.environ.get("OZ_LOG_FILE"):
        return os.environ["OZ_LOG_FILE"]
    if sys.platform != "win32":
        return os.path.join(tempfile.gettempdir(), "fem_solver_crash.log")
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
    return os.path.join(root, "fem_solver_crash.log")


# Artisan MEL procedures used by the paint tools and the script defining each one. Maya sources them only when the
# Paint Attributes tool is first opened: calling them before fails with "Cannot find procedure".
_ARTISAN_PROCS = (
    ("artAttrToolScript", "artAttrToolScript.mel"),
    ("artSetToolAndSelectAttr", "artAttrCreateMenuItems.mel"),
    ("artAttrInitPaintableAttr", "artAttrInitPaintableAttr.mel"),
    ("artAttrPaintOperation", "artAttrCallback.mel"),
    ("artAttrPaintMenu", "artAttrPaintMenu.mel"),
    ("artAttrValues", "artAttrValues.mel"),
)


def next_free_array_index(node, attr):
    """
    Return the next free index of an array attribute.
    :param node: str
    :param attr: str
    :return: int
    """
    existing = cmds.getAttr(f"{node}.{attr}", multiIndices=True) or []
    return (max(existing) + 1) if existing else 0


def ensure_artisan():
    """
    Source the Artisan attribute paint scripts that are not loaded yet (fresh Maya session where the
    Paint Attributes tool was never opened), so that artSetToolAndSelectAttr & co can be called.
    """
    for proc, script in _ARTISAN_PROCS:
        if not mel.eval('exists "{}"'.format(proc)):
            mel.eval('source "{}"'.format(script))
