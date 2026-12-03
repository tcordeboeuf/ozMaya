"""
rivets.py - Rig nodes of tRivetToBone (and its locator), tFieldAdaptor (and its Maya field), tEmbedder.

Rivet rule: the CV positions belong to the curve geometry (scene.curve_data), not to the rivet. A rivet stores its
curve, the indices of its CVs, its bone, its attributes, the name / parent of its locator and the anchor of each CV on
the bone (data "anchors": triangle, barycentrics and offset in the triangle frame, bound at the start frame by OzSim.dll
as the node does), its mode (data "follow": time connected, else the legacy stored bind), the linked vertices and the
legacy bind arrays (data "bind"). It is created with `fem -rivetToBone` where the CVs are in the target scene, without
moving them (transfer: the CVs have moved on the target creature, that is expected), then the stored linked vertices,
legacy bind and mode are restored and the anchor the node computes is checked against the stored one (a difference is a
warning: the curve or the bone is not the one of the rig).
Exception, the mirror: the CVs are put on the mirror of the source rivet positions (data "placement", computed in
the scene at mirror time) so that the mirrored line of action is placed.
"""
from .._maya import cmds

from .. import anchors
from .. import scene
from .base import RigNode, register
from oz.rig.model import rivets as _model


# Rivet attributes owned by the scene, never read nor written: the solver wiring, and the handle anchor (the vertices of a
# triangle of this bone, recomputed by fem -rivetToBone / -rivetLink where the CVs are)
_SCENE_ATTRS = ("startFrame", "time", "anchorTriangle", "anchorTriangleVertices", "anchorTriangleVertices0",
                "anchorTriangleVertices1", "anchorTriangleVertices2", "anchorBary", "anchorBary0", "anchorBary1", "anchorBary2")
# the field_type of a tFieldAdaptor written by the Oz Field of Houdini with the source Volume (a SOP volume, no Maya field)
VOLUME_FIELD = "ozVolumeField"


def rivet_locator(node):
    """Transform of the locator of a rivet (driven through oAnchorMatrix), None when it has none."""
    if not cmds.attributeQuery("oAnchorMatrix", node=node, exists=True):
        return None
    plugs = cmds.listConnections(node + ".oAnchorMatrix", source=False, destination=True, plugs=True) or []
    transforms = [p.split(".")[0] for p in plugs if p.endswith(".offsetParentMatrix")]
    return scene.long_name(transforms[0]) if transforms else None


def curve_cv_count(curve):
    shape = scene.visible_shape(curve, "nurbsCurve")
    return len(cmds.getAttr(shape + ".cv[*]") or []) if shape else 0


