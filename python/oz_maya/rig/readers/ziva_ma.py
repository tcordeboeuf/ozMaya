"""
ziva_ma.py - Read a Ziva VFX rig straight from a Maya ASCII file, without Maya, Ziva nor zBuilder.

The .ma file is a list of createNode / setAttr / connectAttr statements: the reader parses them and rebuilds the same
description as ziva.read_scene() (legacy layout, see serialize.from_description), so the rest of the conversion is
unchanged. What Maya would give through getAttr comes from two places:

    - the values written in the file (setAttr, short attribute names),
    - ziva_attrs.json for the rest: long name <-> short name and default value of every attribute of the Ziva node
      types (Maya only writes the values that differ from the default). The table is generated once with
      a generator script run once under mayapy with Ziva loaded.

The associations follow the Ziva graph: zGeo.iNeutralMatrix <- <mesh>.worldMatrix gives the mesh of a body, the
iGeo / oGeo chain gives the tets, material layers, rest shapes and fibers of a body, the deformer set
(objectSet.usedBy <- node.message, dagSetMembers <- shape) gives the geometry of a deformer. The CV of a rivet is
only in its zSerializedBinaryData storage (first integer after the header).

Limits: ASCII files only (.mb is binary), no file references, fields (zFieldAdaptor) and legacy runup curves
connected to nothing are reported, not read; the value of a keyed attribute at the start frame is interpolated
linearly between its keys; keys carry their tangent types, not their angles.

Usage outside Maya::

    python ziva_ma.py <scene.ma> <description.json>     # rig description
    python ziva_ma.py --strip <scene.ma> <out.ma>       # copy without the Ziva nodes (strip_ziva)
"""
import base64
import json
import math
import os
import re
import sys
import time
import zlib

try:
    from .ziva_tables import ATTACH_ATTRS, BONE_ATTRS, CLOTH_ATTRS, FIBER_ATTRS, LOA_ATTRS, MATERIAL_ATTRS, REST_SHAPE_ATTRS, RIVET_ATTRS, SOLVER_ATTRS, SOLVER_TRANSFORM_ATTRS, SOLVER_XFORM_CHANNELS, TET_ATTRS, TISSUE_ATTRS, ZIVA_UTILITY_CLONES, ZIVA_UTILITY_OTHERS, _REMAP_ATTACHMENT, disable_none_attachment, _REMAP_TISSUE, _key_name, _new_description, bone_entry_id, solver_id
except ImportError:
    # run as a script: the oz_maya.rig package imports Maya
    from ziva_tables import (ATTACH_ATTRS, BONE_ATTRS, CLOTH_ATTRS, FIBER_ATTRS, LOA_ATTRS, MATERIAL_ATTRS,
                             REST_SHAPE_ATTRS, RIVET_ATTRS, SOLVER_ATTRS, SOLVER_TRANSFORM_ATTRS,
                             SOLVER_XFORM_CHANNELS, TET_ATTRS, TISSUE_ATTRS, ZIVA_UTILITY_CLONES,
                             ZIVA_UTILITY_OTHERS, _REMAP_ATTACHMENT, disable_none_attachment, _REMAP_TISSUE, _key_name, _new_description,
                             bone_entry_id, solver_id)

ATTR_TABLE_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ziva_attrs.json")

# Node types whose setAttr statements are kept (the others only need their type, name and parent)
_KEEP_PREFIXES = ("z", "animCurve")
_PRIMITIVES = ("polySphere", "polyCube", "polyPlane")
_KEEP_TYPES = ("transform", "groupParts", "unitConversion") + _PRIMITIVES
_BODY_TYPES = ("zTissue", "zCloth", "zBone")
_SHAPE_TYPES = ("mesh", "nurbsCurve", "nurbsSurface")

# animCurve key tangent types (kit / kot enum)
_TANGENTS = {1: "fixed", 2: "linear", 3: "flat", 5: "step", 6: "slow", 7: "fast", 9: "spline", 10: "clamped",
             16: "plateau", 17: "stepnext", 18: "auto"}
# currentUnit -t -> frames per second
_FPS = {"game": 15.0, "film": 24.0, "pal": 25.0, "ntsc": 30.0, "show": 48.0, "palf": 50.0, "ntscf": 60.0}

_TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"|[^\s"]+')
_ELEMENT = re.compile(r"^(.*)\[(\d+)(?::(\d+))?\]$")
# deformer weights: .wl[0].w[0:499] (dense) or .wl[0].w / .wl[0:1].w (sparse: count then index / value pairs)
_WEIGHTS = re.compile(r"^\.(?:wl|weightList)\[(\d+)(?::(\d+))?\]\.(?:w|weights)(?:\[(\d+)(?::\d+)?\])?$")
# vertex count of a mesh: setAttr -s 1506 ".vt"; or setAttr -s 162 ".vt[0:161]" ...
_VERTEX_COUNT = re.compile(r'^setAttr -s (\d+) "\.vt[\["]')
# deformer geometry output plug: og[k] (fed by ip[k].ig)
_OUTPUT_GEOMETRY = re.compile(r"^(?:og|outputGeometry)\[(\d+)\]$")
_MISSING = object()


# -----------------------------------------------------------------------
# .ma parsing
# -----------------------------------------------------------------------

class MaNode(object):
    """One createNode: type, name, parent and its setAttr statements (attribute string -> [(type, values)])."""
    __slots__ = ("type", "name", "parent", "attrs")

    def __init__(self, node_type, name, parent):
        self.type = node_type
        self.name = name
        self.parent = parent
        self.attrs = {}


def _short(name):
    return name.split("|")[-1].lstrip(":")


def _unquote(token):
    if len(token) >= 2 and token[0] == '"' and token[-1] == '"':
        return token[1:-1]
    return token


def _split_plug(plug):
    """'|grp|node.attr[0].child' -> ('node', 'attr[0].child')."""
    plug = _unquote(plug)
    path, _, attr = plug.partition(".")
    return _short(path), attr


