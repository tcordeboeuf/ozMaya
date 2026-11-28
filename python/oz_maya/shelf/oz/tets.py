"""
tets.py - Tet mesh resolution and refinement paint (reference shelf: tets button and its menu).
"""
import maya.cmds as cmds

from ...tools import fem_actions
from .. import _common
from ..paint import weights


def select_all():
    """Select the tTets connected to the selection (whole scene when nothing is selected)."""
    _common.select_or_warn(_common.query("tTets"), "No tTets found.")


def scale_tet_size(mult):
    """
    Multiply tetSize of the selected tTets (else of the tTets of the selection / scene).
    tetSize 0 means automatic: such nodes are skipped.
    """
    nodes = _common.selected_or_query("tTets")
    if not nodes:
        _common.warn("No tTets found.")
        return
    for node in nodes:
        size = cmds.getAttr(node + ".tetSize")
        if size <= 0.0:
            _common.warn("{}.tetSize is 0 (automatic): set a size first.".format(node))
            continue
        cmds.setAttr(node + ".tetSize", size * mult)
    _common.info("tetSize x{} on {} node(s)".format(mult, len(nodes)))


def init_refinement_paint(value=0.5):
    """Set the tTets refinement weights of each selected mesh to value, then open the paint tool on the first."""
    meshes = cmds.ls(selection=True, transforms=True) or []
    if not meshes:
        _common.warn("Select tissue meshes.")
        return
    for mesh in meshes:
        nodes = _common.query("tTets", [mesh])
        if nodes:
            weights.flood_weights(nodes[0], mesh, value, index=0)
        else:
            _common.warn("{} has no tTets.".format(mesh))
    cmds.select(meshes[0], replace=True)
    fem_actions.paint_tet_refinement_weights()
