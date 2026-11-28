"""
anchors.py - Bone anchors of the rivets and of the damping probes, read in the scene.

A point pinned to a bone is a triangle of the bone (vertex ids of its triangulation), barycentric coordinates and an offset in
the triangle frame. The law lives in OzSim.dll (oz_anchor_*); this module reads the bone in Maya at the start frame, calls the
DLL through oz.sim and compares anchors. Everything is in cm (Maya world space), as the bone points of the nodes.
"""
import array

from ._maya import cmds
from ._maya import om

from . import scene
from oz import host
from oz import sim

# relative tolerance of the comparison of two anchors (the triangle must be the same)
ANCHOR_TOLERANCE = 1e-9
# same, when the bone or the curve was created from stored points (single precision of a Maya mesh)
CREATED_TOLERANCE = 1e-5


_laws = []


def _host_laws():
    """The neutral surface laws of OzSim.dll (the triangulation every host and node uses), created once; None without OzSim.dll."""
    if not _laws:
        shared = sim.shared()
        _laws.append(host.HostLaws(shared) if shared is not None else None)
    return _laws[0]


def bone_mesh(plug):
    """Source plug (shape.worldMesh[i]) of the mesh plug of a node, None when it is not connected."""
    sources = scene.sources(plug, plugs=True)
    return sources[0] if sources else None


def bone_geometry(source, frame):
    """
    World points and triangulation of a bone worldMesh plug at a frame (evaluated in a time context, the scene time is kept).

    :param source: Plug "shape.worldMesh[i]".
    :return: (flat list of xyz, flat list of triangle vertex ids). The triangles are the neutral law (oz_law_mesh_triangulate) on the
        float positions, bit for bit what the nodes compute at those positions; empty without OzSim.dll.
    """
    selection = om.MSelectionList()
    selection.add(source)
    data = selection.getPlug(0).asMObject(om.MDGContext(om.MTime(float(frame), om.MTime.uiUnit())))
    # like the node (OzBoneAnchor.cpp readWorldPoints): object space points of the data, then its matrix when not identity
    fn = om.MFnMesh(data)
    geometry = om.MFnGeometryData(data)
    matrix = geometry.matrix if geometry.isNotIdentity else None
    points = []
    for p in fn.getPoints(om.MSpace.kObject):
        if matrix is not None:
            p = p * matrix
        points.extend((p.x, p.y, p.z))
    laws = _host_laws()
    if laws is None:
        return points, []
    counts, connects = fn.getVertices()
    return points, list(laws.triangulate(array.array("f", points), counts, connects))


def bone_signature(source):
    """Vertex count and topology checksum of the bone mesh behind a worldMesh plug (the rivets store them with their anchors)."""
    selection = om.MSelectionList()
    selection.add(source)
    fn = om.MFnMesh(selection.getPlug(0).asMObject())
    counts, connects = fn.getVertices()
    return {"bone_vertices": fn.numVertices, "bone_topology": scene.topology_checksum(counts, connects)}


def bind(points, triangles, point, vertex=None):
    """
    Anchor of a world point on a bone (oz_anchor_bind), at a vertex of the bone when vertex is given (first triangle holding it).

    :return: {"tri", "bary", "offset"} or None when OzSim.dll refuses it (degenerate triangle) or is not available.
    """
    law = sim.shared()
    if law is None:
        return None
    corner = None
    if vertex is not None and vertex >= 0:
        for index in range(len(triangles) // 3):
            if vertex in triangles[3 * index:3 * index + 3]:
                corner = (index, triangles[3 * index:3 * index + 3].index(vertex))
                break
    found = law.anchor_bind(points, triangles, point, corner)
    return None if found is None else {"tri": found["tri"], "bary": found["bary"], "offset": found["offset"]}


def rivet_anchors(rivet, curve_points, frame):
    """
    Anchor of every rivetted CV of a tRivetToBone, as the node computes it: follow mode, the bind of the rest world CV on the
    closest triangle of the bone at the start frame (on the triangle holding the linked vertex when bindVertices names one);
    legacy mode (time not connected), the stored arrays bindTriangles / bindBary / bindOffset.

    :param curve_points: Rest world CVs of the curve (scene.curve_rest_points).
    :return: dict follow (bool), bone_vertices, anchors (one {"cv", "tri", "bary", "offset"} per CV, in cvIndices order);
        None when the rivet has no bone or OzSim.dll is not available.
    """
    source = bone_mesh(rivet + ".rivetMesh")
    cvs = [int(i) for i in (cmds.getAttr(rivet + ".cvIndices") or [])]
    if not source or not cvs:
        return None
    follow = bool(scene.sources(rivet + ".time"))
    points, triangles = bone_geometry(source, frame)
    anchors = []
    if follow:
        linked = cmds.getAttr(rivet + ".bindVertices") or []
        for slot, cv in enumerate(cvs):
            found = bind(points, triangles, curve_points[cv], linked[slot] if slot < len(linked) else None)
            if found is None:
                return None
            anchors.append(dict(found, cv=cv))
    else:
        tri = cmds.getAttr(rivet + ".bindTriangles") or []
        bary = cmds.getAttr(rivet + ".bindBary") or []
        offset = cmds.getAttr(rivet + ".bindOffset") or []
        for slot, cv in enumerate(cvs):
            anchors.append({"cv": cv, "tri": list(tri[3 * slot:3 * slot + 3]), "bary": list(bary[3 * slot:3 * slot + 3]),
                            "offset": list(offset[3 * slot:3 * slot + 3])})
    return {"follow": follow, "bone_vertices": len(points) // 3, "anchors": anchors}


def same_anchor(a, b, tolerance=ANCHOR_TOLERANCE):
    """True when two anchors have the same triangle and the same barycentric coordinates and offset (relative tolerance)."""
    if list(a["tri"]) != list(b["tri"]):
        return False
    for key in ("bary", "offset"):
        for x, y in zip(a[key], b[key]):
            if abs(x - y) > tolerance * max(1.0, abs(x), abs(y)):
                return False
    return True
