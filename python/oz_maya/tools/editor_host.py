"""
editor_host.py - The Maya host of the Oz Editor (oz_editor.model.Host): the graph of a muscle read from the FEM nodes of the scene.

The rig is read as the rig file reads it (rig.readers.fem.scan: the FemBuilder wiring, never listHistory), once, then kept until a node
or a connection of the rig changes; the sets are read live (a change of members does not read the rig again). A node belongs to the
graph of a body when its references name the body (mesh, source, target, members...); the line of action of a fiber of the body joins
it, the curves of the line and their rivets under it, and the overrides / probes the sets of the body cite (overrideRule / dampingRule
"@name").

An entry is one Maya node (a body, its tets, a material layer, a fiber, an attachment = one pair, a set, an override, a probe...) or a
part of one (a cut and a region of the tets, under them; a curve of a line of action, between the line and its rivets). A Maya node
takes one body or one pair: nothing to isolate, nothing shared to highlight. Fields: the attributes of the rig schema
(rig/data/node_defaults.json: those of the rig file and of the nodes of the other hosts; a material shows the attributes of its kind of
body), keyed at the current frame when animated, read only when driven by a connection.

A map of a combined body (fat, fem -tissue -parts) is painted on its sim mesh (fem_actions._paint_mesh); Show Source Alone shows one source
of it alone (fem_actions.solo_source). A field that pushes every simulated body of its rig (model.field_scope) is a row of Properties,
not of the bodies.

Choosing a row shows it in the draw (tSolverDraw.editorShow) and tints the vertices of its maps (tSolverDraw.mapHighlight), the selection
of Maya left as it is; while a map is painted the draw is hidden (tSolverDraw.editorHide).
"""
import contextlib
import os
import re

import maya.cmds as cmds
import maya.api.OpenMaya as om

from oz_editor import model

from oz.rig import create
from ..rig import scene
from ..rig.nodes.solver import solver_draw
from ..rig.nodes.solver import solver_runup
from ..rig.nodes.solver import solver_shape
from ..rig.readers import fem as fem_reader

BODY_TYPES = {"tTissue": "tissue", "tCloth": "cloth", "tBone": "bone"}
# attributes read by the rig but not edited here (binding data of the probes and rivets)
INTERNAL = re.compile(r"^(bind|anchor)|^(time|startFrame)$")
RULE = re.compile(r"@([^\s,;]+)")
# nodes whose creation, deletion or connections change the graph (a set changes its members live: not here)
GRAPH_TYPES = ("tSolverTransform", "sofaSolverShape", "tGeo", "tTissue", "tCloth", "tBone", "tFat", "tTets", "tMaterial", "tFiber",
               "tRestShape", "tCollisionMap", "tAttachment", "tLineOfAction", "tRivetToBone", "tAttributeOverride", "tDampingProbe",
               "tSolverDraw", "tSolverRunup", "tFieldAdaptor")
# the attributes of the Maya field of a tFieldAdaptor the editor shows under it (those the field type has; the direction of a field is
# a TdataCompound, shown by its three children)
FIELD_ATTRS = ("magnitude", "directionX", "directionY", "directionZ", "attenuation", "useMaxDistance", "maxDistance")
# maps the editor paints: node type -> [(attribute, weightList index or None, label, mesh ref)]
MAPS = {
    "tTets": [("weights", 0, "Refinement", "mesh")],
    "tMaterial": [("weights", 0, "Weights", "mesh")],
    "tFiber": [("weights", 0, "Weights", "mesh"), ("endPoints", None, "End Points", "mesh")],
    "tCollisionMap": [("weights", 0, "Weights", "mesh")],
    "tRestShape": [("weights", 0, "Weights", "mesh")],
    "tAttachment": [("weights", 0, "Source", "source"), ("weights", 1, "Target", "target")],
}
FAT_MAPS = (("depthMap", "Depth"), ("tensionMap", "Tension"), ("offsetMap", "Offset"), ("relaxMap", "Relax"))
PROPERTY_PARTS = (("tSolverTransform", "Solver"), ("shape", "Shape"), ("runup", "Runup"), ("draw", "Draw"))
MAP_SEP = "\t"
MAIN_SET = "mainSet"
MAIN_PREFIX = "main|"
COLLISION_KEYWORDS = ("@all", "@self", "@parent", "@tissues", "@bones", "@cloths")

_STATE = {"index": None, "dirty": True, "nodes": {}, "painting": None, "seen": None, "records_seen": None}
# node types with a draw of their own (the row shows it); a body, a set or a line of action shows what it holds; the others (a
# material layer, a collision map, a rest shape, an override, a probe) have none: the row shows nothing but its painted points
OWN_DRAW = ("tAttachment", "tTets", "tFiber", "tBone", "tRivetToBone", "tTissue", "tCloth", "tFat", "tSet", "tLineOfAction")
NOTHING = "-"       # an editorShow that names no node: the draw shows nothing of the selection
_LISTENERS = []
_CALLBACKS = {"jobs": [], "dg": [], "nodes": {}}


class Part(object):
    """A row that is a part of a node (a cut or a region of the tets, a curve of a line of action), as a Found: type, node, refs, info."""

    def __init__(self, node_type, node, refs=None, info=None):
        self.type = node_type
        self.node = node
        self.refs = refs or {}
        self.info = info or {}
        self.solver = None


# --------------------------------------------------------------------------------------------------------------------
# The rig, read once; the sets, live
# --------------------------------------------------------------------------------------------------------------------

def ref_names(found):
    out = []
    for value in found.refs.values():
        out.extend(value if isinstance(value, (list, tuple)) else [value])
    return [v for v in out if v]


