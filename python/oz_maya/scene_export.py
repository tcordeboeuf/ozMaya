"""
scene_export.py - The Maya side of the .ozscene (oz.scene: the format, its readers): export_scene() writes the rigs,
the animation and the start-frame recordings of a Maya scene, import_scene() rebuilds a scene from a file. The readers of
oz.scene are re-exported here.
"""
import os
import struct

from oz import container
from oz.scene import SCENE_FORMAT, SOURCES_FORMAT, _namespace, baked_points, open_scene, read_scene, rig_payload  # noqa: F401 (re-exported)
from .rig._maya import cmds, mel, om


# -----------------------------------------------------------------------
# Export (Maya)
# -----------------------------------------------------------------------

def _evaluate(plug_names, frames, read):
    """{plug: [read(MObject) per frame]}, each plug evaluated in a DG context of the frame (timeline not moved)."""
    plugs = {}
    for name in plug_names:
        selection = om.MSelectionList()
        selection.add(name)
        plugs[name] = selection.getPlug(0)
    values = dict((name, []) for name in plug_names)
    unit = om.MTime.uiUnit()
    for frame in range(int(frames[0]), int(frames[1]) + 1):
        context = om.MDGContext(om.MTime(frame, unit))
        previous = context.makeCurrent()
        try:
            for name, plug in plugs.items():
                values[name].append(read(plug.asMObject()))
        finally:
            previous.makeCurrent()
    return values


def _world_points(points, matrix):
    """Points of the mesh data (object space: the data carries no DAG path) through the world matrix of the shape, with
    the arithmetic of the C++ MPoint * MMatrix the nodes use (x*m00 + y*m10 + z*m20 + m30, left to right): the
    Python operator does not give the same doubles."""
    m = list(matrix)
    return [[p.x * m[0] + p.y * m[4] + p.z * m[8] + m[12],
             p.x * m[1] + p.y * m[5] + p.z * m[9] + m[13],
             p.x * m[2] + p.y * m[6] + p.z * m[10] + m[14]] for p in points]


_LAWS = []


def _laws():
    """The host laws of OzSim.dll (oz_law_mesh_vertex_normals): the rule the body nodes of the plug-in apply to the world positions."""
    if not _LAWS:
        from oz import host
        _LAWS.append(host.OzHost().laws)
    return _LAWS[0]


def _world_normals(data, world_points):
    """Unit world normals of a mesh as the body node computes them: the neutral surface law (oz_law_mesh_vertex_normals) on the float32
    world positions and the polygons of the mesh data."""
    import array
    import struct
    flat = [c for p in world_points for c in p]
    positions = array.array("f", struct.unpack("<%df" % len(flat), struct.pack("<%df" % len(flat), *flat)))
    counts, connects = om.MFnMesh(data).getVertices()
    normals = _laws().vertex_normals(positions, counts, connects)
    return [list(normals[i:i + 3]) for i in range(0, len(normals), 3)]


def _matrix(data):
    return list(om.MFnMatrixData(data).matrix())


def _anim_keys(node, skip=(), report=None, curves=None):
    """{attr: key entries} of the attributes of a node driven by an animCurve (curves: dict filled with the evaluator
    data of each, rig_scene.curve_info). With a report, every keyable channel driven
    by another node (pairBlend, constraint, expression...) is reported: only its keys could be stored."""
    from .rig import scene as rig_scene
    keys = {}
    pairs = cmds.listConnections(node, source=True, destination=False, connections=True, plugs=True,
                                 type="animCurve") or []
    for plug in pairs[0::2]:
        attr = plug.split(".", 1)[1]
        # the solver rig node keys its channels by short name (tx)
        if attr not in skip and cmds.attributeName(plug, short=True) not in skip:
            keys[attr] = rig_scene.curve_keys(plug)
            if curves is not None:
                curves[attr] = rig_scene.curve_info(plug)
    if report is not None:
        keyable = set(cmds.listAttr(node, keyable=True) or [])
        pairs = cmds.listConnections(node, source=True, destination=False, connections=True, plugs=True,
                                     skipConversionNodes=True) or []
        for plug, src in zip(pairs[0::2], pairs[1::2]):
            attr = plug.split(".", 1)[1]
            if attr in keys or attr in skip or attr not in keyable or cmds.attributeName(plug, short=True) in skip:
                continue
            report.warn("{} is driven by {}: not exported (the reader sees its value at the start frame only)".format(plug, src))
    return keys


def _curve_names(node, found):
    """{sample key: curve info} of every curve info (rig_scene.curve_info) of a payload subtree: the animCurve node
    ("name"), or the driven plug ("plug") when the value is not the curve's own at the current time (a driver that is not a
    curve, a unit conversion factor, a curve whose input is driven)."""
    if isinstance(node, dict):
        kind = node.get("type")
        if isinstance(kind, str) and (kind.startswith("animCurve") or kind == "driver") and "name" in node:
            found.setdefault(node.get("plug") or node["name"], node)
        for value in node.values():
            _curve_names(value, found)
    elif isinstance(node, list):
        for value in node:
            _curve_names(value, found)
    return found


def _curve_samples(payload, frames, report=None):
    """{animCurve node or plug: [value per frame]}: every animation curve of the scene and of its rigs evaluated by Maya
    (MFnAnimCurve.evaluate, internal units) at the frames of the shot, and the value of every plug whose driver is not
    a plain animation curve (curve info "plug": evaluated in the context of each frame, what the node reads). A reader
    uses them, when present, instead of its own evaluation of the curve: the values are Maya's to the bit."""
    from .rig import scene as rig_scene
    unit = om.MTime.uiUnit()
    frame_range = range(int(frames[0]), int(frames[1]) + 1)
    samples = {}
    for key, info in sorted(_curve_names(payload, {}).items()):
        if not cmds.objExists(key):
            continue
        if "." in key:
            samples[key] = [float(cmds.getAttr(key, time=frame)) for frame in frame_range]
            if report is not None and (info["type"] == "driver" or info.get("input_driven")):
                report.warn("{} is driven by {}: Maya's value sampled at frames {}-{}".format(
                    key, info.get("driver") or info["name"], int(frames[0]), int(frames[1])))
            continue
        if not cmds.nodeType(key).startswith("animCurveT"):
            continue   # a curve driven by another plug (set driven key) has no time to sample
        fn = rig_scene.anim_curve_fn(key)
        samples[key] = [fn.evaluate(om.MTime(frame, unit)) for frame in frame_range]
    return samples


