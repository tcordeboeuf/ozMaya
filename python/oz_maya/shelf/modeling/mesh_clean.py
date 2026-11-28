"""
mesh_clean.py - Mesh cleanup and mirror (reference shelf: clean, mirror mesh and their menus).
"""
import functools
import re

import maya.cmds as cmds
import maya.mel as mel

from .. import _common

_AXES = ("x", "y", "z")
_CHANNELS = ("t", "r", "s")


def _undoable(func):
    """One undo step per call of a public entry point."""
    @functools.wraps(func)
    def wrapper(*args, **kwargs):
        with _common.undo_chunk():
            return func(*args, **kwargs)
    return wrapper


def _unlock_transform(obj):
    for channel in _CHANNELS:
        for axis in _AXES:
            cmds.setAttr("{}.{}{}".format(obj, channel, axis), lock=False)


def _delete_orig_shapes(obj):
    origs = cmds.ls(obj + "ShapeOrig*")
    if origs:
        cmds.delete(origs)


@_undoable
def clean():
    """Unlock, freeze, bake the history (tweak + DeleteHistory), set to face normal, delete the intermediate shapes."""
    selection = cmds.ls(selection=True) or []
    if not selection:
        _common.warn("Select meshes.")
        return
    for obj in selection:
        _unlock_transform(obj)
    cmds.makeIdentity(selection, apply=True, translate=True, rotate=True, scale=True)
    cmds.deformer(selection, type="tweak")
    mel.eval("polySetToFaceNormal;")
    mel.eval("DeleteHistory;")
    for shape in cmds.listRelatives(selection, shapes=True, fullPath=True) or []:
        if cmds.getAttr(shape + ".intermediateObject"):
            cmds.delete(shape)


@_undoable
def clean_keep_transform():
    """Bake the history and face normals of each selected mesh, transforms untouched."""
    for obj in cmds.ls(selection=True) or []:
        cmds.deformer(obj, type="tweak")
        cmds.polySetToFaceNormal(obj)
        cmds.select(obj, replace=True)
        mel.eval("DeleteHistory;")
        if cmds.ls(obj + "ShapeOrig*"):
            _delete_orig_shapes(obj)
        else:
            print("{} has no ShapeOrig".format(obj))


@_undoable
def delete_unused_orig_shapes():
    """Delete the intermediate shapes of the selection that have no connection."""
    for shape in cmds.listRelatives(cmds.ls(selection=True) or [], shapes=True, fullPath=True) or []:
        if cmds.getAttr(shape + ".intermediateObject") and not cmds.listConnections(shape):
            print(shape)
            cmds.delete(shape)


@_undoable
def move_pivot_to_origin():
    for obj in cmds.ls(selection=True) or []:
        cmds.xform(obj, pivots=[0, 0, 0], worldSpace=True)


@_undoable
def mirror_and_clean():
    """Mirror the selected meshes across X (scaleX -1), freeze and bake the history."""
    selection = cmds.ls(selection=True) or []
    if not selection:
        _common.warn("Select meshes.")
        return
    for obj in selection:
        _unlock_transform(obj)
        _delete_orig_shapes(obj)
        cmds.setAttr(obj + ".sx", -1)
    cmds.makeIdentity(selection, apply=True, translate=True, rotate=True, scale=True, normal=0, preserveNormals=True)
    cmds.deformer(selection, type="tweak")
    mel.eval("DeleteHistory;")


@_undoable
def connect_shape():
    """Drive the second selected mesh with the first one (outMesh -> inMesh)."""
    selection = cmds.ls(selection=True) or []
    if len(selection) < 2:
        _common.warn("Select the driver mesh then the driven mesh.")
        return
    cmds.connectAttr(selection[0] + ".outMesh", selection[1] + ".inMesh", force=True)


@_undoable
def mirror_group(groups=None, source="l_", target="r_"):
    """
    Duplicate each selected group, rename source -> target in its hierarchy, mirror it across X and bake.
    Namespaced groups keep their namespace (duplicates are created in the current namespace).
    """
    for group in groups or cmds.ls(selection=True) or []:
        group = cmds.ls(group, long=True)[0]
        original = group.split("|")[-1]
        namespace = original.rpartition(":")[0]
        cmds.select(cmds.duplicate(group, returnRootsOnly=True), replace=True)
        mel.eval('searchReplaceNames "{}" "{}" "hierarchy";'.format(source, target))
        mirrored = cmds.ls(selection=True, long=True)[0]
        mirrored = cmds.ls(cmds.rename(mirrored, _final_name(mirrored.split("|")[-1], original, namespace)), long=True)[0]
        # deepest first: renaming a node changes the long names of its descendants only
        for child in sorted(cmds.listRelatives(mirrored, allDescendents=True, type="transform", fullPath=True) or [],
                            key=lambda n: -n.count("|")):
            name = child.split("|")[-1]
            if namespace and not name.startswith(namespace + ":"):
                child = cmds.ls(cmds.rename(child, namespace + ":" + name.rpartition(":")[2]), long=True)[0]
        for node in [mirrored] + (cmds.listRelatives(mirrored, allDescendents=True, type="transform", fullPath=True) or []):
            _unlock_transform(node)
            _delete_orig_shapes(node)
        cmds.setAttr(mirrored + ".sx", -1)
        cmds.select(mirrored, replace=True)
        cmds.makeIdentity(apply=True, translate=True, rotate=True, scale=True, normal=0, preserveNormals=True)
        cmds.deformer(type="tweak")
        mel.eval("DeleteHistory;")


def _final_name(name, original, namespace):
    """Name of the mirrored group: namespace of the source kept (not doubled), the numeric suffix added by the duplicate removed."""
    base = name.rpartition(":")[2]
    if re.search(r"\d+$", base) and not re.search(r"\d+$", original):
        base = re.sub(r"\d+$", "", base)
    return namespace + ":" + base if namespace else base