class Index(object):
    """The FEM nodes of the scene (scan) and what each names."""

    def __init__(self):
        self.found = [f for f in fem_reader.scan() if f.type != "tSet"]
        self.names = {}             # id(found) -> [bodies it names]
        self.bodies = {}            # body -> body type (tissue, cloth, bone)
        self.body_node = {}         # body -> its body node (tTissue / tCloth / tBone / tFat)
        self.mesh_body = {}         # long name of a body mesh -> body
        self.solver_of = {}         # body -> tSolverTransform
        self.node_found = {}        # long name of a node -> Found
        self.member_body = {}       # long name of a body node -> (body, body type): the members of the sets
        for found in self.found:
            self.names[id(found)] = ref_names(found)
            self.node_found[scene.long_name(found.node) or found.node] = found
            if found.type in BODY_TYPES:
                body = found.refs["mesh"]
                self.bodies[body] = BODY_TYPES[found.type]
                self.body_node.setdefault(body, found.node)
                self.solver_of[body] = found.solver
                # a combined body (fat, -parts) is shown from any of its sources and from its sim mesh (<outer>_fatSim)
                for mesh in [body] + list(found.refs.get("parts") or []) + [found.refs.get("fat_outer"), found.info.get("sim")]:
                    if mesh:
                        self.mesh_body.setdefault(scene.long_name(mesh) or mesh, body)
        for found in self.found:
            if found.type == "tFat":
                # the body of a fat in a set is its tFat
                self.body_node[found.refs["inner"]] = found.node
            if found.type in BODY_TYPES or found.type == "tFat":
                self.member_body[scene.long_name(found.node)] = (found.refs.get("mesh") or found.refs.get("inner"),
                                                                  BODY_TYPES.get(found.type, "tissue"))
        # the fields that push every simulated body of their rig: settings of the rig (Properties), not rows of the bodies
        self.rig_fields = set()
        for found in self.of_type("tFieldAdaptor"):
            simulated = [b for b, kind in self.bodies.items() if kind != "bone" and self.solver_of.get(b) == found.solver]
            if model.field_scope(found.refs.get("bodies") or [], simulated) == "rig":
                self.rig_fields.add(id(found))

    def of_type(self, node_type):
        return [f for f in self.found if f.type == node_type]

    def loas_of(self, body):
        owners = set("fiber:%s:%d" % (f.refs["mesh"], f.info.get("index", 0)) for f in self.of_type("tFiber") if f.refs.get("mesh") == body)
        owners |= set("restShape:%s" % body + (":%d" % f.info["occurrence"] if f.info.get("occurrence") else "")
                      for f in self.of_type("tRestShape") if f.refs.get("mesh") == body)
        return [f for f in self.of_type("tLineOfAction") if f.info.get("owner_id") in owners]

    def rivets_of(self, curve):
        return [f for f in self.of_type("tRivetToBone") if f.refs.get("curve") == curve]

    def sets(self):
        """The tSets of the solvers (the masters left out), read live: [Found(tSet, refs members, info parent / member_types)]."""
        out = []
        for xform in [f.node for f in self.of_type("tSolverTransform")]:
            shape = solver_shape(xform)
            for node in scene.sources(shape + ".iSets", node_type="tSet") if shape else []:
                if cmds.getAttr(node + ".master"):
                    continue
                members, kinds, parent = [], [], None
                for member in cmds.sets(node, query=True) or []:
                    if not cmds.objExists(member):
                        continue
                    body, kind = self.member_body.get(scene.long_name(member), (None, None))
                    if body:
                        members.append(body)
                        kinds.append(kind)
                for holder in parent_sets(node):
                    parent = None if cmds.getAttr(holder + ".master") else scene.short(holder)
                found = fem_reader.Found("tSet", node, ("tSet", scene.short(node)), {"members": members},
                                         {"member_kinds": kinds, "parent": parent})
                found.solver = xform
                out.append(found)
        return out

    def cited(self, sets, rule, node_type):
        """The nodes of `node_type` the rule `rule` of these sets cites."""
        names = set()
        for one in sets:
            text = (cmds.getAttr(one.node + "." + rule) or "") if cmds.objExists(one.node) else ""
            names.update(n.lstrip(":") for n in RULE.findall(text))
        out = []
        for found in self.of_type(node_type):
            short = scene.short(found.node) if cmds.objExists(found.node) else found.node
            if short in names or short.rsplit(":", 1)[-1] in names:
                out.append(found)
        return out


def index():
    """The rig of the scene, read again after a change of its nodes or connections."""
    if _STATE["dirty"] or _STATE["index"] is None:
        _STATE["index"] = Index()
        _STATE["dirty"] = False
    return _STATE["index"]


def invalidate():
    _STATE["dirty"] = True


def parent_sets(node):
    return list(dict.fromkeys(cmds.listConnections(node + ".message", source=False, destination=True, type="tSet") or []))


# --------------------------------------------------------------------------------------------------------------------
# Fields
# --------------------------------------------------------------------------------------------------------------------

def schema_attrs(node, node_type, body_kind=None):
    """The attributes the editor shows on a node: the rig schema, else every attribute the rig file reads (no internal data); a
    material, those of the kind of its body."""
    defaults = create.defaults()
    if node_type in defaults:
        names = [a for a in defaults[node_type]["attrs"] if cmds.attributeQuery(a, node=node, exists=True)]
    else:
        names = [a for a in scene.attr_names(node) if not INTERNAL.search(a)]
    if node_type == "tMaterial" and body_kind:
        names = [a for a in names if create.material_attr_shown(a, body_kind)]
    if node_type == "tAttributeOverride":
        # the entries of an override are dynamic attributes (tFiber_excitation...)
        names += [a for a in cmds.listAttr(node, userDefined=True) or [] if a not in names]
    return names


def enum_items(node, attr):
    """[(token, label)] of an enum attribute: the token is its value as text."""
    text = (cmds.attributeQuery(attr, node=node, listEnum=True) or [""])[0]
    items, value = [], 0
    for one in text.split(":"):
        if not one:
            continue
        label, _sep, number = one.partition("=")
        value = int(number) if number else value
        items.append((str(value), label))
        value += 1
    return items


def plug_sources(plug):
    return cmds.listConnections(plug, source=True, destination=False, skipConversionNodes=True) or []


