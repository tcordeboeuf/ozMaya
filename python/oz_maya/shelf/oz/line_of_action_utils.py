"""
line_of_action_utils.py - Closest mesh lookup and riveting of transforms on meshes.
Port of the studio script zLineOfActionUtils (//soleuNas/work/00_SERVICE/pythonScript/maya): Python 3,
maya.api.OpenMaya, and the rivet.mel locator replaced by a native uvPin node (no MEL script dependency).
"""
import maya.cmds as cmds
import maya.api.OpenMaya as om

from .. import _common


def _mesh_shape(obj):
    """Visible mesh shape of a transform (or the mesh itself), None when it is not a mesh."""
    if cmds.nodeType(obj) == "mesh":
        return obj
    shapes = cmds.listRelatives(obj, shapes=True, noIntermediate=True, fullPath=True, type="mesh") or []
    return shapes[0] if shapes else None


def _fn_mesh(shape):
    sel = om.MSelectionList()
    sel.add(shape)
    return om.MFnMesh(sel.getDagPath(0))


def _pivot(transform):
    return om.MPoint(cmds.xform(transform, query=True, rotatePivot=True, worldSpace=True))


def split_meshes(objects):
    """
    Split a list into meshes and other transforms.
    :return: ({mesh: MFnMesh}, [transforms]).
    """
    meshes = {}
    transforms = []
    for obj in objects:
        shape = _mesh_shape(obj)
        if shape:
            meshes[obj] = _fn_mesh(shape)
        else:
            transforms.append(obj)
    return meshes, transforms


def closest_point(point, meshes):
    """
    Closest point to point over all the meshes.
    :param meshes: {mesh: MFnMesh}.
    :return: (mesh, MPoint) or (None, None).
    """
    best = (None, None)
    best_distance = None
    for mesh, fn_mesh in meshes.items():
        found, _ = fn_mesh.getClosestPoint(point, om.MSpace.kWorld)
        distance = found.distanceTo(point)
        if best_distance is None or distance < best_distance:
            best_distance = distance
            best = (mesh, found)
    return best


def find_closest_mesh(objects):
    """
    Closest mesh to the pivot of the first transform of objects (zLineOfActionUtils.find_Closest_Mesh).
    :param objects: Transforms and candidate meshes, in any order.
    :return: Mesh name or None.
    """
    meshes, transforms = split_meshes(objects)
    if not meshes or not transforms:
        return None
    return closest_point(_pivot(transforms[0]), meshes)[0]


def _orig_shape(mesh):
    """Intermediate (rest) shape feeding the deformation chain of mesh, None when the mesh is not deformed."""
    for shape in cmds.listRelatives(mesh, shapes=True, fullPath=True, type="mesh") or []:
        if cmds.getAttr(shape + ".intermediateObject") and not cmds.listConnections(shape + ".inMesh"):
            return shape
    return None


def rivet(transform, mesh, point):
    """
    Rivet locator <transform>_rivet following the mesh surface at point (uvPin on the closest UV), with
    the transform parented under it.
    :return: The rivet locator, None when the mesh has no UV at point.
    """
    shape = _mesh_shape(mesh)
    fn_mesh = _fn_mesh(shape)
    if not fn_mesh.numUVs():
        _common.error("{} has no UVs: {} cannot be riveted on it.".format(mesh, transform))
        return None
    u, v, _ = fn_mesh.getUVAtPoint(point, om.MSpace.kWorld)
    pin = cmds.createNode("uvPin", name=transform + "_uvPin")
    cmds.connectAttr(shape + ".worldMesh[0]", pin + ".deformedGeometry")
    orig = _orig_shape(mesh)
    if orig:
        cmds.connectAttr(orig + ".outMesh", pin + ".originalGeometry")
    cmds.setAttr(pin + ".coordinate[0].coordinateU", u)
    cmds.setAttr(pin + ".coordinate[0].coordinateV", v)
    locator = cmds.spaceLocator(name=transform + "_rivet")[0]
    cmds.connectAttr(pin + ".outputMatrix[0]", locator + ".offsetParentMatrix")
    cmds.parent(transform, locator)
    return locator


def auto_rivet_transforms_to_meshes(objects):
    """
    Rivet each transform of objects on the closest point of the closest mesh of objects, and parent it under its
    rivet locator (zLineOfActionUtils.auto_rivet_transforms_to_meshes).
    :param objects: Transforms and meshes, in any order.
    :return: The rivet locators.
    """
    meshes, transforms = split_meshes(objects)
    if not meshes or not transforms:
        _common.warn("Select transforms and the meshes to rivet them on.")
        return []
    locators = []
    for transform in transforms:
        mesh, point = closest_point(_pivot(transform), meshes)
        locator = rivet(transform, mesh, point)
        if locator:
            locators.append(locator)
    return locators
