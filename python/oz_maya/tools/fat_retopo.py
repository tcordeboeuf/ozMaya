"""
Lighter simulated outer for a fat (docs/theory/fat.rst, "Retopo of the inner").

The fat body is moved onto a light copy of its outer (femRetopo: border, cuts and optional UV seams kept exactly), the
rig of the body (tFat, projection, tissue, tets, materials, attachments, cuts and their seams) is cut and built again
on it with the oz_maya.rig Builder (maps and attachment weights interpolated onto the new topology), and the
original outer is wrapped on the light one with a Maya proximityWrap. The light outer remembers its source and its
settings: running it again (other settings, a new cut given on the original topology) rebuilds the light outer.

    from oz_maya.tools import fat_retopo
    fat_retopo.retopo_fat_outer("l_chest_outer_fat", ratio=3)
    fat_retopo.cut_fat_on_source(["l_chest_outer_fat.e[10:40]"])     # cut on the original topology
    fat_retopo.remove_fat_outer_retopo("l_chest_outer_fat")
"""
import maya.cmds as cmds
import maya.mel as mel
import maya.api.OpenMaya as om

from ..rig.builder import Builder
from oz.rig.naming import NameMapper
from oz.rig.report import Report

SOURCE_ATTR = "ozRetopoSource"
WRAP_ATTR = "ozRetopoWrap"
SETTINGS = (("ozRetopoRatio", "double", 3.0), ("ozRetopoMethod", "string", "qem"),
            ("ozRetopoSymmetry", "string", ""), ("ozRetopoKeepUvSeams", "bool", False))


def _short(name):
    return (cmds.ls(name) or [name])[0]


def _shape(xform):
    shapes = [s for s in cmds.listRelatives(xform, shapes=True, fullPath=True, type="mesh") or []
              if not cmds.getAttr(s + ".intermediateObject")]
    return shapes[0] if shapes else None


def _vertex_count(xform):
    """Vertex count read on the rest shape (Orig): the deformed shape would evaluate the whole fat chain (lattice)."""
    shapes = cmds.listRelatives(xform, shapes=True, fullPath=True, type="mesh") or []
    for s in shapes:
        if cmds.getAttr(s + ".intermediateObject") and not cmds.listConnections(s + ".inMesh", source=True,
                                                                                destination=False):
            return cmds.polyEvaluate(s, vertex=True)
    return cmds.polyEvaluate(xform, vertex=True)


def _fat_of(xform):
    """tFat whose iOuter is fed by a shape of this transform."""
    long_xf = (cmds.ls(xform, long=True) or [None])[0]
    for fat in cmds.ls(type="tFat") or []:
        src = cmds.listConnections(fat + ".iOuter", source=True, destination=False, shapes=True) or []
        if src and cmds.listRelatives(src[0], parent=True, fullPath=True) == [long_xf]:
            return fat
        if src and (cmds.ls(src[0], long=True) or [None])[0] == long_xf:
            return fat
    return None


def _fat_inner(fat):
    src = cmds.listConnections(fat + ".iInner", source=True, destination=False, shapes=True) or []
    if not src:
        return None
    parent = cmds.listRelatives(src[0], parent=True)
    return parent[0] if parent else src[0]


def _light_of(original):
    """The light outer made from an original outer (its message feeds light.ozRetopoSource), None when none."""
    for plug in cmds.listConnections(original + ".message", source=False, destination=True, plugs=True) or []:
        if plug.endswith("." + SOURCE_ATTR):
            return plug.split(".")[0]
    return None


def _source_of(light):
    if not cmds.attributeQuery(SOURCE_ATTR, node=light, exists=True):
        return None
    src = cmds.listConnections(light + "." + SOURCE_ATTR, source=True, destination=False) or []
    return src[0] if src else None


def _rest_shape(xform):
    """Rest shape (intermediate without a connected inMesh, as _vertex_count and the rest_shape of the commands), else
    the visible shape."""
    for s in cmds.listRelatives(xform, shapes=True, fullPath=True, type="mesh") or []:
        if cmds.getAttr(s + ".intermediateObject") and not cmds.listConnections(s + ".inMesh", source=True,
                                                                                destination=False):
            return s
    return _shape(xform)