class MaScene(object):
    """
    Nodes and connections of a Maya ASCII file.
    :ivar nodes: Short name -> MaNode (the first one when a short name is not unique).
    :ivar all_nodes: Every MaNode, in file order.
    :ivar inputs: (node, attr) -> (source node, source attr).
    :ivar raw_inputs: (node, attr) -> (source plug, destination plug) as written in the file (quoted).
    :ivar outputs: node -> [(source attr, destination node, destination attr)].
    """

    def __init__(self, path):
        self.path = path
        self.nodes = {}
        self.all_nodes = []
        self.raw_inputs = {}
        self.duplicates = set()
        self.inputs = {}
        self.outputs = {}
        self.inputs_of = {}
        self.references = []
        self.requires = []
        self.fps = 24.0
        self._read()

    # -- parsing --

    def _read(self):
        with open(self.path, "rb") as handle:
            if not handle.read(64).startswith(b"//Maya ASCII"):
                raise RuntimeError("{} is not a Maya ASCII file".format(self.path))
        current = None
        keep = False
        lines = []
        with open(self.path, encoding="latin-1") as handle:
            for line in handle:
                # continuation: two tabs, or a blank line inside the data (setAttr -type "mesh")
                if line.startswith("\t\t") or not line.strip():
                    if lines:
                        lines.append(line)
                    continue
                if lines:
                    current = self._statement(" ".join(lines), current)
                    keep = current is not None and self._keeps(current)
                lines = []
                stripped = line.lstrip()
                if stripped.startswith("setAttr"):
                    if keep:
                        lines = [stripped]
                    elif current is not None and current.type == "mesh":
                        count = _VERTEX_COUNT.match(stripped)
                        if count:
                            current.attrs[".vt#size"] = [("size", [count.group(1)])]
                        elif '".io"' in stripped:
                            lines = [stripped]
                elif stripped and not stripped.startswith("//"):
                    lines = [stripped]
            if lines:
                self._statement(" ".join(lines), current)

    @staticmethod
    def _keeps(node):
        return node.type.startswith(_KEEP_PREFIXES) or node.type in _KEEP_TYPES

    def _statement(self, text, current):
        """Parse one statement; return the node the next setAttr statements apply to."""
        text = text.strip()
        if text.endswith(";"):
            text = text[:-1]
        command = text.split(None, 1)[0] if text else ""
        if command == "setAttr":
            if current is not None:
                self._set_attr(current, _TOKEN.findall(text)[1:])
            return current
        if command == "createNode":
            tokens = _TOKEN.findall(text)
            name, parent = None, None
            for index, token in enumerate(tokens):
                if token == "-n":
                    name = _unquote(tokens[index + 1])
                elif token == "-p":
                    parent = _unquote(tokens[index + 1])
            node = MaNode(tokens[1], name, parent)
            key = _short(name)
            self.all_nodes.append(node)
            if key in self.nodes:
                self.duplicates.add(key)
            else:
                self.nodes[key] = node
            return node
        if command == "connectAttr":
            tokens = [t for t in _TOKEN.findall(text)[1:] if not t.startswith("-")]
            plugs = [t for t in tokens if t.startswith('"')]
            if len(plugs) >= 2:
                source, destination = _split_plug(plugs[0]), _split_plug(plugs[1])
                self.inputs[destination] = source
                self.raw_inputs[destination] = (plugs[0], plugs[1])
                self.outputs.setdefault(source[0], []).append((source[1], destination[0], destination[1]))
                self.inputs_of.setdefault(destination[0], []).append((destination[1], source[0], source[1]))
            return current
        if command == "select":
            tokens = _TOKEN.findall(text)
            return self.nodes.get(_short(_unquote(tokens[-1])))
        if command == "file" and " -r " in " {} ".format(text):
            self.references.append(text)
        elif command == "requires":
            self.requires.append(text)
        elif command == "currentUnit":
            tokens = text.split()
            if "-t" in tokens:
                unit = tokens[tokens.index("-t") + 1]
                self.fps = float(unit[:-3]) if unit.endswith("fps") else _FPS.get(unit, 24.0)
        return current

    @staticmethod
    def _set_attr(node, tokens):
        """Store setAttr [flags] "attr" [-type "t"] values... on the node."""
        attr, data_type, values, size = None, None, [], None
        index = 0
        while index < len(tokens):
            token = tokens[index]
            if attr is None:
                if token.startswith('"'):
                    attr = _unquote(token)
                elif token in ("-k", "-l", "-cb", "-ch", "-c"):
                    index += 1
                elif token == "-s":
                    size = tokens[index + 1]
                    index += 1
            elif token == "-type" and data_type is None and not values:
                data_type = _unquote(tokens[index + 1])
                index += 1
            else:
                values.append(token)
            index += 1
        if attr is None:
            return
        if not values and data_type is None:
            if size is not None:
                node.attrs.setdefault(attr + "#size", []).append(("size", [size]))
            return
        node.attrs.setdefault(attr, []).append((data_type, values))

    # -- queries --

    def node(self, name):
        return self.nodes.get(_short(name)) if name else None

    def ls(self, node_type):
        return [n for n in self.nodes.values() if n.type == node_type]

    def source(self, node, attr):
        """(source node name, source attr) connected to node.attr, or None."""
        return self.inputs.get((node, attr))

    def sources(self, node, attr_prefix):
        """[(destination attr, source node, source attr)] of the inputs of node whose attribute starts with prefix."""
        return [entry for entry in self.inputs_of.get(node, []) if entry[0].split("[")[0] == attr_prefix]

    def destinations(self, node, attr_prefix):
        """[(source attr, destination node, destination attr)] of the outputs of node.attr_prefix(...)."""
        return [entry for entry in self.outputs.get(node, []) if entry[0].split("[")[0].split(".")[0] == attr_prefix]

    def type_of(self, name):
        node = self.node(name)
        return node.type if node else None

    def full_path(self, name):
        """'|a|b|name' of a DAG node."""
        parts = []
        node = self.node(name)
        while node is not None:
            parts.append(_short(node.name))
            node = self.node(node.parent) if node.parent else None
        return "|" + "|".join(reversed(parts))

    def children(self, name, node_type=None):
        key = _short(name)
        return [n for n in self.all_nodes if n.parent and _short(n.parent) == key and
                (node_type is None or n.type == node_type)]

    def transform_of(self, name):
        """Transform of a shape name; the name itself for a transform."""
        node = self.node(name)
        if node is not None and node.type in _SHAPE_TYPES + ("zRivetToBoneLocator",) and node.parent:
            return _short(node.parent)
        return _short(name)

    def _shape_count(self, shape):
        """Vertex count written on a mesh shape, or of the primitive generating it; None when unknown."""
        for _, values in shape.attrs.get(".vt#size", []):
            return int(values[0])
        source = self.source(_short(shape.name), "i")
        generator = self.node(source[0]) if source else None
        if generator is not None and generator.type in _PRIMITIVES:
            return _primitive_vertex_count(generator)
        return None

    def _source_shape(self, shape):
        """Mesh shape at the start of the deformer chain feeding a shape (og[k] <- ip[k].ig, groupParts og <- ig)."""
        node, attr = _short(shape.name), "i"
        for _ in range(500):
            source = self.inputs.get((node, attr))
            if source is None:
                return None
            node, output = source
            if self.type_of(node) == "mesh":
                return self.node(node)
            match = _OUTPUT_GEOMETRY.match(output)
            if match:
                attr = "ip[{}].ig".format(match.group(1))
            elif output in ("og", "outputGeometry"):
                attr = "ig"
            else:
                return None
        return None

    def vertex_count(self, mesh):
        """
        Vertex count of a mesh transform: the shape feeding the deformer chain of its visible shape (a transform can
        hold several intermediate Orig shapes), else the shape holding vertices, intermediate Orig shape first.
        """
        for shape in self.children(mesh, "mesh"):
            if ".io" in shape.attrs:
                continue
            source = self._source_shape(shape)
            count = self._shape_count(source) if source is not None else None
            if count is not None:
                return count
        counts = []
        for shape in self.children(mesh, "mesh"):
            for _, values in shape.attrs.get(".vt#size", []):
                counts.append((".io" not in shape.attrs, int(values[0])))
            source = self.source(_short(shape.name), "i")
            generator = self.node(source[0]) if source else None
            if generator is not None and generator.type in _PRIMITIVES:
                counts.append((".io" not in shape.attrs, _primitive_vertex_count(generator)))
        return sorted(counts)[0][1] if counts else None