def _bake_bones(builders, frames, objects=None):
    """{bone mesh: baked entry}, only the bones whose world points change over the frames. Each worldMesh is evaluated
    once per frame; a frame whose object points and world matrix are those of the first frame repeats its values, so the
    world points and normals are computed only for the frames that differ (the normals only for a mesh that moves).
    objects: a dict filled, for every baked mesh, with what Maya evaluated per frame (an animation source is written and proved
    from it): {"points": [frame][(x, y, z)] object points, "matrices": [frame][16] world matrix, "counts", "connects", "shape"}."""
    from .rig import scene as rig_scene
    plugs = {}
    for builder in builders:
        for node in builder.nodes:
            # the bones (tBone), the bone meshes the rivets are bound to, whether they are bodies of the solver or not,
            # and the rest shape targets (read per frame by tRestShape)
            if node.TYPE == "tBone":
                meshes = [node.refs.get("mesh")]
            elif node.TYPE == "tRivetToBone":
                meshes = [node.refs.get("bone")]
            elif node.TYPE == "tRestShape":
                meshes = [t for t in (node.refs.get("targets") or []) if t]
            else:
                meshes = []
            for mesh in meshes:
                if mesh and mesh not in plugs and cmds.objExists(mesh):
                    shape = rig_scene.visible_shape(mesh)
                    if shape:
                        plugs[mesh] = (shape + ".worldMesh[0]", shape + ".worldMatrix[0]")
    found = {}
    for mesh, names in plugs.items():
        selection = om.MSelectionList()
        selection.add(names[0])
        selection.add(names[1])
        found[mesh] = (selection.getPlug(0), selection.getPlug(1))
    # per mesh: the first frame (object points, matrix, mesh data, world points) and, per frame, None when the frame
    # repeats the first one, else (matrix, world points, object normals)
    first, sampled = {}, dict((mesh, []) for mesh in found)
    evaluated = dict((mesh, ([], [])) for mesh in found) if objects is not None else None
    unit = om.MTime.uiUnit()
    for frame in range(int(frames[0]), int(frames[1]) + 1):
        context = om.MDGContext(om.MTime(frame, unit))
        previous = context.makeCurrent()
        try:
            for mesh, (mesh_plug, matrix_plug) in found.items():
                data = mesh_plug.asMObject()
                matrix = _matrix(matrix_plug.asMObject())
                points = om.MFnMesh(data).getPoints()
                key = [(p.x, p.y, p.z) for p in points]
                if evaluated is not None:
                    evaluated[mesh][0].append(key)
                    evaluated[mesh][1].append(matrix)
                if mesh not in first:
                    first[mesh] = (key, matrix, data, _world_points(points, matrix))
                    sampled[mesh].append(None)
                elif key == first[mesh][0] and matrix == first[mesh][1]:
                    sampled[mesh].append(None)
                else:
                    world = _world_points(points, matrix)
                    sampled[mesh].append((matrix, world, _world_normals(data, world)))
        finally:
            previous.makeCurrent()
    baked = {}
    for mesh in found:
        key, matrix, data, world = first[mesh]
        points = [world if s is None else s[1] for s in sampled[mesh]]
        if any(p != points[0] for p in points[1:]):
            baked[mesh] = {"frames": [int(frames[0]), int(frames[1])], "points": points}
            normals = _world_normals(data, world)
            world_normals = [normals if s is None else s[2] for s in sampled[mesh]]
            # the normals the bone body sends per frame: whenever they differ in bits between two frames. The law runs on the float world
            # positions, so a bone that only translates can differ by float rounding too: its normals are then baked per frame as well
            if any(n != world_normals[0] for n in world_normals[1:]):
                baked[mesh]["normals"] = world_normals
            if objects is not None:
                counts, connects = om.MFnMesh(data).getVertices()
                objects[mesh] = {"points": evaluated[mesh][0], "matrices": evaluated[mesh][1], "counts": list(counts),
                                 "connects": list(connects), "shape": om.MFnDagNode(found[mesh][0].node()).fullPathName()}
    return baked


