"""
scene.py - Maya scene helpers of the rig builder.

    - connections: sources / destinations always with shapes=True (a shape must not resolve to its transform),
    - deformation chain: chain_origin_shape / rest_shape_of (same algorithm as FemBuilder.cpp chainOriginShape) and
      the deformers stacked on a mesh (walked by geometry index, never listHistory),
    - combined bodies (fat, -tissue -parts): part_meshes / sim_mesh_of follow the tPart through the rest shape of a sim
      mesh or of one of its sources (a source holds a tSplit only: the tissue stack is on the sim mesh),
    - geometry: mesh data and signatures (world rest points, topology checksum), curve signatures,
    - attributes: every writable scalar attribute of a node (no silent drop), ramps, animation keys, painted maps,
      and their writers,
    - the `fem` command.
"""

from ._maya import cmds
from ._maya import om
from ._maya import oma
from ._maya import mel

from oz.rig import naming
from oz.rig.serialize import topology_checksum  # noqa: F401 (the rule of the rig format, read from this module)
from oz.rig import report as _report

# the reports of the rig commands print through Maya (lazy: maya.cmds is read on the first line)
_report.set_output(lambda text: om.MGlobal.displayInfo(text), lambda text: cmds.warning(text))

_MAX_CHAIN = 256
_SIGNATURE_SAMPLES = 32
_SCALAR_TYPES = ("bool", "long", "short", "byte", "enum", "float", "double", "doubleLinear", "doubleAngle", "time",
                 "string")
_BASE_TYPES = ("geometryFilter", "weightGeometryFilter", "transform", "locator")
# Attributes handled apart by the rig nodes (arrays, maps, caches) or the state of the Oz Editor (tSolverDraw)
_SKIPPED_ATTRS = ("endPoints", "targetWeight", "targetCache", "weightList", "editorShow", "editorHide", "mapHighlight")
# FEMSolver attributes always read, even when hidden
EXTRA_ATTRS = {"tSolverTransform": ["worldScale"], "tSolverRunup": ["runupInertialLaw"]}

_base_attrs = set()


# -----------------------------------------------------------------------
# Names and connections
# -----------------------------------------------------------------------

def sources(plug, plugs=False, node_type=None):
    """Source nodes (or plugs) of a plug, shapes=True: a shape source does not resolve to its transform."""
    kwargs = {"type": node_type} if node_type else {}
    return cmds.listConnections(plug, source=True, destination=False, plugs=plugs, shapes=True, **kwargs) or []


def body_geo(body):
    """tGeo of a body (tTissue / tCloth / tBone ...): the payload chain up through the iGeo plugs, None when none."""
    node = body
    for _ in range(16):
        if not node:
            return None
        if cmds.nodeType(node) == "tGeo":
            return node
        if not cmds.objExists(node + ".iGeo"):
            return None
        up = sources(node + ".iGeo")
        node = up[0] if up else None
    return None


def oz_id_of(body):
    """
    Oz id of the tGeo of a body as the solver uses it ("" when none): the stored ozId, else the Maya uuid of the tGeo (a
    referenced tGeo whose file left ozId empty, oz_body_id::effectiveId).
    """
    geo = body_geo(body)
    if not geo or not cmds.objExists(geo + ".ozId"):
        return ""
    return (cmds.getAttr(geo + ".ozId") or (cmds.ls(geo, uuid=True) or [""])[0]).lower()


def restore_oz_id(body, oz_id):
    """
    Give a body just built the Oz id of the rig, unless another tGeo of the scene holds it (the source of a mirror or a paste,
    a body of another solver): the body keeps the new id fem gave it.
    :return: True when the id was written.
    """
    geo = body_geo(body)
    if not oz_id or not geo or cmds.referenceQuery(geo, isNodeReferenced=True):
        return False
    for other in cmds.ls(type="tGeo") or []:
        if other != geo and (cmds.getAttr(other + ".ozId") or "").lower() == oz_id.lower():
            return False
    cmds.setAttr(geo + ".ozId", oz_id, type="string")
    return True


def destinations(plug, plugs=False, node_type=None):
    """Destination nodes (or plugs) of a plug, shapes=True."""
    kwargs = {"type": node_type} if node_type else {}
    return cmds.listConnections(plug, source=False, destination=True, plugs=plugs, shapes=True, **kwargs) or []


def short(node):
    """Shortest unique name of a node."""
    return cmds.ls(node)[0]


def long_name(node):
    found = cmds.ls(node, long=True)
    return found[0] if found else None


def transform_of(node):
    """Transform of a shape (shortest unique name); a transform or an unknown name is returned as is."""
    if cmds.objExists(node) and cmds.nodeType(node) in ("mesh", "nurbsCurve", "nurbsSurface"):
        return short(cmds.listRelatives(node, parent=True, fullPath=True)[0])
    return node


def visible_shape(transform, shape_type="mesh"):
    shapes = cmds.listRelatives(transform, shapes=True, noIntermediate=True, fullPath=True, type=shape_type)
    return shapes[0] if shapes else None


def dag_path(name):
    selection = om.MSelectionList()
    selection.add(name)
    return selection.getDagPath(0)


def depend_node(name):
    selection = om.MSelectionList()
    selection.add(name)
    return selection.getDependNode(0)