def _primitive_int(node, short_name, default):
    entries = node.attrs.get("." + short_name)
    return int(float(entries[-1][1][0])) if entries and entries[-1][1] else default


def _primitive_vertex_count(node):
    """Vertex count of a polySphere / polyCube / polyPlane from its subdivisions."""
    if node.type == "polySphere":
        return _primitive_int(node, "sa", 20) * (_primitive_int(node, "sh", 20) - 1) + 2
    if node.type == "polyPlane":
        return (_primitive_int(node, "sw", 10) + 1) * (_primitive_int(node, "sh", 10) + 1)
    sw, sh, sd = (_primitive_int(node, name, 1) for name in ("sw", "sh", "sd"))
    return (sw + 1) * (sh + 1) * (sd + 1) - (sw - 1) * (sh - 1) * (sd - 1)


# -----------------------------------------------------------------------
# Values
# -----------------------------------------------------------------------

def _convert(token, default):
    token = _unquote(token)
    if isinstance(default, bool):
        return token in ("yes", "on", "true", "1")
    if isinstance(default, int):
        return int(float(token))
    if isinstance(default, float):
        return float(token)
    if isinstance(default, str):
        return token
    try:
        return float(token)
    except ValueError:
        return token


class _Reader(object):
    """State of one read: the parsed scene, the attribute table, the description and the notes."""

    def __init__(self, scene, table, start_frame):
        self.scene = scene
        self.table = table
        self.description = _new_description()
        self.notes = []
        self.start_frame = start_frame
        # zSolver being read (short name) and its description id; the first zSolver also takes the nodes connected to
        # no solver
        self.solver = None
        self.solver_id = None
        self.first = True

    def note(self, message):
        self.notes.append(message)

    # -- attributes --

    def spec(self, node, long_name):
        return self.table.get(node.type, {}).get(long_name)

    def short_name(self, node_type, long_name):
        spec = self.table.get(node_type, {}).get(long_name)
        return spec["short"] if spec else long_name

    def _written(self, node, long_name):
        """Last value written in the file for a scalar attribute, _MISSING when it keeps its default."""
        spec = self.spec(node, long_name)
        names = ["." + long_name] + (["." + spec["short"]] if spec else [])
        for name in names:
            entries = node.attrs.get(name)
            if entries and entries[-1][1]:
                return entries[-1][1]
        return _MISSING

    def attr_value(self, node, long_name):
        """
        Value of an attribute at the start frame: the curve driving it, else the value written, else the default.
        :return: The value, or _MISSING when the node type has no such attribute.
        """
        spec = self.spec(node, long_name)
        if spec is None:
            return _MISSING
        default = spec["default"]
        keys, factor = self.keys_of(node, spec["short"])
        if keys:
            return _convert(str(_evaluate(keys, self.start_frame) * factor), default)
        written = self._written(node, long_name)
        if written is _MISSING:
            return default
        return _convert(written[0], default)

    def read_attrs(self, node, entity_id, names, remap=None):
        """Values (and keys) of the listed attributes, in FEMSolver convention."""
        attrs = {}
        for name in names:
            value = self.attr_value(node, name)
            if value is _MISSING or value is None:
                continue
            attrs[name] = remap[name](value) if remap and name in remap else value
            self.record_keys(node, name, entity_id, remap)
            self._note_driven(node, name)
        return attrs

    def _note_driven(self, node, long_name):
        """Note an attribute driven by a node graph: its value cannot be evaluated, the value written is used."""
        short_name = self.short_name(node.type, long_name)
        source = self.scene.source(_short(node.name), short_name)
        if source is None or self.keys_of(node, short_name)[0]:
            return
        self.note("{}.{} is driven by {}.{}: not evaluated without Maya, the value written in the file is "
                  "used".format(_short(node.name), long_name, *source))

    def weights(self, node, index, mesh):
        """
        weightList[index].weights of a deformer on a mesh, unset entries at the default of the attribute.
        :return: One value per vertex, or None when the vertex count is unknown and nothing is written.
        """
        count = self.scene.vertex_count(mesh) if mesh else None
        spec = self.table.get(node.type, {}).get("weights")
        default = spec["default"] if spec and spec["default"] is not None else 1.0
        values = {}
        for attr, entries in node.attrs.items():
            match = _WEIGHTS.match(attr)
            if not match:
                continue
            lists = range(int(match.group(1)), int(match.group(2) or match.group(1)) + 1)
            if index not in lists:
                continue
            for _, tokens in entries:
                if match.group(3) is not None:
                    # dense: .wl[i].w[a:b] v v v...
                    first = int(match.group(3))
                    for offset, token in enumerate(tokens):
                        values[first + offset] = float(token)
                    continue
                # sparse: .wl[a:b].w  n i v i v... for each list of the range
                position = 0
                for list_index in lists:
                    pairs = int(tokens[position])
                    if list_index == index:
                        for k in range(pairs):
                            values[int(tokens[position + 1 + 2 * k])] = float(tokens[position + 2 + 2 * k])
                    position += 1 + 2 * pairs
        if count is None:
            if not values:
                return None
            count = max(values) + 1
            self.note("vertex count of {} unknown (construction history): map of {} sized {} from its painted "
                      "entries".format(mesh, _short(node.name), count))
        return [values.get(i, default) for i in range(count)]

    def double_array(self, node, long_name):
        written = self._written(node, long_name)
        if written is _MISSING:
            return []
        return [float(v) for v in written[1:]]

    # -- animation --

    def keys_of(self, node, short_name):
        """
        Keys of the curve driving node.short_name (through a unit conversion).
        :return: ([[time, value, in_tangent, out_tangent], ...], factor applied to the curve values).
        """
        source = self.scene.source(_short(node.name), short_name)
        factor = 1.0
        if source and self.scene.type_of(source[0]) == "unitConversion":
            conversion = self.scene.node(source[0])
            entries = conversion.attrs.get(".cf") or conversion.attrs.get(".conversionFactor")
            factor = float(entries[-1][1][0]) if entries else 1.0
            source = self.scene.source(source[0], "i")
        if not source or not (self.scene.type_of(source[0]) or "").startswith("animCurve"):
            return [], factor
        return _curve_keys(self.scene.node(source[0]), self.scene.fps), factor

    def record_keys(self, node, long_name, entity_id, remap=None, key_attr=None):
        keys, factor = self.keys_of(node, self.short_name(node.type, long_name))
        if not keys:
            return
        keys = [[k[0], k[1] * factor] + k[2:] for k in keys]
        if remap and long_name in remap:
            for key in keys:
                key[1] = remap[long_name](key[1])
        self.description["keys"][_key_name(entity_id, key_attr or long_name)] = keys

    # -- graph --

    def geo_mesh(self, geo):
        """Mesh transform of a zGeo (iNeutralMatrix <- mesh.worldMatrix, else iNeutralMesh <- shape.worldMesh)."""
        for attr in ("iNMx", "iNMh"):
            source = self.scene.source(geo, attr)
            if source:
                return self.scene.transform_of(source[0])
        return None

    def body_of(self, name):
        """Body node (zTissue / zCloth / zBone) up the iGeo chain of a Ziva node."""
        seen = set()
        while name and name not in seen:
            seen.add(name)
            node_type = self.scene.type_of(name)
            if node_type in _BODY_TYPES:
                return name
            source = self.scene.source(name, "iGo")
            name = source[0] if source else None
        return None

    def mesh_of_body(self, body):
        source = self.scene.source(body, "iGo")
        return self.geo_mesh(source[0]) if source and self.scene.type_of(source[0]) == "zGeo" else None

    def downstream(self, body):
        """Ziva nodes down the oGeo -> iGeo chain of a body, in chain order."""
        chain, queue, seen = [], [body], {body}
        while queue:
            name = queue.pop(0)
            for _, destination, attr in self.scene.destinations(name, "oGo"):
                if attr.split("[")[0] == "iGo" and destination not in seen:
                    seen.add(destination)
                    chain.append(destination)
                    queue.append(destination)
        return chain

    def deformed_shape(self, name):
        """Shape deformed by a deformer: member of its deformer set, else the shape at the end of its output."""
        for _, destination, attr in self.scene.destinations(name, "msg"):
            if self.scene.type_of(destination) == "objectSet" and attr.startswith("ub"):
                members = self.scene.sources(destination, "dsm")
                if members:
                    return members[0][1]
        queue, seen = [name], set()
        while queue:
            current = queue.pop(0)
            for _, destination, attr in self.scene.destinations(current, "og"):
                node_type = self.scene.type_of(destination)
                if node_type in _SHAPE_TYPES:
                    return destination
                if destination not in seen:
                    seen.add(destination)
                    queue.append(destination)
        return None