@register
class RivetNode(_model.RivetNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        node = cls("rivet:{}".format(found.info["position"]), scene.short(found.node))
        node.refs["curve"] = found.refs["curve"]
        node.refs["bone"] = found.refs["bone"]
        node.data["cvs"] = [int(i) for i in (cmds.getAttr(found.node + ".cvIndices") or [])]
        rctx.read_attrs(node, found.node, skip=_SCENE_ATTRS)
        locator = rivet_locator(found.node)
        node.data["locator"] = locator.split("|")[-1] if locator else None
        parent = cmds.listRelatives(locator, parent=True, fullPath=True) if locator else None
        node.refs["locator_parent"] = scene.short(parent[0]) if parent else None
        node.data.update(cls._read_anchors(found, rctx))
        return node

    @staticmethod
    def _read_anchors(found, rctx):
        """Data "follow", "bone_vertices", "anchors" and "bind" of a rivet (see the module doc); {} when it has no bone."""
        points = scene.curve_rest_points(found.refs["curve"])
        start = cmds.getAttr(found.node + ".startFrame")
        info = anchors.rivet_anchors(found.node, points, start) if points else None
        if info is None:
            if cmds.listConnections(found.node + ".rivetMesh", source=True, destination=False):
                rctx.report.warn("rivet {}: anchors not stored (OzSim.dll bone-anchor law not available)".format(
                    scene.short(found.node)))
            return {}
        data = {"follow": info["follow"], "bone_vertices": info["bone_vertices"], "anchors": info["anchors"]}
        source = anchors.bone_mesh(found.node + ".rivetMesh")
        if source:
            data["bone_topology"] = anchors.bone_signature(source)["bone_topology"]
        bind = {}
        for key, attr in (("vertices", "bindVertices"), ("triangles", "bindTriangles"), ("bary", "bindBary"),
                          ("offset", "bindOffset")):
            values = cmds.getAttr("{}.{}".format(found.node, attr))
            if values:
                bind[key] = list(values)
        if bind:
            data["bind"] = bind
        return data

    def _cvs(self, ctx, curve):
        """CV indices on the target curve: as stored, remapped by curve parameter when the CV count differs."""
        cvs = self.data.get("cvs") or []
        count = curve_cv_count(curve)
        stored = (ctx.builder.meshes.get(self.refs["curve"]) or {}).get("cvs")
        if count and stored and stored != count:
            remapped = [int(round(i * (count - 1) / float(max(stored - 1, 1)))) for i in cvs]
            ctx.report.remap(self.label(), "{} has {} CVs, {} stored: CVs {} -> {}".format(
                curve, count, stored, cvs, remapped))
            return remapped
        if any(i >= count for i in cvs):
            ctx.report.skip(self.label(), "{} has {} CVs, CV index {} stored".format(curve, count, max(cvs)))
            return None
        return cvs

    def scene_key(self, ctx):
        return (self.TYPE, ctx.long_name(self.refs.get("curve")), tuple(self.data.get("cvs") or []))

    def _place(self, curve, cvs, node=None):
        """
        Mirror: put the CVs on data "placement" (mirrored source rivet positions). The handle of an existing rivet is
        reset first (the placement already holds the source handle).
        :return: True when the CVs were placed.
        """
        points = self.data.get("placement")
        if not points or len(points) != len(cvs):
            return False
        locator = rivet_locator(node) if node else None
        if locator:
            cmds.setAttr(locator + ".translate", 0, 0, 0)
            cmds.setAttr(locator + ".rotate", 0, 0, 0)
            cmds.setAttr(locator + ".scale", 1, 1, 1)
        for index, point in zip(cvs, points):
            scene.move_curve_cv(curve, index, point)
        return True

    def create(self, ctx):
        curve, bone = ctx.scene_name(self.refs["curve"]), ctx.scene_name(self.refs["bone"])
        cvs = self._cvs(ctx, curve)
        if not cvs:
            return None
        before = cmds.ls(type="tRivetToBone") or []
        # the CVs are not moved (the rivet binds them where they are in the target scene), except by a mirror
        self._place(curve, cvs)
        components = ["{}.cv[{}]".format(curve, i) for i in cvs]
        # -singleRivet: one rivet holding all its CVs, as stored (without it: one rivet per CV)
        scene.run_fem("-rivetToBone -singleRivet {}".format(scene.quote(components + [bone])))
        created = scene.new_nodes("tRivetToBone", before)
        if not created:
            ctx.report.skip(self.label(), "fem -rivetToBone created no tRivetToBone")
            return None
        return created[0]

    def _bone_is_stored_one(self, node, ctx):
        """True when the bone of the rivet has the stored vertex count (and topology checksum when stored)."""
        source = anchors.bone_mesh(node + ".rivetMesh")
        if not source:
            ctx.report.warn("{}: no bone wired, the stored bind is not restored".format(self.label()))
            return False
        current = anchors.bone_signature(source)
        stored = self.data.get("bone_vertices")
        if stored is not None and stored != current["bone_vertices"]:
            ctx.report.warn("{}: the bone has {} vertices, {} stored: the stored bind is not restored (bound by fem)".format(
                self.label(), current["bone_vertices"], stored))
            return False
        topology = self.data.get("bone_topology")
        if topology is not None and topology != current["bone_topology"]:
            ctx.report.warn("{}: the bone topology is not the stored one: the stored bind is not restored (bound by fem)".format(
                self.label()))
            return False
        return True

    def _restore_bind(self, node, ctx):
        """Linked vertices, legacy bind arrays and mode (time connected or not) as stored, when the bone is the stored one."""
        if not self._bone_is_stored_one(node, ctx):
            return
        bind = self.data.get("bind") or {}
        if bind.get("vertices"):
            cmds.setAttr(node + ".bindVertices", bind["vertices"], type="Int32Array")
        if self.data.get("follow") is False:
            for source in scene.sources(node + ".time", plugs=True):
                cmds.disconnectAttr(source, node + ".time")
            if "triangles" in bind:
                cmds.setAttr(node + ".bindTriangles", bind["triangles"], type="Int32Array")
                cmds.setAttr(node + ".bindBary", bind["bary"], type="doubleArray")
                cmds.setAttr(node + ".bindOffset", bind["offset"], type="doubleArray")

    def _check_anchors(self, node, curve, ctx):
        """Warn when the anchors the node computes are not the stored ones."""
        stored = self.data.get("anchors")
        points = scene.curve_rest_points(curve) if curve else None
        if not stored or not points or not scene.sources(node + ".rivetMesh"):
            return
        found = anchors.rivet_anchors(node, points, cmds.getAttr(node + ".startFrame"))
        if found is None:
            ctx.report.warn("{}: anchors not checked (OzSim.dll bone-anchor law not available)".format(self.label()))
            return
        if found["follow"] != self.data.get("follow"):
            ctx.report.warn("{}: mode {} in the scene, {} stored".format(
                self.label(), "follow" if found["follow"] else "legacy", "follow" if self.data.get("follow") else "legacy"))
            return
        if len(found["anchors"]) != len(stored):
            ctx.report.warn("{}: {} anchors in the scene, {} stored".format(self.label(), len(found["anchors"]), len(stored)))
            return
        # a bone or a curve the build created is stored in single precision (Maya mesh points): the anchor is then only the same
        # to that precision
        created = ctx.builder.created_geometry
        tolerance = anchors.CREATED_TOLERANCE if {self.refs.get("bone"), self.refs.get("curve")} & created \
            else anchors.ANCHOR_TOLERANCE
        # a rig saved before the neutral triangulation holds anchors found on the triangles of another triangulation: with the same
        # bone (vertex count and topology), a different triangle is that, not another bone
        source = anchors.bone_mesh(node + ".rivetMesh")
        signature = anchors.bone_signature(source) if source else {}
        same_bone = bool(signature) and signature.get("bone_vertices") == self.data.get("bone_vertices")             and signature.get("bone_topology") == self.data.get("bone_topology")
        for current, wanted in zip(found["anchors"], stored):
            if current["cv"] != wanted["cv"] or not anchors.same_anchor(current, wanted, tolerance):
                if same_bone and current["cv"] == wanted["cv"]:
                    ctx.report.warn("{}: the anchor of CV {} differs from the stored one (triangle {} in the scene, {} stored): "
                                    "anchors written by an older triangulation, re-save the rig".format(
                                        self.label(), wanted["cv"], current["tri"], wanted["tri"]))
                    continue
                ctx.report.warn("{}: the anchor of CV {} differs from the stored one (triangle {} in the scene, {} stored): "
                                "the curve or the bone is not the one of the rig".format(
                                    self.label(), wanted["cv"], current["tri"], wanted["tri"]))

    def apply(self, node, ctx, created):
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps, skip=_SCENE_ATTRS)
        if not created:
            cvs = [int(i) for i in (cmds.getAttr(node + ".cvIndices") or [])]
            if self._place(ctx.scene_name(self.refs["curve"]), cvs, node):
                # existing rivet: rebind its anchor at the placed CVs
                scene.run_fem("-rivetLink {}".format(scene.quote([node, ctx.scene_name(self.refs["bone"])])))
        if created and "anchors" in self.data:
            self._restore_bind(node, ctx)
        if "anchors" in self.data and "placement" not in self.data:
            self._check_anchors(node, ctx.scene_name(self.refs["curve"]), ctx)
        locator = rivet_locator(node)
        name = self.data.get("locator")
        if not locator or not name:
            return
        if locator.split("|")[-1] != name:
            locator = scene.long_name(cmds.rename(locator, name))
        parent = self.refs.get("locator_parent")
        if not parent:
            return
        target = ctx.scene_name(parent)
        current = cmds.listRelatives(locator, parent=True, fullPath=True)
        if not target:
            ctx.report.warn("rivet locator {}: parent {} is not in the scene, left in place".format(locator, parent))
        elif not current or current[0] != scene.long_name(target):
            # relative: the offsetParentMatrix carries the anchor
            cmds.parent(locator, target, relative=True)


