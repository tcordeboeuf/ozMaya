"""
material.py - Material selection and batch edits (reference shelf: material button).
"""
import maya.cmds as cmds

from .. import _common

DEFAULT_POISSON = 0.4


def select_all():
    """Select the tMaterial connected to the selection (whole scene when nothing is selected)."""
    _common.select_or_warn(_common.query("tMaterial"), "No tMaterial found.")


def set_poisson_if_default(value=0.25):
    """Set poissonsRatio on the selected tMaterial still at the default value (0.4)."""
    nodes = cmds.ls(selection=True, type="tMaterial") or []
    if not nodes:
        _common.warn("Select tMaterial nodes.")
        return
    changed = [n for n in nodes if abs(cmds.getAttr(n + ".poissonsRatio") - DEFAULT_POISSON) < 1e-6]
    _common.set_attr_all(changed, "poissonsRatio", value)
