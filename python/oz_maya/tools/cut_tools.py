"""
cut_tools.py - logic of the Cut Manager: cut bodies (tTets of a tissue, tFat), their cuts (cut[]), their regions and the
per-region tet settings (tTets.region[r]). The commands are fem -cut / -cutIndex / -cutRegions / -cutPlane*; the
display is ui/cut_manager.py. See docs/theory/cuts.rst.
"""
import re

import maya.cmds as cmds
import maya.mel as mel
import maya.api.OpenMaya as om

from . import fem_actions

SEAM_LABELS = ("Off", "Fixed")   # seamMode 0 / 1 (2 = sliding, hidden)
# per-region tet settings: (attribute of region[r], node attribute it overrides, label)
REGION_ATTRS = (("regionTetSize", "tetSize", "Tet Size"),
                ("regionSurfaceRefinement", "surfaceRefinement", "Surface Refinement"),
                ("regionRefinementPropagation", "refinementPropagation", "Propagation"),
                ("regionMaxResolution", "maxResolution", "Max Resolution"))
# seam settings of a body (same names on tTets and tFat)
SEAM_BODY_ATTRS = ("seamStiffness", "seamStiffnessExp", "seamDamping", "cutCollisions")


def is_fat(body):
    return cmds.nodeType(body) == "tFat"


def fat_of_tets(tets):
    """tFat whose tet mesh a tTets builds (None for a tissue tTets)."""
    mesh = fem_actions._tets_mesh(tets)
    found = cmds.femQuery(mesh, type="tFat") or [] if mesh else []
    return found[0] if found else None


def cut_bodies():
    """Every body that can be cut: the tTets of the tissues, then the tFat nodes (a fat is cut on its tFat)."""
    bodies = []
    for tets in sorted(cmds.ls(type="tTets") or []):
        if not fat_of_tets(tets):
            bodies.append(tets)
    bodies += sorted(cmds.ls(type="tFat") or [])
    return bodies


def selected_body():
    """Cut body of the selection (tTets of a tissue or tFat), None when none."""
    body = fem_actions._selected_cut_body()
    if body and cmds.nodeType(body) == "tTets":
        return fat_of_tets(body) or body
    return body


def body_label(body):
    """Body name with its mesh: 'pSphere1 (tTets1)'."""
    mesh = body_mesh(body)
    return "{} ({})".format(mesh, body) if mesh else body


def body_mesh(body):
    """Mesh the cut edges of a body are ids of: the mesh the tTets deforms (tissue), the outer source (fat)."""
    if is_fat(body):
        return fem_actions._fat_mesh(body, "iOuter")
    return fem_actions._tets_mesh(body)


def region_tets(body):
    """tTets holding the region settings of a body: the tTets itself, or the one downstream of a tFat (oFat -> tTets)."""
    if not is_fat(body):
        return body
    front = cmds.listConnections(body + ".oFat", source=False, destination=True) or []
    for _ in range(4):
        following = []
        for node in front:
            if cmds.nodeType(node) == "tTets":
                return node
            if cmds.attributeQuery("oGeo", node=node, exists=True):
                following += cmds.listConnections(node + ".oGeo", source=False, destination=True) or []
        front = following
    return None


# -----------------------------------------------------------------------
# Cuts
# -----------------------------------------------------------------------

def _edges_attr(body):
    return "cutOuterEdges" if is_fat(body) else "cutEdges"


def cuts(body):
    """[{index, edges, inner, enable, seam, weight, depth, plane}] of the cut[] elements of a body."""
    out = []
    for index in cmds.getAttr(body + ".cut", multiIndices=True) or []:
        elem = "{}.cut[{}]".format(body, index)
        planes = cmds.listConnections(elem + ".cutPlane", source=True, destination=False) or []
        out.append({
            "index": index,
            "edges": len(cmds.getAttr(elem + "." + _edges_attr(body)) or []),
            "inner": len(cmds.getAttr(elem + ".cutInnerEdges") or []) if is_fat(body) else 0,
            "enable": bool(cmds.getAttr(elem + ".cutEnable")),
            "seam": cmds.getAttr(elem + ".seamMode"),
            "weight": cmds.getAttr(elem + ".seamWeight"),
            "depth": cmds.getAttr(elem + ".cutDepth") if is_fat(body) else 1.0,
            "plane": planes[0] if planes else "",
        })
    return out