def plug_state(plug):
    """(keyed, driven): animated by a curve; driven by any other connection (read only)."""
    node = plug.split(".", 1)[0]
    leaf = plug.rsplit(".", 1)[1].split("[")[0]
    sources = plug_sources(plug)
    if not sources and cmds.attributeQuery(leaf, node=node, numberOfChildren=True):
        # a compound (a colour...): its children, next to it in the plug path (cut[0].x -> cut[0].xR)
        for child in cmds.attributeQuery(leaf, node=node, listChildren=True) or []:
            sources += plug_sources(plug.rsplit(".", 1)[0] + "." + child)
    curves = [s for s in sources if cmds.objectType(s, isAType="animCurve")]
    return bool(curves), len(curves) != len(sources)


def field_of(node, attr, label=None):
    """The Field of node.attr (key "node.attr"), None for a type the editor does not edit."""
    plug = "%s.%s" % (node, attr)
    kind = cmds.getAttr(plug, type=True)
    keyed, driven = plug_state(plug)
    read_only = driven or cmds.getAttr(plug, lock=True)
    leaf = attr.split(".")[-1].split("[")[0]
    label = label or cmds.attributeQuery(leaf, node=node, niceName=True)
    if kind == "bool":
        return model.Field(plug, label, "bool", bool(cmds.getAttr(plug)), keyed=keyed, read_only=read_only, attr=attr)
    if kind == "enum":
        return model.Field(plug, label, "enum", str(cmds.getAttr(plug)), enum_items(node, leaf), keyed, read_only, attr)
    if kind in ("long", "short", "byte", "char"):
        return model.Field(plug, label, "int", int(cmds.getAttr(plug)), keyed=keyed, read_only=read_only, attr=attr)
    if kind in ("float", "double", "doubleLinear", "doubleAngle", "time"):
        return model.Field(plug, label, "float", float(cmds.getAttr(plug)), keyed=keyed, read_only=read_only, attr=attr)
    if kind in ("float3", "double3"):
        color = cmds.attributeQuery(leaf, node=node, usedAsColor=True)
        return model.Field(plug, label, "color" if color else "vector", tuple(cmds.getAttr(plug)[0]), keyed=keyed, read_only=read_only,
                           attr=attr)
    if kind == "string":
        return model.Field(plug, label, "string", cmds.getAttr(plug) or "", keyed=keyed, read_only=read_only, attr=attr)
    return None


def fields_of(node, attrs):
    return [f for f in (field_of(node, a) for a in attrs) if f is not None]


def node_type_of(found):
    return cmds.nodeType(found.info["shape"]) if found.type == "tDampingProbe" and found.info.get("shape") else found.type


def edit_node(found):
    """The node holding the attributes (a probe: its shape)."""
    return found.info.get("shape") or found.node if found.type == "tDampingProbe" else found.node


def set_value(plug, kind, value):
    """node.attr gets `value`; an animated attribute gets a key at the current frame."""
    node, attr = plug.split(".", 1)
    if kind == "bool":
        cmds.setAttr(plug, bool(value))
    elif kind in ("enum", "int"):
        cmds.setAttr(plug, int(value))
    elif kind == "float":
        cmds.setAttr(plug, float(value))
    elif kind in ("vector", "color"):
        cmds.setAttr(plug, *[float(v) for v in value], type=cmds.getAttr(plug, type=True))
    else:
        cmds.setAttr(plug, value, type="string")
    keyed, _driven = plug_state(plug)
    if keyed:
        cmds.setKeyframe(node, attribute=attr)


# --------------------------------------------------------------------------------------------------------------------
# Maps
# --------------------------------------------------------------------------------------------------------------------

def painted(node, attr, index_):
    try:
        if index_ is None:
            return bool(cmds.getAttr("%s.%s" % (node, attr)))
        return bool(cmds.getAttr("%s.weightList[%d].%s" % (node, index_, attr), multiIndices=True))
    except (RuntimeError, ValueError):
        return False


def fat_map_painted(project, attr):
    """A map of a tFatProject (on its tRetopo when one drives it) is painted when one value differs from 1 (unpainted = 1)."""
    driver = cmds.listConnections("%s.%s" % (project, attr), source=True, destination=False, type="tRetopo") or []
    try:
        values = cmds.getAttr("%s.%s" % (driver[0] if driver else project, attr)) or []
    except (RuntimeError, ValueError):
        return False
    return any(abs(v - 1.0) > 1e-6 for v in values)


def map_items(found, body):
    """[MapItem] of a node; key "node<SEP>attribute<SEP>index<SEP>mesh" (index "" = a per vertex array), a fat "fat<SEP>tFatProject<SEP>attribute"
    (a separator no node name holds: a DAG path has "|")."""
    out = []
    node = found.node
    if found.type == "tFat":
        project = found.info.get("project")
        for attr, label in FAT_MAPS if project else ():
            out.append(model.MapItem(MAP_SEP.join(("fat", project, attr)), label, scene.short(node), body, fat_map_painted(project, attr)))
        return out
    for attr, index_, label, role in MAPS.get(found.type, ()):
        if found.type == "tMaterial" and not found.info.get("layer"):
            continue        # the base material is never painted
        # a map of a combined body (fat, -tissue -parts) is one map over its sim mesh: painted and tinted there
        mesh = found.refs.get(role) or found.refs.get("mesh")
        parts = [scene.short(p) for p in scene.part_meshes(mesh)] if mesh and cmds.objExists(mesh) else []
        mesh = (scene.sim_mesh_of(mesh) or mesh) if parts else mesh
        text = "%s (%s)" % (label, mesh) if found.type == "tAttachment" else label
        fat = len(parts) == 2 and bool(cmds.femQuery(parts[0], type="tFat"))
        out.append(model.MapItem(MAP_SEP.join((node, attr, "" if index_ is None else str(index_), mesh)), text, scene.short(node), mesh,
                                 painted(node, attr, index_), parts if len(parts) > 1 else (), model.part_labels(parts, fat)))
    return out


