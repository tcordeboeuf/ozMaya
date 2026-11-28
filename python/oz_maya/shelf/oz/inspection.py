"""
inspection.py - Self intersection reader over the frame range, tGeo channel box visibility
(reference shelf: self intection reader, hide geo nodes).
"""
import maya.cmds as cmds

from .. import _common
from ..paint import weights


def self_intersections(meshes):
    """Faces of each mesh intersecting the same mesh (femFindIntersections -excludeOthers)."""
    return list(_common.eval_mel("femFindIntersections -excludeOthers {}".format(_common.quote(meshes))) or [])


def self_intersection_reader(meshes=None, deltamush=False, frame_in=None, frame_out=None, smooth=1):
    """
    Step from frame_in to frame_out and print the self intersecting faces of the meshes at each frame.
    :param meshes: Meshes to check; the selection when None.
    :param deltamush: Fix the intersecting meshes with a deltaMush painted on the intersecting vertices.
    :param frame_in: First frame; the current frame when None.
    :param frame_out: Last frame; the playback end when None.
    :param smooth: Smooth passes of the deltaMush weights.
    """
    meshes = meshes or cmds.ls(selection=True) or []
    if not meshes:
        _common.warn("Select the meshes to check.")
        return
    frame = cmds.currentTime(query=True) if frame_in is None else frame_in
    if frame_out is None:
        frame_out = cmds.playbackOptions(query=True, max=True)
    cmds.progressWindow(isInterruptable=True, title="Self intersections", minValue=int(frame),
                        maxValue=int(frame_out))
    while frame <= frame_out:
        if cmds.progressWindow(query=True, isCancelled=True):
            print("manually stopped")
            break
        cmds.currentTime(frame)
        cmds.progressWindow(edit=True, progress=int(frame))
        faces = self_intersections(meshes)
        if faces:
            print("\n FRAME : {} \n {}".format(frame, "\n".join(faces)))
            if deltamush:
                to_clean = list(dict.fromkeys(f.split(".")[0] for f in faces))
                clean_self_intersection(to_clean, smooth)
        frame += 1
    cmds.progressWindow(endProgress=True)
    cmds.select(meshes, replace=True)


def self_intersection_reader_fix():
    self_intersection_reader(deltamush=True, smooth=1)


def clean_self_intersection(meshes, smooth=0):
    """Add (or reuse) a deltaMush on each mesh, weighted on its self intersecting vertices."""
    for mesh in meshes:
        faces = [f for f in self_intersections([mesh]) if mesh in f]
        if not faces:
            continue
        vertices = cmds.polyListComponentConversion(faces, fromFace=True, toVertex=True)
        nodes = cmds.listHistory(mesh, pruneDagObjects=True, interestLevel=1) or []
        blend_shapes = [n for n in nodes if cmds.objectType(n) == "blendShape"]
        delta_mushes = [n for n in nodes if cmds.objectType(n) == "deltaMush"]
        if delta_mushes:
            deformer = delta_mushes[0]
            reset = False
        else:
            # created with the blendShapes off so that the deltaMush binds on the neutral shape
            for blend_shape in blend_shapes:
                cmds.setAttr(blend_shape + ".envelope", 0)
            deformer = cmds.deformer(mesh, type="deltaMush")[0]
            cmds.setAttr(deformer + ".displacement", 0)
            for blend_shape in blend_shapes:
                cmds.setAttr(blend_shape + ".envelope", 1)
            reset = True
        # mask grown 1 ring set to 1, then smoothed on the mask shrunk 1 ring (reference shelf PolySelectTraverse 1 / 2)
        weights.set_mask_weights(mesh, deformer, vertices, reset=reset, grow_steps=1, smooth_passes=smooth,
                                 smooth_shrink=1)


def set_geo_historically_interesting(value=False):
    """Show / hide the tGeo nodes in the channel box (isHistoricallyInteresting)."""
    nodes = cmds.ls(type="tGeo") or []
    for node in nodes:
        cmds.setAttr(node + ".isHistoricallyInteresting", int(value))
    _common.info("{} tGeo node(s) {}".format(len(nodes), "shown" if value else "hidden"))