def set_cut_attr(body, index, attr, value):
    cmds.setAttr("{}.cut[{}].{}".format(body, index, attr), value)


def cut_edge_components(body, indices):
    """Edge components of the given cuts, on the visible mesh (the sim mesh of a fat)."""
    comps = []
    if is_fat(body):
        outer, inner = fem_actions._fat_mesh(body, "iOuter"), fem_actions._fat_mesh(body, "iInner")
        for i in indices:
            for mesh, attr in ((outer, "cutOuterEdges"), (inner, "cutInnerEdges")):
                if mesh:
                    comps += ["{}.e[{}]".format(mesh, e) for e in cmds.getAttr("{}.cut[{}].{}".format(body, i, attr)) or []]
        sim = fem_actions._sim_mesh(outer or inner) if (outer or inner) else None
        if comps and sim and sim != (outer or inner):
            comps = fem_actions._edges_to_sim(sim, comps)
    else:
        mesh = fem_actions._tets_mesh(body)
        for i in indices:
            comps += ["{}.e[{}]".format(mesh, e) for e in cmds.getAttr("{}.cut[{}].cutEdges".format(body, i)) or []]
    return comps


def select_cuts(body, indices):
    comps = cut_edge_components(body, indices)
    if comps:
        cmds.select(comps, replace=True)
    else:
        fem_actions._warn("No edge in the chosen cut(s).")


def _selected_edges():
    return [c for c in cmds.ls(selection=True, flatten=False) or [] if ".e[" in c]


def new_cut(depth=1.0):
    """Cut the body of the selected edges (fem -cut)."""
    fem_actions.cut(depth)


def _transform_long(name):
    """Long name of the transform of a node name (a shape gives its parent), None when it does not exist."""
    found = cmds.ls(name, long=True) or []
    if not found:
        return None
    if cmds.objectType(found[0], isAType="shape"):
        return (cmds.listRelatives(found[0], parent=True, fullPath=True) or [None])[0]
    return found[0]


def _body_edge_meshes(body):
    """Long transform names of the meshes whose edges can be the cut edges of a body (a fat: outer, inner, sim mesh)."""
    meshes = [body_mesh(body)]
    if is_fat(body):
        outer, inner, sim, _ = _fat_layout(body)
        meshes += [outer, inner, sim]
    return set(_transform_long(m) for m in meshes if m) - {None}


def rebuild_cut(body, index):
    """
    Replace the edges of cut[index] by the selected edges (fem -cut -cutIndex): its seam and settings stay.
    The command cuts the body of the selected edges, so edges of another mesh than the body's are refused.
    """
    edges = _selected_edges()
    if not edges:
        fem_actions._warn("Select the new edges of the cut (Select Edges gives the current ones to edit).")
        return False
    allowed = _body_edge_meshes(body)
    foreign = [e for e in edges if _transform_long(e.split(".")[0]) not in allowed]
    if foreign:
        fem_actions._warn("The selected edges are not on the mesh of {} (e.g. {}): select edges of {}.".format(
            body, foreign[0], body_label(body)))
        return False
    return fem_actions._run_fem("fem -cut -cutIndex {} {}".format(index, fem_actions._quote(edges)))


def delete_cuts(body, indices):
    """Delete cut[i] of a body (their planes stay), one undo chunk."""
    cmds.undoInfo(openChunk=True)
    try:
        for i in indices:
            cmds.removeMultiInstance("{}.cut[{}]".format(body, i), b=True)
    finally:
        cmds.undoInfo(closeChunk=True)


def add_cut_plane(body):
    cmds.select(body, replace=True)
    fem_actions.add_cut_plane()


def body_planes(body):
    """tCutPlane transforms linked to a body (iBody)."""
    planes = []
    for shape in cmds.ls(type="tCutPlane") or []:
        if body in (cmds.listConnections(shape + ".iBody", source=True, destination=False) or []):
            planes.append(cmds.listRelatives(shape, parent=True)[0])
    return planes


# -----------------------------------------------------------------------
# Regions
# -----------------------------------------------------------------------