def map_spec(map_item):
    """The item of tSolverDraw.mapHighlight of a map: "node,attribute,index,mesh"."""
    parts = map_item.key.split(MAP_SEP)
    if parts[0] == "fat":
        from . import fem_actions
        inner = fem_actions._fat_project_inner(parts[1])
        # a map driven by a tRetopo is painted on it (one value per light vertex)
        driver = cmds.listConnections("%s.%s" % (parts[1], parts[2]), source=True, destination=False, type="tRetopo") or []
        node = driver[0] if driver else parts[1]
        return "%s,%s,-1,%s" % (node, parts[2], scene.long_name(inner)) if inner else ""
    node, attr, index_, mesh = parts
    return "%s,%s,%s,%s" % (node, attr, index_ if index_ != "" else -1, scene.long_name(mesh) or mesh)


# --------------------------------------------------------------------------------------------------------------------
# The graph of a body
# --------------------------------------------------------------------------------------------------------------------

def tets_parts(tets, key):
    """The cuts and the regions of a tTets, as rows under it: [(Part, Entry)]."""
    from . import cut_tools
    out = []
    for cut in cut_tools.cuts(tets):
        i = cut["index"]
        fields = [f for f in (field_of(tets, "cut[%d].%s" % (i, a), label) for a, label in
                              (("cutEnable", "Enable"), ("seamMode", "Seam"), ("seamWeight", "Seam Weight"))) if f is not None]
        part = Part("cut", tets, info={"index": i})
        label = "cut %d (%d edges)%s" % (i, cut["edges"], " %s" % cut["plane"] if cut["plane"] else "")
        out.append((part, model.Entry("%s|cut|%d" % (key, i), "mesh", label, 0, "", [], [], [model.Section("Cut", fields)], [], False,
                                      "out_tCutPlane.png", [], key)))
    settings = cut_tools.region_settings(tets)
    for r in range(len(cut_tools.region_faces(tets))):
        part = Part("region", tets, info={"index": r})
        if r in settings:
            names = ["region[%d].regionEnable" % r] + ["region[%d].%s" % (r, a) for a, _n, _l in cut_tools.REGION_ATTRS]
            labels = ["Own Settings"] + [label for _a, _n, label in cut_tools.REGION_ATTRS]
            fields = [f for f in (field_of(tets, n, l) for n, l in zip(names, labels)) if f is not None]
        else:
            fields = []
        title = "region %d%s" % (r, "" if r in settings else " (tets settings)")
        out.append((part, model.Entry("%s|region|%d" % (key, r), "mesh", title, 0, "", [], [], [model.Section("Region", fields)], [],
                                      False, "out_tTets.png", [], key)))
    return out


def pair_of(found):
    return model.Pair(scene.short(found.node), found.refs["source"], found.refs["target"])


def node_entry(found, group, body, body_kind, shared=(), pairs=(), parent=""):
    """The entry of one node."""
    node = edit_node(found)
    sections = [model.Section("Attributes", fields_of(node, schema_attrs(node, node_type_of(found), body_kind)))]
    field = found.refs.get("field") if found.type == "tFieldAdaptor" else None
    if field and cmds.objExists(field):
        sections.append(model.Section("Field", fields_of(field, [a for a in FIELD_ATTRS if cmds.attributeQuery(a, node=field, exists=True)])))
    label = scene.short(found.node)
    if found.type == "tMaterial":
        label += "  (base)" if not found.info.get("layer") else "  (layer %d)" % found.info["layer"]
    return model.Entry(scene.long_name(found.node), group, label, 0, "", [(found.type, scene.short(found.node))], sorted(shared),
                       sections, list(pairs), False, "out_%s.png" % found.type, map_items(found, body), parent)


def fat_modelling(project):
    """The nodes that build the inner of a fat, in their order: its tFatProject, then the tRetopo of its light inner."""
    if not project or not cmds.objExists(project):
        return []
    retopos = cmds.listConnections(project + ".oProjected", source=False, destination=True, type="tRetopo") or []
    return [project] + list(dict.fromkeys(retopos))


def fat_rows(entries, fat_entries, add, body, kind):
    """The tFat of the body hangs under its tTissue (the tissue declares the fat: fem -fat), and the tFatProject / tRetopo that build
    its inner hang under the tFat."""
    tissue = next((e.key for e in entries if e.group == "body" and e.records and e.records[0][0] in ("tTissue", "tCloth")), "")
    for found, entry in fat_entries:
        entry.parent = tissue
        for node in fat_modelling(found.info.get("project")):
            part = Part(cmds.nodeType(node), node)
            add(part, node_entry(part, "body", body, kind, parent=entry.key))


def body_entries(body):
    ix = index()
    kind = ix.bodies.get(body)
    sets = [s for s in ix.sets() if body in s.refs.get("members", [])]
    entries, nodes, fats = [], {}, []

    def add(found, entry):
        nodes[entry.key] = [found]
        entries.append(entry)
    for found in ix.found:
        if body not in ix.names[id(found)] or not model.group_of(found.type) or found.type in ("tRivetToBone",):
            continue
        if id(found) in ix.rig_fields:
            continue        # a field of the whole rig: in Properties
        if not cmds.objExists(found.node):
            continue
        pairs = [pair_of(found)] if found.type == "tAttachment" else []
        entry = node_entry(found, model.group_of(found.type), body, kind, pairs=pairs)
        add(found, entry)
        if found.type == "tTets":
            for part, child in tets_parts(found.node, entry.key):
                add(part, child)
        elif found.type == "tFat":
            fats.append((found, entry))
    fat_rows(entries, fats, add, body, kind)
    # a line of action of a fiber of the body > its curves > their rivets
    for loa in ix.loas_of(body):
        entry = node_entry(loa, "fibers", body, kind)
        add(loa, entry)
        for curve in loa.refs.get("curves") or []:
            part = Part("curve", curve)
            curve_key = "%s|curve|%s" % (entry.key, scene.long_name(curve))
            add(part, model.Entry(curve_key, "fibers", scene.short(curve), 0, "", [], [], [], [], False, "out_nurbsCurve.png", [],
                                  entry.key))
            for rivet in ix.rivets_of(curve):
                add(rivet, node_entry(rivet, "fibers", body, kind, parent=curve_key))
    for found in sets:
        add(found, node_entry(found, "control", body, kind, shared=[b for b in found.refs["members"] if b != body]))
    for rule, node_type in (("overrideRule", "tAttributeOverride"), ("dampingRule", "tDampingProbe")):
        for found in ix.cited(sets, rule, node_type):
            citing = [s for s in ix.sets() if found in ix.cited([s], rule, node_type)]
            shared = set(b for s in citing for b in s.refs.get("members") or []) - {body}
            add(found, node_entry(found, "control", body, kind, shared=shared))
    _STATE["nodes"] = nodes
    return entries