def _bake_body_inputs(builders, frames):
    """{mesh transform: entry}, the tissue and cloth bodies whose input changes over the frames (a mesh under an animated
    parent, an animated deformer upstream): what their tGeo reads per frame, its iInMesh points through its iNeutralMesh
    matrix (world cm, the arithmetic of the node) and the unit world normals (float32) when they change. The body is
    identified by the Oz id of its tGeo ("oz_id") and the transform of its input mesh (the key)."""
    from .rig import scene as rig_scene
    found = {}
    for builder in builders:
        for node in builder.nodes:
            if node.TYPE not in ("tTissue", "tCloth") or not cmds.objExists(node.name):
                continue
            geo = rig_scene.body_geo(node.name)
            if not geo or any(entry[0] == geo for entry in found.values()):
                continue
            sources = rig_scene.sources(geo + ".iInMesh")
            transform = rig_scene.short(rig_scene.transform_of(sources[0]) if sources else geo)
            selection = om.MSelectionList()
            selection.add(geo + ".iInMesh")
            selection.add(geo + ".iNeutralMesh")
            found[transform] = (geo, rig_scene.oz_id_of(node.name), selection.getPlug(0), selection.getPlug(1))
    first, sampled = {}, dict((key, []) for key in found)
    unit = om.MTime.uiUnit()
    for frame in range(int(frames[0]), int(frames[1]) + 1):
        context = om.MDGContext(om.MTime(frame, unit))
        previous = context.makeCurrent()
        try:
            for key, (geo, oz_id, mesh_plug, matrix_plug) in found.items():
                data = mesh_plug.asMObject()
                matrix = list(om.MFnMatrixData(matrix_plug.asMObject()).matrix())
                points = om.MFnMesh(data).getPoints()
                object_points = [(p.x, p.y, p.z) for p in points]
                if key not in first:
                    first[key] = (object_points, matrix, data, _world_points(points, matrix))
                    sampled[key].append(None)
                elif object_points == first[key][0] and matrix == first[key][1]:
                    sampled[key].append(None)
                else:
                    world = _world_points(points, matrix)
                    sampled[key].append((matrix, world, _world_normals(data, world)))
        finally:
            previous.makeCurrent()
    baked = {}
    for key, (geo, oz_id, _, _) in found.items():
        if all(s is None for s in sampled[key]):
            continue
        _, matrix, data, world = first[key]
        points = [world if s is None else s[1] for s in sampled[key]]
        if not any(p != points[0] for p in points[1:]):
            continue
        baked[key] = {"geo": rig_scene.short(geo), "oz_id": oz_id, "frames": [int(frames[0]), int(frames[1])], "points": points}
        normals = _world_normals(data, world)
        world_normals = [normals if s is None else s[2] for s in sampled[key]]
        if any(n != world_normals[0] for n in world_normals[1:]):
            baked[key]["normals"] = world_normals
    return baked


def _line_of_action_curve(data):
    """(degree, form, knots, [x, y, z per CV], [w per CV]) of a curve data as TLineOfActionNode reads it: object CVs
    through the matrix of the data when it is not the identity, with the arithmetic of the C++ MPoint * MMatrix."""
    fn = om.MFnNurbsCurve(data)
    points = fn.cvPositions(om.MSpace.kObject)
    geometry = om.MFnGeometryData(data)
    moved = geometry.isNotIdentity
    moved = moved() if callable(moved) else moved
    matrix = geometry.matrix if moved else None
    m = list(matrix() if callable(matrix) else matrix) if moved else None
    cvs, weights = [], []
    for p in points:
        x, y, z = p.x, p.y, p.z
        if moved:
            x, y, z = (x * m[0] + y * m[4] + z * m[8] + m[12],
                       x * m[1] + y * m[5] + z * m[9] + m[13],
                       x * m[2] + y * m[6] + z * m[10] + m[14])
        cvs.append([x, y, z])
        weights.append(p.w)
    return fn.degree, fn.form, list(fn.knots()), cvs, weights


def _bake_line_of_action_curves(builders, frames, report=None):
    """{tLineOfAction node: baked curves}: the curves each node receives (its "curves" input, physical order) at every
    frame, evaluated in a DG context of the frame like the node samples its rest length. A node whose curves change
    count, degree, form or knots over the frames is not baked (a reader recomputes it from the rivets)."""
    names = []
    for builder in builders:
        for node in builder.nodes:
            if node.TYPE == "tLineOfAction" and node.name not in names and cmds.objExists(node.name):
                names.append(node.name)
    plugs = {}
    for name in names:
        selection = om.MSelectionList()
        selection.add(name + ".curves")
        plugs[name] = selection.getPlug(0)
    sampled = dict((name, []) for name in names)
    unit = om.MTime.uiUnit()
    for frame in range(int(frames[0]), int(frames[1]) + 1):
        context = om.MDGContext(om.MTime(frame, unit))
        previous = context.makeCurrent()
        try:
            for name, plug in plugs.items():
                count = plug.evaluateNumElements()
                sampled[name].append([_line_of_action_curve(plug.elementByPhysicalIndex(i).asMObject())
                                      for i in range(count)])
        finally:
            previous.makeCurrent()
    baked = {}
    for name in names:
        per_frame = sampled[name]
        shape = [(c[0], c[1], c[2], len(c[3])) for c in per_frame[0]]
        if any([(c[0], c[1], c[2], len(c[3])) for c in curves] != shape for curves in per_frame[1:]):
            if report is not None:
                report.warn("{}: its curves change topology over the frames: not baked".format(name))
            continue
        curves = []
        for i, (degree, form, knots, _) in enumerate(shape):
            sources = cmds.listConnections("{}.curves[{}]".format(name, plugs[name].elementByPhysicalIndex(i).logicalIndex()),
                                           source=True, destination=False, plugs=True) or [""]
            entry = {"source": sources[0], "degree": int(degree), "form": int(form), "knots": knots,
                     "cvs": [curves_at[i][3] for curves_at in per_frame]}
            if any(w != 1.0 for curves_at in per_frame for w in curves_at[i][4]):
                entry["weights"] = [curves_at[i][4] for curves_at in per_frame]
            curves.append(entry)
        baked[name] = {"frames": [int(frames[0]), int(frames[1])], "curves": curves}
    return baked


def _cbrt(value):
    import math
    if hasattr(math, "cbrt"):
        return math.cbrt(value)
    # Python < 3.11 (Maya 2023): the C runtime's cbrt, the function std::cbrt calls
    import ctypes
    function = ctypes.CDLL("ucrtbase").cbrt
    function.restype, function.argtypes = ctypes.c_double, [ctypes.c_double]
    return function(value)


_IDENTITY = [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0]


