"""
sets.py - Rig nodes of the collision sets and of the nodes their rules cite: tSet, tAttributeOverride, tDampingProbe. ::

    tSet                 name, parent set, members (body meshes), enable / priority (and keys), the three rules. The master
                         set belongs to the solver (created with it, never stored): a set without parent hangs under the
                         master of the target solver.
    tAttributeOverride   weight (and keys), one dynamic attribute per entry (<nodeType>_<attribute>, values and keys), and its
                         element of the override controller (data["controller"]: alias, value, keys, connected or not).
    tDampingProbe        bone mesh, the bind (vertices of the bound triangle, barycentrics, offset: data "bind") with the signature of the bone, the
                         bound point, the world matrix and the local channels of the probe transform at the start frame, its parent, settings,
                         response ramp, draw. The build sets the bind as stored when the bone has the stored topology, else it
                         rebinds on the closest point to the stored world position (`fem -probeBind`) and warns.

The three rules cite names: collisionRule bodies (mesh transforms) and sets, overrideRule / dampingRule "@name" nodes
(override node, probe TRANSFORM). A rename of the rig (NameMapper) rewrites the names in the rules with the same mapper, so
the rules stay consistent; a name the rule leaves unqualified stays relative to the set namespace.
Membership: a body is in one set only (the plugin refuses a second membership): adding it to a set takes it out of its former
set, the master included (the master only holds the bodies no set claims).
"""
import re

from .._maya import cmds
from .._maya import om

from .. import anchors
from oz.rig import naming
from .. import scene
from .base import RigNode, register
from ..readers import fem as fem_reader
from .solver import solver_shape
from oz.rig.model import sets as _model
from oz.rig.model.sets import RULE_ATTRS, _TOKEN, _split_token, map_rule, mapped_name_function, namespace_of, qualify, rule_names  # noqa: F401 (also read from this module)

SET_ATTRS = ("enable", "priority") + RULE_ATTRS
# Probe attributes owned by the scene: the solver wiring and the bind (rebuilt from the world position)
_PROBE_SCENE_ATTRS = ("startFrame", "time", "bindTriangle", "bindTriangleVertices", "bindTriangleVertices0", "bindTriangleVertices1",
                      "bindTriangleVertices2", "bindBary", "bindBary0", "bindBary1", "bindBary2", "bindOffset",
                      "bindOffset0", "bindOffset1", "bindOffset2")


# -----------------------------------------------------------------------
# Rules: names cited by a rule
# -----------------------------------------------------------------------


def ensure_namespace(name):
    """Create the namespace of a node name when it does not exist."""
    namespace = namespace_of(name)
    if namespace and not cmds.namespace(exists=":" + namespace):
        cmds.namespace(addNamespace=namespace)


def node_exists(name, node_type=None):
    if not name or not cmds.objExists(name):
        return False
    return node_type is None or cmds.nodeType(name) == node_type or \
        bool(cmds.listRelatives(name, children=True, type=node_type))


def master_of(solver):
    shape = solver_shape(solver) if solver else None
    return fem_reader.master_set(shape) if shape else None


# -----------------------------------------------------------------------
# tSet
# -----------------------------------------------------------------------

