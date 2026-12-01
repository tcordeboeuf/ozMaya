"""
fem.py - Discovery of the FEM rig nodes of the scene, following the connections wired by FemBuilder.cpp (never
listHistory). ::

    - bodies: the sources of solver shape iGeo[i], followed upstream through iGeo up to the tGeo; the nodes met are
      the payload chain of the body (tTissue / tCloth / tTets / tMaterial / tFiber / tRestShape, or tBone),
    - mesh of a body: tGeo.iInMesh -> shape -> transform; for a fat or a `-tissue -parts` body it is the sim mesh, the
      rig describes the body by its sources (tPart order: refs "mesh" = the first source, "parts" = all of them),
    - attachments: the sources of iAttachment[i] and their iGeo1Data / iGeo2 inputs,
    - lines of action, subtissues, rivets, fields and the embedder: their own plugs.

scan() returns Found records (type, scene node, structural scene key, references, info, solver) used both to read a rig
(Builder.retrieve_from_scene) and to index the nodes already in a scene before a build (no duplicate). A mesh can be a
bone of several solvers: the key of a tBone holds its solver.
"""
from .._maya import cmds

from .. import scene
from ..nodes.solver import solver_shape

_MAX_CHAIN = 1000


class Found(object):
    """A rig node found in the scene."""

    def __init__(self, node_type, node, key, refs=None, info=None):
        self.type = node_type
        self.node = node
        self.key = key
        self.refs = refs or {}
        self.info = info or {}
        self.solver = None      # tSolverTransform the node was found under (scan)

    def __repr__(self):
        return "<Found {} {}>".format(self.type, self.node)


def _chain_of(shape, index):
    """Payload chain of shape.iGeo[index]: the nodes upstream through iGeo up to the tGeo, tGeo first."""
    chain = []
    plug = "{}.iGeo[{}]".format(shape, index)
    for _ in range(_MAX_CHAIN):
        sources = scene.sources(plug)
        if not sources:
            break
        chain.append(sources[0])
        if cmds.nodeType(sources[0]) == "tGeo":
            break
        plug = sources[0] + ".iGeo"
        if not cmds.objExists(plug):
            break
    return chain[::-1]


def geo_of(node):
    """The tGeo of a tGeo or of a node chained to it through iGeo (tBone...), None when there is none."""
    for _ in range(_MAX_CHAIN):
        if cmds.nodeType(node) == "tGeo":
            return node
        sources = scene.sources(node + ".iGeo") if cmds.objExists(node + ".iGeo") else []
        if not sources:
            return None
        node = sources[0]
    return None


def geo_mesh(geo, report=None):
    """(mesh transform, long name of the shape read by the tGeo), (None, None) when iInMesh is not a mesh. The mesh of a
    combined body (fat, -parts) is its sim mesh."""
    sources = scene.sources(geo + ".iInMesh")
    if not sources or cmds.nodeType(sources[0]) != "mesh":
        if report is not None:
            report.warn("{}.iInMesh is not connected to a mesh".format(geo))
        return None, None
    shape = scene.long_name(sources[0])
    return scene.transform_of(shape), shape


def fat_of(geo):
    """(tFat, outer mesh transform) of a fat body's tGeo, None when the body is not a fat."""
    fats = scene.sources(geo + ".iFatData", node_type="tFat") if cmds.objExists(geo + ".iFatData") else []
    if not fats:
        return None
    outer = scene.sources(fats[0] + ".iOuter", node_type="mesh")
    return (fats[0], scene.transform_of(scene.long_name(outer[0]))) if outer else None


def fat_project_of(inner):
    """tFatProject of a projected fat (fem -fat -fatProject), at the head of the inner stack. None when there is none."""
    found = scene.chain_deformers(inner, ("tFatProject",)) if inner else None
    return found[0][0] if found else None


def body_key(mesh):
    """Mesh a rig names a body by: the first source of a combined body (mesh given as its sim mesh or one of its
    sources), the mesh itself otherwise."""
    parts = scene.part_meshes(mesh) if mesh else []
    return parts[0] if parts else mesh


def plug_mesh(plug):
    """Mesh (the body key) of the tGeo / tBone feeding a plug, None when unconnected."""
    sources = scene.sources(plug)
    geo = geo_of(sources[0]) if sources else None
    return body_key(geo_mesh(geo)[0]) if geo else None


