"""
bodies.py - Rig nodes of the simulated bodies: tTissue (+ subtissue link), tFat, tTets, tMaterial layers, tCloth, tBone.

`fem -tissue` creates the tTissue, its tTets and its base tMaterial; `fem -cloth` the tCloth and its base tMaterial.
`fem -fat inner outer` combines the inner and the outer (tPart) into the sim mesh `<outer>_fatSim`, which carries the tissue
stack, and creates the tFat; `fem -tissue -parts` does the same for any meshes (docs/theory/fat.rst, "One combined sim mesh").
A combined body is keyed by its first source (refs "mesh") and lists its sources in refs "parts" (tPart order); the map of
each deformer of the sim mesh is stored cut by source (Map roles "mesh", "part_1"...) and joined at the build.
`fem -fat -fatProject outer targets` also generates the inner `<outer>_fatInner` from the tFatProject at the head of the
inner stack (docs/theory/fat.rst, "Projection").
The base layer (index 0) is never created on its own; the other layers are added by `fem -material`, in order.
"""
import heapq
import math

from .._maya import cmds
from .._maya import om

from oz.rig import create
from .. import interpolate
from .. import scene
from oz.rig.parameters import Map
from .base import SOLVER_REF, RigNode, register
from oz.rig.model import bodies as _model

TET_TYPE_BCC = 2
# hidden group of the static user tet mesh copies an import makes (fem -userTetMesh feeds tTets.iTet with them)
USER_TET_GROUP = "oz_user_tet_meshes"
# tTets.region[r] children (regions of a cut fat or tissue meshed separately): rig key -> attribute
_REGION_ATTRS = (("enable", "regionEnable"), ("tet_size", "regionTetSize"),
                 ("surface_refinement", "regionSurfaceRefinement"),
                 ("refinement_propagation", "regionRefinementPropagation"), ("max_resolution", "regionMaxResolution"))
# tFatProject: painted maps of the inner (doubleArray, empty = default) and attributes kept out of its settings part
# (startFrame comes from the solver; recompute is written last, so that the build settings are projected)
_PROJECT_MAPS = create.FAT_PROJECT_MAPS
_PROJECT_SKIP = ("startFrame", "recompute")
# tRetopo: the frozen topology (attribute of the node, key of the record data, array type)
_RETOPO_ARRAYS = (("faces", "retopoFaces", "Int32Array"), ("anchors", "retopoAnchors", "Int32Array"),
                  ("weights", "retopoWeights", "doubleArray"), ("lifts", "retopoLifts", "doubleArray"))
_RETOPO_SKIP = tuple(attr for _, attr, _ in _RETOPO_ARRAYS) + ("featureEdges",) + tuple(attr for attr, _ in create.FAT_PROJECT_MAPS)
# the sculpt of a tRetopo: its settings are attrs of the record only when a sculpt is connected
_SCULPT_ATTRS = tuple(create.RETOPO_SCULPT_ATTRS)


def _register_created(ctx, created):
    """Index the nodes a body command created (tTets, base tMaterial) under their scene keys."""
    for key, node in created.items():
        ctx.existing.setdefault(key, node)


def _mesh_fn(mesh):
    sel = om.MSelectionList()
    sel.add(mesh)
    dag = sel.getDagPath(0)
    dag.extendToShape()
    return dag, om.MFnMesh(dag)


def _edge_vertices(mesh, edges):
    """Vertex pairs of edge ids of a mesh."""
    if not edges or not mesh or not cmds.objExists(mesh):
        return []
    _, fn = _mesh_fn(mesh)
    return [list(fn.getEdgeVertices(e)) for e in edges if 0 <= e < fn.numEdges]


def _set_seam_mode(plug, mode):
    """cut[].seamMode of a tFat / tTets: 2 (sliding) is hidden from the user (no enum label)
    and refused by setAttr: written through the API."""
    sel = om.MSelectionList()
    sel.add(plug)
    sel.getPlug(0).setShort(int(mode))


def _placement(ctx, mesh, target):
    """Point transform placing the stored source mesh on its target (mirror, aligned bounding boxes, or identity), as
    the rig correspondence does."""
    if ctx.mirror_axis:
        return interpolate.mirror_transform(ctx.mirror_axis)
    if ctx.align:
        return interpolate.align_transform(ctx.builder.meshes[mesh]["bbox"], ctx.target_mesh(target)["bbox"])
    return interpolate.identity_transform


def _fat_regions(fat):
    """
    Regions of a fat split by its through cuts, as tFat numbers them (faces of the outer rest mesh joined across the
    edges not cut, numbered in the order of their first face): world centroid of each region, [] when not split.
    """
    if not fat or not cmds.objExists(fat):
        return []
    edges = set()
    for index in cmds.getAttr(fat + ".cut", multiIndices=True) or []:
        elem = "{}.cut[{}]".format(fat, index)
        if cmds.getAttr(elem + ".cutEnable") and cmds.getAttr(elem + ".cutDepth") >= 1.0:
            edges.update(cmds.getAttr(elem + ".cutOuterEdges") or [])
    sources = scene.sources(fat + ".iOuter")
    return _regions_of(sources[0], edges) if sources else []


def _tissue_cut_mesh(mesh):
    """Mesh whose edges a tissue cut stores: the sim mesh of a combined body (`-tissue -parts`), else the mesh itself."""
    return scene.sim_mesh_of(mesh) or mesh if mesh else None


def _tissue_cut_edges(tets):
    """Edges of the enabled cuts of a tTets (tissue cut, fem -cut)."""
    edges = set()
    for index in cmds.getAttr(tets + ".cut", multiIndices=True) or []:
        elem = "{}.cut[{}]".format(tets, index)
        if cmds.getAttr(elem + ".cutEnable"):
            edges.update(cmds.getAttr(elem + ".cutEdges") or [])
    return edges


def _regions_of(mesh, edges):
    """
    Regions of a mesh split by cut edges, as tFat / tTets number them (faces joined across the edges not cut, numbered
    in the order of their first face): world centroid of each region, [] when not split.
    """
    if not edges or not mesh or not cmds.objExists(mesh):
        return []
    sel = om.MSelectionList()
    sel.add(mesh if cmds.nodeType(mesh) == "mesh" else scene.visible_shape(mesh))
    dag = sel.getDagPath(0)
    fn = om.MFnMesh(dag)
    parent = list(range(fn.numPolygons))

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    it = om.MItMeshEdge(dag)
    while not it.isDone():
        if it.index() not in edges:
            faces = list(it.getConnectedFaces())
            for f in faces[1:]:
                a, b = find(faces[0]), find(f)
                if a != b:
                    parent[max(a, b)] = min(a, b)
        it.next()
    points = fn.getPoints(om.MSpace.kWorld)
    region_of_root, sums = {}, []
    for f in range(fn.numPolygons):
        root = find(f)
        if root not in region_of_root:
            region_of_root[root] = len(sums)
            sums.append([0.0, 0.0, 0.0, 0])
        acc = sums[region_of_root[root]]
        for v in fn.getPolygonVertices(f):
            p = points[v]
            acc[0] += p.x
            acc[1] += p.y
            acc[2] += p.z
            acc[3] += 1
    if len(sums) < 2:
        return []
    return [[s[0] / max(s[3], 1), s[1] / max(s[3], 1), s[2] / max(s[3], 1)] for s in sums]


def _fat_of_outer(outer):
    """tFat whose outer surface is a mesh transform (None when there is none)."""
    if not outer or not cmds.objExists(outer):
        return None
    outer = scene.long_name(outer)
    for fat in cmds.ls(type="tFat") or []:
        sources = scene.sources(fat + ".iOuter")
        if sources and scene.long_name(scene.transform_of(sources[0])) == outer:
            return fat
    return None