# Solver given to the `fem` commands by -useSolver (Builder.build sets it while it builds the nodes of a solver)
_use_solver = [None]


class UseSolver(object):
    """Block in which every `fem` command acts on a solver (-useSolver), the previous one restored on exit."""

    def __init__(self, xform):
        self.xform = xform
        self.previous = None

    def __enter__(self):
        self.previous = _use_solver[0]
        _use_solver[0] = self.xform
        return self

    def __exit__(self, *exc):
        _use_solver[0] = self.previous
        return False


def run_fem(args):
    """Run `fem <args>` (flags and quoted names), with -useSolver inside a UseSolver block."""
    if _use_solver[0] and not args.lstrip().startswith("-defaultSolver"):
        # flags before the objects
        args = '-useSolver "{}" {}'.format(_use_solver[0], args)
    return mel.eval("fem {};".format(args))


def migrate_collision_sets(solvers, report):
    """
    Move the integer collisionSets of the bodies of these solvers to collision sets (`fem -setFromCollisionSets`): with a
    master set connected the integers are ignored, so a rig that writes them would lose them silently.
    Nothing is done when no body holds an integer other than 0, and a master that already has its own rule is left alone
    (the migration would overwrite it): the integers are then reported as ignored.
    :return: Number of solvers migrated.
    """
    holders = []
    for node_type in ("tTissue", "tBone", "tCloth"):
        for node in cmds.ls(type=node_type) or []:
            if cmds.objExists(node + ".collisionSets") and cmds.getAttr(node + ".collisionSets").strip() not in ("", "0"):
                holders.append(node)
    if not holders:
        return 0
    done = 0
    for solver in solvers:
        shape = (cmds.listRelatives(solver, shapes=True, type="sofaSolverShape") or [None])[0]
        if not shape:
            continue
        masters = [s for s in sources(shape + ".iSets") if cmds.nodeType(s) == "tSet" and cmds.getAttr(s + ".master")]
        if not masters:
            continue   # legacy solver without master: the integers are read as they stand
        rule = cmds.getAttr(masters[0] + ".collisionRule")
        if rule not in ("", "@all"):
            report.warn("{}: the master {} has its own rule ({}), the collisionSets integers of the rig are ignored".format(
                solver, masters[0], rule))
            continue
        try:
            run_fem('-setFromCollisionSets "{}"'.format(solver))
            done += 1
        except RuntimeError as exc:
            report.warn("{}: collisionSets migration failed, the integers are ignored: {}".format(solver, str(exc).strip()))
    if done:
        report.note("collisionSets of {} solver(s) migrated to sets".format(done))
    return done


def quote(names):
    return " ".join('"{}"'.format(n) for n in names)


def new_nodes(node_type, before):
    """Nodes of a type that are not in before (nodes created by the last command)."""
    before = set(before)
    return [n for n in (cmds.ls(type=node_type) or []) if n not in before]


# -----------------------------------------------------------------------
# Deformation chain
# -----------------------------------------------------------------------

# Shape type -> (input plug of the visible shape, name of the MFn type of the origin shape)
_CHAIN_START = {"mesh": ("inMesh", "kMesh"), "nurbsCurve": ("create", "kNurbsCurve")}


def _upstream_plug(source):
    """
    Input plug to follow upstream of a node reached through source (outputGeometry[k] -> input[k].inputGeometry,
    else inputGeometry / inputPolymesh / inMesh / inputCurve), None on a creation node.
    """
    fn = om.MFnDependencyNode(source.node())
    if source.isElement and om.MFnAttribute(source.array().attribute()).name == "outputGeometry":
        element = fn.findPlug("input", False).elementByLogicalIndex(source.logicalIndex())
        return element.child(fn.attribute("inputGeometry"))
    for name in ("inputGeometry", "inputPolymesh", "inMesh", "inputCurve"):
        if fn.hasAttribute(name):
            return fn.findPlug(name, False)
    return None


def _walk_chain(transform, shape_type):
    """
    Walk up the deformation chain from the input of the visible shape.
    :return: (list of (node MObject, geometry index or None) met before the origin, origin shape MObject or None).
    """
    visible = visible_shape(transform, shape_type)
    if not visible:
        return [], None
    start, fn_type_name = _CHAIN_START[shape_type]
    fn_type = getattr(om.MFn, fn_type_name)
    plug = om.MFnDependencyNode(depend_node(visible)).findPlug(start, False)
    nodes = []
    for _ in range(_MAX_CHAIN):
        source = plug.source()
        if source.isNull:
            return nodes, None
        node = source.node()
        if node.hasFn(fn_type):
            return nodes, node
        index = source.logicalIndex() if source.isElement else None
        nodes.append((node, index))
        # a projected fat inner: the chain starts at its tFatProject, whose oMesh feeds the inner Orig (its input is
        # the outer rest), same rule as FemBuilder.cpp chainOriginShape
        fn = om.MFnDependencyNode(node)
        if fn.typeName == "tRetopo":
            # the light inner of a projected fat: its tFatProject (inMesh <- oProjected) is part of the chain, and the light mesh feeds
            # the inner Orig
            owner = long_name(transform)
            project = fn.findPlug("inMesh", False).source().node()
            for dest in fn.findPlug("outMesh", False).destinations():
                if dest.node().hasFn(fn_type) and                         om.MDagPath.getAPathTo(dest.node()).fullPathName().startswith(owner + "|"):
                    if om.MFnDependencyNode(project).typeName == "tFatProject":
                        nodes.append((project, None))
                    return nodes, dest.node()
        if fn.typeName == "tFatProject":
            owner = long_name(transform)
            for dest in fn.findPlug("oMesh", False).destinations():
                if dest.node().hasFn(fn_type) and \
                        om.MDagPath.getAPathTo(dest.node()).fullPathName().startswith(owner + "|"):
                    return nodes, dest.node()
        plug = _upstream_plug(source)
        if plug is None:
            return nodes, None
    return nodes, None