def _evaluate(keys, frame):
    """Value of keys [[time, value, in_tangent, out_tangent, in_angle, out_angle], ...] at a frame (Hermite)."""
    if frame is None or frame <= keys[0][0]:
        return keys[0][1]
    for k0, k1 in zip(keys, keys[1:]):
        if not k0[0] <= frame <= k1[0]:
            continue
        dt = k1[0] - k0[0]
        if dt == 0 or k0[3] == "step":
            return k0[1] if frame < k1[0] else k1[1]
        if k0[3] == "stepnext":
            return k1[1] if frame > k0[0] else k0[1]
        s = (frame - k0[0]) / dt
        m0 = math.tan(math.radians(k0[5])) * dt
        m1 = math.tan(math.radians(k1[4])) * dt
        return ((2 * s ** 3 - 3 * s ** 2 + 1) * k0[1] + (s ** 3 - 2 * s ** 2 + s) * m0 +
                (-2 * s ** 3 + 3 * s ** 2) * k1[1] + (s ** 3 - s ** 2) * m1)
    return keys[-1][1]


def _enum_entries(curve, short_name):
    """Per key values of a curve multi attribute (.kit / .kix...): index -> value."""
    values = {}
    for attr, entries in curve.attrs.items():
        match = _ELEMENT.match(attr)
        if not match or match.group(1) != short_name:
            continue
        first = int(match.group(2))
        for _, tokens in entries:
            for offset, token in enumerate(tokens):
                values[first + offset] = float(token)
    return values


def _tangent_slope(keys, index, tangent, side, fixed):
    """
    Slope (value per frame) of a key tangent, by the rule of its type:
        fixed: written vector, linear: towards the neighbour on that side, flat / step / stepnext: 0,
        spline: (next - previous) / (t next - t previous), the secant to the neighbour at an end,
        clamped: spline, 0 on an extremum, auto / plateau: clamped, 0 at the ends.
    """
    if tangent == "fixed" and fixed is not None:
        return fixed
    previous = keys[index - 1] if index > 0 else None
    following = keys[index + 1] if index + 1 < len(keys) else None
    time, value = keys[index][:2]

    def secant(a, b):
        return (b[1] - a[1]) / (b[0] - a[0]) if b[0] != a[0] else 0.0

    if tangent == "linear":
        neighbour = previous if side == "in" else following
        if neighbour is None:
            return 0.0
        return secant(neighbour, keys[index]) if neighbour is previous else secant(keys[index], neighbour)
    if tangent not in ("spline", "clamped", "auto", "plateau"):
        return 0.0
    if previous is None or following is None:
        if tangent in ("auto", "plateau"):
            return 0.0
        neighbour = previous or following
        if neighbour is None:
            return 0.0
        return secant(neighbour, keys[index]) if neighbour is previous else secant(keys[index], neighbour)
    if tangent != "spline" and (value - previous[1]) * (following[1] - value) <= 0:
        return 0.0
    return secant(previous, following)


def _curve_keys(curve, fps):
    """
    [[time, value, in_tangent, out_tangent, in_angle, out_angle], ...] of an animCurve node. The angles of a fixed
    tangent come from its vector (.kix / .kiy, x in seconds), the others from the rule of their type (_tangent_slope:
    Maya's auto / clamped overshoot limit is not reproduced).
    """
    pairs = []
    for attr, entries in curve.attrs.items():
        match = _ELEMENT.match(attr)
        if not match or match.group(1) not in (".ktv", ".keyTimeValue"):
            continue
        for _, tokens in entries:
            pairs.extend((float(tokens[i]), float(tokens[i + 1])) for i in range(0, len(tokens) - 1, 2))
    order = sorted(range(len(pairs)), key=lambda i: pairs[i][0])
    default_type = curve.attrs.get(".tan")
    default_type = int(float(default_type[-1][1][0])) if default_type else 18
    vectors = dict((name, _enum_entries(curve, name)) for name in (".kit", ".kot", ".kix", ".kiy", ".kox", ".koy"))

    def fixed(index, x_name, y_name):
        if index not in vectors[x_name] or index not in vectors[y_name] or vectors[x_name][index] == 0:
            return None
        return vectors[y_name][index] / (vectors[x_name][index] * fps)

    keys = [[pairs[i][0], pairs[i][1],
             _TANGENTS.get(int(vectors[".kit"].get(i, default_type)), "auto"),
             _TANGENTS.get(int(vectors[".kot"].get(i, default_type)), "auto"), i] for i in order]
    for index, key in enumerate(keys):
        file_index = key.pop()
        slopes = (_tangent_slope(keys, index, key[2], "in", fixed(file_index, ".kix", ".kiy")),
                  _tangent_slope(keys, index, key[3], "out", fixed(file_index, ".kox", ".koy")))
        key.extend([0.0, 0.0])
        key[4], key[5] = (math.degrees(math.atan(slope)) for slope in slopes)
    return keys