def _fat_inner(fat):
    """Inner mesh transform of a tFat, None when unconnected."""
    sources = scene.sources(fat + ".iInner")
    return scene.transform_of(sources[0]) if sources else None


def _fat_inner_model(inner):
    """Inner model feeding the rest shape of a fat inner (model outMesh -> inner Orig.inMesh), None when none."""
    origin = scene.chain_origin_shape(inner) if inner else None
    sources = scene.sources(origin + ".inMesh") if origin else []
    if sources and cmds.nodeType(sources[0]) == "mesh":
        return scene.transform_of(sources[0])
    return None


def _link_fat_inner_model(model, inner):
    """model outMesh -> the inner rest shape (Orig), as fem -fat model outer does."""
    origin = scene.chain_origin_shape(inner)
    shape = scene.visible_shape(model)
    if origin and shape:
        cmds.connectAttr(shape + ".outMesh", origin + ".inMesh", force=True)
    return bool(origin and shape)


def _fat_project(fat):
    """tFatProject of a tFat (head of its inner stack), None for a fat with a modelled (or baked) inner."""
    sources = scene.sources(fat + ".iInner")
    found = scene.chain_deformers(scene.transform_of(sources[0]), ("tFatProject",)) if sources else None
    return found[0][0] if found else None


def _retopo_of_project(fat_project):
    """tRetopo downstream of a tFatProject (its light inner), None when the inner keeps the topology of the projection."""
    found = cmds.listConnections(fat_project + ".oProjected", source=False, destination=True, type="tRetopo") or []
    return found[0] if found else None


def _target_indices(fat_project):
    """{long name of the target transform: iTarget index} of a tFatProject."""
    found = {}
    for index in cmds.getAttr(fat_project + ".iTarget", multiIndices=True) or []:
        sources = scene.sources("{}.iTarget[{}].iTargetMesh".format(fat_project, index))
        if sources:
            found[scene.long_name(scene.transform_of(sources[0]))] = index
    return found


def _match_regions(stored, targets, place):
    """
    Target region index for each stored region: the target region whose centroid is the closest to the placed stored
    centroid (each target region used once, closest pairs first).
    :return: {stored index: target index}.
    """
    pairs = []
    for s, centroid in enumerate(stored):
        placed = place(centroid)
        for t, other in enumerate(targets):
            pairs.append((sum((a - b) ** 2 for a, b in zip(placed, other)), s, t))
    matched, used = {}, set()
    for _, s, t in sorted(pairs):
        if s not in matched and t not in used:
            matched[s] = t
            used.add(t)
    return matched


def _edge_graph(mesh):
    """Vertex adjacency of a mesh: {vertex: [(neighbour, edge id, length)]}."""
    _, fn = _mesh_fn(mesh)
    points = fn.getPoints(om.MSpace.kWorld)
    graph = {}
    for edge in range(fn.numEdges):
        a, b = fn.getEdgeVertices(edge)
        length = points[a].distanceTo(points[b])
        graph.setdefault(a, []).append((b, edge, length))
        graph.setdefault(b, []).append((a, edge, length))
    return graph


def _distance(a, b):
    return sum((x - y) ** 2 for x, y in zip(a, b)) ** 0.5


def _border_vertices(mesh):
    """Vertices of a scene mesh on an open border."""
    dag, _ = _mesh_fn(mesh)
    border = set()
    it = om.MItMeshVertex(dag)
    while not it.isDone():
        if it.onBoundary():
            border.add(it.index())
        it.next()
    return border


def _border_vertices_of_data(data):
    """Vertices on an open border of stored mesh data (counts / connects): edges used by a single polygon."""
    uses, offset = {}, 0
    for count in data.get("counts") or []:
        polygon = data["connects"][offset:offset + count]
        offset += count
        for i in range(count):
            edge = tuple(sorted((polygon[i], polygon[(i + 1) % count])))
            uses[edge] = uses.get(edge, 0) + 1
    return set(v for edge, n in uses.items() if n == 1 for v in edge)


def _edges_between(graph, a, b):
    """
    The edge joining two vertices, else the edges of the shortest path between them (Dijkstra on the edge lengths;
    no Maya selection involved). [] when they are not connected.
    """
    for vertex, edge, _ in graph.get(a, ()):
        if vertex == b:
            return [edge]
    distance, previous, heap = {a: 0.0}, {}, [(0.0, a)]
    while heap:
        d, vertex = heapq.heappop(heap)
        if vertex == b:
            break
        if d > distance.get(vertex, float("inf")):
            continue
        for other, edge, length in graph.get(vertex, ()):
            nd = d + length
            if nd < distance.get(other, float("inf")):
                distance[other] = nd
                previous[other] = (vertex, edge)
                heapq.heappush(heap, (nd, other))
    if b not in previous:
        return []
    path, vertex = [], b
    while vertex != a:
        vertex, edge = previous[vertex]
        path.append(edge)
    return path[::-1]


def _edges_of_pairs(mesh, pairs):
    """
    Edge ids of stored vertex pairs on the same topology, for a cut saved without its edge ids (a rig written by another host,
    whose edge numbering is not the one of Maya): the edge joining the two vertices (else the shortest edge path, as on another
    topology), sorted. None when the mesh is missing or no pair gives an edge.
    """
    if not pairs or not mesh or not cmds.objExists(mesh):
        return None
    graph = _edge_graph(mesh)
    edges = set()
    for a, b in pairs:
        if a != b:
            edges.update(_edges_between(graph, a, b))
    return sorted(edges) or None