def found_of_entry(entry):
    found = (_STATE.get("nodes") or {}).get(entry.key)
    if found is None:
        raise RuntimeError("Oz Editor: %s is no longer in the rig" % entry.key)
    return found


# --------------------------------------------------------------------------------------------------------------------
# Properties: tSolverTransform, its shape, runup and draw
# --------------------------------------------------------------------------------------------------------------------

def ae_layouts(node_type):
    """[(layout label, [attributes])] of the Attribute Editor template of a node type (scripts/AE<type>Template.mel), [] when none."""
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    path = os.path.join(os.path.dirname(root), "scripts", "AE%sTemplate.mel" % node_type)
    if not os.path.isfile(path):
        return []
    out, stack = [], []
    with open(path) as handle:
        for line in handle:
            begin = re.search(r'-beginLayout\s+"([^"]+)"', line)
            if begin:
                stack.append(begin.group(1))
                out.append((begin.group(1), []))
                continue
            if "-endLayout" in line and stack:
                stack.pop()
                continue
            control = re.search(r'-addControl\s+"([^"]+)"', line)
            if control and stack:
                next(attrs for label, attrs in out if label == stack[-1]).append(control.group(1))
    return [(label, attrs) for label, attrs in out if attrs]


def ae_suppressed(node_type):
    """The attributes the Attribute Editor template of a node type hides (editorTemplate -suppress), empty when none."""
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    path = os.path.join(os.path.dirname(root), "scripts", "AE%sTemplate.mel" % node_type)
    if not os.path.isfile(path):
        return set()
    with open(path) as handle:
        return set(re.findall(r'-suppress\s+"([^"]+)"', handle.read()))


def layout_sections(node, attrs):
    """[Section]: the attributes by the layouts of the Attribute Editor of the node, the others at the end (those the template
    hides are left out, as in the Attribute Editor)."""
    sections, placed = [], set(ae_suppressed(cmds.nodeType(node)))
    for label, names in ae_layouts(cmds.nodeType(node)):
        fields = fields_of(node, [a for a in names if a in attrs and a not in placed])
        placed.update(names)
        if fields:
            sections.append(model.Section(label, fields))
    rest = fields_of(node, [a for a in attrs if a not in placed])
    if rest:
        sections.append(model.Section("Attributes" if not sections else "Other", rest))
    return sections


def property_entries():
    defaults = create.defaults()
    parts = defaults["tSolverTransform"].get("parts") or {}
    out = []
    for xform in cmds.ls(type="tSolverTransform") or []:
        shape = solver_shape(xform)
        nodes = {"tSolverTransform": xform, "shape": shape, "runup": solver_runup(shape) if shape else None,
                 "draw": solver_draw(shape) if shape else None}
        for part, title in PROPERTY_PARTS:
            node = nodes[part]
            if not node:
                continue
            attrs = list(defaults["tSolverTransform"]["attrs"]) if part == "tSolverTransform" else list(parts.get(part, {}).get("attrs") or {})
            attrs = [a for a in attrs if cmds.attributeQuery(a, node=node, exists=True)]
            out.append(model.Entry(scene.long_name(node), scene.short(xform), scene.short(node), 0, title,
                                   sections=layout_sections(node, attrs), icon="out_%s.png" % cmds.nodeType(node)))
        out.extend(rig_field_entries(xform))
    return out


def rig_field_entries(xform):
    """The fields that push every simulated body of the rig of a solver (model.field_scope): one entry each, under the rig."""
    ix = index()
    out = []
    for found in ix.of_type("tFieldAdaptor"):
        if id(found) not in ix.rig_fields or scene.long_name(found.solver) != scene.long_name(xform) or not cmds.objExists(found.node):
            continue
        entry = node_entry(found, "fields", None, None)
        out.append(model.Entry(scene.long_name(found.node), scene.short(xform), scene.short(found.node), 0,
                               "Field %s" % scene.short(found.refs.get("field") or found.node), sections=entry.sections,
                               icon=entry.icon))
    return out


# --------------------------------------------------------------------------------------------------------------------
# Sets: the tSets of each solver, its master = the mainSet
# --------------------------------------------------------------------------------------------------------------------

def set_section(node):
    return [model.Section("Set", fields_of(node, [a for a in ("enable", "priority", "collisionRule", "overrideRule", "dampingRule")
                                                    if cmds.attributeQuery(a, node=node, exists=True)]))]


def set_items():
    ix = index()
    solvers = [f.node for f in ix.of_type("tSolverTransform")]
    out = []
    main_names = {}
    for xform in solvers:
        shape = solver_shape(xform)
        master = fem_reader.master_set(shape) if shape else None
        if not master:
            continue
        name = MAIN_SET if len(solvers) == 1 else "%s (%s)" % (MAIN_SET, scene.short(xform))
        main_names[xform] = name
        members = []
        for member in cmds.sets(master, query=True) or []:
            body, kind = ix.member_body.get(scene.long_name(member), (None, None))
            if body:
                members.append((body, kind))
        out.append(model.SetItem(MAIN_PREFIX + scene.long_name(master), name, "", scene.short(xform), members, "", [], "out_tSet.png"))
    for found in ix.sets():
        members = list(zip(found.refs["members"], found.info["member_kinds"]))
        parent = found.info.get("parent") or main_names.get(found.solver, "")
        out.append(model.SetItem(scene.long_name(found.node), scene.short(found.node), parent, scene.short(found.solver), members,
                                 " ".join(b for b, _t in members), set_section(found.node), "out_tSet.png"))
    return out


def is_main(item):
    return item is not None and item.key.startswith(MAIN_PREFIX)