def _world_points(xform):
    """Rest points of the transform in world space (the deformed shape would evaluate the whole fat chain)."""
    sel = om.MSelectionList()
    sel.add(_rest_shape(xform))
    points = om.MFnMesh(sel.getDagPath(0)).getPoints(om.MSpace.kObject)
    matrix = om.MMatrix(cmds.xform(xform, query=True, matrix=True, worldSpace=True))
    return [om.MPoint(p) * matrix for p in points]


def _vertex_index(points, tolerance=1e-3):
    """Position -> vertex lookup (grid of tolerance cells)."""
    cell = 2.0 * tolerance
    grid = {}
    for i, p in enumerate(points):
        grid.setdefault((int(p.x // cell), int(p.y // cell), int(p.z // cell)), []).append(i)

    def find(q):
        key = (int(q.x // cell), int(q.y // cell), int(q.z // cell))
        best, best_d = None, tolerance
        for di in (-1, 0, 1):
            for dj in (-1, 0, 1):
                for dk in (-1, 0, 1):
                    for i in grid.get((key[0] + di, key[1] + dj, key[2] + dk), ()):
                        d = points[i].distanceTo(q)
                        if d < best_d:
                            best, best_d = i, d
        return best
    return find


def _edge_between(xform, a, b):
    """Edge id joining vertices a and b of a mesh, None when they are not neighbours."""
    sel = om.MSelectionList()
    sel.add(_shape(xform))
    it = om.MItMeshVertex(sel.getDagPath(0))
    it.setIndex(a)
    for e in it.getConnectedEdges():
        sel_e = om.MItMeshEdge(sel.getDagPath(0))
        sel_e.setIndex(e)
        if b in (sel_e.vertexId(0), sel_e.vertexId(1)):
            return e
    return None


def _edge_pairs(xform, edges):
    sel = om.MSelectionList()
    sel.add(_shape(xform))
    it = om.MItMeshEdge(sel.getDagPath(0))
    pairs = []
    for e in edges:
        it.setIndex(e)
        pairs.append((it.vertexId(0), it.vertexId(1)))
    return pairs


def _map_edges(src_xform, edges, dst_xform):
    """Edges of src carried onto dst through their vertex positions (exact on kept feature edges)."""
    src_pts, dst_pts = _world_points(src_xform), _world_points(dst_xform)
    find = _vertex_index(dst_pts)
    out, missing = [], 0
    for a, b in _edge_pairs(src_xform, edges):
        va, vb = find(src_pts[a]), find(src_pts[b])
        e = _edge_between(dst_xform, va, vb) if va is not None and vb is not None else None
        if e is None:
            missing += 1
        else:
            out.append(e)
    return out, missing


def _cut_edges(fat):
    """Outer cut edges of every cut of a tFat."""
    edges = []
    for index in cmds.getAttr(fat + ".cut", multiIndices=True) or []:
        edges.extend(cmds.getAttr("{}.cut[{}].cutOuterEdges".format(fat, index)) or [])
    return edges


def _settings(light, ratio, method, symmetry, keep_uv_seams):
    values = {"ozRetopoRatio": ratio, "ozRetopoMethod": method, "ozRetopoSymmetry": symmetry,
              "ozRetopoKeepUvSeams": keep_uv_seams}
    for attr, _, default in SETTINGS:
        if values[attr] is None:
            values[attr] = (cmds.getAttr(light + "." + attr) if light and cmds.attributeQuery(attr, node=light, exists=True)
                            else default)
    return values


def _store(light, original, values):
    if not cmds.attributeQuery(SOURCE_ATTR, node=light, exists=True):
        cmds.addAttr(light, longName=SOURCE_ATTR, attributeType="message")
    cmds.connectAttr(original + ".message", light + "." + SOURCE_ATTR, force=True)
    for attr, kind, _ in SETTINGS:
        if not cmds.attributeQuery(attr, node=light, exists=True):
            if kind == "string":
                cmds.addAttr(light, longName=attr, dataType="string")
            else:
                cmds.addAttr(light, longName=attr, attributeType=kind)
        if kind == "string":
            cmds.setAttr(light + "." + attr, values[attr] or "", type="string")
        else:
            cmds.setAttr(light + "." + attr, values[attr])


def _wrap_of(light):
    """The proximityWrap made for a light outer (its message feeds light.ozRetopoWrap), None when none. The wraps of
    the artist are never touched."""
    if cmds.attributeQuery(WRAP_ATTR, node=light, exists=True):
        src = cmds.listConnections(light + "." + WRAP_ATTR, source=True, destination=False) or []
        if src:
            return src[0]
    # light outers made before the attribute existed: the wrap driven by the light outer shape
    shape = _shape(light)
    driven = cmds.listConnections(shape, source=False, destination=True, type="proximityWrap") if shape else None
    return driven[0] if driven else None


def _delete_wrap_of(light):
    wrap = _wrap_of(light)
    if wrap:
        cmds.delete(wrap)


def _wrap(original, light):
    """Maya proximityWrap of the original outer, driven by the light outer (bound at the current pose = rest)."""
    import maya.internal.nodes.proximitywrap.node_interface as node_interface
    _delete_wrap_of(light)
    wrap = cmds.deformer(original, type="proximityWrap", name=_short(original) + "_ozRetopoWrap")[0]
    node_interface.NodeInterface(wrap).addDrivers([_shape(light)])
    if not cmds.attributeQuery(WRAP_ATTR, node=light, exists=True):
        cmds.addAttr(light, longName=WRAP_ATTR, attributeType="message")
    cmds.connectAttr(wrap + ".message", light + "." + WRAP_ATTR, force=True)
    return wrap


def _solver_of(fat):
    """tSolverTransform of a tFat (femQuery follows the solver wiring of the plug-in), None when it is in no solver."""
    xforms = cmds.femQuery(fat, type="tSolverTransform", longNames=True) or []
    return xforms[0] if xforms else None


def _to_start_frame(fat=None):
    """Current time to the start frame of the solver of the fat (the first solver when it cannot be found)."""
    xform = _solver_of(fat) if fat else None
    if not xform:
        xforms = cmds.ls(type="tSolverTransform", long=True) or []
        xform = xforms[0] if xforms else None
        if fat and xform:
            cmds.warning("[FEMSolver] {} is in no solver: start frame of {} used".format(fat, xform))
    if xform and cmds.attributeQuery("startFrame", node=xform, exists=True):
        cmds.currentTime(cmds.getAttr(xform + ".startFrame"))


def _rebuild_on(current_outer, new_outer, report):
    """Cut the rig of the fat body of current_outer and build it again on new_outer (maps interpolated)."""
    fat = _fat_of(current_outer)
    inner = _fat_inner(fat)
    meshes = [m for m in (_short(current_outer), _short(inner) if inner else None) if m]
    builder = Builder()
    builder.retrieve_from_scene(meshes=meshes, report=report)
    bodies = [n.refs["mesh"] for n in builder.nodes if n.TYPE in ("tTissue", "tCloth", "tBone") and n.refs.get("mesh")]
    from ..rig import commands
    commands.remove(bodies or meshes, report)
    old_short, old_long = _short(current_outer), (cmds.ls(current_outer, long=True) or [current_outer])[0]
    mapper = NameMapper(table={old_short: _short(new_outer), old_long: _short(new_outer)})
    builder.build(mapper=mapper, report=report)
    return builder


def retopo_fat_outer(mesh, ratio=None, method=None, symmetry=None, keep_uv_seams=None, cut_edges=None, hide=True):
    """
    Move the fat body of an outer onto a light copy of it (or rebuild that light copy) and wrap the original on it.
    :param mesh: The original outer, or its light outer.
    :param ratio: Vertex ratio (default: stored setting, else 3). :param method: "qem" / "isotropic".
    :param symmetry: "" = auto (symmetric remesh when the outer is its own mirror), "off", or "x" / "y" / "z".
    :param keep_uv_seams: Keep the UV seams of the original as edges of the light outer.
    :param cut_edges: Edge ids of the ORIGINAL outer: a new cut of the fat (kept in the light outer, then cut there).
    :return: (light outer, report).
    """
    report = Report()
    source = _source_of(mesh)
    original = source or mesh
    light = mesh if source else _light_of(original)
    current = light or original
    fat = _fat_of(current)
    if not fat:
        raise RuntimeError("{} is not the outer of a fat (fem -fat first)".format(current))
    values = _settings(light, ratio, method, symmetry, keep_uv_seams)
    _to_start_frame(fat)
    cmds.undoInfo(openChunk=True, chunkName="fat_retopo_outer")
    try:
        # feature edges on the original: the current cuts (carried back from the light outer) + the new cut
        features = _cut_edges(fat)
        if light and features:
            features, missing = _map_edges(light, features, original)
            if missing:
                report.warn("{} cut edges of {} not found on {}".format(missing, light, original))
        features = sorted(set(features) | set(cut_edges or []))
        args = ["-r", str(values["ozRetopoRatio"]), "-m", values["ozRetopoMethod"], "-kfc", "false"]
        if values["ozRetopoSymmetry"]:
            args += ["-sym", values["ozRetopoSymmetry"]]
        if values["ozRetopoKeepUvSeams"]:
            args += ["-kus", "true"]
        targets = ["{}.e[{}]".format(original, e) for e in features] or [original]
        new_light = mel.eval("femRetopo {} {};".format(" ".join(args), " ".join('"{}"'.format(t) for t in targets)))
        _rebuild_on(current, new_light, report)
        if light:
            _delete_wrap_of(light)
            cmds.delete(light)
            new_light = cmds.rename(new_light, _short(original) + "_retopo")
        _store(new_light, original, values)
        # new cut: on the kept edges of the light outer
        if cut_edges:
            mapped, missing = _map_edges(original, cut_edges, new_light)
            if missing:
                report.warn("{} new cut edges not found on {}".format(missing, new_light))
            if mapped:
                cmds.select(["{}.e[{}]".format(new_light, e) for e in mapped], replace=True)
                mel.eval("fem -cut;")
        _wrap(original, new_light)
        if hide:
            cmds.setAttr(new_light + ".visibility", 0)
        report.note("{}: fat moved onto {} ({} vertices for {})".format(
            original, new_light, _vertex_count(new_light), _vertex_count(original)))
    finally:
        cmds.undoInfo(closeChunk=True)
    return new_light, report


def cut_fat_on_source(edges):
    """
    Cut a fat from edges selected on its ORIGINAL outer topology: plain fem -cut when the fat is on that outer,
    else the light outer is rebuilt with the cut kept, then cut there.
    :param edges: ["mesh.e[...]", ...] of one mesh.
    """
    flat = cmds.ls(edges, flatten=True) or []
    if not flat:
        raise RuntimeError("Select edges of a fat outer")
    mesh = flat[0].split(".")[0]
    ids = [int(e.split("[")[-1].rstrip("]")) for e in flat]
    if _fat_of(mesh) and not _light_of(mesh):
        cmds.undoInfo(openChunk=True, chunkName="fat_cut_on_source")
        try:
            cmds.select(flat, replace=True)
            mel.eval("fem -cut;")
        finally:
            cmds.undoInfo(closeChunk=True)
        return None
    return retopo_fat_outer(mesh, cut_edges=ids)


def remove_fat_outer_retopo(mesh):
    """Move the fat body back onto the original outer (maps interpolated), delete the light outer and the wrap."""
    report = Report()
    source = _source_of(mesh)
    original = source or mesh
    light = mesh if source else _light_of(original)
    if not light:
        raise RuntimeError("{} has no light outer".format(mesh))
    fat = _fat_of(light)
    if not fat:
        raise RuntimeError("{} is not the outer of a fat (fem -fat first)".format(light))
    _to_start_frame(fat)
    cmds.undoInfo(openChunk=True, chunkName="fat_retopo_outer_remove")
    try:
        _delete_wrap_of(light)
        _rebuild_on(light, original, report)
        cmds.delete(light)
    finally:
        cmds.undoInfo(closeChunk=True)
    return report
