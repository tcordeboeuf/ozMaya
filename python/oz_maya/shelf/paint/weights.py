"""
weights.py - Deformer weight maps computed without Artisan (no paint tool, no selection change):
vertex masks, grow / shrink and smooth on the mesh topology (OpenMaya), dense I/O through rig.scene.
"""
import maya.cmds as cmds
import maya.api.OpenMaya as om

from ...rig import scene


def _transform_long(name):
    """Long name of the transform of a node name (a shape gives its parent)."""
    found = cmds.ls(name, long=True) or []
    if not found:
        return None
    if cmds.objectType(found[0], isAType="shape"):
        return (cmds.listRelatives(found[0], parent=True, fullPath=True) or [None])[0]
    return found[0]


def on_mesh(components, mesh):
    """The component names that belong to mesh (exact node, long names: arm does not match forearm)."""
    wanted = _transform_long(mesh)
    return [c for c in components or [] if _transform_long(c.split(".")[0]) == wanted]


def vertex_indices(components, mesh=None):
    """Vertex indices of component names (mesh.vtx[3], mesh.vtx[4:9]...), only those of mesh when it is given."""
    if mesh:
        components = on_mesh(components, mesh)
    indices = []
    for name in cmds.ls(components or [], flatten=True):
        if ".vtx[" in name:
            indices.append(int(name.rpartition("[")[2].rstrip("]")))
    return indices


def vertex_neighbors(mesh):
    """
    Edge-connected vertices of each vertex of the mesh.
    :return: List (per vertex) of neighbour index lists.
    """
    sel = om.MSelectionList()
    sel.add(mesh)
    dag = sel.getDagPath(0)
    dag.extendToShape()
    neighbors = []
    it = om.MItMeshVertex(dag)
    while not it.isDone():
        neighbors.append(list(it.getConnectedVertices()))
        it.next()
    return neighbors


def grow(indices, neighbors, steps=1):
    """The vertex set plus its neighbours, steps times (PolySelectTraverse 1)."""
    current = set(indices)
    for _ in range(steps):
        current |= set(n for i in current for n in neighbors[i])
    return current


def shrink(indices, neighbors, steps=1):
    """The vertices of the set whose neighbours all are in the set, steps times (PolySelectTraverse 2)."""
    current = set(indices)
    for _ in range(steps):
        current = set(i for i in current if all(n in current for n in neighbors[i]))
    return current


def smooth(values, neighbors, passes=1, region=None):
    """
    Average each value with its neighbours (Artisan smooth flood, full opacity).
    :param region: Vertex indices smoothed, every vertex when None.
    :return: New list of values.
    """
    values = list(values)
    region = range(len(values)) if region is None else sorted(region)
    for _ in range(passes):
        previous = list(values)
        for i in region:
            ring = neighbors[i]
            values[i] = (previous[i] + sum(previous[n] for n in ring)) / (1.0 + len(ring))
    return values


def geometry_index(deformer, mesh):
    """weightList index of mesh in the deformer (0 when it cannot be resolved)."""
    shapes = cmds.ls(cmds.deformer(deformer, query=True, geometry=True) or [], long=True)
    indices = cmds.deformer(deformer, query=True, geometryIndices=True) or []
    mesh_shapes = cmds.ls(cmds.listRelatives(mesh, shapes=True, noIntermediate=True, fullPath=True) or [mesh],
                          long=True)
    for shape, index in zip(shapes, indices):
        if shape in mesh_shapes:
            return index
    return 0


def set_mask_weights(mesh, deformer, vertex_mask, reset=True, grow_steps=0, smooth_passes=0, smooth_shrink=None):
    """
    Weight map of a deformer: 1 on the vertex mask (grown grow_steps rings), 0 elsewhere (or the current map when
    reset is False), then smoothed.
    :param mesh: Deformed mesh.
    :param deformer: Deformer with a weightList (shrinkWrap, deltaMush, tAttachment...).
    :param vertex_mask: Vertex component names.
    :param reset: Start from 0 everywhere instead of the current weights.
    :param grow_steps: Rings added to the mask before setting it to 1.
    :param smooth_passes: Smooth passes after the mask.
    :param smooth_shrink: Smooth only the (ungrown) mask shrunk this many rings; the whole mesh when None.
    :return: The written values.
    """
    neighbors = vertex_neighbors(mesh)
    count = len(neighbors)
    index = geometry_index(deformer, mesh)
    current = None if reset else scene.read_weights(deformer, count, index)
    values = list(current) if current else [0.0 if reset else 1.0] * count   # a never painted map is 1 (Maya default)
    mask = vertex_indices(vertex_mask, mesh)
    for i in grow(mask, neighbors, grow_steps):
        values[i] = 1.0
    if smooth_passes:
        region = None if smooth_shrink is None else shrink(mask, neighbors, smooth_shrink)
        values = smooth(values, neighbors, smooth_passes, region)
    scene.write_weights(deformer, values, index)
    return values


def flood_weights(deformer, mesh, value, index=None):
    """Set every vertex weight of mesh in the deformer to value."""
    count = cmds.polyEvaluate(mesh, vertex=True)
    if index is None:
        index = geometry_index(deformer, mesh)
    scene.write_weights(deformer, [value] * count, index)