def solver_frame(matrix):
    """The solver frame the node computes from the world matrix of the solver transform (SolverFrame::from, same MMatrix
    operations, so the same doubles): {"W", "Winv", "LinvT": 16 row-major values, "scale", "identity"}."""
    source = om.MMatrix(matrix)
    frame = {"W": list(_IDENTITY), "Winv": list(_IDENTITY), "LinvT": list(_IDENTITY), "scale": 1.0, "identity": True}
    det3 = source.det3x3()
    if det3 == 0.0 or source.det4x4() == 0.0:
        return frame
    d = abs(det3)
    scale = _cbrt(d)
    rounded = float(round(scale))
    if rounded * rounded * rounded == d:
        scale = rounded
    frame["scale"] = scale
    m = om.MMatrix(source)
    if scale != 1.0:
        for i in range(3):
            for j in range(3):
                m.setElement(i, j, source.getElement(i, j) / scale)
    if list(m) == _IDENTITY:
        return frame
    lin = om.MMatrix(m)
    for k in range(3):
        lin.setElement(3, k, 0.0)
        lin.setElement(k, 3, 0.0)
    lin.setElement(3, 3, 1.0)
    frame.update({"W": list(m), "Winv": list(m.inverse()), "LinvT": list(lin.inverse().transpose()), "identity": False})
    return frame


def _solver_matrices(builders, frames):
    solvers = {}
    for builder in builders:
        for node in builder.nodes:
            if node.TYPE == "tSolverTransform":
                solvers[node.name] = node
    plugs = dict((name, name + ".worldMatrix[0]") for name in solvers)
    sampled = _evaluate(list(plugs.values()), frames, _matrix)
    out = {}
    for name, node in solvers.items():
        matrices = sampled[plugs[name]]
        animated = any(m != matrices[0] for m in matrices[1:])
        out[name] = {"id": node.id, "frames": [int(frames[0]), int(frames[1])],
                     "world_matrix": matrices if animated else matrices[0],
                     "solver_frame": [solver_frame(m) for m in matrices] if animated else solver_frame(matrices[0])}
    return out


def _embedded_meshes(builders, frames, report=None):
    """{mesh transform: entry}: the meshes the tEmbedder of each solver deforms (its output geometries), what a reader outside
    Maya needs to write them as Maya does: the solver transform, the slot and the tissue it takes (tissueOzId, else
    tissueIndex, else the slot), the shape and the world matrix of the shape with its inverse (MMatrix.inverse, the deformer's
    world -> local), 16 values, or one per frame when animated. A mesh that is not a mesh of the rig (another mesh than the
    simulated one) has no rest geometry in the file: it is reported, a reader cannot bind it."""
    from .rig import scene as rig_scene
    from .rig.nodes.solver import solver_shape
    found = {}
    for builder in builders:
        for node in builder.nodes:
            if node.TYPE != "tSolverTransform" or not cmds.objExists(node.name):
                continue
            shape = solver_shape(node.name)
            for embedder in (rig_scene.destinations(shape + ".oSolved", node_type="tEmbedder") if shape else []):
                indices = cmds.getAttr(embedder + ".tissueIndex", multiIndices=True) or []
                for slot in cmds.getAttr(embedder + ".outputGeometry", multiIndices=True) or []:
                    meshes = rig_scene.destinations("{}.outputGeometry[{}]".format(embedder, slot), node_type="mesh")
                    if not meshes:
                        continue
                    mesh = rig_scene.short(meshes[0])
                    transform = rig_scene.transform_of(mesh)
                    index = cmds.getAttr("{}.tissueIndex[{}]".format(embedder, slot)) if slot in indices else slot
                    found[transform] = {"solver": node.name, "embedder": rig_scene.short(embedder), "slot": slot,
                                        "shape": mesh.split("|")[-1], "tissue_index": int(index),
                                        "oz_id": cmds.getAttr("{}.tissueOzId[{}]".format(embedder, slot)) or "",
                                        "plug": mesh + ".worldMatrix[0]",
                                        "path": rig_scene.long_name(transform),
                                        "mesh_path": rig_scene.long_name(meshes[0]),
                                        # a mesh that is not a mesh of the rig: its geometry is stored here
                                        "own": not any(transform in b.meshes for b in builders),
                                        "start": int(cmds.getAttr(node.name + ".startFrame"))}
    sampled = _evaluate([e["plug"] for e in found.values()], frames, _matrix)
    for transform, entry in found.items():
        matrices = sampled[entry.pop("plug")]
        inverses = [list(om.MMatrix(m).inverse()) for m in matrices]
        animated = any(m != matrices[0] for m in matrices[1:])
        entry["frames"] = [int(frames[0]), int(frames[1])]
        entry["world_matrix"] = matrices if animated else matrices[0]
        entry["world_inverse"] = inverses if animated else inverses[0]
        entry.update(_render_attributes(entry.pop("mesh_path"), transform, report))
        start = entry.pop("start")
        if entry.pop("own"):
            # the tEmbedder binds at the first frame it deforms, the first stepped frame S+1 (S at most when the range ends
            # there): the input geometry of its slot through the world matrix of the shape at that frame
            bind = min(max(start + 1, int(frames[0])), int(frames[1]))
            plug = "{}.input[{}].inputGeometry".format(entry["embedder"], entry["slot"])
            data = _evaluate([plug], (bind, bind), lambda value: value)[plug][0]
            fn = om.MFnMesh(data)
            counts, connects = fn.getVertices()
            entry["bind_frame"] = bind
            entry["rest_points"] = _world_points(fn.getPoints(), matrices[bind - int(frames[0])])
            entry["counts"] = list(counts)
            entry["connects"] = list(connects)
    return found