def master_of_body(body):
    shape = solver_shape(index().solver_of[body])
    return fem_reader.master_set(shape)


def move_to_set(body, target):
    """A body is in one set only: its body node leaves every other set, then joins `target`."""
    node = index().body_node[body]
    for other in parent_sets(node):
        if scene.long_name(other) != scene.long_name(target):
            cmds.sets(node, remove=other)
    if not cmds.sets(node, isMember=target):
        cmds.sets(node, add=target)


def rename_in_rules(old, new):
    """The collision rules citing the set `old` (+old / -old) cite `new`."""
    token = re.compile(r"(^|[\s,;])([+\-])%s(?=$|[\s,;])" % re.escape(old))
    for node in cmds.ls(type="tSet") or []:
        text = cmds.getAttr(node + ".collisionRule") or ""
        changed = token.sub(lambda m: m.group(1) + m.group(2) + new, text)
        if changed != text:
            cmds.setAttr(node + ".collisionRule", changed, type="string")


# --------------------------------------------------------------------------------------------------------------------
# The draw of the editor (tSolverDraw: editorShow, mapHighlight, editorHide)
# --------------------------------------------------------------------------------------------------------------------

def set_draw(attr, value):
    """An editor attribute of every tSolverDraw; the viewport redrawn when one changed."""
    changed = False
    for draw in cmds.ls(type="tSolverDraw") or []:
        if not cmds.attributeQuery(attr, node=draw, exists=True):
            continue
        current = cmds.getAttr(draw + "." + attr)
        if (current or ("" if isinstance(value, str) else False)) == value:
            continue
        # API 2 plug writes are not undoable: the state of the window stays out of the undo queue
        node = om.MSelectionList().add(draw).getDependNode(0)
        plug = om.MFnDependencyNode(node).findPlug(attr, False)
        if isinstance(value, str):
            plug.setString(value)
        else:
            plug.setBool(bool(value))
        changed = True
    if changed and not cmds.about(batch=True):
        cmds.refresh()


def painting():
    """True while the Artisan attribute paint tool is the current tool."""
    ctx = cmds.currentCtx()
    return bool(ctx) and cmds.contextInfo(ctx, exists=True) and cmds.contextInfo(ctx, c=True).startswith("artAttr")


def paint_started():
    """The draw hidden while the Artisan tool paints a map; shown again when the tool changes. Nothing when the tool did not open
    (an attachment without source...)."""
    if not painting() or _STATE.get("painting") is not None:
        return      # a paint already in progress: its state and its ToolChanged job are in place
    previous = ""
    for draw in cmds.ls(type="tSolverDraw") or []:
        previous = previous or (cmds.getAttr(draw + ".mapHighlight") or "")
    set_draw("editorHide", True)
    set_draw("mapHighlight", "")
    _STATE["painting"] = previous       # the maps shown again after the paint
    if not cmds.about(batch=True):
        cmds.scriptJob(event=["ToolChanged", paint_ended], runOnce=True)


def paint_ended():
    if painting():
        # still painting (another map): wait for the next change of tool
        cmds.scriptJob(event=["ToolChanged", paint_ended], runOnce=True)
        return
    set_draw("editorHide", False)
    set_draw("mapHighlight", _STATE.get("painting") or "")
    _STATE["painting"] = None


# --------------------------------------------------------------------------------------------------------------------
# Selection, callbacks
# --------------------------------------------------------------------------------------------------------------------

def selection():
    return tuple(cmds.ls(selection=True, long=True) or [])


def body_of_object(name):
    """The body a selected object points at: a body mesh (or one of its components), a FEM node of one body."""
    ix = index()
    name = name.split(".", 1)[0]
    if not cmds.objExists(name):
        return None
    if cmds.objectType(name, isAType="shape"):
        name = (cmds.listRelatives(name, parent=True, fullPath=True) or [name])[0]
    long_ = scene.long_name(name)
    if long_ in ix.mesh_body:
        return ix.mesh_body[long_]
    if fem_reader.body_key(long_) != long_:
        return owner_body(long_)
    found = ix.node_found.get(long_)
    if found is None and cmds.objectType(name, isAType="transform"):
        for shape in cmds.listRelatives(name, shapes=True, fullPath=True) or []:
            found = found or ix.node_found.get(scene.long_name(shape))
    if found is None:
        return None
    if found.type == "tAttachment":
        source = found.refs["source"]
        return source if ix.bodies.get(source) != "bone" else found.refs["target"]
    bodies = [b for b in ix.names[id(found)] if b in ix.bodies]
    return bodies[0] if bodies else None


def owner_body(name):
    """The body the editor shows for a mesh: the body itself, or the combined body (fat, fem -tissue -parts) it is a source or the sim
    mesh of (the outer of a fat shows its body). None when the mesh belongs to no body."""
    ix = index()
    if name in ix.bodies:
        return name
    name = name.split(".", 1)[0]
    if not cmds.objExists(name):
        return None
    if cmds.objectType(name, isAType="shape"):
        name = (cmds.listRelatives(name, parent=True, fullPath=True) or [name])[0]
    long_ = scene.long_name(name)
    if long_ in ix.mesh_body:
        return ix.mesh_body[long_]
    key = fem_reader.body_key(long_)
    return key if key in ix.bodies else ix.mesh_body.get(scene.long_name(key))


def notify(*_args):
    for callback in list(_LISTENERS):
        try:
            callback()
        except Exception:
            pass


def on_graph_change(*_args):
    invalidate()
    notify()


def on_node(node, *_args):
    kind = om.MFnDependencyNode(node).typeName
    if kind in GRAPH_TYPES:
        on_graph_change()
    elif kind == "tSet":
        notify()


def on_scene_change(*_args):
    """A scene was opened: the callbacks of the nodes of the old scene are gone with them."""
    drop_node_callbacks()
    on_graph_change()


def on_rename(node, _old_name, *_args):
    """The rig is read by names (bodies are mesh names): a renamed node of the rig, or a transform / shape, reads it again."""
    if node.hasFn(om.MFn.kDagNode) or om.MFnDependencyNode(node).typeName in GRAPH_TYPES:
        on_graph_change()
    elif om.MFnDependencyNode(node).typeName == "tSet":
        notify()


