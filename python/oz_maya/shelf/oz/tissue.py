"""
tissue.py - Tissue creation and batch edits (reference shelf: tissue button and its menu).
"""
import maya.cmds as cmds

from ...tools import fem_actions
from .. import _common


def create():
    """Add the selected meshes as tissues (fem -tissue)."""
    fem_actions.add_tissues()


def select_all():
    """Select the tissues connected to the selection (whole scene when nothing is selected)."""
    _common.select_or_warn(_common.query("tTissue"), "No tTissue found.")


def set_side_enable(prefix="r_", value=False):
    """
    Enable / disable the tissues of one side, by name prefix (<mesh>_tTissue naming).
    :param prefix: Name prefix of the side, e.g. ``r_``.
    :param value: New tTissue.enable value.
    """
    tissues = cmds.ls(prefix + "*", type="tTissue") or []
    if not tissues:
        _common.warn("No tTissue named {}*".format(prefix))
        return
    _common.set_attr_all(tissues, "enable", value)


def set_inertial_damping(value=1.0, prefix=""):
    """Set inertialDamping on every tissue (optionally only those named prefix*)."""
    tissues = cmds.ls(prefix + "*", type="tTissue") or []
    _common.set_attr_all(tissues, "inertialDamping", value)