def chain_origin_shape(transform, shape_type="mesh"):
    """
    First shape found walking up the deformation chain from the visible shape of a transform: the shape the chain
    really starts from (several intermediate shapes can sit under a transform, only one is the origin). Same
    algorithm as FemBuilder.cpp chainOriginShape.
    :return: Long name of the origin shape, None when the chain does not start from a shape of this transform.
    """
    _, origin = _walk_chain(transform, shape_type)
    if origin is None:
        return None
    origin = om.MDagPath.getAPathTo(origin).fullPathName()
    owner = long_name(transform)
    if not origin.startswith(owner + "|"):
        cmds.warning("[FemRig] {}: the deformation chain starts from {} which is not under the mesh".format(
            transform, origin))
        return None
    return origin


def chain_deformers(transform, node_types):
    """
    Deformers of the given types stacked on a mesh, walked up its own chain by geometry index (never listHistory,
    which crosses the shared embedder and the attachments).
    :return: [(deformer name, geometry index)] from the origin up (creation order).
    """
    nodes, _ = _walk_chain(transform, "mesh")
    found = []
    for node, index in nodes:
        name = om.MFnDependencyNode(node).name()
        if cmds.nodeType(name) in node_types:
            found.append((name, index or 0))
    return found[::-1]


def tpart_of(transform):
    """tPart combining a mesh: the one feeding the rest shape of a sim mesh, or fed by the rest shape of a source."""
    origin = chain_origin_shape(transform)
    if not origin:
        return None
    found = sources(origin + ".inMesh", node_type="tPart") or destinations(origin + ".outMesh", node_type="tPart")
    return found[0] if found else None


def part_meshes(transform):
    """
    Source meshes of a combined body (fat, fem -tissue -parts), in tPart order, from the sim mesh or from one of its
    sources: [] for a mesh that is not combined. The tPart is followed through the rest shape of the mesh, as FemBuilder
    findTGeoOf does.
    :return: List of mesh transforms.
    """
    part = tpart_of(transform)
    if not part:
        return []
    found = []
    for index in cmds.getAttr(part + ".iPart", multiIndices=True) or []:
        mesh = [s for s in sources("{}.iPart[{}].iPartMesh".format(part, index)) if cmds.nodeType(s) == "mesh"]
        if not mesh:
            return []
        found.append(transform_of(long_name(mesh[0])))
    return found


def sim_mesh_of(transform):
    """Sim mesh transform of a combined body (from its sim mesh or one of its sources), None when not combined."""
    part = tpart_of(transform)
    if not part:
        return None
    for shape in destinations(part + ".outMesh", node_type="mesh"):
        return transform_of(long_name(shape))
    return None


def rest_shape_of(transform, kind="simulated"):
    """
    Shape whose points are the rest geometry of a mesh: the chain origin for "simulated" (tissue, cloth; reading the
    visible shape of a simulated body evaluates the solver), else (or without origin) the visible shape.
    """
    if kind == "simulated":
        origin = chain_origin_shape(transform)
        if origin:
            return origin
    return visible_shape(transform)


# -----------------------------------------------------------------------
# Geometry
# -----------------------------------------------------------------------

def _bbox_of(points):
    if not points:
        return [[0.0] * 3, [0.0] * 3]
    return [[min(p[a] for p in points) for a in range(3)], [max(p[a] for p in points) for a in range(3)]]


def diagonal(bbox):
    return sum((hi - lo) ** 2 for lo, hi in zip(bbox[0], bbox[1])) ** 0.5


def mesh_data(transform, kind="simulated", with_points=True):
    """
    Geometry of a mesh as plain data, read on its rest shape (world space).

    :param kind: "simulated" (chain origin) or "visible".
    :param with_points: Store the points (exact, world space) and the polygons: needed to interpolate maps on another topology
        and to create the mesh again.
    :return: Dict kind, path, shape, vertices, faces, topology (checksum), bbox, centroid, sample_indices, samples,
             and points / counts / connects; None when the transform has no mesh.
    """
    shape = rest_shape_of(transform, kind)
    if not shape:
        return None
    fn = om.MFnMesh(dag_path(shape))
    points = [[p.x, p.y, p.z] for p in fn.getPoints(om.MSpace.kWorld)]
    counts, connects = fn.getVertices()
    count = len(points)
    wanted = min(_SIGNATURE_SAMPLES, count)
    if wanted > 1:
        indices = [int(round(i * (count - 1) / float(wanted - 1))) for i in range(wanted)]
    else:
        indices = [0] if count else []
    data = {"kind": kind, "path": long_name(transform), "shape": shape.split("|")[-1], "vertices": count,
            "faces": fn.numPolygons, "topology": topology_checksum(counts, connects), "bbox": _bbox_of(points),
            "centroid": [sum(p[a] for p in points) / max(count, 1) for a in range(3)],
            "sample_indices": indices, "samples": [points[i] for i in indices]}
    if with_points:
        data["points"] = [list(p) for p in points]
        data["counts"] = list(counts)
        data["connects"] = list(connects)
        if kind == "simulated":
            deformer_input = deformer_input_points(transform, points)
            if deformer_input is not None:
                data["deformer_input"] = deformer_input
    return data