def _render_attributes(shape, transform, report=None):
    """The static attributes of a render mesh (its deformed shape) an Alembic writer needs, laid out like Maya's AbcExport reads
    them: per face-vertex arrays in the order of MFnMesh.getVertices. "normal_ids" (MFnMesh.getNormalIds: equal ids share a
    normal, a hard edge splits them), "normal_method" (vertexNormalMethod), "opposite"; the current UV set ("uv_set", "uvs"
    [[u, v]], "uv_ids", only when every face-vertex has a UV); "color_sets" [{"name", "channels" (3: RGB, else 4), "current",
    "colors" [[r, g, b, a]], "ids" (-1: no color)}]; "face_sets" [{"name", "faces"}]: the renderable sets (shading groups) holding
    faces of the mesh as components (a set holding the whole mesh writes no face set, like AbcExport)."""

    def warn(text):
        if report is not None:
            report.warn("{}: {}".format(transform, text))

    selection = om.MSelectionList()
    selection.add(shape)
    dag = selection.getDagPath(0)
    fn = om.MFnMesh(dag)
    poly_counts = list(fn.getVertices()[0])
    out = {"normal_ids": list(fn.getNormalIds()[1]),
           "normal_method": int(cmds.getAttr(shape + ".vertexNormalMethod")),
           "opposite": bool(cmds.getAttr(shape + ".opposite"))}
    if any(fn.isNormalLocked(i) for i in range(fn.numNormals)):
        warn("locked (user) normals are not reproduced: the Alembic normals are computed from the deformed points")
    uv_set = fn.currentUVSetName()
    if uv_set and fn.numUVs(uv_set) > 0:
        counts, ids = fn.getAssignedUVs(uv_set)
        if list(counts) == poly_counts:
            us, vs = fn.getUVs(uv_set)
            out["uv_set"] = uv_set
            out["uvs"] = [[u, v] for u, v in zip(us, vs)]
            out["uv_ids"] = list(ids)
        else:
            warn("UV set {} does not cover every face: no UV stored".format(uv_set))
    current = fn.currentColorSetName()
    color_sets = []
    for name in fn.getColorSetNames():
        colors = fn.getColors(name)
        ids = []
        for face, count in enumerate(poly_counts):
            for k in range(count):
                ids.append(fn.getColorIndex(face, k, name))
        color_sets.append({"name": name, "channels": 3 if fn.getColorRepresentation(name) == om.MFnMesh.kRGB else 4,
                           "current": name == current, "colors": [[c.r, c.g, c.b, c.a] for c in colors], "ids": ids})
    if color_sets:
        out["color_sets"] = color_sets
    sets, components = fn.getConnectedSetsAndMembers(dag.instanceNumber(), True)
    face_sets = []
    for i in range(len(sets)):
        if components[i].isNull():
            continue
        faces = sorted(om.MFnSingleIndexedComponent(components[i]).getElements())
        if faces:
            face_sets.append({"name": om.MFnDependencyNode(sets[i]).name(), "faces": faces})
    if face_sets:
        out["face_sets"] = face_sets
    return out


def _dag_transforms(embedded, frames):
    """{full path: {"frames": [f0, f1], "matrix", "world_matrix": 16 values, or [frame][16] when animated, "inherits"}}: the
    transform of every render mesh and all its ancestors (an Alembic writer rebuilds Maya's hierarchy from their local
    matrices, .matrix, and folds the nodes above a root with their world matrices)."""
    paths = []
    for entry in embedded.values():
        path = entry.get("path")
        while path:
            if path not in paths:
                paths.append(path)
            path = path.rpartition("|")[0]
    plugs = [p + ".matrix" for p in paths] + [p + ".worldMatrix[0]" for p in paths]
    sampled = _evaluate(plugs, frames, _matrix)
    out = {}
    for path in paths:
        local, world = sampled[path + ".matrix"], sampled[path + ".worldMatrix[0]"]
        animated = any(m != local[0] for m in local[1:]) or any(m != world[0] for m in world[1:])
        out[path] = {"frames": [int(frames[0]), int(frames[1])], "matrix": local if animated else local[0],
                     "world_matrix": world if animated else world[0],
                     "inherits": bool(cmds.getAttr(path + ".inheritsTransform"))}
    return out


def _bake_start(xforms, report):
    """{solver transform: {"shape", "frame", "tape"}}: the OzSim recording of the start-frame evaluation of each solver
    (femExport -sampleFrames 0: every body and attachment exactly as OzSim receives them, no simulation).
    A solver that reads a tCache would play its cached frames back instead of evaluating them: every tCache of the scene
    (the linked solvers' included) is switched off (cache = 0) during the bake and switched on again afterwards, outside the
    undo queue; the cached frames stay in the tCache. A tCache is never exported: the rig only keeps its settings."""
    import shutil
    import tempfile
    from .rig import scene as rig_scene
    baked = {}
    current = cmds.currentTime(query=True)
    folder = tempfile.mkdtemp(prefix="oz_bake_")
    undo = cmds.undoInfo(query=True, state=True)
    switched = []
    try:
        cmds.undoInfo(stateWithoutFlush=False)
        for cache in cmds.ls(type="tCache") or []:
            if not cmds.getAttr(cache + ".cache"):
                continue
            if not cmds.getAttr(cache + ".cache", settable=True):
                report.warn("{}.cache cannot be switched off (locked or driven): the solver reading it is not baked".format(cache))
                continue
            cmds.setAttr(cache + ".cache", 0)
            switched.append(cache)
        for xform in xforms:
            shapes = cmds.listRelatives(xform, shapes=True, type="sofaSolverShape", fullPath=True) or []
            if not shapes:
                report.warn("{}: no sofaSolverShape, nothing baked".format(xform))
                continue
            start = int(cmds.getAttr(xform + ".startFrame"))
            target = os.path.join(folder, "start.ozrec").replace("\\", "/")
            cmds.currentTime(start)
            try:
                mel.eval('femExport -file "{}" -solver "{}" -sampleFrames 0;'.format(target, shapes[0]))
            except RuntimeError as error:
                report.warn("{}: start frame not baked ({})".format(xform, error))
                continue
            with open(target, "rb") as handle:
                tape = handle.read()
            os.remove(target)
            # keyed by the short name, like the rigs and the animation entries (a long path would match no solver)
            baked[rig_scene.short(xform)] = {"shape": shapes[0].split("|")[-1], "frame": start, "tape": tape}
    finally:
        for cache in switched:
            cmds.setAttr(cache + ".cache", 1)
        cmds.undoInfo(stateWithoutFlush=undo)
        cmds.currentTime(current)
        shutil.rmtree(folder, ignore_errors=True)
    return baked