def _through_cut_edges(body):
    """Edge ids of the enabled through cuts: the edges that split the body into regions."""
    edges = set()
    for index in cmds.getAttr(body + ".cut", multiIndices=True) or []:
        elem = "{}.cut[{}]".format(body, index)
        if not cmds.getAttr(elem + ".cutEnable"):
            continue
        if is_fat(body) and cmds.getAttr(elem + ".cutDepth") < 1.0:
            continue
        edges.update(cmds.getAttr(elem + "." + _edges_attr(body)) or [])
    return edges


def region_faces(body):
    """
    Faces of every region of a cut body, numbered as tTets / tFat number them (faces joined across the edges not cut, in
    the order of their first face): [[face ids of region 0], ...], [] when the body is not split.
    """
    mesh = body_mesh(body)
    edges = _through_cut_edges(body)
    if not edges or not mesh:
        return []
    sel = om.MSelectionList()
    sel.add(mesh)
    dag = sel.getDagPath(0)
    dag.extendToShape()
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
    region_of_root, regions = {}, []
    for f in range(fn.numPolygons):
        root = find(f)
        if root not in region_of_root:
            region_of_root[root] = len(regions)
            regions.append([])
        regions[region_of_root[root]].append(f)
    return regions if len(regions) > 1 else []


def region_settings(tets):
    """{region index: {enable, regionTetSize, ...}} of the region[] elements of a tTets."""
    out = {}
    if not tets:
        return out
    for r in cmds.getAttr(tets + ".region", multiIndices=True) or []:
        elem = "{}.region[{}]".format(tets, r)
        values = {"enable": bool(cmds.getAttr(elem + ".regionEnable"))}
        for attr, _, _ in REGION_ATTRS:
            values[attr] = cmds.getAttr(elem + "." + attr)
        out[r] = values
    return out


def node_tet_settings(tets):
    """{node attribute: value} of the tTets settings a region falls back to."""
    return dict((node_attr, cmds.getAttr(tets + "." + node_attr)) for _, node_attr, _ in REGION_ATTRS) if tets else {}


def create_region_settings(body):
    """One region[r] per region with the current tTets settings (fem -cutRegions)."""
    try:
        return mel.eval('fem -cutRegions "{}"'.format(body))
    except RuntimeError as exc:
        fem_actions._error("fem -cutRegions failed: {}".format(exc))
        return None


def add_region_setting(tets, r):
    """region[r] with the current tTets settings (only this region gets its own lattice settings)."""
    elem = "{}.region[{}]".format(tets, r)
    cmds.undoInfo(openChunk=True)
    try:
        cmds.setAttr(elem + ".regionEnable", True)
        for attr, node_attr, _ in REGION_ATTRS:
            cmds.setAttr(elem + "." + attr, cmds.getAttr(tets + "." + node_attr))
    finally:
        cmds.undoInfo(closeChunk=True)


def remove_region_settings(tets, regions):
    cmds.undoInfo(openChunk=True)
    try:
        for r in regions:
            cmds.removeMultiInstance("{}.region[{}]".format(tets, r), b=True)
    finally:
        cmds.undoInfo(closeChunk=True)


def set_region_attr(tets, r, attr, value):
    cmds.setAttr("{}.region[{}].{}".format(tets, r, attr), value)


def select_regions(body, regions):
    """Select the faces of the given regions (on the sim mesh of a fat: the faces of its outer vertices)."""
    faces = region_faces(body)
    chosen = [f for r in regions if r < len(faces) for f in faces[r]]
    if not chosen:
        return
    mesh = body_mesh(body)
    comps = ["{}.f[{}]".format(mesh, f) for f in chosen]
    if is_fat(body):
        sim = fem_actions._sim_mesh(mesh)
        if sim and sim != mesh:
            # the sim mesh holds the inner vertices then the outer ones (tPart order)
            inner = fem_actions._fat_mesh(body, "iInner")
            offset = cmds.polyEvaluate(inner, vertex=True) if inner else 0
            verts = cmds.polyListComponentConversion(comps, fromFace=True, toVertex=True) or []
            ids = set()
            for v in cmds.ls(verts, flatten=True):
                ids.add(int(re.search(r"\[(\d+)\]$", v).group(1)) + offset)
            sim_verts = ["{}.vtx[{}]".format(sim, i) for i in sorted(ids)]
            comps = cmds.polyListComponentConversion(sim_verts, fromVertex=True, toFace=True, internal=True) or []
    cmds.select(comps, replace=True)