def deformer_input_points(transform, rest_points):
    """
    World points of the geometry entering the tTets of a mesh (the surface the embedder binds, after the component tweaks
    below the FEM deformers), read as TTetsNode embeddedCoverPoints does (object points times the world matrix of the
    mesh). Stored only when they differ from the rest points: the host gives them as the cover points of the tets.
    :return: List of [x, y, z], None without tTets or when the input equals the rest shape.
    """
    found = chain_deformers(transform, ("tTets",))
    if not found:
        return None
    tets, index = found[0]
    fn = om.MFnDependencyNode(depend_node(tets))
    plug = fn.findPlug("input", False).elementByLogicalIndex(index).child(fn.attribute("inputGeometry"))
    geometry = plug.asMObject()
    if geometry.isNull() or not geometry.hasFn(om.MFn.kMesh):
        return None
    world = dag_path(transform).inclusiveMatrix()
    points = [[w.x, w.y, w.z] for w in (p * world for p in om.MFnMesh(geometry).getPoints(om.MSpace.kObject))]
    if len(points) == len(rest_points) and all(_close(a, b, 1e-4) for a, b in zip(points, rest_points)):
        return None
    return points


def curve_rest_points(transform):
    """
    World CVs of a curve before its deformers (rivet handle...): origin CVs plus the tweaks of the visible shape, else
    the visible CVs when the curve has no deformer.
    """
    visible = visible_shape(transform, "nurbsCurve")
    if not visible:
        return None
    origin = chain_origin_shape(transform, "nurbsCurve")
    if not origin:
        return [[p.x, p.y, p.z] for p in om.MFnNurbsCurve(dag_path(visible)).cvPositions(om.MSpace.kWorld)]
    world = dag_path(visible).inclusiveMatrix()
    points = []
    for index, point in enumerate(om.MFnNurbsCurve(dag_path(origin)).cvPositions(om.MSpace.kObject)):
        tweak = cmds.getAttr("{}.controlPoints[{}]".format(visible, index))[0]
        world_point = (point + om.MVector(*tweak)) * world
        points.append([world_point.x, world_point.y, world_point.z])
    return points


def curve_world_points(transform):
    """World CVs of a curve as seen (deformers and rivet handles included)."""
    visible = visible_shape(transform, "nurbsCurve")
    if not visible:
        return None
    return [[p.x, p.y, p.z] for p in om.MFnNurbsCurve(dag_path(visible)).cvPositions(om.MSpace.kWorld)]


def move_curve_cv(transform, index, point):
    """
    Put a CV of a curve on a world point through the tweak of the visible shape (controlPoints): works on a deformed
    curve (a rivet re-reads the tweak) as on a plain one.
    """
    visible = visible_shape(transform, "nurbsCurve")
    path = dag_path(visible)
    current = om.MFnNurbsCurve(path).cvPosition(index, om.MSpace.kWorld)
    delta = (om.MPoint(*point) - current) * path.inclusiveMatrixInverse()
    plug = "{}.controlPoints[{}]".format(visible, index)
    tweak = cmds.getAttr(plug)[0]
    cmds.setAttr(plug, tweak[0] + delta.x, tweak[1] + delta.y, tweak[2] + delta.z)


def curve_data(transform, with_points=True):
    """
    Geometry of a curve as plain data: kind "curve", path, cvs (count), degree, form (MFnNurbsCurve form), bbox.

    :param with_points: Also store the rest world CVs (curve_rest_points, exact floats, cm), the Maya knot vector and the
        weights when the curve is rational (the curve can be created again: create_curve).
    :return: The dict, None when the transform has no curve.
    """
    points = curve_rest_points(transform)
    if points is None:
        return None
    fn = om.MFnNurbsCurve(dag_path(visible_shape(transform, "nurbsCurve")))
    data = {"kind": "curve", "path": long_name(transform), "cvs": len(points), "degree": fn.degree, "form": fn.form,
            "bbox": _bbox_of(points)}
    if with_points:
        data["points"] = points
        data["knots"] = list(fn.knots())
        weights = [p.w for p in fn.cvPositions(om.MSpace.kObject)]
        if any(w != 1.0 for w in weights):
            data["weights"] = weights
    return data


def _close(a, b, tol):
    return all(abs(x - y) <= tol for x, y in zip(a, b))


