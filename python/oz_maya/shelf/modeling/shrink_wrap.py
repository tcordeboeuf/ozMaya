"""
shrink_wrap.py - Push a mesh out of another one with a shrinkWrap painted on the intersecting vertices
(reference shelf: shrinkWrap button). Intersections found by femFindIntersections.
"""
import maya.cmds as cmds

from .. import _common
from ..paint import paint
from ..paint import weights


def clean_intersection(meshes=None, smooth=5):
    """
    Select the mesh to fix then the reference mesh: add a shrinkWrap (projection 4, toward the reference) weighted
    1 on the intersecting vertices, then smoothed.
    :return: The shrinkWrap deformer, None when nothing intersects.
    """
    meshes = meshes or cmds.ls(selection=True) or []
    if len(meshes) < 2:
        _common.warn("Select the mesh to fix then the reference mesh.")
        return None
    faces = _common.eval_mel("femFindIntersections -excludeSelf {}".format(_common.quote(meshes[:2]))) or []
    faces = weights.on_mesh(faces, meshes[0])
    if not faces:
        _common.info("No intersection between {} and {}.".format(meshes[0], meshes[1]))
        return None
    with _common.undo_chunk():
        vertices = cmds.polyListComponentConversion(faces, fromFace=True, toVertex=True)
        deformer = cmds.deformer(meshes[0], type="shrinkWrap", name=meshes[0].split("|")[-1] + "_shrinkWrap")[0]
        cmds.setAttr(deformer + ".projection", 4)
        cmds.connectAttr(meshes[1] + ".worldMesh[0]", deformer + ".targetGeom")
        weights.set_mask_weights(meshes[0], deformer, vertices, smooth_passes=smooth)
        cmds.select(deformer, replace=True)
    return deformer


def paint_shrink_wrap():
    """Open the weights paint tool of the shrinkWrap of the selected mesh."""
    selection = cmds.ls(selection=True) or []
    if not selection:
        _common.warn("Select a mesh with a shrinkWrap.")
        return
    history = cmds.listHistory(selection[0]) or []
    wraps = [n for n in history if cmds.objectType(n, isAType="shrinkWrap")]
    if not wraps:
        _common.warn("{} has no shrinkWrap".format(selection[0]))
        return
    paint.open_deformer_paint("shrinkWrap", wraps[0])