@register
class SetNode(_model.SetNode, RigNode):
    def scene_key(self, ctx):
        return (self.TYPE, self.name)

    @classmethod
    def read(cls, found, rctx):
        node = cls("set:" + scene.short(found.node), scene.short(found.node))
        # members sorted by name (the order of a set is not stable)
        pairs = sorted(zip(found.refs["members"], found.info["member_types"]))
        node.refs["members"] = [m for m, _ in pairs]
        node.data["member_types"] = [t for _, t in pairs]
        node.data["parent"] = found.info["parent"]
        curves = {}
        attrs, keys = scene.read_attrs(found.node, SET_ATTRS, own=False, report=rctx.report, curves=curves)
        node.attrs.update(attrs)
        node.keys.update(keys)
        if curves:
            node.data["curves"] = curves
        return node

    def find(self, ctx):
        return self.name if node_exists(self.name, "tSet") and not cmds.getAttr(self.name + ".master") else None

    def create(self, ctx):
        if not ctx.solver:
            ctx.report.skip(self.label(), "no solver to hold the set")
            return None
        ensure_namespace(self.name)
        # the solver stands for the object that resolves the solver; the set is created under the master, empty
        name = scene.run_fem('-set -name "{}" "{}"'.format(self.name, ctx.solver))
        return name

    def _member_node(self, ctx, mesh, member_type):
        """Body node a member mesh stands for in the scene (a fat: its tFat), None when it is not built."""
        long_mesh = ctx.long_name(mesh)
        for body_type in ("tTissue", "tCloth", "tBone"):
            # a bone: the one of the set's solver
            body = ctx.body_node(body_type, long_mesh) if long_mesh else None
            if body:
                break
        else:
            return None
        if member_type == "tFat":
            geo = fem_reader.geo_of(body)
            fats = scene.sources(geo + ".iFatData", node_type="tFat") if geo and cmds.objExists(geo + ".iFatData") else []
            if fats:
                return fats[0]
        return body

    def apply(self, node, ctx, created):
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps)
        master = master_of(ctx.solver)
        wanted = []
        types = self.data.get("member_types") or []
        for index, mesh in enumerate(self.refs.get("members") or []):
            body = self._member_node(ctx, mesh, types[index] if index < len(types) else None)
            if not body:
                ctx.report.skip("{} member {}".format(self.label(), mesh), "no simulated body on it in the scene")
                continue
            wanted.append(body)
            if cmds.sets(body, isMember=node):
                continue
            # a body is in one set only (the plugin refuses the second membership): it leaves its set, the master included
            for holder in _solver_sets(ctx.solver) + ([master] if master else []):
                if holder != node and cmds.sets(body, isMember=holder):
                    cmds.sets(body, edit=True, remove=holder)
                    if holder != master:
                        ctx.report.note("{}: {} left {}".format(self.label(), body, holder))
            cmds.sets(body, edit=True, addElement=node)
        if self.data.get("replace_members"):
            wanted_long = set(scene.long_name(b) for b in wanted)
            for member in cmds.sets(node, query=True) or []:
                if cmds.nodeType(member) == "tSet" or scene.long_name(member) in wanted_long:
                    continue
                cmds.sets(member, edit=True, remove=node)
                if master and not any(cmds.sets(member, isMember=s) for s in _solver_sets(ctx.solver)):
                    cmds.sets(member, edit=True, addElement=master)
                ctx.report.note("{}: member {} left the set (mirror replaces the members)".format(self.label(), member))

    def post_build(self, ctx):
        """Parent link, once every set of the rig exists."""
        node = ctx.built.get(self.id)
        if not node or not ctx.solver:
            return
        master = master_of(ctx.solver)
        parent = self.data.get("parent")
        target = None
        if parent:
            target = ctx.existing.get(("tSet", parent)) or (parent if node_exists(parent, "tSet") else None)
            if not target:
                ctx.report.warn("{}: parent set {} is not in the scene, set left under the master".format(self.label(), parent))
        target = target or master
        if not target:
            return
        holders = [s for s in _solver_sets(ctx.solver) if s != node and cmds.sets(node, isMember=s)]
        if holders == [target]:
            return
        for holder in holders:
            cmds.sets(node, edit=True, remove=holder)
        cmds.sets(node, edit=True, addElement=target)


def _solver_sets(solver):
    shape = solver_shape(solver) if solver else None
    return scene.sources(shape + ".iSets", node_type="tSet") if shape else []


# -----------------------------------------------------------------------
# tAttributeOverride
# -----------------------------------------------------------------------

def entry_spec(attr_name):
    """"tFiber.excitation" of the dynamic attribute "tFiber_excitation"."""
    return attr_name.replace("_", ".", 1)


def entry_attrs(node):
    """Dynamic entry attributes of an override node, in order."""
    return [a for a in cmds.listAttr(node, userDefined=True) or [] if "_" in a and cmds.getAttr(node + "." + a, type=True) == "double"]


def alias_base(name):
    """Alias the override controller gives to the element of an override (same rule as the plugin): namespace stripped, every
    character outside ``[A-Za-z0-9_]`` becomes ``_``, a leading digit gets "o" in front."""
    leaf = name.split("|")[-1].rpartition(":")[2]
    base = re.sub(r"[^A-Za-z0-9_]", "_", leaf) or "override"
    return "o" + base if base[0].isdigit() else base