def compare_geometry(name, stored, transform):
    """
    Compare stored geometry data with the scene. The scene is the reference, only a topology difference changes how the
    maps are written.
    :return: List of (severity, message): "topology" for a different topology, "info" for a position difference.
    """
    if not cmds.objExists(transform):
        return [("missing", "{}: not in the scene".format(name))]
    curve = stored["kind"] == "curve"
    with_points = "points" in stored
    if curve:
        current = curve_data(transform, with_points)
    else:
        current = mesh_data(transform, stored["kind"], with_points)
    if current is None:
        return [("missing", "{}: {} has no geometry of the expected type".format(name, transform))]
    problems = []
    keys = ("cvs", "degree", "form") if curve else ("vertices", "faces", "topology")
    for key in keys:
        if key in stored and stored[key] != current[key]:
            problems.append(("topology", "{}: {} {} in the scene, {} stored".format(
                name, key, current[key], stored[key])))
    if problems:
        return problems
    tol = max(1e-4, 1e-3 * diagonal(stored["bbox"]))
    if with_points:
        wrong = [i for i, (a, b) in enumerate(zip(stored["points"], current["points"])) if not _close(a, b, tol)]
        if not wrong:
            return []
        what = "{} of {} {} differ (tolerance {:.5f})".format(len(wrong), len(stored["points"]),
                                                              "CVs" if curve else "vertices", tol)
        if not curve and _close([-stored["centroid"][0]] + list(stored["centroid"][1:]), current["centroid"], tol):
            what = "mirrored in X"
        return [("info", "{}: {}".format(name, what))]
    if not (_close(stored["bbox"][0], current["bbox"][0], tol) and _close(stored["bbox"][1], current["bbox"][1], tol)):
        problems.append(("info", "{}: bounding box differs (tolerance {:.5f})".format(name, tol)))
    if curve:
        return problems
    if not _close(stored["centroid"], current["centroid"], tol):
        mirrored = [-stored["centroid"][0]] + list(stored["centroid"][1:])
        what = "mirrored in X" if _close(mirrored, current["centroid"], tol) else "centroid differs"
        problems.append(("info", "{}: {}".format(name, what)))
    elif any(not _close(a, b, tol) for a, b in zip(stored.get("samples", []), current["samples"])):
        problems.append(("info", "{}: sampled vertices differ (tolerance {:.5f})".format(name, tol)))
    return problems


def create_mesh(data, name, parent=None):
    """
    Create a mesh (world space points) from mesh data.
    :return: The new transform name.
    """
    points = om.MPointArray([om.MPoint(*p) for p in data["points"]])
    created = om.MFnMesh().create(points, data["counts"], data["connects"])
    node = om.MFnDagNode(created)
    transform = node.fullPathName()
    if node.object().hasFn(om.MFn.kMesh):
        transform = cmds.listRelatives(transform, parent=True, fullPath=True)[0]
    transform = cmds.rename(transform, name)
    cmds.sets(transform, edit=True, forceElement="initialShadingGroup")
    if parent:
        transform = cmds.parent(transform, parent)[0]
    return transform


def create_curve(data, name, parent=None):
    """
    Create a NURBS curve (world space CVs) from curve data (curve_data with points).
    :return: The new transform name.
    """
    rational = "weights" in data
    cvs = om.MPointArray([om.MPoint(p[0], p[1], p[2], data["weights"][i] if rational else 1.0)
                          for i, p in enumerate(data["points"])])
    created = om.MFnNurbsCurve().create(cvs, om.MDoubleArray(data["knots"]), data["degree"], data["form"], False, rational)
    node = om.MFnDagNode(created)
    transform = node.fullPathName()
    if node.object().hasFn(om.MFn.kNurbsCurve):
        transform = cmds.listRelatives(transform, parent=True, fullPath=True)[0]
    transform = cmds.rename(transform, name)
    if parent:
        transform = cmds.parent(transform, parent)[0]
    return transform


def read_mesh_points(shape):
    """Points (world), counts and connects of a mesh shape: user tet mesh data."""
    fn = om.MFnMesh(dag_path(shape))
    counts, connects = fn.getVertices()
    return {"points": [[p.x, p.y, p.z] for p in fn.getPoints(om.MSpace.kWorld)],
            "counts": list(counts), "connects": list(connects)}


# -----------------------------------------------------------------------
# Attributes (read)
# -----------------------------------------------------------------------

def _base_attributes():
    """Attributes of the base classes of our nodes (geometryFilter, transform, locator, network), computed once."""
    if not _base_attrs:
        for node_type in _BASE_TYPES:
            _base_attrs.update(cmds.attributeInfo(allAttributes=True, type=node_type) or [])
        probe = cmds.createNode("network")
        _base_attrs.update(cmds.listAttr(probe) or [])
        cmds.delete(probe)
    return _base_attrs


def _is_color(node, name, attr_type):
    return attr_type in ("float3", "double3") and cmds.attributeQuery(name, node=node, usedAsColor=True)


def attr_names(node, listed=(), own=True):
    """
    Attributes to read on a node (no silent drop).

    :param listed: Attributes always read when they exist.
    :param own: Also read every writable scalar / color attribute the node adds to its base classes (internal inputs
                'iXxx', computed outputs 'oXxx' and children of a compound excluded).
    """
    names = [n for n in listed if cmds.objExists("{}.{}".format(node, n))]
    if own:
        base = _base_attributes()
        for name in cmds.listAttr(node, write=True) or []:
            if "." in name or "[" in name or name in base or name in names or name in _SKIPPED_ATTRS:
                continue
            # internal inputs 'iXxx' and computed outputs 'oXxx' (writable only to show in the channel box)
            if len(name) > 1 and name[0] in "io" and name[1].isupper():
                continue
            parent = cmds.attributeQuery(name, node=node, listParent=True)
            # a color is read as a whole, the children of another compound (gravityX...) one by one
            if parent and (_is_color(node, parent[0], cmds.getAttr("{}.{}".format(node, parent[0]), type=True))
                           or cmds.attributeQuery(parent[0], node=node, multi=True)):
                continue
            attr_type = cmds.getAttr("{}.{}".format(node, name), type=True)
            if attr_type in _SCALAR_TYPES or _is_color(node, name, attr_type):
                names.append(name)
    # the envelope of a deformer comes from geometryFilter (base) but is a rig value
    for name in EXTRA_ATTRS.get(cmds.nodeType(node), []) + ["envelope"]:
        if name not in names and cmds.objExists("{}.{}".format(node, name)):
            names.append(name)
    return names