@register
class FieldNode(_model.FieldNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        field = found.refs["field"]
        node = cls("field:" + scene.short(found.node), scene.short(found.node))
        node.refs["field"] = field
        node.refs["bodies"] = found.refs["bodies"]
        node.data["field_type"] = cmds.nodeType(field)
        rctx.read_attrs(node, found.node)
        node.parts["field"] = read_field(field, rctx)
        frame = read_field_frame(field)
        if frame:
            node.parts["field"]["attrs"]["rotateOrder"] = frame["rotateOrder"]
            node.parts["field"]["data"] = frame["data"]
        return node

    def create(self, ctx):
        field_type = self.data.get("field_type") or ""
        if field_type == VOLUME_FIELD:
            ctx.report.skip(self.label(), "the field is a Houdini volume (Oz Field, source Volume): Maya has no field that replays it")
            return None
        bodies = self._bodies(ctx)
        if not bodies:
            ctx.report.skip(self.label(), "none of its bodies {} is built".format(self.refs.get("bodies")))
            return None
        field = ctx.scene_name(self.refs["field"])
        if not field:
            if not field_type.endswith("Field") or not hasattr(cmds, field_type[:-5]):
                ctx.report.skip(self.label(), "Maya has no field of type {}".format(field_type or "?"))
                return None
            field = self._create_field(ctx)
        before = cmds.ls(type="tFieldAdaptor") or []
        scene.run_fem("-connectField {}".format(scene.quote([field] + bodies)))
        created = scene.new_nodes("tFieldAdaptor", before) or \
            cmds.listConnections(field_shape(field) + ".message", type="tFieldAdaptor") or []
        if not created:
            ctx.report.skip(self.label(), "fem -connectField created no tFieldAdaptor")
            return None
        return created[0]

    def _bodies(self, ctx):
        bodies = []
        for body in self.refs.get("bodies") or []:
            long_body = ctx.long_name(body)
            if long_body and (ctx.existing.get(("tTissue", long_body)) or ctx.existing.get(("tCloth", long_body))):
                bodies.append(ctx.scene_name(body))
            else:
                ctx.report.skip("{} body {}".format(self.label(), body), "no tissue or cloth on it")
        return bodies

    def _create_field(self, ctx):
        name = self.refs["field"]
        cmds.select(clear=True)
        transform_name = name[:-5] if name.endswith("Shape") else name
        created = getattr(cmds, self.data["field_type"][:-5])(name=transform_name)
        cmds.select(clear=True)
        field = created[0] if isinstance(created, (list, tuple)) else created
        parent = ((self.parts.get("field") or {}).get("data") or {}).get("parent_matrix")
        if parent and [float(v) for v in parent] != IDENTITY:
            # the field was under a parent: its world frame comes back through offsetParentMatrix (the parent is not rebuilt)
            cmds.setAttr(field + ".offsetParentMatrix", [float(v) for v in parent], type="matrix")
        ctx.resolved[name] = field
        ctx.report.created_node("field {}".format(name), field)
        return field

    def apply(self, node, ctx, created):
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps)
        field = ctx.scene_name(self.refs["field"])
        if field and "field" in self.parts:
            write_field(field, self.parts["field"], ctx)
        if created:
            return
        connected = set(scene.long_name(scene.transform_of(b)) for b in
                        [m for m in field_bodies(node)])
        missing = [b for b in self._bodies(ctx) if scene.long_name(b) not in connected]
        if missing:
            scene.run_fem("-connectField {}".format(scene.quote([field] + missing)))