def _fn_mesh(mesh):
    sel = om.MSelectionList()
    sel.add(mesh)
    dag = sel.getDagPath(0)
    dag.extendToShape()
    return om.MFnMesh(dag)


def _fat_layout(body):
    """(outer, inner, sim, number of inner vertices) of a fat; the sim mesh holds the inner vertices then the outer ones."""
    outer, inner = fem_actions._fat_mesh(body, "iOuter"), fem_actions._fat_mesh(body, "iInner")
    sim = fem_actions._sim_mesh(outer) if outer else None
    n_inner = cmds.polyEvaluate(inner, vertex=True) if inner else 0
    return outer, inner, sim, n_inner


def region_paint_vertices(body, regions):
    """
    (painted mesh, vertex ids) of the given regions: the vertices of their faces on the mesh the maps are painted on (the
    tTets mesh of a tissue, the sim mesh of a fat). A fat inner vertex belongs to the region of the closest outer face.
    """
    faces = region_faces(body)
    chosen = set(r for r in regions if r < len(faces))
    mesh = body_mesh(body)
    if not chosen or not mesh:
        return None, []
    fn = _fn_mesh(mesh)
    verts = set()
    for r in chosen:
        for f in faces[r]:
            verts.update(fn.getPolygonVertices(f))
    if not is_fat(body):
        return mesh, sorted(verts)
    outer, inner, sim, n_inner = _fat_layout(body)
    if not sim or sim == outer:
        return outer, sorted(verts)
    region_of_face = {}
    for r, region in enumerate(faces):
        for f in region:
            region_of_face[f] = r
    out = set(v + n_inner for v in verts)
    if inner:
        for v, p in enumerate(_fn_mesh(inner).getPoints(om.MSpace.kWorld)):
            _, face = fn.getClosestPoint(p, om.MSpace.kWorld)
            if region_of_face.get(face) in chosen:
                out.add(v)
    return sim, sorted(out)


def regions_of_selection(body):
    """Regions holding the selected components (faces, vertices, edges) of the body mesh, sorted."""
    faces = region_faces(body)
    if not faces:
        return []
    region_of_face = {}
    for r, region in enumerate(faces):
        for f in region:
            region_of_face[f] = r
    mesh = body_mesh(body)
    candidates = [mesh]
    if is_fat(body):
        outer, inner, sim, n_inner = _fat_layout(body)
        candidates = [m for m in (outer, sim) if m]
    found = set()
    for comp in cmds.ls(selection=True, flatten=False) or []:
        if "." not in comp:
            continue
        owner = comp.split(".")[0]
        owner_long = (cmds.ls(owner, long=True) or [""])[0]
        match = [m for m in candidates if (cmds.ls(m, long=True) or [""])[0] == owner_long]
        if not match:
            continue
        on_sim = is_fat(body) and match[0] != mesh
        if ".f[" in comp and not on_sim:
            # a face is in one region (its vertices on a cut loop touch two)
            for face in cmds.ls(comp, flatten=True):
                r = region_of_face.get(int(re.search(r"\[(\d+)\]$", face).group(1)))
                if r is not None:
                    found.add(r)
            continue
        vertices = cmds.polyListComponentConversion(comp, toVertex=True) or []
        for v in cmds.ls(vertices, flatten=True):
            vid = int(re.search(r"\[(\d+)\]$", v).group(1))
            if on_sim:
                vid -= _fat_layout(body)[3]
                if vid < 0:
                    continue   # an inner vertex: its region is that of the closest outer face, not looked up here
            for f in cmds.polyListComponentConversion("{}.vtx[{}]".format(mesh, vid), fromVertex=True, toFace=True) or []:
                for face in cmds.ls(f, flatten=True):
                    r = region_of_face.get(int(re.search(r"\[(\d+)\]$", face).group(1)))
                    if r is not None:
                        found.add(r)
    return sorted(found)


def paint_refinement(body):
    """Paint the tet refinement weights of the body mesh (tTets deformer)."""
    mesh = fem_actions._sim_mesh(body_mesh(body)) if is_fat(body) else body_mesh(body)
    if not mesh:
        return
    cmds.select(mesh, replace=True)
    fem_actions.paint_tet_refinement_weights()