def on_connection(source, destination, *_args):
    kinds = (om.MFnDependencyNode(source.node()).typeName, om.MFnDependencyNode(destination.node()).typeName)
    if "tSet" in kinds:
        notify()            # a member or a set joins / leaves a set: the sets are read live
    elif kinds[0] in GRAPH_TYPES or kinds[1] in GRAPH_TYPES:
        on_graph_change()


def install_callbacks():
    if _CALLBACKS["jobs"]:
        return
    # (a batch session makes no scriptJob: None)
    for event in ("SelectionChanged", "timeChanged", "Undo", "Redo"):
        _CALLBACKS["jobs"].append(cmds.scriptJob(event=[event, notify]))
    for event in ("SceneOpened", "NewSceneOpened"):
        _CALLBACKS["jobs"].append(cmds.scriptJob(event=[event, on_scene_change]))
    _CALLBACKS["jobs"] = [j for j in _CALLBACKS["jobs"] if j is not None] or [None]
    _CALLBACKS["dg"] = [om.MDGMessage.addNodeAddedCallback(on_node, "dependNode"),
                        om.MDGMessage.addNodeRemovedCallback(on_node, "dependNode"),
                        om.MDGMessage.addConnectionCallback(on_connection),
                        om.MNodeMessage.addNameChangedCallback(om.MObject.kNullObj, on_rename)]


def remove_callbacks():
    for job in _CALLBACKS["jobs"]:
        if job is not None and cmds.scriptJob(exists=job):
            cmds.scriptJob(kill=job, force=True)
    _CALLBACKS["jobs"] = []
    for one in _CALLBACKS["dg"]:
        om.MMessage.removeCallback(one)
    _CALLBACKS["dg"] = []
    drop_node_callbacks()


def drop_node_callbacks():
    for callback, _handle in _CALLBACKS["nodes"].values():
        remove_node_callback(callback)
    _CALLBACKS["nodes"] = {}


def remove_node_callback(callback):
    """Removes the callback of a node. A node deleted since may be gone with its callback (RuntimeError), or only dead in the
    undo queue (isValid, not isAlive) where the callback is still registered and must be removed."""
    try:
        om.MMessage.removeCallback(callback)
    except RuntimeError:
        pass


def watch_nodes(nodes):
    """An attribute callback on each node the window shows (and only on them)."""
    if not _LISTENERS:
        return
    wanted = set(scene.long_name(n) for n in nodes if n and cmds.objExists(n))
    for name in list(_CALLBACKS["nodes"]):
        if name not in wanted or not _CALLBACKS["nodes"][name][1].isAlive():
            remove_node_callback(_CALLBACKS["nodes"].pop(name)[0])
    for name in wanted:
        if name not in _CALLBACKS["nodes"]:
            selection_list = om.MSelectionList()
            selection_list.add(name)
            node = selection_list.getDependNode(0)
            _CALLBACKS["nodes"][name] = (om.MNodeMessage.addAttributeChangedCallback(node, notify), om.MObjectHandle(node))


# --------------------------------------------------------------------------------------------------------------------
# The host
# --------------------------------------------------------------------------------------------------------------------