def _animation(builders, frames, report=None, objects=None):
    from .rig import scene as rig_scene
    keys, curves, transforms, rig_keys = {}, {}, {}, {}
    candidates = []
    for builder in builders:
        names = [n for n in builder.meshes if n not in candidates and cmds.objExists(n)]
        candidates.extend(names)
        # at the start frame of the rig: the frame of its stored rest geometry
        start = builder.meta.get("start_frame", frames[0])
        matrices = _evaluate([n + ".worldMatrix[0]" for n in names], (start, start), _matrix)
        for name in names:
            transforms[name] = {"parent": (cmds.listRelatives(name, parent=True, fullPath=True) or [None])[0],
                                "world_matrix": matrices[name + ".worldMatrix[0]"][0]}
        for node in builder.nodes:
            if node.TYPE == "tSolverTransform":
                rig_keys[node.name] = set(node.keys)
    nodes = list(candidates)
    for name in candidates:
        for parent in (cmds.listRelatives(name, allParents=True, fullPath=True) or []):
            while parent:
                short = rig_scene.short(parent)
                if short not in nodes:
                    nodes.append(short)
                parent = (cmds.listRelatives(parent, parent=True, fullPath=True) or [None])[0]
    nodes.extend(n for n in rig_keys if n not in nodes)
    for name in nodes:
        # the attributes of a rig node are read (and their drivers reported) by the Builder
        node_curves = {}
        found = _anim_keys(name, rig_keys.get(name, ()), None if name in rig_keys else report, node_curves)
        if found:
            keys[name] = found
            curves[name] = node_curves
    embedded = _embedded_meshes(builders, frames, report)
    return {"keys": keys, "curves": curves, "transforms": transforms, "baked": _bake_bones(builders, frames, objects),
            "body_inputs": _bake_body_inputs(builders, frames),
            "loa_curves": _bake_line_of_action_curves(builders, frames, report),
            "solvers": _solver_matrices(builders, frames), "embedded": embedded, "dag": _dag_transforms(embedded, frames)}


def _bits(values):
    """The bytes of doubles: two lists are bit-identical when these are equal (-0.0 and 0.0 differ)."""
    values = list(values)
    return struct.pack("<%dd" % len(values), *values)


def _relative(path, scene_path):
    """Path of a source as stored in the scene: relative to the .ozscene when on the same drive, else absolute."""
    try:
        return os.path.relpath(os.path.abspath(path), os.path.dirname(os.path.abspath(scene_path))).replace("\\", "/")
    except ValueError:
        return os.path.abspath(path).replace("\\", "/")


def _abc_name(mesh, used):
    """Name of the transform of a baked mesh in the bones Alembic: the mesh name, '|' and ':' made '_', unique."""
    base = mesh.split("|")[-1].replace(":", "_") or "mesh"
    name, k = base, 1
    while name in used:
        k += 1
        name = "{}_{}".format(base, k)
    used.add(name)
    return name


def write_bones_abc(abc_path, objects, frames, fps):
    """Writes the baked meshes `objects` (_bake_bones) into an Alembic file: each mesh in its own transform under the top, its
    object points (Maya's floats) and one matrix per frame (Maya's world matrix, written as one matrix: read back bit for bit).
    Returns {mesh: object path}."""
    from oz import point_source
    first, last = int(frames[0]), int(frames[1])
    writer = point_source.AbcWriter(abc_path, fps, first)
    paths, index, used = {}, {}, set()
    try:
        for mesh in sorted(objects):
            o = objects[mesh]
            name = _abc_name(mesh, used)
            index[mesh] = writer.add_mesh(name, o["counts"], o["connects"], len(o["points"][0]), [c for m in o["matrices"] for c in m])
            paths[mesh] = "/" + name
        for k in range(last - first + 1):
            for mesh in sorted(objects):
                writer.write_frame(index[mesh], first + k, [c for p in objects[mesh]["points"][k] for c in p])
    finally:
        writer.close()
    return paths


def _alembic_candidates(objects, report):
    """({mesh: (source id, object path)}, {source id: file}) of the baked meshes an AlembicNode drives (a direct connection to the
    inMesh of the shape, else to a channel of its transform): the object of the file whose last name (without namespace) is the
    mesh's, when it is unique."""
    from oz import point_source
    from .rig import scene as rig_scene
    found, files, ids = {}, {}, {}
    for mesh in sorted(objects):
        shape = objects[mesh]["shape"]
        nodes = cmds.listConnections(shape + ".inMesh", source=True, destination=False, type="AlembicNode") or []
        if not nodes:
            parent = (cmds.listRelatives(shape, parent=True, fullPath=True) or [None])[0]
            nodes = (cmds.listConnections(parent, source=True, destination=False, type="AlembicNode") or []) if parent else []
        if not nodes:
            # one node between the file and the bone (a transformGeometry, a deformer): Maya computed the points, the file does not
            # hold them, so the bone cannot be read from the file bit for bit
            feeders = cmds.listConnections(shape + ".inMesh", source=True, destination=False) or []
            meshes = [m for f in feeders for m in (cmds.listConnections(f, source=True, destination=False, shapes=True, type="mesh") or [])]
            upstream = [a for m in meshes for a in (cmds.listConnections(m + ".inMesh", source=True, destination=False, type="AlembicNode") or [])]
            if upstream:
                report.warn("{}: fed by {} through {} (its points are computed by Maya, not read from the file): baked".format(
                    mesh, upstream[0], feeders[0]))
            continue
        path = cmds.getAttr(nodes[0] + ".abc_File")
        if not path or not os.path.isfile(path):
            report.warn("{}: the Alembic file of {} is not found ({}): baked".format(mesh, nodes[0], path))
            continue
        if path not in ids:
            ids[path] = "abc{}".format(len(ids))
            files[ids[path]] = path
        bare = rig_scene.short(mesh).split(":")[-1]
        with point_source.Source(path) as source:
            matches = [o for o in source.objects() if o.split("/")[-1].split(":")[-1] == bare]
        if len(matches) != 1:
            report.warn("{}: {} object(s) named {} in {}: baked".format(mesh, len(matches), bare, path))
            continue
        found[mesh] = (ids[path], matches[0])
    return found, files