# -----------------------------------------------------------------------
# zSerializedBinaryData
# -----------------------------------------------------------------------

def _storage_bytes(node, short_name):
    entries = node.attrs.get("." + short_name)
    if not entries:
        return None
    raw = "".join(re.findall(r'"([^"]*)"', " ".join(entries[-1][1])))
    return zlib.decompress(base64.b64decode(raw))


def _storage_integers(data, count):
    """
    First integers of a Ziva storage blob: 8 bytes of header, then fields 'size byte + little endian value'
    (00 = zero, 01 xx, 02 xx xx...).
    """
    values, index = [], 8
    while len(values) < count and index < len(data):
        size = data[index]
        if size not in (0, 1, 2, 4):
            break
        values.append(int.from_bytes(data[index + 1:index + 1 + size], "little"))
        index += 1 + size
    return values


# -----------------------------------------------------------------------
# Rig parts
# -----------------------------------------------------------------------

def _solvers(scene):
    """zSolver nodes of the scene, an error when there is none."""
    solvers = scene.ls("zSolver")
    if not solvers:
        if scene.references:
            raise RuntimeError("No zSolver in {}: the rig is probably in one of its {} file references, which are not "
                               "read (read the referenced .ma; its reference edits are not applied)".format(
                                   scene.path, len(scene.references)))
        raise RuntimeError("No zSolver in {}".format(scene.path))
    return solvers


def _read_solver(reader, solver):
    """Solver entry of a zSolver in description "solvers" (the first one is also "solver"); sets reader.solver_id."""
    scene = reader.scene
    description = reader.description
    xform = scene.node(solver.parent)
    if xform is not None and xform.type != "zSolverTransform":
        xform = None
    name = _short(xform.name if xform is not None else solver.name)
    reader.solver = _short(solver.name)
    reader.solver_id = solver_id(name, [s["id"] for s in description["solvers"]])
    entry = {"id": reader.solver_id, "name": name, "attrs": {}, "transform": None}
    if not description["solvers"]:
        description["solver"] = entry
    description["solvers"].append(entry)
    entry["attrs"] = reader.read_attrs(solver, reader.solver_id, SOLVER_ATTRS)
    if xform is None:
        return
    transform_id = "solverTransform" + reader.solver_id[len("solver"):]
    transform = {"parent": scene.full_path(xform.parent) if xform.parent else None,
                 "rotateOrder": reader.attr_value(xform, "rotateOrder")}
    for channel in SOLVER_XFORM_CHANNELS:
        reader.record_keys(xform, channel, transform_id)
    for prefix, compound, default in (("t", "translate", 0.0), ("r", "rotate", 0.0), ("s", "scale", 1.0)):
        written = reader._written(xform, compound)
        vector = [float(v) for v in written[:3]] if written is not _MISSING else [default] * 3
        for axis, name in enumerate(prefix + a for a in "xyz"):
            long_name = compound + "XYZ"[axis]
            keys, factor = reader.keys_of(xform, name)
            if keys:
                vector[axis] = _evaluate(keys, reader.start_frame) * factor
            elif reader._written(xform, long_name) is not _MISSING:
                vector[axis] = float(reader._written(xform, long_name)[0])
        transform[prefix] = vector
    transform["attrs"] = reader.read_attrs(xform, transform_id, SOLVER_TRANSFORM_ATTRS)
    entry["transform"] = transform


def _read_layers(reader, body_mesh, chain):
    layers = []
    for index, name in enumerate(n for n in chain if reader.scene.type_of(n) == "zMaterial"):
        node = reader.scene.node(name)
        layer_id = "layer:{}:{}".format(body_mesh, index)
        layers.append({"id": layer_id, "attrs": reader.read_attrs(node, layer_id, MATERIAL_ATTRS),
                       "weights": reader.weights(node, 0, body_mesh) if index else None})
    return layers


def _solver_order(reader, node_type):
    """
    Nodes of a type connected to the zSolver being read (reader.solver), in the order zBuilder gives them: index of
    their input on the zSolver (iGeo[i] for the end of a body chain, iConstraints[i] for an attachment). The nodes
    connected to no zSolver go to the first one, in file order after the others.
    """
    scene = reader.scene

    def index(node):
        """(index on the solver being read, connected to some solver)"""
        name = _short(node.name)
        body = node_type in _BODY_TYPES
        chain = [name] + (reader.downstream(name) if body else [])
        inputs = ("iGo", "iGeo") if body else ("iC", "iConstraints")
        indices, connected = [], False
        for member in chain:
            for _, destination, attr in scene.outputs.get(member, []):
                if scene.type_of(destination) == "zSolver" and attr.split("[")[0] in inputs:
                    connected = True
                    if destination == reader.solver:
                        indices.append(_element_index(attr))
        return (min(indices) if indices else float("inf")), connected

    nodes = scene.ls(node_type)
    keyed = [(index(n), position, n) for position, n in enumerate(nodes)]
    kept = [(i, position, n) for (i, connected), position, n in keyed if i != float("inf") or
            (not connected and reader.first)]
    return [n for _, _, n in sorted(kept, key=lambda k: (k[0], k[1]))]


def _read_bodies(reader):
    scene = reader.scene
    description = reader.description
    for node in _solver_order(reader, "zTissue"):
        name = _short(node.name)
        mesh = reader.mesh_of_body(name)
        chain = reader.downstream(name)
        tissue_id = "tissue:" + mesh
        tet_id = "tets:" + mesh
        tet_attrs, tet_weights = {}, None
        tets = [n for n in chain if scene.type_of(n) == "zTet"]
        if tets:
            tet = scene.node(tets[0])
            tet_attrs = reader.read_attrs(tet, tet_id, TET_ATTRS)
            tet_weights = reader.weights(tet, 0, mesh)
        parent = scene.source(name, reader.short_name("zTissue", "iParentTissue"))
        parent_mesh = reader.mesh_of_body(parent[0]) if parent and scene.type_of(parent[0]) == "zTissue" else None
        description["tissues"].append({
            "id": tissue_id, "mesh": mesh, "solver": reader.solver_id, "parent_tissue": parent_mesh,
            "attrs": reader.read_attrs(node, tissue_id, TISSUE_ATTRS, _REMAP_TISSUE),
            "tets": {"id": tet_id, "attrs": tet_attrs, "weights": tet_weights},
            "layers": _read_layers(reader, mesh, chain), "fibers": [], "_node": name})
    for node in _solver_order(reader, "zCloth"):
        name = _short(node.name)
        mesh = reader.mesh_of_body(name)
        cloth_id = "cloth:" + mesh
        description["cloths"].append({
            "id": cloth_id, "mesh": mesh, "solver": reader.solver_id,
            "attrs": reader.read_attrs(node, cloth_id, CLOTH_ATTRS),
            "layers": _read_layers(reader, mesh, reader.downstream(name))})
    for node in _solver_order(reader, "zBone"):
        mesh = reader.mesh_of_body(_short(node.name))
        bone_id = bone_entry_id(description, mesh, reader.solver_id)
        description["bones"].append({"id": bone_id, "mesh": mesh, "solver": reader.solver_id,
                                     "attrs": reader.read_attrs(node, bone_id, BONE_ATTRS)})
    for node in _solver_order(reader, "zAttachment"):
        name = _short(node.name)
        meshes = []
        for attr in ("iGeo1", "iGeo2"):
            source = scene.source(name, reader.short_name("zAttachment", attr))
            meshes.append(reader.geo_mesh(source[0]) if source else None)
        attachment_id = "attachment:{}".format(len(description["attachments"]))
        attrs = reader.read_attrs(node, attachment_id, ATTACH_ATTRS, _REMAP_ATTACHMENT)
        if disable_none_attachment(attrs):
            reader.note("attachment {} has attachmentMode none: converted with envelope 0 (it does not pull)".format(name))
        description["attachments"].append({
            "id": attachment_id, "source": meshes[0], "target": meshes[1], "solver": reader.solver_id,
            "attrs": attrs, "weights": reader.weights(node, 0, meshes[0])})