def _check_origin(mesh, shape, report):
    origin = scene.chain_origin_shape(mesh)
    if origin and origin != shape and report is not None:
        report.warn("{}: the tGeo reads {} but the deformation chain starts from {} (scene built before the mirror "
                    "fix): the rest shape is wrong, rebuild the rig".format(mesh, shape, origin))


def _loa_curves(loa):
    curves = []
    for index in cmds.getAttr(loa + ".curves", multiIndices=True) or []:
        for source in scene.sources("{}.curves[{}]".format(loa, index)):
            curves.append(scene.transform_of(source))
    return curves


def master_set(shape):
    """Master tSet of a solver shape (iSets), None when it has none."""
    for node in scene.sources(shape + ".iSets", node_type="tSet"):
        if cmds.getAttr(node + ".master"):
            return node
    return None


def _scan_sets(shape, start, report, found):
    """
    Overrides (iOverrides), damping probes (iProbes) and collision sets (iSets, the master excluded) of a solver shape.
    The members of a set are the body nodes it holds, given by their body mesh (the first source of a combined body).
    """
    for index in cmds.getAttr(shape + ".iOverrides", multiIndices=True) or []:
        for node in scene.sources("{}.iOverrides[{}]".format(shape, index), node_type="tAttributeOverride")[:1]:
            found.append(Found("tAttributeOverride", node, ("tAttributeOverride", scene.short(node))))
    for index in cmds.getAttr(shape + ".iProbes", multiIndices=True) or []:
        for probe in scene.sources("{}.iProbes[{}]".format(shape, index), node_type="tDampingProbe")[:1]:
            found.append(probe_found(probe))
    meshes = {}
    for item in found[start:]:
        if item.type in ("tTissue", "tCloth", "tBone"):
            meshes[scene.long_name(item.node)] = (item.refs["mesh"], item.type)
        elif item.type == "tFat":
            meshes[scene.long_name(item.node)] = (item.refs["inner"], "tFat")
    sets = scene.sources(shape + ".iSets", node_type="tSet")
    parents = {}
    for node in sets:
        for member in cmds.sets(node, query=True) or []:
            if cmds.objExists(member) and cmds.nodeType(member) == "tSet":
                parents.setdefault(scene.long_name(member), node)
    ordered = []
    for node in sets:
        if cmds.getAttr(node + ".master"):
            continue
        depth, current, seen = 0, node, set()
        while scene.long_name(current) in parents and scene.long_name(current) not in seen:
            seen.add(scene.long_name(current))
            current = parents[scene.long_name(current)]
            depth += 1
        ordered.append((depth, node))
    ordered.sort(key=lambda item: item[0])
    for depth, node in ordered:
        members, types = [], []
        for member in cmds.sets(node, query=True) or []:
            if not cmds.objExists(member) or cmds.nodeType(member) == "tSet":
                continue
            body = meshes.get(scene.long_name(member))
            if body is None:
                if report is not None:
                    report.warn("set {}: member {} is not a body of the rig, skipped".format(node, member))
                continue
            members.append(body[0])
            types.append(body[1])
        parent = parents.get(scene.long_name(node))
        parent = None if parent is None or cmds.getAttr(parent + ".master") else scene.short(parent)
        found.append(Found("tSet", node, ("tSet", scene.short(node)), {"members": members},
                           {"member_types": types, "parent": parent}))


def probe_found(probe):
    """Found of a tDampingProbe given by its shape or its transform."""
    if cmds.nodeType(probe) == "tDampingProbe":
        shape = scene.long_name(probe)
        xform = scene.short(cmds.listRelatives(shape, parent=True, fullPath=True)[0])
    else:
        xform = scene.short(probe)
        shape = (cmds.listRelatives(xform, children=True, type="tDampingProbe", fullPath=True) or [None])[0]
    bones = scene.sources(shape + ".boneMesh", node_type="mesh") if shape else []
    return Found("tDampingProbe", xform, ("tDampingProbe", xform), {"bone": scene.transform_of(bones[0]) if bones else None},
                 {"shape": shape})


def link_solvers(link):
    """(solver A, solver B) transforms (shortest names) of a tSolverLink, None for a side connected to no solver."""
    ends = []
    for side in ("solverA", "solverB"):
        shapes = scene.sources("{}.{}".format(link, side), node_type="sofaSolverShape")
        parent = cmds.listRelatives(shapes[0], parent=True, fullPath=True) if shapes else None
        ends.append(scene.short(parent[0]) if parent else None)
    return tuple(ends)