def _connect_bone_sources(payload, objects, scene_path, mode, abc, report):
    """Moves the baked meshes to animation sources (oz_scene 3): "write_abc" writes them into `abc` (default <scene>_bones.abc),
    "reference" connects those an AlembicNode feeds to their file. Each connection is proved before it is written: the source read
    back by OzAbc.dll must give Maya's polygons and object points at every frame, bit for bit, else the mesh stays baked; a world
    matrix that differs is stored (matrix "stored") from Maya's."""
    from oz import point_source
    animation, meta = payload["animation"], payload["meta"]
    baked = animation["baked"]
    frames = (meta["start_frame"], meta["end_frame"])
    if mode == "write_abc":
        abc = abc or os.path.splitext(scene_path)[0] + "_bones.abc"
        paths = write_bones_abc(abc, dict((m, objects[m]) for m in baked), frames, meta["fps"])
        candidates, files = dict((m, ("bones", p)) for m, p in paths.items()), {"bones": abc}
    elif mode == "reference":
        candidates, files = _alembic_candidates(dict((m, objects[m]) for m in baked), report)
    else:
        raise ValueError("bones must be 'bake', 'write_abc' or 'reference', not {!r}".format(mode))
    connected, opened = {}, {}
    try:
        for mesh, (sid, obj) in sorted(candidates.items()):
            if sid not in opened:
                opened[sid] = point_source.Source(files[sid])
            source, o = opened[sid], objects[mesh]
            n, counts, connects = source.faces(obj)
            if n != len(o["points"][0]) or counts != o["counts"] or connects != o["connects"]:
                report.warn("{}: {} in {} has other polygons than the Maya mesh: baked".format(mesh, obj, files[sid]))
                continue
            same_points, same_matrix = True, True
            for k, frame in enumerate(range(int(frames[0]), int(frames[1]) + 1)):
                seconds = frame * meta["frame_seconds"]
                if _bits(source.points(obj, seconds)) != _bits(c for p in o["points"][k] for c in p):
                    same_points = False
                    break
                if same_matrix and _bits(source.matrix(obj, seconds)[0]) != _bits(o["matrices"][k]):
                    same_matrix = False
            if not same_points:
                tweak = cmds.listConnections(o["shape"] + ".tweakLocation", source=True, destination=False) or []
                report.warn("{}: {} in {} does not give Maya's object points at frame {}{}: baked".format(
                    mesh, obj, files[sid], frame,
                    " (the shape adds the component tweaks of {}: bake them)".format(tweak[0]) if tweak else ""))
                continue
            entry = {"source": sid, "object": obj, "frames": [int(frames[0]), int(frames[1])], "matrix": "source" if same_matrix else "stored",
                     "points": n, "faces": point_source.faces_signature(counts, connects)}
            if not same_matrix:
                matrices = [list(m) for m in o["matrices"]]
                entry["world_matrix"] = matrices[0] if all(_bits(m) == _bits(matrices[0]) for m in matrices) else matrices
            connected[mesh] = entry
    finally:
        for source in opened.values():
            source.close()
    for mesh in connected:
        del baked[mesh]
    animation["bone_sources"] = connected
    used = set(e["source"] for e in connected.values())
    if connected:
        payload["sources"] = dict((sid, {"type": "alembic", "path": _relative(files[sid], scene_path)}) for sid in sorted(used))
        payload["oz_scene"] = SOURCES_FORMAT
    report.note("{} baked mesh(es) connected to an animation source ({}), {} still baked".format(
        len(connected), ", ".join(sorted(files[s] for s in used)) or "none", len(baked)))