def controller_element(override):
    """
    Element of the override controller that belongs to an override (it stays while the override is released).
    :return: {controller, index, plug, alias, connected} or None.
    """
    for plug in cmds.listConnections(override + ".message", source=False, destination=True, plugs=True, type="tOverrideController") or []:
        if ".overrideNode[" not in plug:
            continue
        controller, _, rest = plug.partition(".overrideNode[")
        index = int(rest.rstrip("]"))
        aliases = cmds.aliasAttr(controller, query=True) or []
        alias = next((aliases[i] for i in range(0, len(aliases) - 1, 2) if aliases[i + 1] == "overrideWeight[{}]".format(index)), "")
        sources = cmds.listConnections(override + ".weight", source=True, destination=False, shapes=True) or []
        return {"controller": controller, "index": index, "plug": "{}.overrideWeight[{}]".format(controller, index),
                "alias": alias, "connected": any(cmds.nodeType(src) == "tOverrideController" for src in sources)}
    return None


@register
class OverrideNode(_model.OverrideNode, RigNode):
    def scene_key(self, ctx):
        return (self.TYPE, self.name)

    @classmethod
    def read(cls, found, rctx):
        node = cls("override:" + scene.short(found.node), scene.short(found.node))
        # the weight of a driven override is the value at the current time; its animation is on the controller element
        rctx.read_attrs(node, found.node, driven_ok=("weight",))
        element = controller_element(found.node)
        if element:
            node.data["controller"] = {"alias": element["alias"], "connected": element["connected"],
                                       "value": cmds.getAttr(element["plug"]), "keys": scene.curve_keys(element["plug"]),
                                       "curve": scene.curve_info(element["plug"])}
            if element["connected"]:
                node.keys.pop("weight", None)
        return node

    def find(self, ctx):
        return self.name if node_exists(self.name, "tAttributeOverride") else None

    def create(self, ctx):
        if not ctx.solver:
            ctx.report.skip(self.label(), "no solver to hold the override")
            return None
        ensure_namespace(self.name)
        return scene.run_fem('-attributeOverride -name "{}" "{}"'.format(self.name, ctx.solver))

    def apply(self, node, ctx, created):
        # the controller first: `-overrideConnect` moves the keys of the weight onto its element, so keys written on the
        # weight of an override stored released (below) would be moved away, then lost by the disconnect
        if self.data.get("controller"):
            self._apply_controller(node, ctx, self.data["controller"])
        element = controller_element(node)
        driven = bool(element and element["connected"])
        attrs, keys = self.attrs, self.keys
        if driven:
            # the weight is set on the controller element
            attrs = dict((k, v) for k, v in attrs.items() if k != "weight")
            keys = dict((k, v) for k, v in keys.items() if k != "weight")
        entries = [a for a in list(self.attrs) + list(self.keys) if a != "weight" and "_" in a]
        for attr in dict.fromkeys(entries):
            if not cmds.objExists("{}.{}".format(node, attr)):
                try:
                    scene.run_fem('-overrideAttr "{}" -attr "{}"'.format(node, entry_spec(attr)))
                except RuntimeError as exc:
                    ctx.report.warn("{}: entry {} cannot be added: {}".format(self.label(), attr, str(exc).strip()))
        if self.data.get("replace_entries"):
            for attr in entry_attrs(node):
                if attr not in self.attrs and attr not in self.keys:
                    scene.run_fem('-overrideAttrRemove "{}" -attr "{}"'.format(node, entry_spec(attr)))
        ctx.write_attrs(node, attrs, keys, self.ramps)

    def _apply_controller(self, node, ctx, data):
        """The element of the override controller: created by `fem -overrideConnect` (alias from the name), then its value, keys
        and connection restored. An override the rig stores released keeps its element and goes back to its own weight."""
        element = controller_element(node)
        if element is None:
            try:
                scene.run_fem('-overrideConnect "{}"'.format(node))
            except RuntimeError as exc:
                ctx.report.warn("{}: controller element not created: {}".format(self.label(), str(exc).strip()))
                return
            element = controller_element(node)
        if element is None:
            return
        wanted = data.get("alias")
        # the alias recomputed from the name wins unless the stored one is the same name (a de-duplicated "name_1" survives)
        base = alias_base(node)
        if wanted and wanted != element["alias"] and re.match(r"^{}(_\d+)?$".format(re.escape(base)), wanted) \
                and not cmds.attributeQuery(wanted, node=element["controller"], exists=True):
            if element["alias"]:
                cmds.aliasAttr("{}.{}".format(element["controller"], element["alias"]), remove=True)
            cmds.aliasAttr(wanted, element["plug"])
        if "attributes" in ctx.aspects and not data.get("keys"):
            scene.set_value(element["controller"], "overrideWeight[{}]".format(element["index"]), data["value"], ctx.report)
        if "keys" in ctx.aspects and data.get("keys"):
            scene.set_keys(element["controller"], "overrideWeight[{}]".format(element["index"]), data["keys"],
                           ctx.time_scale)
        if data.get("connected") and not element["connected"]:
            scene.run_fem('-overrideConnect "{}"'.format(node))
        elif not data.get("connected") and element["connected"]:
            scene.run_fem('-overrideDisconnect "{}"'.format(node))   # the weight (value, keys) is written by apply