def _excitation_driver(reader, fiber):
    """Plug driving the fiber excitation (not an animation curve nor a Ziva node), or None."""
    source = reader.scene.source(fiber, reader.short_name("zFiber", "excitation"))
    if source and reader.scene.type_of(source[0]) == "unitConversion":
        source = reader.scene.source(source[0], "i")
    if not source:
        return None
    node_type = reader.scene.type_of(source[0]) or ""
    if node_type.startswith(("animCurve", "z")):
        return None
    return "{}.{}".format(*source)


def _read_fibers(reader):
    """Fibers of the tissues of the zSolver being read (a fiber on no tissue noted with the first zSolver)."""
    scene = reader.scene
    tissues = dict((t["_node"], t) for t in reader.description["tissues"])
    for node in scene.ls("zFiber"):
        name = _short(node.name)
        body = reader.body_of(name)
        if body not in tissues:
            if reader.first:
                reader.note("fiber {} is not on a tissue, skipped".format(name))
            continue
        tissue = tissues[body]
        if tissue["solver"] != reader.solver_id:
            continue
        mesh = tissue["mesh"]
        position = len(tissue["fibers"])
        loa = None
        source = scene.source(name, reader.short_name("zFiber", "iLineOfActionData"))
        if source and scene.type_of(source[0]) == "zLineOfAction":
            loa_node = scene.node(source[0])
            loa_id = "loa:{}:{}".format(mesh, position)
            curves = [scene.transform_of(s[1]) for s in sorted(scene.sources(source[0], "cRv"),
                                                               key=lambda s: _element_index(s[0]))]
            loa = {"id": loa_id, "curves": curves, "attrs": reader.read_attrs(loa_node, loa_id, LOA_ATTRS)}
        fiber_id = "fiber:{}:{}".format(mesh, position)
        tissue["fibers"].append({
            "id": fiber_id, "name": name,
            "attrs": reader.read_attrs(node, fiber_id, FIBER_ATTRS),
            "end_points": reader.double_array(node, "endPoints"),
            "weights": reader.weights(node, 0, mesh) or [],
            "driver": _excitation_driver(reader, name), "line_of_action": loa})


def _element_index(attr):
    match = _ELEMENT.match(attr)
    return int(match.group(2)) if match else 0


def _body_solver(description, mesh):
    """Solver id of the tissue / cloth / first bone of a mesh in the description, None when it is no body."""
    for section in ("tissues", "cloths", "bones"):
        for body in description[section]:
            if body["mesh"] == mesh:
                return body.get("solver")
    return None


def _read_rest_shapes(reader):
    """Rest shapes of the bodies of the zSolver being read (on no body: with the first zSolver)."""
    scene = reader.scene
    for node in scene.ls("zRestShape"):
        name = _short(node.name)
        mesh = reader.mesh_of_body(reader.body_of(name)) if reader.body_of(name) else None
        body_solver = _body_solver(reader.description, mesh)
        if body_solver != reader.solver_id and (body_solver is not None or not reader.first):
            continue
        rest_id = "restShape:{}".format(mesh)
        targets, weights = [], []
        for position, (attr, source, _) in enumerate(sorted(scene.sources(name, "tgt"),
                                                             key=lambda s: _element_index(s[0]))):
            index = _element_index(attr)
            targets.append(scene.transform_of(source))
            written = node.attrs.get(".wgt[{}]".format(index))
            weights.append(float(written[-1][1][0]) if written else 1.0)
            reader.record_keys(node, "targetWeight[{}]".format(index), rest_id,
                               key_attr="targetWeight[{}]".format(position))
        painted = reader.weights(node, 0, mesh)
        reader.description["rest_shapes"].append({
            "id": rest_id, "mesh": mesh, "solver": reader.solver_id, "targets": targets, "target_weights": weights,
            "attrs": reader.read_attrs(node, rest_id, REST_SHAPE_ATTRS),
            "weights": None if painted is None or all(v == 1.0 for v in painted) else painted})


def _rivet_locator(reader, name):
    """Locator of a zRivetToBone (segments -> zRivetToBoneLocator shape), '_zRivet' renamed '_tRivet'."""
    for _, destination, _ in reader.scene.destinations(name, "seg"):
        if reader.scene.type_of(destination) != "zRivetToBoneLocator":
            continue
        xform = reader.scene.transform_of(destination)
        locator = xform[:-len("_zRivet")] + "_tRivet" if xform.endswith("_zRivet") else xform
        parent = reader.scene.node(xform).parent if reader.scene.node(xform) else None
        return {"name": locator, "parent": _short(parent) if parent else None, "t": None, "r": None, "s": None}
    return None


def _hops_to_shape(scene, name):
    """Number of nodes between a deformer and the shape it deforms, down its output geometry."""
    hops, current, seen = 0, name, set()
    while current not in seen:
        seen.add(current)
        following = [d for _, d, _ in scene.destinations(current, "og")]
        if not following:
            break
        current = following[0]
        if scene.type_of(current) in _SHAPE_TYPES:
            break
        hops += 1
    return hops


def _rivet_order(reader):
    """
    zRivetToBone nodes in the zBuilder order: curves in the order of the lines of action (fiber, then tissue order),
    the rivets of a curve from its shape up the history; then the rivets of the other curves by name (cmds.ls).
    """
    scene = reader.scene
    curves = []
    for tissue in reader.description["tissues"]:
        for fiber in tissue["fibers"]:
            for curve in (fiber["line_of_action"] or {}).get("curves", []):
                if curve not in curves:
                    curves.append(curve)
    nodes = scene.ls("zRivetToBone")

    def key(node):
        shape = reader.deformed_shape(_short(node.name))
        curve = scene.transform_of(shape) if shape else None
        rank = curves.index(curve) if curve in curves else len(curves)
        if rank == len(curves):
            return rank, 0, _short(node.name)
        return rank, _hops_to_shape(scene, _short(node.name)), ""

    return sorted(nodes, key=key)