def field_shape(field):
    if cmds.nodeType(field) == "transform":
        return (cmds.listRelatives(field, shapes=True, fullPath=True) or [field])[0]
    return field


def _field_nodes(field):
    """The field node and, when it is a shape, its transform (the attributes may live on either)."""
    nodes = [field]
    if cmds.objectType(field) != "transform":
        nodes.extend(cmds.listRelatives(field, parent=True) or [])
    return nodes


IDENTITY = [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0]


def read_field_frame(field):
    """The frame of a field beyond its own translate / rotate / scale: its rotateOrder (attrs) and, in the part data, the matrix of its
    parent (parentMatrix x offsetParentMatrix, rows) and its world matrix at the time of the export (a host composes the world frame of
    the field from its attributes and the parent matrix; the world matrix tells it whether pivots or shear it does not replay are set).
    :return: {"rotateOrder": int, "data": {"parent_matrix": 16 floats, "world_matrix": 16 floats}}, {} for a field without a frame."""
    # a Maya field is a DAG node of its own (a transform kind): its matrix and world matrix are its own
    node = field
    if not cmds.attributeQuery("worldMatrix", node=node, exists=True):
        return {}
    world = [float(v) for v in cmds.getAttr(node + ".worldMatrix[0]")]
    local = [float(v) for v in cmds.getAttr(node + ".matrix")]
    parent = _matrix_product(_matrix_inverse(local), world)
    return {"rotateOrder": int(cmds.getAttr(node + ".rotateOrder")),
            "data": {"parent_matrix": [round(v, 12) + 0.0 for v in parent], "world_matrix": world}}


def _matrix_product(a, b):
    return [sum(a[r * 4 + k] * b[k * 4 + c] for k in range(4)) for r in range(4) for c in range(4)]