@register
class FatNode(_model.FatNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        node = cls("fat:" + found.refs["inner"], scene.short(found.node))
        node.refs["inner"] = found.refs["inner"]
        node.refs["outer"] = found.refs["outer"]
        rctx.read_attrs(node, found.node)
        clips = []
        for index in cmds.getAttr(found.node + ".iClip", multiIndices=True) or []:
            for source in scene.sources("{}.iClip[{}]".format(found.node, index)):
                xform = scene.transform_of(source) if cmds.nodeType(source) != "transform" else source
                clips.append({"name": scene.short(xform), "matrix": cmds.xform(xform, query=True, matrix=True,
                                                                               worldSpace=True)})
        if clips:
            node.data["clips"] = clips
        # cuts (fem -cut): edge ids of the outer / inner meshes, and their vertex pairs, so that a mirror or another
        # topology can find the edges again through the vertex correspondence
        cuts = []
        for index in cmds.getAttr(found.node + ".cut", multiIndices=True) or []:
            elem = "{}.cut[{}]".format(found.node, index)
            outer_edges = list(cmds.getAttr(elem + ".cutOuterEdges") or [])
            inner_edges = list(cmds.getAttr(elem + ".cutInnerEdges") or [])
            cuts.append({"outer_edges": outer_edges,
                         "inner_edges": inner_edges,
                         "outer_pairs": _edge_vertices(found.refs["outer"], outer_edges),
                         "inner_pairs": _edge_vertices(found.refs["inner"], inner_edges),
                         "depth": cmds.getAttr(elem + ".cutDepth"),
                         "enable": bool(cmds.getAttr(elem + ".cutEnable")),
                         "seam": {"mode": cmds.getAttr(elem + ".seamMode"),
                                  "weight": cmds.getAttr(elem + ".seamWeight"),
                                  "top_weight": cmds.getAttr(elem + ".seamTopWeight"),
                                  "bottom_weight": cmds.getAttr(elem + ".seamBottomWeight"),
                                  "outer_weights": list(cmds.getAttr(elem + ".seamOuterWeights") or [])}})
        if cuts:
            node.data["cuts"] = cuts
        if found.info.get("project"):
            cls._read_project(node, found.info["project"], rctx)
        else:
            model = _fat_inner_model(found.refs["inner"])
            if model:
                node.refs["model"] = model
        return node

    @staticmethod
    def _read_project(node, fat_project, rctx):
        """Projection block: targets (iTarget order), settings and the maps of the inner (the sculpt is the one of the tRetopo)."""
        targets, enables, matrices = [], [], []
        for index in cmds.getAttr(fat_project + ".iTarget", multiIndices=True) or []:
            elem = "{}.iTarget[{}]".format(fat_project, index)
            sources = scene.sources(elem + ".iTargetMesh")
            if not sources:
                rctx.report.warn("{} has no target mesh, skipped".format(elem))
                continue
            targets.append(scene.transform_of(sources[0]))
            enables.append(bool(cmds.getAttr(elem + ".targetEnable")))
            matrices.append(list(cmds.getAttr(elem + ".targetRestMatrix")))
        node.refs["targets"] = targets
        node.parts["project"] = rctx.read_part(fat_project, skip=_PROJECT_SKIP)
        # rest matrices: informative, the build captures the ones of the target scene (fem -fat -fatProject)
        project = {"target_enable": enables, "target_rest_matrices": matrices,
                   "recompute": bool(cmds.getAttr(fat_project + ".recompute"))}
        for attr, default in _PROJECT_MAPS:
            # a map driven by the tRetopo of the fat is painted on its light mesh: it belongs to the tRetopo record
            driven = cmds.listConnections("{}.{}".format(fat_project, attr), source=True, destination=False, type="tRetopo")
            values = None if driven else cmds.getAttr("{}.{}".format(fat_project, attr)) or []
            if values and all(abs(v - 1.0) <= 1e-6 for v in values):
                values = None   # 1 everywhere: unpainted
            node.maps[attr] = Map(role="inner", values=values or None, default=default)
        if scene.sources(fat_project + ".iSource"):
            project["source"] = True
        node.data["project"] = project
        # the inner of a generated fat has the vertex order of the outer: its maps go through the outer, which is exact
        # whatever the projection state of the target inner when they are written; a light inner (its tRetopo has a topology) or a
        # modelled inner has its own topology
        retopo = _retopo_of_project(fat_project)
        light = bool(retopo and cmds.getAttr(retopo + ".retopoFaces"))
        role = "inner" if light or project.get("source") else "outer"
        for attr, _ in _PROJECT_MAPS:
            node.maps[attr].role = role

    def create(self, ctx):
        before = dict((t, cmds.ls(type=t) or []) for t in ("tFat", "tTissue", "tTets", "tMaterial"))
        targets = []
        if self.projected():
            for target in self.refs.get("targets") or []:
                if ctx.scene_name(target):
                    targets.append(ctx.scene_name(target))
                else:
                    ctx.report.skip("{} target {}".format(self.label(), target), "not in the scene")
            if not targets:
                ctx.report.skip(self.label(), "no projection target in the scene")
                return None
        from_model = False
        if self.generated():
            scene.run_fem("-fat -fatProject {}".format(scene.quote([ctx.scene_name(self.refs["outer"])] + targets)))
        else:
            inner, outer = ctx.scene_name(self.refs["inner"]), ctx.scene_name(self.refs["outer"])
            model = ctx.scene_name(self.refs.get("model")) if self.modelled() else None
            if not inner and not model:
                ctx.report.skip(self.label(), "neither the inner {} nor its model {} is in the scene".format(
                    self.refs["inner"], self.refs.get("model")))
                return None
            # only the model (its mirror, modelled by hand): fem -fat creates the simulated inner from it
            from_model = not inner
            scene.run_fem("-fat {}".format(scene.quote([inner or model, outer])))
            if inner and model and _fat_inner_model(inner) is None:
                fats = scene.new_nodes("tFat", before["tFat"])
                if fats and _link_fat_inner_model(model, _fat_inner(fats[0])):
                    ctx.report.note("{}: inner {} fed by its model {}".format(self.label(), inner, model))
            if self.source_mode():
                # the modelled inner recaled on the targets (its topology and paints stay)
                scene.run_fem("-fatProjectInner {}".format(scene.quote([inner] + targets)))
        fats = scene.new_nodes("tFat", before["tFat"])
        if not fats:
            ctx.report.skip(self.label(), "fem -fat created no tFat")
            return None
        if self.generated() or from_model:
            # the rig name of the inner now resolves to the generated one (the nodes keyed by the inner follow)
            inner = _fat_inner(fats[0])
            if inner != self.refs["inner"]:
                ctx.report.remap(self.label(), "inner {} generated as {}".format(self.refs["inner"], inner))
            ctx.resolved[self.refs["inner"]] = inner
        long_inner = ctx.long_name(self.refs["inner"])
        created = {}
        for node_type, key in (("tTissue", ("tTissue", long_inner)), ("tTets", ("tTets", long_inner)),
                               ("tMaterial", ("tMaterial", long_inner, 0))):
            nodes = scene.new_nodes(node_type, before[node_type])
            if nodes:
                created[key] = nodes[0]
        _register_created(ctx, created)
        return fats[0]

    def apply(self, node, ctx, created):
        """tFat values, then the projection block (its maps are doubleArray attributes of tFatProject, not weights)."""
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps)
        if self.projected():
            self._apply_project(node, ctx)

    def _apply_project(self, fat, ctx):
        """Targets (added / removed to match the rig, enable by target), tFatProject settings and maps."""
        label = "{} projection".format(self.label())
        fat_project = _fat_project(fat)
        if not fat_project:
            ctx.report.skip(label, "{} has no tFatProject (baked, or built with a modelled inner)".format(fat))
            return
        wanted = [ctx.scene_name(t) for t in self.refs.get("targets") or []]
        wanted_long = [scene.long_name(t) if t else None for t in wanted]
        current = _target_indices(fat_project)
        missing = [t for t, long_t in zip(wanted, wanted_long) if t and long_t not in current]
        extra = [t for t in current if t not in wanted_long]
        if missing:
            scene.run_fem("-fatTarget {}".format(scene.quote([fat_project] + missing)))
        if extra:
            scene.run_fem("-fatTargetRemove {}".format(scene.quote([fat_project] + extra)))
            ctx.report.note("{}: targets not in the rig removed: {}".format(label, [scene.short(t) for t in extra]))
        if "attributes" in ctx.aspects:
            current = _target_indices(fat_project)
            for long_t, enable in zip(wanted_long, self.data["project"].get("target_enable") or []):
                if long_t in current:
                    cmds.setAttr("{}.iTarget[{}].targetEnable".format(fat_project, current[long_t]), enable)
        ctx.write_part(fat_project, self.parts.get("project") or {})
        if "maps" not in ctx.aspects:
            return
        # the maps of a light inner are written once its tRetopo has its topology (post_build)
        if self._retopo_record(ctx):
            return
        self._write_project_maps(fat_project, ctx)

    def _retopo_record(self, ctx):
        """The tRetopo record of the rig that lights the inner of this fat, None when there is none."""
        for other in ctx.builder.nodes:
            if other.TYPE == "tRetopo" and other.kind() == "fat" and other.refs.get("target") == self.refs.get("inner")                     and other.has_topology():
                return other
        return None

    def _write_project_maps(self, fat_project, ctx):
        for attr, _ in _PROJECT_MAPS:
            map_ = self.maps.get(attr)
            plug = "{}.{}".format(fat_project, attr)
            driver = cmds.listConnections(plug, source=True, destination=False, type="tRetopo") or []
            if driver:
                # painted on the tRetopo (its record writes them); a map of the light inner stored here goes to it
                if map_ is None or map_.values is None or map_.role != "inner":
                    continue
                plug = "{}.{}".format(driver[0], attr)
            if map_ is None or map_.values is None:
                continue   # unpainted: the node keeps its 1 on every vertex
            values = ctx.map_values(self, attr, map_)
            if values is not None:
                cmds.setAttr(plug, values, type="doubleArray")

    def post_build(self, ctx):
        """Clip planes (the stored transforms, or locators at their stored world matrix) and cuts (edge ids)."""
        fat = ctx.built.get(self.id)
        if not fat:
            return
        if self.projected() and "maps" in ctx.aspects and self._retopo_record(ctx):
            fat_project = _fat_project(fat)
            if fat_project:
                self._write_project_maps(fat_project, ctx)
        self._build_cuts(fat, ctx)
        self._build_recompute(fat, ctx)
        clips = self.data.get("clips") or []
        if not clips:
            return
        if ctx.mirror_axis:
            ctx.report.skip("{} clip planes".format(self.label()), "clip planes are not mirrored: place them by hand")
            return
        connected = cmds.getAttr(fat + ".iClip", multiIndices=True) or []
        for index, clip in enumerate(clips):
            if index in connected:
                continue
            xform = clip["name"]
            if not cmds.objExists(xform):
                xform = cmds.spaceLocator(name=clip["name"])[0]
                cmds.xform(xform, matrix=clip["matrix"], worldSpace=True)
                ctx.report.note("{}: clip plane {} recreated as a locator".format(self.label(), xform))
            cmds.connectAttr(xform + ".worldMatrix[0]", "{}.iClip[{}]".format(fat, index), force=True)

    def _build_cuts(self, fat, ctx):
        """
        Cuts: the stored edge ids on the same topology (the edges of the stored vertex pairs when the rig has no ids, written
        by another host); through a mirror or on another topology, the stored vertex pairs
        mapped by the vertex correspondence (an edge between the two mapped vertices, else the shortest edge path), and
        the seam weights per outer vertex interpolated.
        """
        cuts = self.data.get("cuts") or []
        if not cuts or cmds.getAttr(fat + ".cut", multiIndices=True):
            return
        label = "{} cuts".format(self.label())
        same = {}
        for ref in ("inner", "outer"):
            stored = ctx.builder.meshes.get(self.refs[ref])
            problems = scene.compare_geometry(self.refs[ref], stored, ctx.scene_name(self.refs[ref])) if stored else []
            same[ref] = not ctx.mirror_axis and not any(severity == "topology" for severity, _ in problems)
        for index, cut in enumerate(cuts):
            edges = {}
            for ref, ids_key, pairs_key in (("outer", "outer_edges", "outer_pairs"), ("inner", "inner_edges", "inner_pairs")):
                if same[ref] and not cut.get(ids_key) and cut.get(pairs_key):
                    # pairs without edge ids (a rig of another host): the edges of the pairs on the same topology
                    found = _edges_of_pairs(ctx.scene_name(self.refs[ref]), cut.get(pairs_key))
                    if found is None:
                        ctx.report.skip(label, "cut {}: the vertex pairs of {} give no edge".format(index, self.refs[ref]))
                        edges = None
                        break
                    ctx.report.note("{} cut {}: {} {} vertex pairs -> {} edge ids".format(
                        label, index, len(cut.get(pairs_key)), ref, len(found)))
                    edges[ref] = found
                    continue
                if same[ref] or not cut.get(ids_key) and not cut.get(pairs_key):
                    edges[ref] = cut.get(ids_key) or []
                    continue
                remapped = self._remap_edges(ctx, self.refs[ref], cut.get(pairs_key))
                if remapped is None:
                    ctx.report.skip(label, "cut {}: {} has another topology and the rig stores no vertex pairs or no "
                                           "geometry to map them (saved before 2026-10-17?)".format(index, self.refs[ref]))
                    edges = None
                    break
                edges[ref] = remapped
            if edges is None:
                continue
            if not same["outer"]:
                ctx.report.remap("{} cut {}".format(label, index), "{} outer edges mapped to {} ({})".format(
                    len(cut.get("outer_edges") or []), len(edges["outer"]), "mirror" if ctx.mirror_axis else "topology"))
            elem = "{}.cut[{}]".format(fat, index)
            cmds.setAttr(elem + ".cutOuterEdges", edges["outer"], type="Int32Array")
            cmds.setAttr(elem + ".cutInnerEdges", edges["inner"], type="Int32Array")
            cmds.setAttr(elem + ".cutDepth", cut.get("depth", 1.0))
            cmds.setAttr(elem + ".cutEnable", cut.get("enable", True))
            seam = cut.get("seam") or {}
            _set_seam_mode(elem + ".seamMode", seam.get("mode", 0))
            cmds.setAttr(elem + ".seamWeight", seam.get("weight", 1.0))
            cmds.setAttr(elem + ".seamTopWeight", seam.get("top_weight", 1.0))
            cmds.setAttr(elem + ".seamBottomWeight", seam.get("bottom_weight", 1.0))
            weights = seam.get("outer_weights") or []
            if weights and not same["outer"]:
                weights = self._remap_values(ctx, self.refs["outer"], weights) or []
            cmds.setAttr(elem + ".seamOuterWeights", weights, type="doubleArray")

    def _build_recompute(self, fat, ctx):
        """Projected fat, once its values are written: recompute (off freezes the projection, so it comes last)."""
        fat_project = _fat_project(fat) if self.projected() else None
        if fat_project and "attributes" in ctx.aspects and "recompute" in self.data["project"]:
            cmds.setAttr(fat_project + ".recompute", self.data["project"]["recompute"])

    @staticmethod
    def _remap_edges(ctx, mesh, pairs):
        """
        Edge ids on the target of a mesh for stored vertex pairs (None when they cannot be mapped): each cut vertex goes
        to its corresponding target vertex (the closest one to its placed position on a coarser target), consecutive
        vertices are joined by the shortest edge path. So that a cut splitting the source still splits the target:
        an open end on a source border snaps to a close target border, and open ends left inside the target close to
        each other (a source hole the target topology closes) are joined.
        """
        if not pairs or not ctx.can_interpolate(mesh):
            return None
        target = ctx.scene_name(mesh)
        correspondence = ctx.correspondence(mesh, target)
        place = _placement(ctx, mesh, target)
        target_points = ctx.target_mesh(target)["points"]
        source_points = ctx.builder.meshes[mesh]["points"]
        graph = _edge_graph(target)
        lengths = sorted(length for links in graph.values() for _, _, length in links)
        reach = 4.0 * lengths[len(lengths) // 2] if lengths else 0.0
        target_border = sorted(_border_vertices(target))
        source_border = _border_vertices_of_data(ctx.builder.meshes[mesh])
        degree = {}
        for pair in pairs:
            for v in pair:
                degree[v] = degree.get(v, 0) + 1
        mapped = {}
        for vertex in sorted(degree):
            placed = place(source_points[vertex])
            mapped[vertex] = correspondence.nearest_target(vertex)
            if mapped[vertex] is None:
                mapped[vertex] = interpolate.nearest_point_index(placed, target_points)
            if degree[vertex] == 1 and vertex in source_border and target_border:
                hit = target_border[interpolate.nearest_point_index(placed, [target_points[v] for v in target_border])]
                if _distance(target_points[hit], placed) <= reach:
                    mapped[vertex] = hit
        # paths summed modulo 2: a path retracing the previous one cancels instead of leaving a spur, so only the true
        # ends of the cut keep an odd degree
        edges = set()
        for a, b in pairs:
            ta, tb = mapped.get(a), mapped.get(b)
            if ta is None or tb is None or ta == tb:
                continue
            edges.symmetric_difference_update(_edges_between(graph, ta, tb))
        # open ends inside the target: join them by pairs, closest first. A source cut without open end inside its
        # surface (closed, or border to border) has every inner end of its target an artefact of the mapping: joined
        # whatever the distance (reported beyond the reach); otherwise only the close pairs are joined.
        sealed = not any(n == 1 and v not in source_border for v, n in degree.items())
        edge_ends = dict((edge, (v, other)) for v, links in graph.items() for other, edge, _ in links)
        cut_degree = {}
        for edge in edges:
            for v in edge_ends[edge]:
                cut_degree[v] = cut_degree.get(v, 0) + 1
        border = set(target_border)
        ends = sorted(v for v, n in cut_degree.items() if n % 2 and v not in border)
        joins = sorted((_distance(target_points[a], target_points[b]), a, b)
                       for i, a in enumerate(ends) for b in ends[i + 1:])
        used = set()
        for d, a, b in joins:
            if d > reach and not sealed:
                break
            if a in used or b in used:
                continue
            used.update((a, b))
            if d > reach:
                ctx.report.note("{} cut: open ends vtx[{}] and vtx[{}] of the mapped path joined across {:.3g} (check "
                                "the cut on the new topology)".format(target, a, b, d))
            edges.symmetric_difference_update(_edges_between(graph, a, b))
        return sorted(edges)

    @staticmethod
    def _remap_values(ctx, mesh, values):
        if not ctx.can_interpolate(mesh):
            return None
        return ctx.correspondence(mesh, ctx.scene_name(mesh)).apply(values)


@register
class RetopoNode(_model.RetopoNode, RigNode):
    """
    tRetopo: the frozen light topology of a projected fat inner (refs source = the outer, target = the inner) or of a mesh (source = the
    mesh, target = its light mesh). Built after its tFat, before the bodies keyed by the inner: the inner has its final topology when
    their maps are written. A mirror build carries the anchors through the vertex map of the mirrored sources.
    """
    @classmethod
    def read(cls, found, rctx):
        node = cls("retopo:" + found.refs["target"], scene.short(found.node))
        node.refs["source"] = found.refs["source"]
        node.refs["target"] = found.refs["target"]
        sculpt = scene.sources(found.node + ".iSculpt")
        rctx.read_attrs(node, found.node, skip=_RETOPO_SKIP + (() if sculpt else _SCULPT_ATTRS))
        node.data["kind"] = found.info["kind"]
        if sculpt:
            node.refs["sculpt"] = scene.transform_of(sculpt[0])
            capture = cmds.getAttr(found.node + ".sculptCapture") or []
            if capture:
                node.data["sculpt_capture"] = [[round(c, 6) for c in point[:3]] for point in capture]
        for key, attr, _ in _RETOPO_ARRAYS:
            node.data[key] = list(cmds.getAttr("{}.{}".format(found.node, attr)) or [])
        edges = list(cmds.getAttr(found.node + ".featureEdges") or [])
        if edges:
            node.data["feature_edges"] = edges
        node.data["source_vertices"] = cmds.polyEvaluate(found.refs["source"], vertex=True)
        # the maps of the node before, painted on the light mesh (only those that drive it). Without topology the light mesh has the
        # vertex order of the source: its maps go through the source, which is exact (a generated inner has no stored geometry)
        role = "target" if node.data.get("faces") else "source"
        for attr, default in create.FAT_PROJECT_MAPS:
            if cmds.listConnections("{}.o{}{}".format(found.node, attr[0].upper(), attr[1:]), source=False, destination=True):
                values = cmds.getAttr("{}.{}".format(found.node, attr)) or []
                if values and all(abs(v - 1.0) <= 1e-6 for v in values):
                    values = None   # 1 everywhere: unpainted
                node.maps[attr] = Map(role=role, values=values or None, default=default)
        return node

    def create(self, ctx):
        if self.kind() == "fat":
            found = scene.chain_deformers(ctx.scene_name(self.refs["target"]), ("tFatProject",))
            fat_project = found[0][0] if found else None
            if not fat_project:
                ctx.report.skip(self.label(), "{} has no tFatProject".format(self.refs["target"]))
                return None
            return scene.run_fem("-retopoNode {}".format(scene.quote([fat_project])))
        before = cmds.ls(type="tRetopo") or []
        scene.run_fem("-retopoNode -plainMesh {}".format(scene.quote([ctx.scene_name(self.refs["source"])])))
        created = scene.new_nodes("tRetopo", before)
        if not created:
            return None
        light = cmds.listConnections(created[0] + ".outputGeometry[0]", source=False, destination=True, type="mesh") or []
        if light:
            xform = scene.transform_of(light[0])
            ctx.resolved[self.refs["target"]] = xform
        return created[0]

    def apply(self, node, ctx, created):
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps)
        if "maps" not in ctx.aspects or not self.has_topology():
            return
        arrays = dict((key, self.data.get(key) or []) for key, _, _ in _RETOPO_ARRAYS)
        anchors = arrays["anchors"]
        n_source = cmds.polyEvaluate(ctx.scene_name(self.refs["source"]), vertex=True)
        same = (not ctx.mirror_axis and self.data.get("source_vertices") == n_source and anchors and max(anchors) < n_source)
        if not same and ctx.mirror_axis:
            mapped = self._mirror_anchors(ctx, anchors, ctx.scene_name(self.refs["source"]))
            if mapped is not None:
                faces = list(arrays["faces"])
                for t in range(0, len(faces) - 2, 3):
                    faces[t + 1], faces[t + 2] = faces[t + 2], faces[t + 1]
                arrays["faces"], arrays["anchors"] = faces, mapped
                same = True
                # vertex k of the mirrored light mesh is the mirror of the stored vertex k: its maps go by index
                if self.kind() == "fat":
                    ctx.index_meshes.add(self.refs["target"])
                    ctx._targets.pop(ctx.scene_name(self.refs["target"]), None)
                ctx.report.note("{}: retopo mirrored (light maps by index)".format(self.label()))
        if not same:
            # another source topology: the frozen topology does not apply, it is computed again with the stored settings
            scene.run_fem("-retopo {}".format(scene.quote([node])))
            ctx.report.note("{}: retopo computed again (other source topology)".format(self.label()))
            return
        # a mesh fed by the light mesh keeps its old faces when only the topology changes: every consumer is reconnected around the change
        links = [(out, dest) for out in (node + ".outMesh", node + ".outputGeometry[0]")
                 for dest in cmds.listConnections(out, source=False, destination=True, plugs=True) or []]
        for out, dest in links:
            cmds.disconnectAttr(out, dest)
        for key, attr, data_type in _RETOPO_ARRAYS:
            cmds.setAttr("{}.{}".format(node, attr), arrays[key], type=data_type)
        for out, dest in links:
            cmds.connectAttr(out, dest)
        if self.kind() == "fat":
            self._sync_part_count(ctx.scene_name(self.refs["target"]))

    def post_build(self, ctx):
        """The sculpt (fem -fatSculpt; the mesh is recreated from its stored geometry when missing) on the light mesh in its final
        topology, then its stored capture (the neutral of the offset mode; fem -fatSculpt captures the current light mesh)."""
        node = ctx.built.get(self.id)
        if node and "maps" in ctx.aspects:
            self._write_maps(node, ctx)
        sculpt = self.refs.get("sculpt")
        if not node or not sculpt or self.kind() != "fat":
            return
        label = "{} sculpt".format(self.label())
        mesh = ctx.scene_name(sculpt) or self._recreate_sculpt(ctx, label)
        current = scene.sources(node + ".iSculpt")
        if mesh and (not current or scene.long_name(scene.transform_of(current[0])) != scene.long_name(mesh)):
            scene.run_fem("-fatSculpt {}".format(scene.quote([node, mesh])))
        capture = self.data.get("sculpt_capture")
        if capture and mesh and "attributes" in ctx.aspects:
            points = self._points_on_light(ctx, capture, label + " capture")
            if points is not None:
                cmds.setAttr(node + ".sculptCapture", len(points), *[tuple(p) + (1.0,) for p in points], type="pointArray")

    def _write_maps(self, node, ctx):
        """The maps painted on the light mesh, in its final topology (they drive the maps of the node before)."""
        if not self.maps:
            return
        ctx._targets.pop(ctx.scene_name(self.refs["target"]), None)
        for attr, map_ in sorted(self.maps.items()):
            if not cmds.attributeQuery(attr, node=node, exists=True):
                continue
            if map_.values is None:
                continue   # unpainted: the node keeps its 1 on every light vertex
            values = ctx.map_values(self, attr, map_)
            if values is not None:
                cmds.setAttr("{}.{}".format(node, attr), values, type="doubleArray")

    def _light_count(self, ctx):
        target = ctx.scene_name(self.refs["target"])
        return ctx.vertex_count(target) if target else 0

    def _points_on_light(self, ctx, points, label):
        """Stored per vertex positions of the light mesh (sculpt, capture) on the built light mesh: as stored, or placed (mirror /
        alignment) when the retopo was carried by index. None when the vertex count differs (reported)."""
        if not self.has_topology():
            return self._points_on_outer(ctx, points, label)
        count = self._light_count(ctx)
        if len(points) != count:
            ctx.report.skip(label, "the light mesh has {} vertices, the rig stores {} positions (new retopo: sculpt again)".format(
                count, len(points)))
            return None
        if ctx.mirror_axis or ctx.align:
            place = _placement(ctx, self.refs["source"], ctx.scene_name(self.refs["source"]))
            return [list(place(p)) for p in points]
        return [list(p) for p in points]

    def _points_on_outer(self, ctx, points, label):
        """A retopo without topology passes the projection through: sculpt and capture are in the vertex order of the outer. On the
        target outer: as stored on the same topology, else the stored positions placed (mirror / alignment) and blended by the outer
        correspondence. None when they cannot be mapped (reported)."""
        outer = self.refs["source"]
        target = ctx.scene_name(outer)
        count = ctx.vertex_count(target)
        if not ctx.mirror_axis and len(points) == count and ctx.same_topology(outer):
            return [list(p) for p in points]
        stored = ctx.builder.meshes.get(outer) or {}
        if not ctx.can_interpolate(outer) or len(points) != stored.get("vertices"):
            ctx.report.skip(label, "{} has another topology and the rig stores no outer geometry to map the {} "
                                   "positions".format(target, len(points)))
            return None
        place = _placement(ctx, outer, target)
        placed = [place(p) for p in points]
        correspondence = ctx.correspondence(outer, target)
        columns = [correspondence.apply([p[axis] for p in placed]) for axis in range(3)]
        ctx.report.remap(label, "positions mapped from {} to {} vertices ({})".format(
            len(points), count, "mirror" if ctx.mirror_axis else "topology"))
        return [list(p) for p in zip(*columns)]

    def _recreate_sculpt(self, ctx, label):
        """Sculpt mesh missing from the scene: rebuilt from its stored world geometry (the topology of the stored mesh when nothing
        moves it, else the one of the built light mesh with the stored positions placed by index)."""
        sculpt = self.refs["sculpt"]
        stored = ctx.builder.meshes.get(sculpt)
        if not stored or not stored.get("points"):
            ctx.report.skip(label, "{} is not in the scene and the rig stores no geometry to recreate it".format(sculpt))
            return None
        name = sculpt.split("|")[-1].split(":")[-1]
        if not ctx.mirror_axis and not ctx.align and stored.get("vertices") == self._light_count(ctx)                 and (self.has_topology() or ctx.same_topology(self.refs["source"])):
            mesh = scene.create_mesh(stored, name)
        else:
            points = self._points_on_light(ctx, stored["points"], label)
            light = ctx.target_mesh(ctx.scene_name(self.refs["target"]))
            if points is None or not light:
                return None
            mesh = scene.create_mesh({"points": points, "counts": light["counts"], "connects": light["connects"]}, name)
        mesh = scene.short(mesh)
        ctx.resolved[sculpt] = mesh
        ctx.report.note("{}: {} recreated from the stored geometry".format(label, mesh))
        return mesh

    @staticmethod
    def _sync_part_count(inner):
        """The inner changed topology (retopo arrays written): the tPart of the fat takes its new vertex count, as
        `fem -fatRetopo` does. The maps of the sim mesh stack are written after, by the nodes keyed by the inner."""
        tpart = scene.tpart_of(inner) if inner else None
        if not tpart:
            return
        after = om.MFnMesh(scene.dag_path(scene.rest_shape_of(inner))).numVertices
        counts = list(cmds.getAttr(tpart + ".partCounts") or [])
        if counts and counts[0] != after:
            counts[0] = after
            cmds.setAttr(tpart + ".partCounts", counts, type="Int32Array")

    def _mirror_anchors(self, ctx, anchors, outer_shape, tolerance=0.01):
        """
        Anchors of the stored outer carried onto the mirrored target outer: every stored outer vertex mirrored must land
        on a target outer vertex (within tolerance cm). None when the outers are not exact mirrors.
        """
        source = ctx.builder.meshes.get(self.refs.get("source")) or {}
        points = source.get("points")
        if not points or not outer_shape:
            return None
        axis = interpolate.AXES[ctx.mirror_axis.lower()]
        sel = om.MSelectionList()
        sel.add(outer_shape)
        target = [(p.x, p.y, p.z) for p in om.MFnMesh(sel.getDagPath(0)).getPoints(om.MSpace.kWorld)]
        cell = 2.0 * tolerance
        grid = {}
        for index, p in enumerate(target):
            grid.setdefault(tuple(int(math.floor(c / cell)) for c in p), []).append(index)
        mapping = {}
        for v in set(anchors):
            if v >= len(points):
                return None
            q = list(points[v])
            q[axis] = -q[axis]
            key = tuple(int(math.floor(c / cell)) for c in q)
            best, best_d = None, tolerance * tolerance
            for di in (-1, 0, 1):
                for dj in (-1, 0, 1):
                    for dk in (-1, 0, 1):
                        for u in grid.get((key[0] + di, key[1] + dj, key[2] + dk), ()):
                            d = sum((a - b) ** 2 for a, b in zip(target[u], q))
                            if d < best_d:
                                best, best_d = u, d
            if best is None:
                return None
            mapping[v] = best
        return [mapping[v] for v in anchors]