def solver_links(xform):
    """The tSolverLink nodes wired to the iLinks of a solver (a link joins two solvers: it is listed by both)."""
    shape = solver_shape(xform)
    links = scene.sources(shape + ".iLinks", node_type="tSolverLink") if shape else []
    return list(dict.fromkeys(links))


def link_found(link):
    """Found of a tSolverLink: info solverA / solverB = the solver transforms it joins (None when a side is empty)."""
    solver_a, solver_b = link_solvers(link)
    return Found("tSolverLink", link, ("tSolverLink", scene.short(link)), {}, {"solverA": solver_a, "solverB": solver_b})


def set_found(set_node):
    """Found of a non-master tSet of the scene (members, parent), None for a master."""
    if cmds.getAttr(set_node + ".master"):
        return None
    for shape in cmds.ls(type="sofaSolverShape") or []:
        if scene.long_name(set_node) in [scene.long_name(s) for s in scene.sources(shape + ".iSets", node_type="tSet")]:
            found = []
            _scan_solver(scene.short(cmds.listRelatives(shape, parent=True, fullPath=True)[0]), None, found, {}, set())
            return next((f for f in found if f.type == "tSet" and scene.long_name(f.node) == scene.long_name(set_node)), None)
    return None


def _scan_solver(xform, report, found, counters, rivets_done):
    shape = solver_shape(xform)
    if not shape:
        if report is not None:
            report.warn("{} has no solver shape, skipped".format(xform))
        return
    start = len(found)
    found.append(Found("tSolverTransform", xform, ("tSolverTransform", scene.short(xform))))
    bodies = {}
    for index in cmds.getAttr(shape + ".iGeo", multiIndices=True) or []:
        chain = _chain_of(shape, index)
        if not chain or cmds.nodeType(chain[0]) != "tGeo":
            if report is not None:
                report.warn("{}.iGeo[{}] does not come from a tGeo, skipped".format(shape, index))
            continue
        mesh, read_shape = geo_mesh(chain[0], report)
        if not mesh:
            continue
        # combined body (fat, -parts): the tGeo reads the sim mesh, the rig is keyed by the first source
        parts = scene.part_meshes(mesh)
        sim = mesh
        if parts:
            mesh = parts[0]
        long_mesh = scene.long_name(mesh)
        by_type = {}
        for node in chain[1:]:
            by_type.setdefault(cmds.nodeType(node), []).append(node)
        if "tBone" in by_type:
            found.append(Found("tBone", by_type["tBone"][0], ("tBone", long_mesh, scene.long_name(xform)), {"mesh": mesh}))
            continue
        body_type = "tTissue" if "tTissue" in by_type else "tCloth" if "tCloth" in by_type else None
        if not body_type:
            if report is not None:
                report.warn("{}: payload chain {} holds no tissue, cloth or bone, skipped".format(mesh, chain))
            continue
        _check_origin(sim, read_shape, report)
        body = by_type[body_type][0]
        bodies[body] = mesh
        # parts: the sources of the combined mesh (the maps of the body are read on the sim mesh and cut by source)
        body_refs = {"mesh": mesh}
        if parts:
            body_refs["parts"] = parts
        info = {"sim": sim if parts else None}
        # fat layer (tFat): inner = the first source, outer = the second one; the tFat builds the body
        fat = fat_of(chain[0]) if body_type == "tTissue" and parts else None
        if fat:
            # keyed by the outer: the inner of a projected fat (fem -fat -fatProject) is created by the build
            found.append(Found("tFat", fat[0], ("tFat", scene.long_name(fat[1])), {"inner": mesh, "outer": fat[1]},
                               {"project": fat_project_of(mesh)}))
            body_refs["fat_outer"] = fat[1]
            # its light inner: the tRetopo downstream of its tFatProject (the topology is stored when there is one)
            project = fat_project_of(mesh)
            lights = cmds.listConnections(project + ".oProjected", source=False, destination=True, type="tRetopo") if project else None
            # the topology is stored when there is one, and the sculpt (acting on the light mesh) when one is connected
            if lights and (cmds.getAttr(lights[0] + ".retopoFaces") or cmds.listConnections(lights[0] + ".iSculpt", source=True, destination=False)):
                found.append(Found("tRetopo", lights[0], ("tRetopo", scene.long_name(fat[1]), "fat"),
                                   {"source": fat[1], "target": mesh}, {"kind": "fat"}))
        found.append(Found(body_type, body, (body_type, long_mesh), dict(body_refs), dict(info)))
        for tets in by_type.get("tTets", [])[:1]:
            found.append(Found("tTets", tets, ("tTets", long_mesh), dict(body_refs), dict(info)))
        for layer, material in enumerate(by_type.get("tMaterial", [])):
            found.append(Found("tMaterial", material, ("tMaterial", long_mesh, layer), dict(body_refs),
                               dict(info, layer=layer)))
        for index_map, collision_map in enumerate(by_type.get("tCollisionMap", [])):
            found.append(Found("tCollisionMap", collision_map, ("tCollisionMap", long_mesh, index_map), dict(body_refs),
                               dict(info, index=index_map)))
        for index_fiber, fiber in enumerate(by_type.get("tFiber", [])):
            found.append(Found("tFiber", fiber, ("tFiber", long_mesh, index_fiber), dict(body_refs),
                               dict(info, index=index_fiber)))
            fiber_id = "fiber:{}:{}".format(mesh, index_fiber)
            for loa in scene.sources(fiber + ".iLineOfActionData", node_type="tLineOfAction")[:1]:
                found.append(Found("tLineOfAction", loa, ("tLineOfAction", scene.long_name(fiber), None),
                                   {"curves": _loa_curves(loa)},
                                   {"owner_id": fiber_id, "owner_type": "tFiber", "plug": None}))
        for occurrence, rest in enumerate(by_type.get("tRestShape", [])):
            found.append(Found("tRestShape", rest, ("tRestShape", long_mesh, occurrence), dict(body_refs),
                               dict(info, occurrence=occurrence)))
            rest_id = "restShape:{}".format(mesh) + (":{}".format(occurrence) if occurrence else "")
            plugs = [("targetWeight[{}]".format(position), "targetWeight[{}]".format(index)) for position, index
                     in enumerate(cmds.getAttr(rest + ".target", multiIndices=True) or [])] + [("envelope", "envelope")]
            for stored, attr in plugs:
                for loa in scene.sources("{}.{}".format(rest, attr), node_type="tLineOfAction")[:1]:
                    found.append(Found("tLineOfAction", loa, ("tLineOfAction", scene.long_name(rest), stored),
                                       {"curves": _loa_curves(loa)},
                                       {"owner_id": rest_id, "owner_type": "tRestShape", "plug": stored}))
    # subtissues
    tissues = dict((n, m) for n, m in bodies.items() if cmds.nodeType(n) == "tTissue")
    for item in found:
        if item.type == "tTissue" and item.node in tissues:
            sources = scene.sources(item.node + ".iParentTissue")
            if sources and sources[0] in tissues:
                item.refs["parent_tissue"] = tissues[sources[0]]
            elif sources and report is not None:
                report.warn("parent tissue {} of {} is not in the rig".format(sources[0], item.node))
    # attachments
    pairs = {}
    body_types = dict((f.key[1], f.type) for f in found if f.type in ("tTissue", "tCloth", "tBone"))
    for index in cmds.getAttr(shape + ".iAttachment", multiIndices=True) or []:
        sources = scene.sources("{}.iAttachment[{}]".format(shape, index))
        if not sources or cmds.nodeType(sources[0]) != "tAttachment":
            continue
        node = sources[0]
        source, target = plug_mesh(node + ".iGeo1Data"), plug_mesh(node + ".iGeo2")
        if not (source and target):
            if report is not None:
                report.warn("{} is not connected to two bodies, skipped".format(node))
            continue
        pair = (scene.long_name(source), scene.long_name(target))
        occurrence = pairs.get(pair, 0)
        pairs[pair] = occurrence + 1
        refs = {"source": source, "target": target}
        source_parts = scene.part_meshes(source)
        if source_parts:
            refs["source_parts"] = source_parts
        target_parts = scene.part_meshes(target)
        if target_parts:
            refs["target_parts"] = target_parts
        found.append(Found("tAttachment", node, ("tAttachment",) + pair + (occurrence,), refs,
                           {"position": counters.setdefault("attachment", [0])[0],
                            "target_body": body_types.get(pair[1])}))
        counters["attachment"][0] += 1
    # rivets: started by this solver, or by none (taken by the first solver scanned)
    for node in cmds.ls(type="tRivetToBone") or []:
        if node in rivets_done:
            continue
        driver = scene.sources(node + ".startFrame")
        if driver and scene.long_name(driver[0]) != scene.long_name(xform):
            continue
        rivets_done.add(node)
        geometry = cmds.deformer(node, query=True, geometry=True) or []
        bone = scene.sources(node + ".rivetMesh")
        cvs = [int(i) for i in (cmds.getAttr(node + ".cvIndices") or [])]
        if not (geometry and bone and cvs):
            if report is not None:
                report.warn("rivet {} skipped: no curve, bone or CV".format(node))
            continue
        curve = scene.transform_of(geometry[0])
        found.append(Found("tRivetToBone", node, ("tRivetToBone", scene.long_name(curve), tuple(cvs)),
                           {"curve": curve, "bone": scene.transform_of(bone[0])},
                           {"position": counters.setdefault("rivet", [0])[0]}))
        counters["rivet"][0] += 1
    # fields: one adaptor per Maya field
    adaptors = {}
    for body, mesh in bodies.items():
        for adaptor in scene.sources(body + ".fields"):
            if cmds.nodeType(adaptor) == "tFieldAdaptor":
                adaptors.setdefault(adaptor, []).append(mesh)
    for adaptor, meshes in adaptors.items():
        sources = scene.sources(adaptor + ".field")
        if not sources:
            if report is not None:
                report.warn("field adaptor {} has no field, skipped".format(adaptor))
            continue
        field = scene.short(sources[0])
        found.append(Found("tFieldAdaptor", adaptor, ("tFieldAdaptor", scene.long_name(field)),
                           {"field": field, "bodies": meshes}))
    for embedder in scene.destinations(shape + ".oSolved", node_type="tEmbedder")[:1]:
        found.append(Found("tEmbedder", embedder, ("tEmbedder", scene.long_name(xform)),
                           info={"solver": scene.short(xform)}))
    _scan_sets(shape, start, report, found)
    # links: listed by both solvers, kept under the first one scanned
    listed = set(scene.long_name(f.node) for f in found if f.type == "tSolverLink")
    for link in solver_links(xform):
        if scene.long_name(link) not in listed:
            found.append(link_found(link))
    for item in found[start:]:
        item.solver = xform