def curve_keys(plug):
    """
    Keys of the animation curve driving a plug (or of a curve node).
    :return: [[time, value, in_tangent, out_tangent, in_angle, out_angle], ...], [] when there is none.
    """
    times = cmds.keyframe(plug, query=True, timeChange=True)
    if not times:
        return []
    return [list(entry) for entry in zip(times, cmds.keyframe(plug, query=True, valueChange=True),
                                         cmds.keyTangent(plug, query=True, inTangentType=True),
                                         cmds.keyTangent(plug, query=True, outTangentType=True),
                                         cmds.keyTangent(plug, query=True, inAngle=True),
                                         cmds.keyTangent(plug, query=True, outAngle=True))]


def anim_curve_fn(curve):
    """MFnAnimCurve of an animCurve node name."""
    selection = om.MSelectionList()
    selection.add(curve)
    return oma.MFnAnimCurve(selection.getDependNode(0))


def anim_curve_info(fn):
    """
    Everything an evaluator outside Maya needs of an animation curve (MFnAnimCurve), in Maya internal units. Time is
    absolute: the key times of a time input are in seconds, whatever the time unit of the scene.
    :return: {"type", "name" (the animCurve node), "weighted", "pre", "post",
              "time_unit" (3 = MTime.kSeconds for a time input: the times are seconds; -1 for a unitless input),
              "times" (key inputs: seconds, or the unitless floats),
              "values", "in" / "out" ([x, y] per key from getTangentXY, x in seconds), "in_type", "out_type",
              "breakdown"}.
    """
    count = fn.numKeys
    times, in_tangents, out_tangents = [], [], []
    unit = -1
    for index in range(count):
        time = fn.input(index)
        # a curve with a time input (animCurveT*) gives MTime keys, a curve with a unitless input (animCurveU*) floats
        if isinstance(time, om.MTime):
            unit = om.MTime.kSeconds
            time = time.asUnits(om.MTime.kSeconds)
        times.append(time)
        in_tangents.append(list(fn.getTangentXY(index, True)))
        out_tangents.append(list(fn.getTangentXY(index, False)))
    if count == 0 and om.MFnDependencyNode(fn.object()).typeName.startswith("animCurveT"):
        unit = om.MTime.kSeconds
    return {"type": om.MFnDependencyNode(fn.object()).typeName, "name": om.MFnDependencyNode(fn.object()).name(),
            "weighted": bool(fn.isWeighted),
            "pre": int(fn.preInfinityType), "post": int(fn.postInfinityType),
            "time_unit": int(unit),
            "times": times, "values": [fn.value(i) for i in range(count)],
            "in": in_tangents, "out": out_tangents,
            "in_type": [int(fn.inTangentType(i)) for i in range(count)],
            "out_type": [int(fn.outTangentType(i)) for i in range(count)],
            "breakdown": [bool(fn.isBreakdown(i)) for i in range(count)]}


def plug_driver(plug):
    """
    What drives a plug, through its unit conversion nodes.
    :return: None when nothing drives it, else {"source": the first node above the plug that is not a unitConversion,
             "curve": that node when it is an animation curve (else None), "factors": the conversionFactor of each
             unitConversion between it and the plug (from the source down to the plug), "plain": True for an animCurveT*
             whose input is not connected (Maya evaluates it at the current time: its keys give the value)}.
    """
    found = cmds.listConnections(plug, source=True, destination=False, plugs=True) or []
    if not found:
        return None
    node, factors = found[0].split(".", 1)[0], []
    for _ in range(_MAX_CHAIN):
        if cmds.nodeType(node) != "unitConversion":
            break
        factors.insert(0, cmds.getAttr(node + ".conversionFactor"))
        above = cmds.listConnections(node + ".input", source=True, destination=False, plugs=True) or []
        if not above:
            break
        node = above[0].split(".", 1)[0]
    node_type = cmds.nodeType(node)
    curve = node if node_type.startswith("animCurve") else None
    plain = bool(curve) and node_type.startswith("animCurveT") and \
        not cmds.listConnections(node + ".input", source=True, destination=False)
    return {"source": node, "curve": curve, "factors": factors, "plain": plain}