# -----------------------------------------------------------------------
# tDampingProbe
# -----------------------------------------------------------------------

def probe_shape(xform):
    return (cmds.listRelatives(xform, children=True, type="tDampingProbe") or [None])[0]


@register
class ProbeNode(_model.ProbeNode, RigNode):
    def scene_key(self, ctx):
        return (self.TYPE, self.name)

    @classmethod
    def read(cls, found, rctx):
        node = cls("probe:" + found.node, found.node)
        node.refs["bone"] = found.refs["bone"]
        shape = found.info["shape"]
        # the world position of the bound point at the start frame (the build rebinds on the closest point of the bone)
        node.data["position"] = [round(v, 9) for v in cmds.xform(found.node, query=True, worldSpace=True, translation=True)]
        rctx.read_attrs(node, shape, skip=_PROBE_SCENE_ATTRS)
        start = cmds.getAttr(shape + ".startFrame")
        # the bound triangle is stored as the three vertex ids of the bone; a probe still on the legacy index (bindTriangle, an index
        # into a triangulation) keeps "triangle" only, and the build rebinds it on the stored position
        vertices = list(cmds.getAttr(shape + ".bindTriangleVertices")[0])
        node.data["bind"] = {"bary": list(cmds.getAttr(shape + ".bindBary")[0]),
                             "offset": list(cmds.getAttr(shape + ".bindOffset")[0])}
        if min(vertices) >= 0:
            node.data["bind"]["vertices"] = vertices
        else:
            node.data["bind"]["triangle"] = cmds.getAttr(shape + ".bindTriangle")
        node.data["anchor"] = list(cmds.getAttr(shape + ".oAnchorMatrix", time=start)[12:15])
        node.data["matrix"] = list(cmds.getAttr(found.node + ".worldMatrix[0]", time=start))
        fn = om.MFnTransform(scene.dag_path(found.node))
        euler = fn.rotation(om.MSpace.kTransform)
        node.data["local"] = {"translate": list(fn.translation(om.MSpace.kTransform)), "rotate": [euler.x, euler.y, euler.z],
                              "rotate_order": euler.order, "scale": list(fn.scale()), "shear": list(fn.shear())}
        node.data.update(cls._bone_signature(shape))
        parent = cmds.listRelatives(found.node, parent=True, fullPath=True)
        node.data["parent"] = scene.short(parent[0]) if parent else None
        return node

    @staticmethod
    def _bone_signature(shape):
        """Vertex count and topology checksum of the bone mesh of a probe ({} when it has none)."""
        source = anchors.bone_mesh(shape + ".boneMesh")
        if not source:
            return {}
        return ProbeNode._mesh_signature(source.split(".")[0])

    @staticmethod
    def _mesh_signature(mesh):
        path = scene.dag_path(mesh)
        path.extendToShape()
        fn = om.MFnMesh(path)
        counts, connects = fn.getVertices()
        return {"bone_vertices": fn.numVertices,
                "bone_topology": scene.topology_checksum(counts, connects)}

    def find(self, ctx):
        return self.name if node_exists(self.name, "tDampingProbe") else None

    def create(self, ctx):
        if not ctx.solver:
            ctx.report.skip(self.label(), "no solver to hold the probe")
            return None
        ensure_namespace(self.name)
        bone = ctx.scene_name(self.refs["bone"])
        # created on the first vertex; apply() rebinds it to the stored position
        xform = scene.run_fem('-dampingProbe -name "{}" "{}.vtx[0]"'.format(self.name, bone))
        return xform

    def apply(self, node, ctx, created):
        shape = probe_shape(node)
        if not shape:
            ctx.report.skip(self.label(), "{} has no tDampingProbe shape".format(node))
            return
        ctx.write_attrs(shape, self.attrs, self.keys, self.ramps)
        if "attributes" not in ctx.aspects:
            return
        bone = ctx.scene_name(self.refs["bone"])
        exact = False
        if bone:
            exact = self._set_bind(node, shape, bone, ctx)
            if not exact:
                position = self.data.get("position")
                if position:
                    scene.run_fem('-probeBind "{}" -position {} {} {} -bone "{}"'.format(
                        node, position[0], position[1], position[2], bone))
                    self._report_distance(shape, ctx)
        self._place(node, ctx, exact)

    def _set_bind(self, node, shape, bone, ctx):
        """
        Write the stored bind when the bone of the scene has the stored topology (vertex ids in range).
        :return: True when the bind was written; False when the build must rebind on the closest point (a v4 / v5 file has no
            stored bind, and a bind by legacy triangle index depends on a triangulation: nothing to warn about).
        """
        bind = self.data.get("bind")
        if not bind:
            return False
        source = anchors.bone_mesh(shape + ".boneMesh")
        current = self._mesh_signature(source.split(".")[0] if source else bone)
        stored = dict((k, self.data.get(k)) for k in current)
        vertices = bind.get("vertices")
        if not vertices:
            return False
        if stored != current or not all(0 <= v < current["bone_vertices"] for v in vertices):
            ctx.report.warn("{}: the bone {} is not the one of the rig (vertices, topology {} in the scene, {} stored): "
                            "rebound on the closest point of the stored position".format(
                                self.label(), bone, [current[k] for k in sorted(current)], [stored[k] for k in sorted(stored)]))
            return False
        cmds.setAttr(shape + ".bindTriangle", -1)
        cmds.setAttr(shape + ".bindTriangleVertices", *vertices)
        cmds.setAttr(shape + ".bindBary", *bind["bary"], type="double3")
        cmds.setAttr(shape + ".bindOffset", *bind["offset"], type="double3")
        return True

    def _report_distance(self, shape, ctx):
        """Warn with the distance between the stored bound point and the one of the new bind."""
        stored = self.data.get("anchor")
        if not stored:
            return
        start = cmds.getAttr(shape + ".startFrame")
        now = cmds.getAttr(shape + ".oAnchorMatrix", time=start)[12:15]
        distance = sum((a - b) ** 2 for a, b in zip(stored, now)) ** 0.5
        ctx.report.warn("{}: rebound on the closest point of the bone, {:.6g} cm from the stored bound point".format(
            self.label(), distance))

    def _place(self, node, ctx, exact=True):
        """
        Parent, then (only when the stored bind was restored exactly) local channels and world matrix at the start frame of the
        probe transform as stored. A probe rebound on the closest point keeps the place of the rebind under its parent.
        """
        parent = self.data.get("parent")
        current = (cmds.listRelatives(node, parent=True, fullPath=True) or [None])[0]
        if parent:
            target = scene.resolve_name(parent)[0]
            if not target:
                ctx.report.warn("{}: parent {} is not in the scene, left in place".format(self.label(), parent))
            elif current != scene.long_name(target):
                node = cmds.parent(node, target)[0]
        elif current and "parent" in self.data:
            node = cmds.parent(node, world=True)[0]
        if not exact:
            return
        local = self.data.get("local")
        if local:
            # the channels as stored: with the parent and the anchor of the rig the world matrix is then the stored one bit for bit
            fn = om.MFnTransform(scene.dag_path(node))
            fn.setTranslation(om.MVector(*local["translate"]), om.MSpace.kTransform)
            fn.setRotation(om.MEulerRotation(local["rotate"][0], local["rotate"][1], local["rotate"][2], local["rotate_order"]),
                           om.MSpace.kTransform)
            fn.setScale(local["scale"])
            fn.setShear(local["shear"])
        matrix = self.data.get("matrix")
        if matrix and list(cmds.getAttr(node + ".worldMatrix[0]")) != matrix:
            # another parent or anchor: the world matrix wins
            cmds.xform(node, worldSpace=True, matrix=matrix)