@register
class TissueNode(_model.TissueNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        mesh = found.refs["mesh"]
        node = cls("tissue:" + mesh, scene.short(found.node))
        node.refs["mesh"] = mesh
        node.refs["parent_tissue"] = found.refs.get("parent_tissue")
        if found.refs.get("parts"):
            node.refs["parts"] = list(found.refs["parts"])
        if found.refs.get("fat_outer"):
            node.refs["fat_outer"] = found.refs["fat_outer"]
        rctx.read_attrs(node, found.node)
        return node

    def create(self, ctx):
        if self.refs.get("fat_outer"):
            ctx.report.skip(self.label(), "fat tissue: built by its tFat (fem -fat), which is not built")
            return None
        mesh = ctx.scene_name(self.refs["mesh"])
        before = dict((t, cmds.ls(type=t) or []) for t in ("tTissue", "tTets", "tMaterial"))
        parts = [ctx.scene_name(p) for p in self.refs.get("parts") or []]
        if len(parts) > 1:
            # several meshes, one tissue: the sim mesh <first>_partsSim is built from them
            scene.run_fem("-tissue -parts {}".format(scene.quote(parts)))
        else:
            scene.run_fem("-tissue {}".format(scene.quote([mesh])))
        tissues = scene.new_nodes("tTissue", before["tTissue"])
        if not tissues:
            ctx.report.skip(self.label(), "fem -tissue created no tTissue")
            return None
        long_mesh = ctx.long_name(self.refs["mesh"])
        created = {}
        tets = scene.new_nodes("tTets", before["tTets"])
        if tets:
            cmds.setAttr(tets[0] + ".tetType", TET_TYPE_BCC)
            created[("tTets", long_mesh)] = tets[0]
        bases = scene.new_nodes("tMaterial", before["tMaterial"])
        if bases:
            created[("tMaterial", long_mesh, 0)] = bases[0]
        _register_created(ctx, created)
        return tissues[0]

    def post_build(self, ctx):
        """Subtissue: `fem -addSubtissue parent child` once every tissue exists (parents first: depth order)."""
        parent = self.refs.get("parent_tissue")
        child_node = ctx.built.get(self.id)
        if not parent or not child_node:
            return
        parent_node = ctx.existing.get(("tTissue", ctx.long_name(parent)))
        if not parent_node:
            ctx.report.skip("subtissue {}".format(self.refs["mesh"]), "parent tissue {} is not built".format(parent))
            return
        current = scene.sources(child_node + ".iParentTissue")
        if current and current[0] == parent_node:
            return
        scene.run_fem("-addSubtissue {}".format(scene.quote([ctx.scene_name(parent),
                                                             ctx.scene_name(self.refs["mesh"])])))


@register
class TetsNode(_model.TetsNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        mesh = found.refs["mesh"]
        node = cls("tets:" + mesh, scene.short(found.node))
        node.refs["mesh"] = mesh
        rctx.read_attrs(node, found.node)
        # surface refinement map: per vertex multiplier of surfaceRefinement (a fat: one map over the sim mesh, cut by source)
        if found.refs.get("fat_outer"):
            node.refs["fat_outer"] = found.refs["fat_outer"]
        rctx.read_part_maps(node, found.node, found.refs)
        sources = scene.sources(found.node + ".iTet")
        if sources:
            data = scene.read_mesh_points(sources[0])
            data["name"] = scene.transform_of(sources[0])
            node.data["user_tet_mesh"] = data
        # tissue cuts (fem -cut, tTets.cut[]): edge ids of the mesh the tTets deforms (the sim mesh of a combined body) and
        # their vertex pairs, so that a mirror or another topology finds the edges again through the vertex correspondence.
        # A fat is cut by its tFat.
        cut_mesh = None if found.refs.get("fat_outer") else _tissue_cut_mesh(mesh)
        cuts = []
        for index in (cmds.getAttr(found.node + ".cut", multiIndices=True) or []) if cut_mesh else []:
            elem = "{}.cut[{}]".format(found.node, index)
            edges = list(cmds.getAttr(elem + ".cutEdges") or [])
            cuts.append({"edges": edges, "pairs": _edge_vertices(cut_mesh, edges),
                         "enable": bool(cmds.getAttr(elem + ".cutEnable")),
                         "seam": {"mode": cmds.getAttr(elem + ".seamMode"), "weight": cmds.getAttr(elem + ".seamWeight")}})
        if cuts:
            node.data["cuts"] = cuts
        # regions meshed separately (fem -cutRegions): settings per region index
        regions = []
        for index in cmds.getAttr(found.node + ".region", multiIndices=True) or []:
            elem = "{}.region[{}]".format(found.node, index)
            regions.append(dict([("index", index)] + [(key, cmds.getAttr(elem + "." + attr)) for key, attr in _REGION_ATTRS]))
        if regions:
            node.data["regions"] = regions
            # world centroid of each region, to find the regions again on another topology or a mirror
            centroids = _fat_regions(_fat_of_outer(found.refs.get("fat_outer"))) if found.refs.get("fat_outer") \
                else _regions_of(cut_mesh, _tissue_cut_edges(found.node))
            if centroids:
                node.data["region_centroids"] = centroids
        return node

    def create(self, ctx):
        ctx.report.skip(self.label(), "the tissue of {} is not built (tTets come with fem -tissue)".format(
            self.refs["mesh"]))
        return None

    def post_build(self, ctx):
        """Tissue cuts, then the region settings, once the cuts exist (a fat: the tFat post_build runs first) so the
        regions can be matched."""
        node = ctx.built.get(self.id)
        if not node:
            return
        self._build_cuts(node, ctx)
        if "attributes" not in ctx.aspects or not self.data.get("regions"):
            return
        indices = self._region_indices(ctx)
        for region in self.data["regions"]:
            index = indices.get(region["index"], region["index"])
            if index is None:
                continue
            elem = "{}.region[{}]".format(node, index)
            for key, attr in _REGION_ATTRS:
                if key in region:
                    cmds.setAttr(elem + "." + attr, region[key])

    def _region_indices(self, ctx):
        """
        Target region index of each stored region: tFat numbers the regions in the order of their faces, which another
        topology can change, so they are matched by their centroid placed like the maps (mirror / alignment).
        :return: {stored index: target index or None when the target has fewer regions}, {} to keep the stored ones.
        """
        stored = self.data.get("region_centroids")
        outer = self.refs.get("fat_outer")
        if not stored:
            return {}
        if outer:
            targets = _fat_regions(_fat_of_outer(ctx.scene_name(outer)))
            placed_mesh = outer
        else:
            built = ctx.built.get(self.id)
            targets = _regions_of(_tissue_cut_mesh(ctx.scene_name(self.refs["mesh"])), _tissue_cut_edges(built)) \
                if built else []
            placed_mesh = self.refs["mesh"]
        if not targets:
            return {}
        place = _placement(ctx, placed_mesh, ctx.scene_name(placed_mesh)) if placed_mesh in ctx.builder.meshes \
            else interpolate.identity_transform
        matched = _match_regions(stored, targets, place)
        indices = dict((index, matched.get(index)) for index in range(len(stored)))
        if any(index != target for index, target in indices.items()) or len(targets) != len(stored):
            ctx.report.remap("{} regions".format(self.label()), "{} stored -> {} on the target: {}".format(
                len(stored), len(targets), indices))
        return indices

    def _build_cuts(self, tets, ctx):
        """
        Tissue cuts: the stored edge ids on the same topology (the edges of the stored vertex pairs when the rig has no ids,
        written by another host); through a mirror or on another topology, the stored vertex
        pairs mapped by the vertex correspondence (FatNode._remap_edges: shortest edge paths, loops closed again). A
        combined body (`-tissue -parts`) on another topology is skipped (its edges are the sim mesh ones).
        """
        cuts = self.data.get("cuts") or []
        if not cuts or cmds.getAttr(tets + ".cut", multiIndices=True):
            return
        label = "{} cuts".format(self.label())
        meshes = [self.refs["mesh"]] + list(self.refs.get("parts") or [])[1:]
        same = not ctx.mirror_axis
        for mesh in meshes:
            stored = ctx.builder.meshes.get(mesh)
            problems = scene.compare_geometry(mesh, stored, ctx.scene_name(mesh)) if stored else []
            same = same and not any(severity == "topology" for severity, _ in problems)
        if not same and len(meshes) > 1:
            ctx.report.skip(label, "combined body on another topology or mirrored: cut it again (FEM Tools > Cut)")
            return
        for index, cut in enumerate(cuts):
            edges = cut.get("edges") or []
            if same and not edges and cut.get("pairs"):
                # pairs without edge ids (a rig of another host): the edges of the pairs on the same topology
                found = None if len(meshes) > 1 else _edges_of_pairs(ctx.scene_name(self.refs["mesh"]), cut.get("pairs"))
                if found is None:
                    ctx.report.skip(label, "cut {}: stored as vertex pairs only, {} (cut it again: FEM Tools > Cut)".format(
                        index, "on a combined body" if len(meshes) > 1 else "they give no edge of " + self.refs["mesh"]))
                    continue
                ctx.report.note("{} cut {}: {} vertex pairs -> {} edge ids".format(label, index, len(cut["pairs"]), len(found)))
                edges = found
            if not same:
                edges = FatNode._remap_edges(ctx, self.refs["mesh"], cut.get("pairs"))
                if edges is None:
                    ctx.report.skip(label, "cut {}: {} has another topology and the rig stores no geometry to map "
                                           "the edges".format(index, self.refs["mesh"]))
                    continue
                ctx.report.remap("{} cut {}".format(label, index), "{} edges mapped to {} ({})".format(
                    len(cut.get("edges") or []), len(edges), "mirror" if ctx.mirror_axis else "topology"))
            elem = "{}.cut[{}]".format(tets, index)
            cmds.setAttr(elem + ".cutEdges", edges, type="Int32Array")
            cmds.setAttr(elem + ".cutEnable", cut.get("enable", True))
            seam = cut.get("seam") or {}
            _set_seam_mode(elem + ".seamMode", seam.get("mode", 0))
            cmds.setAttr(elem + ".seamWeight", seam.get("weight", 1.0))

    def apply(self, node, ctx, created):
        RigNode.apply(self, node, ctx, created)
        user_tets = self.data.get("user_tet_mesh")
        if not user_tets or "maps" not in ctx.aspects and "attributes" not in ctx.aspects:
            return
        if scene.sources(node + ".iTet"):
            return
        mesh = self.refs["mesh"]
        stored = ctx.builder.meshes.get(mesh)
        problems = scene.compare_geometry(mesh, stored, ctx.scene_name(mesh)) if stored else [("info", "no geometry")]
        if problems:
            # the tet mesh is world space points of the source shape: on another shape the tets are regenerated
            ctx.report.skip("{} user tet mesh".format(self.label()),
                            "the tissue has another shape ({}): tets regenerated from the tTets settings".format(
                                problems[0][1]))
            return
        # fem -userTetMesh keeps a copy of the mesh it is given: the temporary mesh is deleted right after
        temp = scene.create_mesh(user_tets, user_tets["name"].replace(":", "_").replace("|", "_") + "_import")
        scene.run_fem("-userTetMesh {}".format(scene.quote([ctx.scene_name(mesh), temp])))
        cmds.delete(temp)
        # the static copy feeds tTets.iTet only: hidden, under one group, so that the tissue shows its own tets (a shown copy over
        # the muscle looks like user tets that stay after iTet is disconnected)
        copies = scene.sources(node + ".iTet")
        if copies:
            copy = cmds.listRelatives(copies[0].split(".")[0], parent=True, fullPath=True)[0]
            group = USER_TET_GROUP if cmds.objExists(USER_TET_GROUP) else cmds.group(empty=True, world=True, name=USER_TET_GROUP)
            cmds.setAttr(group + ".visibility", False)
            cmds.parent(copy, group)


@register
class MaterialNode(_model.MaterialNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        mesh = found.refs["mesh"]
        layer = found.info["layer"]
        node = cls("layer:{}:{}".format(mesh, layer), scene.short(found.node))
        node.refs["mesh"] = mesh
        node.data["layer"] = layer
        rctx.read_attrs(node, found.node)
        if layer:
            rctx.read_part_maps(node, found.node, found.refs)
        return node

    def create(self, ctx):
        if not self.data.get("layer"):
            ctx.report.skip(self.label(), "base material of {}: its body is not built".format(self.refs["mesh"]))
            return None
        before = cmds.ls(type="tMaterial") or []
        scene.run_fem("-material {}".format(scene.quote([ctx.scene_name(self.refs["mesh"])])))
        created = scene.new_nodes("tMaterial", before)
        if not created:
            ctx.report.skip(self.label(), "fem -material created no tMaterial")
            return None
        return created[0]


@register
class CollisionMapNode(_model.CollisionMapNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        mesh = found.refs["mesh"]
        index = found.info["index"]
        node = cls("collisionMap:{}:{}".format(mesh, index), scene.short(found.node))
        node.refs["mesh"] = mesh
        node.data["index"] = index
        rctx.read_attrs(node, found.node)
        rctx.read_part_maps(node, found.node, found.refs, default=0.0)
        return node

    def create(self, ctx):
        before = cmds.ls(type="tCollisionMap") or []
        scene.run_fem("-collisionMap {}".format(scene.quote([ctx.scene_name(self.refs["mesh"])])))
        created = scene.new_nodes("tCollisionMap", before)
        if not created:
            ctx.report.skip(self.label(), "fem -collisionMap created no tCollisionMap")
            return None
        return created[0]


@register
class ClothNode(_model.ClothNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        mesh = found.refs["mesh"]
        node = cls("cloth:" + mesh, scene.short(found.node))
        node.refs["mesh"] = mesh
        rctx.read_attrs(node, found.node)
        return node

    def create(self, ctx):
        before = dict((t, cmds.ls(type=t) or []) for t in ("tCloth", "tMaterial"))
        scene.run_fem("-cloth {}".format(scene.quote([ctx.scene_name(self.refs["mesh"])])))
        cloths = scene.new_nodes("tCloth", before["tCloth"])
        if not cloths:
            ctx.report.skip(self.label(), "fem -cloth created no tCloth")
            return None
        bases = scene.new_nodes("tMaterial", before["tMaterial"])
        if bases:
            _register_created(ctx, {("tMaterial", ctx.long_name(self.refs["mesh"]), 0): bases[0]})
        return cloths[0]


@register
class BoneNode(_model.BoneNode, RigNode):
    def scene_key(self, ctx):
        return (self.TYPE, ctx.long_name(self.refs.get("mesh")), scene.long_name(ctx.solver) if ctx.solver else None)

    @classmethod
    def read(cls, found, rctx):
        mesh = found.refs["mesh"]
        node = cls("bone:" + mesh, scene.short(found.node))
        node.refs["mesh"] = mesh
        rctx.read_attrs(node, found.node)
        return node

    def create(self, ctx):
        before = cmds.ls(type="tBone") or []
        scene.run_fem("-bone {}".format(scene.quote([ctx.scene_name(self.refs["mesh"])])))
        created = scene.new_nodes("tBone", before)
        if not created:
            ctx.report.skip(self.label(), "fem -bone created no tBone")
            return None
        return created[0]