def curve_info(plug):
    """
    Evaluator data (anim_curve_info) of the animation curve driving a plug (or of a curve node), None when nothing drives
    the plug. Goes with curve_keys: same curve, same key order. A driven plug whose value is not that of an animCurveT
    evaluated at the current time carries "plug" (its name: a scene export samples its value per frame under that key);
    unit conversions between the curve and the plug add "factors". A driver that is not an animation curve (expression,
    constraint, utility node) gives {"type": "driver", "name" / "plug": the plug, "driver": node, "driver_type": its type}.
    """
    if "." not in plug:
        return anim_curve_info(anim_curve_fn(plug))
    driver = plug_driver(plug)
    if driver is None:
        return None
    if driver["curve"] is None:
        return {"type": "driver", "name": plug, "plug": plug, "driver": driver["source"],
                "driver_type": cmds.nodeType(driver["source"])}
    info = anim_curve_info(anim_curve_fn(driver["curve"]))
    if driver["factors"]:
        info["factors"] = driver["factors"]
    if driver["factors"] or not driver["plain"]:
        info["plug"] = plug
    if not driver["plain"]:
        # the input of the curve is driven (set driven key, time warp): the keys alone do not give the value
        info["input_driven"] = True
    return info


def read_attrs(node, listed=(), skip=(), driven_ok=(), own=True, report=None, curves=None):
    """
    Values and animation keys of the attributes of a node.

    :param curves: Dict filled with the evaluator data (curve_info) of each driven attribute (animation curve or another
        driver, sampled per frame by a scene export).
    :param driven_ok: Attributes whose driver other than an animation curve is expected (recorded elsewhere).
    :return: (attrs {name: value}, keys {name: key list}).
    """
    attrs, keys = {}, {}
    for name in attr_names(node, listed, own):
        if name in skip:
            continue
        plug = "{}.{}".format(node, name)
        source = sources(plug)
        driver = None
        if source and cmds.nodeType(source[0]) != "tLineOfAction":
            driver = plug_driver(plug)
            if driver and driver["curve"] is None and name in driven_ok:
                driver = None
            if driver and not driver["plain"] and report is not None:
                report.warn("{} is driven by {}: a scene export samples its value per frame, a rig keeps its current "
                            "value".format(plug, driver["source"]))
        value = cmds.getAttr(plug)
        # a compound (color) comes back as [(r, g, b)]
        attrs[name] = list(value[0]) if isinstance(value, list) and value and isinstance(value[0], tuple) else value
        # keyframe follows a unit conversion node up to the animation curve
        animated = curve_keys(plug) if source else []
        if animated:
            keys[name] = animated
        if curves is not None and driver is not None and not isinstance(attrs[name], (list, str)):
            info = curve_info(plug)
            if info:
                curves[name] = info
    return attrs, keys


def read_ramps(node):
    """
    Ramps (multi compounds with <name>_Position children) of a node.
    :return: {ramp: [[position, value, interp], ...]} in index order; value [r, g, b] for a color ramp.
    """
    ramps = {}
    base = _base_attributes()
    names = sorted(set(n.split("[")[0] for n in cmds.listAttr(node, write=True, multi=True) or [] if "." not in n))
    for name in names:
        if name in base or cmds.attributeQuery(name, node=node, listParent=True):
            continue
        children = cmds.attributeQuery(name, node=node, listChildren=True) or []
        if "{}_Position".format(name) not in children:
            continue
        value_attr = "{}_Color".format(name) if "{}_Color".format(name) in children else "{}_FloatValue".format(name)
        if value_attr not in children or "{}_Interp".format(name) not in children:
            continue
        entries = []
        for index in cmds.getAttr("{}.{}".format(node, name), multiIndices=True) or []:
            element = "{}.{}[{}]".format(node, name, index)
            value = cmds.getAttr("{}.{}".format(element, value_attr))
            entries.append([cmds.getAttr("{}.{}_Position".format(element, name)),
                            list(value[0]) if isinstance(value, list) else value,
                            cmds.getAttr("{}.{}_Interp".format(element, name))])
        ramps[name] = entries
    return ramps


def read_weights(node, count, index=0, default=1.0):
    """
    Dense per vertex values of weightList[index].weights.
    :param default: Value of a vertex absent from a sparse map (Maya does not store the weights left at default).
    :return: List of values, None when nothing is painted.
    """
    if not cmds.attributeQuery("weightList", node=node, exists=True):
        return None
    plug = "{}.weightList[{}].weights".format(node, index)
    indices = cmds.getAttr(plug, multiIndices=True)
    if not indices:
        return None
    if indices == list(range(count)):
        values = cmds.getAttr("{}[0:{}]".format(plug, count - 1))
        return list(values) if isinstance(values, (list, tuple)) else [values]
    values = [default] * count
    for vertex in indices:
        if vertex < count:
            values[vertex] = cmds.getAttr("{}[{}]".format(plug, vertex))
    return values


# -----------------------------------------------------------------------
# Attributes (write)
# -----------------------------------------------------------------------