def scan(solvers=None, report=None):
    """
    FEM rig nodes of the scene.
    :param solvers: tSolverTransform (or solver shape) names, every solver of the scene when None.
    :return: List of Found, solver by solver.
    """
    if solvers is None:
        solvers = cmds.ls(type="tSolverTransform") or []
    found, counters, rivets_done = [], {}, set()
    for solver in solvers:
        if cmds.nodeType(solver) != "tSolverTransform":
            solver = scene.short(cmds.listRelatives(solver, parent=True, fullPath=True)[0])
        _scan_solver(solver, report, found, counters, rivets_done)
    _scan_mesh_retopos(found)
    return found


def _scan_mesh_retopos(found):
    """tRetopo of a plain mesh (fem -retopo mesh): no solver, source = the mesh it reads, target = its light mesh."""
    for node in cmds.ls(type="tRetopo") or []:
        if cmds.listConnections(node + ".inMesh", source=True, destination=False, type="tFatProject"):
            continue   # the light inner of a fat: found with its tFat
        sources = cmds.listConnections(node + ".inMesh", source=True, destination=False, type="mesh") or []
        lights = cmds.listConnections(node + ".outMesh", source=False, destination=True, type="mesh") or []
        if not sources or not lights or not cmds.getAttr(node + ".retopoFaces"):
            continue
        source, light = scene.transform_of(sources[0]), scene.transform_of(lights[0])
        found.append(Found("tRetopo", node, ("tRetopo", scene.long_name(source), "mesh"), {"source": source, "target": light},
                           {"kind": "mesh"}))


def scan_deformers(meshes, node_types, report=None):
    """
    Maya deformers stacked on meshes (walked up each mesh chain by geometry index), one Found per (deformer, mesh),
    origin first.
    :param meshes: Mesh transforms.
    :param node_types: Deformer node types to report.
    """
    found = []
    for mesh in meshes:
        if not mesh or not cmds.objExists(mesh) or not scene.visible_shape(mesh):
            continue
        long_mesh = scene.long_name(mesh)
        occurrences = {}
        for node, index in scene.chain_deformers(mesh, node_types):
            node_type = cmds.nodeType(node)
            occurrence = occurrences.get(node_type, 0)
            occurrences[node_type] = occurrence + 1
            found.append(Found(node_type, node, (node_type, long_mesh, occurrence), {"mesh": scene.short(mesh)},
                               {"index": index}))
    return found