def _matrix_inverse(m):
    rows = [list(m[r * 4:r * 4 + 4]) + [1.0 if r == c else 0.0 for c in range(4)] for r in range(4)]
    for c in range(4):
        pivot = max(range(c, 4), key=lambda r: abs(rows[r][c]))
        rows[c], rows[pivot] = rows[pivot], rows[c]
        d = rows[c][c]
        rows[c] = [v / d for v in rows[c]]
        for r in range(4):
            if r != c:
                k = rows[r][c]
                rows[r] = [v - k * w for v, w in zip(rows[r], rows[c])]
    return [rows[r][4 + c] for r in range(4) for c in range(4)]


def read_field(field, rctx):
    """
    Keyable / channel box scalar attributes of a Maya field and of its transform, their keys and the field ramps.
    :return: Part {"attrs", "keys", "ramps"}.
    """
    attrs, keys, curves = {}, {}, {}
    for node in _field_nodes(field):
        names = set(cmds.listAttr(node, keyable=True, scalar=True) or [])
        names.update(cmds.listAttr(node, channelBox=True, scalar=True) or [])
        for name in sorted(names):
            if "." in name or name in attrs or not cmds.objExists("{}.{}".format(node, name)):
                continue
            value = cmds.getAttr("{}.{}".format(node, name))
            if isinstance(value, (int, float, bool)):
                attrs[name] = value
                plug = "{}.{}".format(node, name)
                found = scene.curve_keys(plug) if scene.sources(plug) else []
                if found:
                    keys[name] = found
                    curves[name] = scene.curve_info(plug)
    part = {"attrs": attrs}
    if keys:
        part["keys"] = keys
        part["curves"] = curves
    ramps = {}
    for name in cmds.listAttr(field) or []:
        if "." in name or not cmds.attributeQuery(name, node=field, multi=True):
            continue
        children = cmds.attributeQuery(name, node=field, listChildren=True) or []
        suffixes = [name + "_Position", name + "_FloatValue", name + "_Interp"]
        if any(s not in children for s in suffixes):
            continue
        ramps[name] = [[cmds.getAttr("{}.{}[{}].{}".format(field, name, index, s)) for s in suffixes]
                       for index in cmds.getAttr("{}.{}".format(field, name), multiIndices=True) or []]
    if ramps:
        part["ramps"] = ramps
    return part


def write_field(field, part, ctx):
    """Write the values that differ from the scene (Maya defaults such as maxDistance -1 are below the settable minimum)."""
    nodes = _field_nodes(field_shape(field))
    keys = part.get("keys") or {}
    for attr, value in part.get("attrs", {}).items():
        for node in nodes:
            if not cmds.attributeQuery(attr, node=node, exists=True):
                continue
            if attr in keys and "keys" in ctx.aspects:
                ctx.write_keys(node, attr, keys[attr])
            elif "attributes" in ctx.aspects and cmds.getAttr("{}.{}".format(node, attr)) != value:
                scene.set_value(node, attr, value, ctx.report)
            break
    if part.get("ramps") and "attributes" in ctx.aspects:
        scene.set_ramps(field_shape(field), part["ramps"], ctx.report)


def field_bodies(adaptor):
    """Meshes of the bodies a field adaptor feeds."""
    meshes = []
    for body in scene.destinations(adaptor + ".outField"):
        geo = body
        for _ in range(1000):
            if cmds.nodeType(geo) == "tGeo":
                break
            sources = scene.sources(geo + ".iGeo") if cmds.objExists(geo + ".iGeo") else []
            if not sources:
                geo = None
                break
            geo = sources[0]
        if geo:
            mesh = scene.sources(geo + ".iInMesh")
            if mesh:
                meshes.append(scene.transform_of(mesh[0]))
    return meshes


@register
class EmbedderNode(_model.EmbedderNode, RigNode):
    def scene_key(self, ctx):
        return (self.TYPE, scene.long_name(ctx.solver) if ctx.solver else None)

    @classmethod
    def read(cls, found, rctx):
        node = cls("embedder:" + found.info["solver"], scene.short(found.node))
        node.data["solver"] = found.info["solver"]
        rctx.read_attrs(node, found.node)
        return node

    def find(self, ctx):
        from .solver import solver_shape
        shape = solver_shape(ctx.solver) if ctx.solver else None
        found = scene.destinations(shape + ".oSolved", node_type="tEmbedder") if shape else []
        return found[0] if found else None

    def create(self, ctx):
        ctx.report.skip(self.label(), "the solver has no embedder (it comes with the first tissue or cloth)")
        return None