def _rivet_solver(description, curve, bone):
    """
    Solver id of a rivet: the solver of the tissue whose fiber line of action uses the curve, else the solver of the
    first bone of its bone mesh, else the first solver.
    """
    for tissue in description["tissues"]:
        for fiber in tissue["fibers"]:
            if curve in ((fiber.get("line_of_action") or {}).get("curves") or []):
                return tissue["solver"]
    return _body_solver(description, bone) or description["solvers"][0]["id"]


def _read_rivets(reader):
    scene = reader.scene
    for node in _rivet_order(reader):
        name = _short(node.name)
        shape = reader.deformed_shape(name)
        bone = scene.source(name, reader.short_name("zRivetToBone", "rivetMesh"))
        data = _storage_bytes(node, reader.short_name("zRivetToBone", "storage"))
        cvs = _storage_integers(data, 1) if data else []
        if not bone and node.attrs.get("." + reader.short_name("zRivetToBone", "rivetMesh")):
            reader.note("rivet {} skipped: its bone mesh is no longer in the scene (only a copy is stored in the "
                        "rivet)".format(name))
            continue
        if not (shape and bone and cvs):
            reader.note("rivet {} skipped: no curve, bone or CV".format(name))
            continue
        reader.description["rivets"].append({
            "id": "rivet:{}".format(len(reader.description["rivets"])), "curve": scene.transform_of(shape),
            "cvs": cvs, "bone": scene.transform_of(bone[0]),
            "solver": _rivet_solver(reader.description, scene.transform_of(shape), scene.transform_of(bone[0])),
            "attrs": reader.read_attrs(node, "rivet:{}".format(len(reader.description["rivets"])), RIVET_ATTRS),
            "locator": _rivet_locator(reader, name)})


def _check_unsupported(reader):
    scene = reader.scene
    if scene.references:
        reader.note("{} file references: their nodes are not read".format(len(scene.references)))
    if scene.ls("zFieldAdaptor"):
        reader.note("{} zFieldAdaptor: fields are not read from a .ma".format(len(scene.ls("zFieldAdaptor"))))
    orphans = [n.name for n in scene.nodes.values() if n.type.startswith("animCurve") and
               not scene.outputs.get(_short(n.name))]
    if orphans:
        reader.note("{} animation curves connected to nothing (legacy runup?) are not read: {}".format(
            len(orphans), orphans[:5]))
    duplicated = sorted(d for d in scene.duplicates if scene.type_of(d) and
                        (scene.type_of(d).startswith("z") or scene.type_of(d) in _SHAPE_TYPES + ("transform",)))
    if duplicated:
        reader.note("{} short names are not unique, the first node is used: {}".format(len(duplicated),
                                                                                        duplicated[:10]))


# -----------------------------------------------------------------------
# Ziva nodes stripped from the file text
# -----------------------------------------------------------------------

_ZIVA_EXTRA_TYPES = ("zRivetToBoneLocator", "zCache", "zCacheTransform")
_REQUIRES_TYPE = re.compile(r'-nodeType "(\w+)"')
# top level statements naming nodes in their quoted arguments
_NODE_STATEMENTS = ("connectAttr", "disconnectAttr", "relationship", "parent")


def _ziva_types(scene, table):
    """
    Ziva node types removed by the strip: the attribute table, the extra types, the node types the scene requires from
    'ziva'; the utility types with an Oz clone are rewritten instead (see strip_ziva).
    """
    types = set(table) | set(_ZIVA_EXTRA_TYPES)
    for text in scene.requires:
        if '"ziva"' in text:
            types.update(_REQUIRES_TYPE.findall(text))
    return types - set(ZIVA_UTILITY_CLONES)


def _clone_plugs(text, cloned):
    """Statement text with the input plugs of the cloned nodes renamed ("n.iply[0]" -> "n.inputPoly[0]")."""
    for name, node_type in cloned.items():
        for ziva_attr, oz_attr in ZIVA_UTILITY_CLONES[node_type][1].items():
            text = re.sub(r'"({}\.){}([\[."])'.format(re.escape(name), ziva_attr), r'"\g<1>{}\2'.format(oz_attr), text)
    return text


def _removed_nodes(scene, ziva_types):
    """
    What deleting the Ziva rig removes, by short name: the Ziva nodes and their DAG descendants, the transforms of the
    rivet locators, the groupParts / groupId / deformer set of each Ziva deformer, the animation curves (and unit
    conversions) driving removed nodes only. Native Maya nodes upstream (tweaks, utility nodes, drivers) are kept.
    """
    removed = set(_short(n.name) for n in scene.all_nodes if n.type in ziva_types)
    for node in scene.all_nodes:
        if node.type == "zRivetToBoneLocator" and node.parent:
            xform = _short(node.parent)
            if all(_short(c.name) in removed for c in scene.children(xform)):
                removed.add(xform)
    changed = True
    while changed:
        changed = False
        for node in scene.all_nodes:
            name = _short(node.name)
            if name not in removed and node.parent and _short(node.parent) in removed:
                removed.add(name)
                changed = True
    for (node, attr), (source, _) in list(scene.inputs.items()):
        if node not in removed or not attr.startswith(("ip[", "input[")):
            continue
        source_type = scene.type_of(source)
        if (attr.endswith((".ig", ".inputGeometry")) and source_type == "groupParts") or \
                (attr.endswith((".gi", ".groupId")) and source_type == "groupId"):
            removed.add(source)
    for node in scene.all_nodes:
        users = scene.sources(_short(node.name), "ub")
        if node.type == "objectSet" and users and all(u[1] in removed for u in users):
            removed.add(_short(node.name))
    changed = True
    while changed:
        changed = False
        for node in scene.all_nodes:
            name = _short(node.name)
            outputs = scene.outputs.get(name)
            if name in removed or not outputs or not (node.type.startswith("animCurve") or
                                                       node.type == "unitConversion"):
                continue
            if all(destination in removed for _, destination, _ in outputs):
                removed.add(name)
                changed = True
    clash = sorted(removed & scene.duplicates)
    if clash:
        raise RuntimeError("names of nodes to strip are not unique, cannot strip the text: {}".format(clash[:10]))
    return removed


def _upstream_plug(scene, removed, node, attr):
    """
    Plug feeding the output of a removed deformer through the removed chain (og[k] <- ip[k].ig, groupParts og <- ig).
    :return: The source plug as written in the file, None when the chain does not come from a kept node.
    """
    raw = None
    while node in removed:
        match = _OUTPUT_GEOMETRY.match(attr)
        if match:
            key = (node, "ip[{}].ig".format(match.group(1)))
        elif scene.type_of(node) == "groupParts" and attr in ("og", "outputGeometry"):
            key = (node, "ig")
        else:
            return None
        if key not in scene.inputs:
            return None
        raw = scene.raw_inputs[key][0]
        node, attr = scene.inputs[key]
    return raw