class MayaHost(model.Host):
    isolate_enabled = False         # a Maya node takes one body or one pair
    shared_highlight = False

    def main_window(self):
        from ..ui.qt_compat import maya_main_window
        return None if cmds.about(batch=True) else maya_main_window()

    def qt_icon(self, name):
        from oz_editor.qt import QtGui
        if name.startswith("oza:"):
            import oz_editor
            path = oz_editor.icon_path(name)
            return QtGui.QIcon(path) if path else None
        if cmds.about(batch=True):
            root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
            path = os.path.join(root, "icons", name)
            return QtGui.QIcon(path) if os.path.isfile(path) else None
        from ..ui.qt_compat import maya_icon
        icon = maya_icon(name)
        return None if icon.isNull() else icon

    def bodies(self):
        return sorted(index().bodies)

    def followed_body(self):
        for name in reversed(selection()):
            body = body_of_object(name)
            if body:
                return body
        return None

    def owner_of(self, body):
        return owner_body(body) or body

    def entries(self, body):
        found = body_entries(owner_body(body) or body)
        watch_nodes([edit_node(f) for items in _STATE["nodes"].values() for f in items if not isinstance(f, Part) or f.type != "curve"])
        return found

    def set_field(self, entry, field, value):
        if field.read_only:
            raise RuntimeError("%s is driven by a connection: edit its driver" % field.key)
        set_value(field.key, field.kind, value)

    def show(self, entry):
        nodes = [f.node for f in found_of_entry(entry)] if not entry.key.startswith(MAIN_PREFIX) else []
        if not nodes and cmds.objExists(entry.key):
            nodes = [entry.key]
        if nodes:
            cmds.select(nodes, replace=True, noExpand=True)

    def paint_map(self, entry, map_item):
        from . import fem_actions
        parts = map_item.key.split(MAP_SEP)
        if parts[0] == "fat":
            fem_actions.paint_fat_project_map(parts[2], parts[1])
        else:
            node, attr, index_, mesh = parts
            node_type = cmds.nodeType(node)
            if node_type == "tAttachment":
                (fem_actions.paint_attachment_source if index_ == "0" else fem_actions.paint_attachment_target)(node)
            else:
                fem_actions._open_paint(mesh, node, node_type, attr)
        paint_started()

    def isolate_part(self, part):
        """Show Source Alone (fem_actions.solo_source): only the faces of the source `part` shown on the sim mesh, the paint limited to
        its vertices; the same part again shows the whole sim mesh."""
        from . import fem_actions
        return fem_actions.solo_source(part)

    def isolated_part(self):
        from . import fem_actions
        return fem_actions.soloed_source()

    def swap(self, entry, pair):
        from . import editor_actions
        return editor_actions.swap(found_of_entry(entry)[0])

    def highlight(self, bodies):
        """Select Members of the Sets page: the meshes of the bodies selected in Maya."""
        if bodies:
            cmds.select([b for b in bodies if cmds.objExists(b)], replace=True)

    def show_in_draw(self, entry, pair_names):
        """The chosen row drawn alone: the draw of its node (or of what it holds), nothing for a node without a draw of its own;
        no row: the draw of the selection."""
        names = []
        if entry is not None and entry.key in (_STATE.get("nodes") or {}):
            for found in _STATE["nodes"][entry.key]:
                if found.type == "curve":
                    names.extend(scene.long_name(r.node) for r in index().rivets_of(found.node))
                elif found.type in ("cut", "region"):
                    names.append(scene.long_name(found.node))
                elif found.type in OWN_DRAW:
                    names.append(scene.long_name(found.node) or found.node)
        names += [n for n in pair_names or [] if cmds.objExists(n)]
        if entry is not None and not names:
            names = [NOTHING]
        set_draw("editorShow", " ".join(n for n in names if n))

    def selection_changed(self):
        current = selection()
        changed = _STATE["seen"] is not None and current != _STATE["seen"]
        _STATE["seen"] = current
        return changed

    def show_maps(self, maps):
        if _STATE.get("painting") is not None:
            return
        set_draw("mapHighlight", ";".join(s for s in (map_spec(m) for m in maps or []) if s))

    def selected_records(self):
        """The tAttachment nodes selected in Maya, reported once: the editor does not set the selection of Maya, so an attachment that
        stays selected must not take back the row the artist chose in the editor at each refresh."""
        current = [scene.short(n) for n in cmds.ls(selection=True, type="tAttachment") or []]
        if current == _STATE["records_seen"]:
            return []
        _STATE["records_seen"] = current
        return current

    def actions(self, entry, pair):
        from . import editor_actions
        return editor_actions.actions(entry, pair, found_of_entry(entry))

    def run_action(self, entry, pair, key):
        from . import editor_actions
        return editor_actions.run(entry, pair, found_of_entry(entry), key)

    # ---- group pages -------------------------------------------------------------------------------------------------
    def group_page(self, body, group):
        from . import editor_actions
        return editor_actions.group_page(body, group)

    def set_group_field(self, body, group, field, value):
        from . import editor_actions
        editor_actions.set_group_field(body, group, field, value)

    def run_group_action(self, body, group, key):
        from . import editor_actions
        return editor_actions.run_group(body, group, key)

    def properties(self):
        found = property_entries()
        watch_nodes(list(_CALLBACKS["nodes"]) + [e.key for e in found])
        return found

    # ---- sets ------------------------------------------------------------------------------------------------------
    def sets(self):
        found = set_items()
        watch_nodes(list(_CALLBACKS["nodes"]) + [i.key for i in found if not is_main(i)])
        return found

    def picked_bodies(self):
        ix = index()
        out = []
        for name in selection():
            long_ = scene.long_name(name.split(".", 1)[0])
            if cmds.objectType(long_, isAType="shape"):
                long_ = scene.long_name(cmds.listRelatives(long_, parent=True, fullPath=True)[0])
            body = ix.mesh_body.get(long_)
            if body and body not in out:
                out.append(body)
        return out

    def body_icon(self, body_type):
        return {"tissue": "out_tTissue.png", "cloth": "out_tCloth.png", "bone": "out_tBone.png"}.get(body_type, "")

    def rule_items(self, attr):
        ix = index()
        if attr == "overrideRule":
            names = [scene.short(f.node) for f in ix.of_type("tAttributeOverride")]
        elif attr == "dampingRule":
            names = [scene.short(f.node) for f in ix.of_type("tDampingProbe")]
        else:
            sets = [scene.short(f.node) for f in ix.sets()]
            return [(k, k) for k in COLLISION_KEYWORDS] + [("+" + s, "+" + s) for s in sets] + [("-" + s, "-" + s) for s in sets]
        return [("@" + n, n) for n in sorted(set(names))]

    def new_set(self, name, bodies, near=None):
        ix = index()
        nodes = [ix.body_node[b] for b in bodies if b in ix.body_node]
        for node in nodes:
            # a body is in one set only: it leaves its set (the master included) before joining the new one
            for other in parent_sets(node):
                cmds.sets(node, remove=other)
        kwargs = {"setCreate": True, "name": name}
        if near is not None and not is_main(near) and near.parent and not near.parent.startswith(MAIN_SET):
            kwargs["setParent"] = near.parent
        meshes = [b for b in bodies if b in ix.body_node]
        result = cmds.fem(*meshes, **kwargs) if meshes else cmds.fem(**kwargs)
        node = result[0] if isinstance(result, (list, tuple)) else result
        return scene.long_name(node)

    def add_members(self, item, bodies):
        target = item.key[len(MAIN_PREFIX):] if is_main(item) else item.key
        for body in bodies:
            move_to_set(body, target)

    def remove_members(self, item, bodies):
        if is_main(item):
            return
        for body in bodies:
            move_to_set(body, master_of_body(body))

    def rename_set(self, item, name):
        if is_main(item):
            raise RuntimeError("the mainSet is the master of the solver: it has no name of its own")
        new = cmds.rename(item.key, name)
        rename_in_rules(item.name, scene.short(new))
        return scene.long_name(new)

    def delete_set(self, item):
        from . import fem_actions
        if is_main(item):
            return
        before = selection()
        cmds.select(item.key, replace=True, noExpand=True)
        fem_actions.delete_collision_sets()
        cmds.select([n for n in before if cmds.objExists(n)], replace=True, noExpand=True)

    def watch(self, callback):
        _LISTENERS.append(callback)
        install_callbacks()

        def stop():
            if callback in _LISTENERS:
                _LISTENERS.remove(callback)
            if not _LISTENERS:
                remove_callbacks()
        return stop

    @contextlib.contextmanager
    def undo(self, label):
        cmds.undoInfo(openChunk=True, chunkName=label)
        try:
            yield
        finally:
            cmds.undoInfo(closeChunk=True)


_HOST = []


def host():
    if not _HOST:
        _HOST.append(MayaHost())
    return _HOST[0]