def set_value(node, attr, value, report=None):
    """
    Set a scalar, color or string attribute when it exists and is settable (not locked, not connected).
    :return: True when written.
    """
    plug = "{}.{}".format(node, attr)
    if not cmds.objExists(plug):
        if report is not None:
            report.warn("{}: no such attribute, value not written".format(plug))
        return False
    if not cmds.getAttr(plug, settable=True):
        # a locked plug already holding the value (base material envelope) is not a loss
        if cmds.getAttr(plug, lock=True) and not isinstance(value, (str, list, tuple)) \
                and abs(cmds.getAttr(plug) - value) < 1e-9:
            return True
        if report is not None:
            report.warn("{}: locked or connected, value not written".format(plug))
        return False
    attr_type = cmds.getAttr(plug, type=True)
    if isinstance(value, str) and attr_type == "enum":
        fields = (cmds.attributeQuery(attr.split(".")[-1], node=node, listEnum=True) or [""])[0].split(":")
        if value not in fields:
            if report is not None:
                report.warn("{}: unknown enum field {}".format(plug, value))
            return False
        cmds.setAttr(plug, fields.index(value))
    elif isinstance(value, str):
        cmds.setAttr(plug, value, type="string")
    elif isinstance(value, (list, tuple)) and len(value) == 3 and attr_type in ("float3", "double3"):
        cmds.setAttr(plug, *value, type="double3")
    else:
        cmds.setAttr(plug, value)
    return True


def frames_per_second():
    """Frames per second of the scene time unit (the unit of the key times of an animation curve)."""
    return om.MTime(1.0, om.MTime.kSeconds).asUnits(om.MTime.uiUnit())


def set_keys(node, attr, keys, time_scale=1.0):
    """
    Replace the animation keys of an attribute.
    :param keys: [[time, value, in_tangent, out_tangent, (in_angle, out_angle)], ...]
    :param time_scale: Factor on the key times (frames per second of the scene over the one of the rig).
    """
    plug = "{}.{}".format(node, attr)
    if cmds.keyframe(plug, query=True, keyframeCount=True):
        cmds.cutKey(plug, clear=True)
    for entry in keys:
        time, value, in_tangent, out_tangent = entry[:4]
        time = time * time_scale
        # by plug: the name of an object set (tSet) would key its members
        cmds.setKeyframe(plug, time=time, value=value)
        cmds.keyTangent(plug, edit=True, time=(time, time), inTangentType=in_tangent, outTangentType=out_tangent)
        if len(entry) >= 6 and "fixed" in (in_tangent, out_tangent):
            cmds.keyTangent(plug, edit=True, time=(time, time), inAngle=entry[4], outAngle=entry[5])


def set_ramps(node, ramps, report=None):
    """Replace the entries of the ramps of a node: {ramp: [[position, value, interp], ...]}."""
    for name, entries in ramps.items():
        if not cmds.attributeQuery(name, node=node, exists=True):
            if report is not None:
                report.warn("{}: no ramp {}, skipped".format(node, name))
            continue
        for index in cmds.getAttr("{}.{}".format(node, name), multiIndices=True) or []:
            cmds.removeMultiInstance("{}.{}[{}]".format(node, name, index), b=True)
        for index, (position, value, interp) in enumerate(entries):
            element = "{}.{}[{}]".format(node, name, index)
            cmds.setAttr("{}.{}_Position".format(element, name), position)
            if isinstance(value, (list, tuple)):
                cmds.setAttr("{}.{}_Color".format(element, name), *value, type="double3")
            else:
                cmds.setAttr("{}.{}_FloatValue".format(element, name), value)
            cmds.setAttr("{}.{}_Interp".format(element, name), interp)


def write_weights(node, values, index=0):
    """Write a dense per vertex map to weightList[index].weights."""
    if values:
        cmds.setAttr("{}.weightList[{}].weights[0:{}]".format(node, index, len(values) - 1), *values)


# -----------------------------------------------------------------------
# Name resolution in the scene
# -----------------------------------------------------------------------

def _unique(name):
    found = cmds.ls(name)
    return found[0] if len(found) == 1 else None


def resolve_name(name, stored_path=None, report=None):
    """
    Scene node matching a rig name. A name with a namespace that exists in the scene stays in it (a missing "B:foo" never
    resolves to "A:foo"); a namespace the scene does not have is dropped and the node found in another namespace is reported.
    :param stored_path: Long path stored at export (breaks a tie between several candidates), or None.
    :param report: Report receiving the remap to another namespace, or None.
    :return: (shortest unique scene name or None, reason when unresolved).
    """
    if not name:
        return None, "empty name"
    node, dot, attr = name.partition(".")
    found = _unique(node)
    if found:
        return found + dot + attr, None
    stripped = naming.strip_namespace(node)
    leaf = stripped.split("|")[-1]
    # recursive: every namespace; the two patterns can list the same node twice
    candidates = sorted(set(cmds.ls(leaf, "*:" + leaf, recursive=True, long=True) or []))
    namespace = node.split("|")[-1].rpartition(":")[0]
    if namespace and cmds.namespace(exists=":" + namespace.strip(":")):
        wanted = namespace.strip(":")
        candidates = [c for c in candidates if c.split("|")[-1].rpartition(":")[0].strip(":") == wanted]
        namespace = ""
    if "|" in stripped.strip("|"):
        candidates = [c for c in candidates if naming.strip_namespace(c).endswith(stripped.strip("|"))]
    if len(candidates) > 1 and stored_path:
        wanted = naming.strip_namespace(stored_path)
        candidates = [c for c in candidates if naming.strip_namespace(c) == wanted] or candidates
    if len(candidates) == 1:
        resolved = cmds.ls(candidates[0])[0]
        if namespace and report is not None:
            report.remap(name, "the namespace {} is not in the scene, found {}".format(namespace, resolved))
        return resolved + dot + attr, None
    return None, "ambiguous ({} candidates)".format(len(candidates)) if candidates else "not in the scene"