def _names_removed(text, removed):
    for token in _TOKEN.findall(text):
        if token.startswith('"') and _split_plug(token)[0] in removed:
            return True
    return False


def strip_ziva(path, out_path, table=None):
    """
    Write a copy of a Maya ASCII file without its Ziva rig, as deleting the Ziva nodes would leave it: the Ziva nodes
    (and what goes with them, see _removed_nodes) are dropped, each geometry output of a Ziva deformer is reconnected
    to the plug feeding the Ziva chain (e.g. tweak.og[0] -> meshShape.inMesh), the 'requires ziva' statement is dropped.
    The riveted curves go back to their bind shape (Maya would do the same on a delete). The Ziva utility nodes with an
    Oz clone (ZIVA_UTILITY_CLONES, e.g. zPolyCombine) become the clone, same name, same connections, without their
    stored values (the clone computes its output). Nothing else is rewritten.
    :return: Dict with the counts of removed nodes by type, of rewired connections, of cloned nodes by type, and the
             Ziva utility nodes without a clone (ZIVA_UTILITY_OTHERS), removed with the rig.
    """
    scene = MaScene(path)
    removed = _removed_nodes(scene, _ziva_types(scene, table or load_attr_table()))
    cloned = dict((_short(n.name), n.type) for n in scene.all_nodes
                  if n.type in ZIVA_UTILITY_CLONES and _short(n.name) not in removed)
    clash = sorted(set(cloned) & scene.duplicates)
    if clash:
        raise RuntimeError("names of Ziva nodes to convert are not unique, cannot rewrite the text: {}".format(clash))
    others = sorted(_short(n.name) for n in scene.all_nodes if n.type in ZIVA_UTILITY_OTHERS)
    rewired = []
    for (node, attr), (source, source_attr) in scene.inputs.items():
        if source in removed and node not in removed:
            plug = _upstream_plug(scene, removed, source, source_attr)
            if plug:
                rewired.append("connectAttr {} {};\n".format(plug, scene.raw_inputs[(node, attr)][1]))
    rewired_count = len(rewired)
    created = iter(scene.all_nodes)
    skip_block = False

    def write(statement, out):
        nonlocal skip_block
        first = statement[0]
        if first.startswith("\t"):
            if not skip_block:
                out.writelines(statement)
            return
        command = first.split(None, 1)[0] if first.strip() else ""
        text = "".join(statement)
        if command == "createNode":
            node = next(created)
            name = _short(node.name)
            skip_block = name in removed
            if name in cloned:
                # the clone, without the stored values of the Ziva node (uid, input sizes, stored output mesh)
                out.write(text.replace("createNode " + node.type, "createNode " + ZIVA_UTILITY_CLONES[node.type][0], 1))
                skip_block = True
                return
        elif command == "select":
            skip_block = _names_removed(text, removed)
        else:
            skip_block = False
            if command == "requires" and '"ziva"' in text:
                return
            if command in _NODE_STATEMENTS and _names_removed(text, removed):
                return
            if command in _NODE_STATEMENTS and cloned:
                renamed = _clone_plugs(text, cloned)
                if renamed != text:
                    out.write(renamed)
                    return
            if first.startswith("// End of"):
                out.writelines(rewired)
                rewired[:] = []
        if not skip_block:
            out.writelines(statement)

    with open(path, encoding="latin-1", newline="") as source, \
            open(out_path, "w", encoding="latin-1", newline="") as out:
        statement = []
        for line in source:
            if (line.startswith("\t\t") or not line.strip()) and statement:
                statement.append(line)
                continue
            if statement:
                write(statement, out)
            statement = [line]
        if statement:
            write(statement, out)
        out.writelines(rewired)
    counts = {}
    for name in removed:
        node_type = scene.type_of(name)
        counts[node_type] = counts.get(node_type, 0) + 1
    cloned_counts = {}
    for node_type in cloned.values():
        cloned_counts[node_type] = cloned_counts.get(node_type, 0) + 1
    return {"removed": counts, "rewired": rewired_count, "cloned": cloned_counts, "utility_removed": others}


# -----------------------------------------------------------------------
# Entry points
# -----------------------------------------------------------------------

def load_attr_table(path=ATTR_TABLE_PATH):
    with open(path) as handle:
        return json.load(handle)


def read_ma(path, with_fibers=True, start_frame=None, table=None):
    """
    Read the Ziva rig of a Maya ASCII file, without Maya.
    :param with_fibers: False to skip the fibers, lines of action and rivets.
    :param start_frame: Frame of the attribute values, the zSolverTransform startFrame when None.
    :return: (description as ziva.read_scene() returns it, notes on what was not read).
    """
    scene = MaScene(path)
    reader = _Reader(scene, table or load_attr_table(), start_frame)
    _check_unsupported(reader)
    starts = []
    # zSolver by zSolver, each one at its start frame; each node goes to the zSolver it is connected to
    for index, solver in enumerate(_solvers(scene)):
        reader.first = index == 0
        xform = scene.node(solver.parent)
        if start_frame is None and xform is not None and xform.type == "zSolverTransform":
            reader.start_frame = reader.attr_value(xform, "startFrame")
        starts.append(reader.start_frame)
        _read_solver(reader, solver)
        _read_bodies(reader)
        if with_fibers:
            _read_fibers(reader)
        _read_rest_shapes(reader)
    # the rivets once every solver is read (zBuilder order: lines of action of every tissue), at the first start frame
    reader.start_frame, reader.first = starts[0], True
    if with_fibers:
        _read_rivets(reader)
    for tissue in reader.description["tissues"]:
        tissue.pop("_node")
    return reader.description, reader.notes


def main(argv):
    if len(argv) == 3 and argv[0] == "--strip":
        start = time.time()
        summary = strip_ziva(argv[1], argv[2])
        print("[ZivaMaReader] stripped {} nodes {}, {} connections rewired, cloned {} in {:.1f} s".format(
            sum(summary["removed"].values()), summary["removed"], summary["rewired"], summary["cloned"],
            time.time() - start))
        if summary["utility_removed"]:
            print("[ZivaMaReader] Ziva utility nodes without an Oz clone, removed: {}".format(summary["utility_removed"]))
        return 0
    if len(argv) != 2:
        print(__doc__)
        return 1
    start = time.time()
    description, notes = read_ma(argv[0])
    for note in notes:
        print("[ZivaMaReader] " + note)
    with open(argv[1], "w") as handle:
        json.dump(description, handle, indent=1, sort_keys=True)
    print("[ZivaMaReader] {} tissues, {} bones, {} attachments, {} rivets in {:.1f} s".format(
        len(description["tissues"]), len(description["bones"]), len(description["attachments"]),
        len(description["rivets"]), time.time() - start))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