def export_scene(path, solvers=None, frames=None, refs=None, report=None, bake=True, bones="bake", abc=None):
    """
    Write the open scene as an .ozscene: one rig per namespace of the solvers, the animation keys, the animated bones
    baked per frame and the solver world matrices.

    :param solvers: tSolverTransform names, every solver when None.
    :param frames: (first, last) frames sampled, the playback range when None; first is moved back to the earliest
        startFrame of the solvers when it is later.
    :param refs: {namespace: .ozrig path}: these rigs are stored as a reference instead of embedded ("" = root).
    :param bake: store the start-frame inputs of OzSim of each solver (computed products: tets, attachment pairs, fat,
        cuts, Maya's triangulation), so that a reader simulates the scene bit for bit like Maya.
    :param bones: the moving bones (and rivetted bones, rest shape targets): "bake" stores their points per frame; "write_abc"
        writes them into the Alembic file `abc` (default <scene>_bones.abc) and connects them (oz_scene 3); "reference" connects
        the bones an AlembicNode feeds to its file. A connection is proved bit for bit first, else the bone stays baked.
    :return: Report.
    """
    from .rig.builder import Builder
    from oz.rig.report import Report
    report = report or Report()
    refs = refs or {}
    current = cmds.currentTime(query=True)
    xforms = solvers or cmds.ls(type="tSolverTransform") or []
    if not xforms:
        raise RuntimeError("No solver in the scene")
    if frames is None:
        frames = (cmds.playbackOptions(query=True, minTime=True), cmds.playbackOptions(query=True, maxTime=True))
    # a solver simulates from its startFrame S: the sampled range covers S..end even when S precedes the range (preroll),
    # so that the baked bones, the curve samples and the solver / render mesh matrices exist at every simulated frame
    starts = [int(cmds.getAttr(x + ".startFrame")) for x in xforms if cmds.objExists(x + ".startFrame")]
    if starts and min(starts) < int(frames[0]):
        report.note("frames {}-{} extended to start at the solver start frame {}".format(int(frames[0]), int(frames[1]), min(starts)))
        frames = (min(starts), frames[1])
    groups = {}
    for xform in xforms:
        groups.setdefault(_namespace(xform), []).append(xform)
    rigs, builders, rig_payloads = [], [], []
    for namespace in sorted(groups):
        builder = Builder()
        builder.retrieve_from_scene(solvers=groups[namespace], store_points=namespace not in refs, report=report)
        builders.append(builder)
        # the payload of a referenced rig is not stored, but its curves are sampled like the embedded ones
        rig_payloads.append(builder.to_payload())
        if namespace in refs:
            rigs.append({"namespace": namespace, "ref": refs[namespace]})
        else:
            rigs.append({"namespace": namespace, "rig": rig_payloads[-1]})
    cmds.currentTime(current)
    unit = om.MTime.uiUnit()
    meta = {"scene": cmds.file(query=True, sceneName=True) or "", "maya": cmds.about(version=True),
            "time_unit": cmds.currentUnit(query=True, time=True),
            "fps": om.MTime(1.0, om.MTime.kSeconds).asUnits(unit),
            # exactly the frame length the nodes feed the control tools (tLineOfAction)
            "frame_seconds": om.MTime(1.0, unit).asUnits(om.MTime.kSeconds),
            "frames_per_second": om.MTime(1.0, om.MTime.kSeconds).asUnits(unit),
            "start_frame": int(frames[0]), "end_frame": int(frames[1]), "unit": "cm"}
    objects = {} if bones != "bake" else None
    payload = {"oz_scene": SCENE_FORMAT, "meta": meta, "rigs": rigs, "animation": _animation(builders, frames, report, objects)}
    if bones != "bake":
        _connect_bone_sources(payload, objects, path, bones, abc, report)
    if bake:
        payload["bake"] = _bake_start(xforms, report)
        payload["animation"]["samples"] = _curve_samples([payload["animation"]] + rig_payloads, frames, report)
    container.write(path, "scene", payload)
    report.note("scene written: {} rig(s), {} baked mesh(es), {} moving body input(s), {} baked solver(s), frames {}-{}".format(
        len(rigs), len(payload["animation"]["baked"]), len(payload["animation"]["body_inputs"]), len(payload.get("bake", {})),
        meta["start_frame"], meta["end_frame"]))
    return report


# -----------------------------------------------------------------------
# Import (Maya)
# -----------------------------------------------------------------------

def _create_mesh(name, data, transform):
    """Mesh or curve of the stored rest geometry, its transform at the stored world matrix (no parent)."""
    from .rig import scene as rig_scene
    namespace = _namespace(name)
    if namespace and not cmds.namespace(exists=namespace):
        cmds.namespace(add=namespace)
    matrix = om.MMatrix(transform["world_matrix"]) if transform else om.MMatrix()
    inverse = matrix.inverse()
    local = dict(data)
    local["points"] = [list(om.MPoint(p) * inverse)[:3] for p in data["points"]]
    if data.get("kind") == "curve":
        created = rig_scene.create_curve(local, name)
    else:
        created = rig_scene.create_mesh(local, name)
    cmds.xform(created, matrix=list(matrix), worldSpace=True)
    return created


def import_scene(path, create_meshes=True, build=True, report=None):
    """
    Build an .ozscene in the open scene: the meshes of the rigs missing from the scene (stored rest geometry), the rigs
    (Builder.build), the animation keys and the time range. The baked meshes are not applied.

    :return: Report.
    """
    from .rig import scene as rig_scene
    from .rig import serialize
    from .rig.builder import Builder
    from .rig.naming import NameMapper
    from oz.rig.report import Report
    report = report or Report()
    payload = read_scene(path)
    meta, animation = payload["meta"], payload["animation"]
    if meta.get("time_unit"):
        cmds.currentUnit(time=meta["time_unit"])
    cmds.playbackOptions(minTime=meta["start_frame"], maxTime=meta["end_frame"])
    for entry in payload["rigs"]:
        source = entry.get("ref") or "embedded rig {!r}".format(entry["namespace"])
        builder = Builder().load(*serialize.from_payload(rig_payload(entry, path), source, report), report=report)
        if create_meshes:
            for name, data in sorted(builder.meshes.items()):
                if cmds.objExists(name):
                    continue
                if "points" not in data or ("knots" if data.get("kind") == "curve" else "counts") not in data:
                    report.warn("{} is not in the scene and has no stored geometry: not created".format(name))
                    continue
                _create_mesh(name, data, animation["transforms"].get(name))
                report.note("{} created from the stored geometry".format(name))
        if build:
            # a referenced rig goes in the namespace of its entry (an embedded rig already holds its names)
            mapper = NameMapper(namespace=entry["namespace"]) if "ref" in entry and entry["namespace"] else None
            builder.build(mapper=mapper, create_missing=create_meshes, report=report)
    for node, attrs in sorted(animation["keys"].items()):
        if not cmds.objExists(node):
            report.warn("{} is not in the scene: its keys are not written".format(node))
            continue
        for attr, entries in sorted(attrs.items()):
            rig_scene.set_keys(node, attr, entries)
    for mesh in sorted(animation["baked"]):
        report.warn("{}: baked motion not applied (stored for readers outside Maya)".format(mesh))
    for mesh in sorted(animation.get("bone_sources") or {}):
        report.warn("{}: motion of an animation source not applied (read by readers outside Maya)".format(mesh))
    cmds.currentTime(meta["start_frame"])
    return report
