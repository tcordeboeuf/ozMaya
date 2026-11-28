"""
base.py - Base class of the rig nodes, the node registry and the read / build contexts.

A rig node is plain data::

    id      stable identifier given at retrieve time (never renamed),
    name    scene node name at retrieve time (informative, renamed with the meshes for the solver),
    refs    {role: scene name or [names]}: meshes, curves, bones, fields... renamed by a NameMapper; refs["solver"]
            is the id of the solver rig node the node belongs to (a rig id, never renamed nor resolved in the scene),
    attrs   {attribute: value}, keys {attribute: key list}, ramps {ramp: entries},
    maps    {name: Map}, data {...} type specific (layer index, CV indices, target weights...),
    parts   {part: {"attrs", "keys", "ramps"}}: secondary scene nodes (solver shape, tSolverDraw, Maya field).

Each node type knows how to be read from the scene (following the FemBuilder wiring), created with the `fem`
command, updated on an existing node, and how it is paired with the scene (structural key, never by node name).
"""
from .._maya import cmds
from .._maya import om

from .. import interpolate
from oz.rig import naming
from .. import scene
from oz.rig.parameters import Map
from oz.rig.report import Report
from oz.rig.model import base as _model
from oz.rig.model.base import ASPECTS, BODY_TYPES, CATEGORIES, CATEGORY_FLAGS, REGISTRY, SOLVER_REF, _deep_copy, node_class, register  # noqa: F401 (also read from this module)


class RigNode(_model.RigNode):
    # -------------------------------------------------------------------
    # Pairing
    # -------------------------------------------------------------------

    def scene_key(self, ctx):
        """Key of the scene node this rig node maps to (existing node index), with resolved long names."""
        return self.key_parts(ctx.long_name)

    # -------------------------------------------------------------------
    # Build
    # -------------------------------------------------------------------

    def build(self, ctx):
        """
        Find the scene node of this rig node, or create it (unless update only), then write its values.
        :return: The scene node, None when the node was not built (reported).
        """
        for role in self.required_refs():
            names = self.refs.get(role)
            for name in (names if isinstance(names, (list, tuple)) else [names]):
                if not ctx.scene_name(name):
                    ctx.report.skip(self.label(), "{} {} is not in the scene".format(role, name))
                    return None
        key = ctx.occurrence_key(self)
        node = ctx.existing.get(key) or self.find(ctx)
        created = False
        if node is None:
            if ctx.update_only:
                ctx.report.skip(self.label(), "no such node in the scene (update only)")
                return None
            other = ctx.body_type(self.refs.get("mesh")) if self.TYPE in BODY_TYPES else None
            if other and not (self.TYPE == "tBone" and other == "tBone"):
                # one body per mesh (a bone of another solver aside): the rig nodes referring to this mesh are built on
                # the scene body
                ctx.report.skip(self.label(), "{} is already a {} in the scene".format(self.refs["mesh"], other))
                return None
            node = self.create(ctx)
            if not node:
                return None
            created = True
            if self.TYPE in BODY_TYPES:
                scene.restore_oz_id(node, self.data.get("oz_id"))
            ctx.existing[key] = node
            ctx.report.created_node(self.label(), node)
        else:
            ctx.report.updated_node(self.label(), node)
        ctx.built[self.id] = node
        self.apply(node, ctx, created)
        return node

    def find(self, ctx):
        """Scene node created implicitly by another command (embedder...), None by default."""
        return None

    def create(self, ctx):
        """Create the scene node (subclasses), return its name or None (reported)."""
        ctx.report.skip(self.label(), "this node type cannot be created")
        return None

    def apply(self, node, ctx, created):
        """Write attributes, keys, ramps and maps on the scene node."""
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps)
        if self.refs.get("parts"):
            ctx.write_part_maps(node, self)
            return
        for name, map_ in self.maps.items():
            ctx.write_map(node, self, name, map_)

    def post_build(self, ctx):
        """Second pass once every node is built (subtissue links...)."""


# -----------------------------------------------------------------------
# Read context
# -----------------------------------------------------------------------

class ReadContext(object):
    """State of a retrieve: the report, the vertex counts read on the rest shapes."""

    def __init__(self, report=None):
        self.report = report or Report()
        self._counts = {}

    def vertex_count(self, mesh):
        """Vertex count read on the rest shape (a count on the visible mesh of a simulated body evaluates it)."""
        if mesh not in self._counts:
            shape = scene.rest_shape_of(mesh, "simulated")
            self._counts[mesh] = om.MFnMesh(scene.dag_path(shape)).numVertices
        return self._counts[mesh]

    def read_attrs(self, rig_node, node, listed=(), skip=(), driven_ok=()):
        curves = {}
        attrs, keys = scene.read_attrs(node, listed, skip, driven_ok, report=self.report, curves=curves)
        rig_node.attrs.update(attrs)
        rig_node.keys.update(keys)
        if curves:
            rig_node.data.setdefault("curves", {}).update(curves)
        ramps = scene.read_ramps(node)
        if ramps:
            rig_node.ramps.update(ramps)

    def read_part(self, node, listed=(), skip=(), own=True):
        curves = {}
        attrs, keys = scene.read_attrs(node, listed, skip, own=own, report=self.report, curves=curves)
        part = {"attrs": attrs}
        if keys:
            part["keys"] = keys
        if curves:
            part["curves"] = curves
        ramps = scene.read_ramps(node)
        if ramps:
            part["ramps"] = ramps
        return part

    def read_map(self, node, mesh, role="mesh", index=0, default=1.0):
        return Map(role=role, values=scene.read_weights(node, self.vertex_count(mesh), index, default),
                   default=default, index=index)

    def read_part_maps(self, rig_node, node, refs, name="weights", default=1.0):
        """
        Map of a deformer of a body, into rig_node.maps. On a combined body (fat, -parts: refs "parts") the deformer
        holds one map over the sim mesh: it is stored cut by source (role "mesh" for the first source, "part_k" named
        <name>_part<k> for the others) so that transfer, mirror and paste work source by source.
        """
        parts = refs.get("parts")
        if not parts:
            rig_node.maps[name] = self.read_map(node, refs["mesh"], default=default)
            return
        values = scene.read_weights(node, sum(self.vertex_count(p) for p in parts), 0, default)
        self.split_map(rig_node, parts, values, name, default)

    def split_map(self, rig_node, parts, values, name, default, binary=False, mesh_role="mesh", prefix=""):
        """
        Values over the sim mesh of a combined body, cut by source into rig_node.maps (the sources go in
        rig_node.refs[prefix + "parts"]): <name> on the first source (role mesh_role), <name>_part<k> on the others
        (role <prefix>part_<k>). None when nothing is painted: one unpainted map.
        """
        rig_node.refs[prefix + "parts"] = list(parts)
        if values is None:
            rig_node.maps[name] = Map(role=mesh_role, values=None, default=default, binary=binary)
            return
        start = 0
        for k, part in enumerate(parts):
            count = self.vertex_count(part)
            rig_node.maps[name if k == 0 else "{}_part{}".format(name, k)] = Map(
                role=mesh_role if k == 0 else "{}part_{}".format(prefix, k), values=values[start:start + count],
                default=default, binary=binary)
            start += count


# -----------------------------------------------------------------------
# Build context
# -----------------------------------------------------------------------

class BuildContext(object):
    """
    State of a build: options, name resolution, existing node index, built nodes, target geometry and map transfer.

    :param builder: Builder being built (meshes: stored source geometry).
    :param existing: {scene key: scene node} of the rig nodes already in the scene.
    :param resolved: {rig name: scene name or None}.
    :param aspects: Aspects written (attributes, keys, maps).
    :param update_only: Never create a node, only write on the existing ones.
    :param interpolate: "auto" (interpolate when the topology differs), False (identical topology required).
    :param align: Align the source mesh bounding box on the target before interpolating.
    :param mirror_axis: Axis of a mirror ("x"...): every map goes through the mirror correspondence.
    :param center_mirror: (axis, rig mesh names, rig node ids) of a paste with substitution: the maps of
        these nodes on these central meshes go through the mirror correspondence, the other maps are pasted as is.
    :param append_counted: The counted nodes (attachments, rest shapes) never pair with the scene ones: always created.
    :param keep_drivers: Reconnect the external plugs driving a fiber excitation.
    :param backend: Backend of a created solver.
    """

    def __init__(self, builder, existing, resolved, report, aspects=ASPECTS, update_only=False, interpolate="auto",
                 align=True, mirror_axis=None, center_mirror=None, append_counted=False, keep_drivers=False,
                 backend="sofa"):
        self.builder = builder
        self.existing = existing
        self.resolved = resolved
        self.report = report
        self.time_scale = 1.0   # factor on the key times (rig time unit -> scene time unit)
        self.aspects = set(aspects)
        self.update_only = update_only
        self.interpolate = interpolate
        self.align = align
        self.mirror_axis = mirror_axis
        self.center_mirror = center_mirror
        self.append_counted = append_counted
        # rig names of meshes whose target has the stored vertex order (mirrored fat retopo): maps copied by index
        self.index_meshes = set()
        self.keep_drivers = keep_drivers
        self.backend = backend
        self.built = {}
        self.solver = None
        self.solvers = []   # every solver that received nodes during the build, in order
        self.solver_names = {}   # {solver rig id: solver name after the mapper}, the solver nodes left out included
        self.solver_option = None   # solver given to the build (build(solver=...))
        self.suspended = None
        self._targets = {}
        self._correspondences = {}
        self._occurrences = {}
        self.rest_targets = {}
        self.lines_of_action = {}   # (rig name, curves) -> scene tLineOfAction, shared by several fibers

    # names ------------------------------------------------------------

    def scene_name(self, name):
        """Scene name a rig name resolved to (None when unresolved)."""
        if not name:
            return None
        if name in self.resolved:
            return self.resolved[name]
        found, _ = scene.resolve_name(name, None, self.report)
        self.resolved[name] = found
        return found

    def body_type(self, name):
        """Body type (tTissue, tCloth, tBone) a rig mesh name is in the scene or in this build, None when none."""
        long_mesh = self.long_name(name)
        for node_type in BODY_TYPES:
            if long_mesh and self.body_node(node_type, long_mesh, any_solver=True):
                return node_type
        return None

    def body_node(self, node_type, long_mesh, any_solver=False):
        """
        Scene node of a body given by its type and long mesh name, None when there is none. A bone is the one of the
        current solver (a mesh can be a bone of several solvers), of any solver with any_solver.
        """
        if node_type != "tBone":
            return self.existing.get((node_type, long_mesh))
        if not any_solver:
            return self.existing.get((node_type, long_mesh, scene.long_name(self.solver) if self.solver else None))
        for key, node in self.existing.items():
            if key[0] == node_type and key[1] == long_mesh:
                return node
        return None

    def long_name(self, name):
        found = self.scene_name(name)
        if not found:
            return None
        node, dot, attr = found.partition(".")
        return (scene.long_name(node) or node) + dot + attr

    def occurrence_key(self, rig_node):
        """Scene key of a node, with its occurrence among the nodes of the same key (attachments, rest shapes...)."""
        key = rig_node.scene_key(self)
        if not getattr(rig_node, "COUNTED", False):
            return key
        forced = getattr(rig_node, "scene_occurrence", None)
        if forced is not None:
            # paired with a given scene occurrence (paste onto: the existing node of equal properties)
            return key + (forced,)
        if key not in self._occurrences and self.append_counted:
            # after the scene occurrences: a new node
            count = 0
            while key + (count,) in self.existing:
                count += 1
            self._occurrences[key] = count
        count = self._occurrences.get(key, 0)
        self._occurrences[key] = count + 1
        return key + (count,)

    # values -----------------------------------------------------------

    def write_attrs(self, node, attrs, keys=None, ramps=None, skip=()):
        keys = keys or {}
        if "attributes" in self.aspects:
            for attr, value in attrs.items():
                if attr in skip or (attr in keys and "keys" in self.aspects):
                    continue
                plug = "{}.{}".format(node, attr)
                if cmds.objExists(plug) and cmds.keyframe(plug, query=True, keyframeCount=True):
                    if "keys" not in self.aspects:
                        continue
                    cmds.cutKey(plug, clear=True)
                scene.set_value(node, attr, value, self.report)
            if ramps:
                scene.set_ramps(node, ramps, self.report)
        if "keys" in self.aspects:
            for attr, entries in keys.items():
                if attr in skip:
                    continue
                self.write_keys(node, attr, entries)

    def write_keys(self, node, attr, entries):
        plug = "{}.{}".format(node, attr)
        if not cmds.objExists(plug):
            self.report.warn("{}: no such attribute, keys not written".format(plug))
            return
        source = scene.sources(plug)
        if source and not cmds.keyframe(plug, query=True, keyframeCount=True):
            self.report.warn("{} is driven by {}: keys not written".format(plug, source[0]))
            return
        scene.set_keys(node, attr, entries, self.time_scale)

    def write_part(self, node, part, skip=()):
        self.write_attrs(node, part.get("attrs", {}), part.get("keys"), part.get("ramps"), skip)

    # geometry ---------------------------------------------------------

    def target_mesh(self, scene_name):
        """Geometry of a target mesh (rest shape, world space, with points), cached."""
        if scene_name not in self._targets:
            self._targets[scene_name] = scene.mesh_data(scene_name, "simulated") if scene_name else None
        return self._targets[scene_name]

    def vertex_count(self, scene_name):
        target = self.target_mesh(scene_name)
        return target["vertices"] if target else 0

    def same_topology(self, rig_name):
        """True when the stored geometry of a mesh has the topology of its target (vertex count when unknown)."""
        target = self.target_mesh(self.scene_name(rig_name))
        source = self.builder.meshes.get(rig_name)
        if not target or not source:
            return bool(target)
        if "topology" in source:
            return source["topology"] == target["topology"]
        return source.get("vertices") == target["vertices"]

    def correspondence(self, rig_name, scene_name, mirror_axis=None):
        """Correspondence from the stored mesh of a rig name to its target mesh (mirror, or aligned / identity)."""
        mirror_axis = mirror_axis or self.mirror_axis
        key = (rig_name, scene_name, mirror_axis)
        if key not in self._correspondences:
            source = self.builder.meshes.get(rig_name)
            target = self.target_mesh(scene_name)
            if mirror_axis:
                transform = interpolate.mirror_transform(mirror_axis)
            elif self.align:
                transform = interpolate.align_transform(source["bbox"], target["bbox"])
            else:
                transform = interpolate.identity_transform
            self._correspondences[key] = interpolate.Correspondence(source, target["points"], transform)
        return self._correspondences[key]

    def same_vertices(self, rig_name, scene_name, mirror_axis):
        """True when the mirrored stored mesh falls on its target vertex for vertex (maps copied by index, exactly)."""
        key = ("index", rig_name, scene_name, mirror_axis)
        if key not in self._correspondences:
            source = self.builder.meshes.get(rig_name)
            target = self.target_mesh(scene_name)
            self._correspondences[key] = interpolate.index_correspondence(
                source["points"], target["points"], interpolate.mirror_transform(mirror_axis))
        return self._correspondences[key]

    def can_interpolate(self, rig_name):
        source = self.builder.meshes.get(rig_name)
        return bool(source and source.get("points") and source.get("counts"))

    def map_mirror_axis(self, rig_node, mesh):
        """Mirror axis of the maps of a node on a mesh: the mirror build, or a central mesh of a paste with
        substitution, None otherwise."""
        if self.mirror_axis:
            return self.mirror_axis
        if self.center_mirror:
            axis, meshes, ids = self.center_mirror
            if rig_node.id in ids and mesh in meshes:
                return axis
        return None

    def map_values(self, rig_node, name, map_):
        """
        Values of a map for its target mesh: as stored on the same topology, interpolated otherwise (and always in a
        mirror). None when the map cannot be written (reported).
        """
        if map_.values is None:
            return None
        label = "{} map {}".format(rig_node.label(), name)
        mesh = rig_node.role_mesh(map_.role)
        target_name = self.scene_name(mesh)
        target = self.target_mesh(target_name)
        if not target:
            self.report.skip(label, "mesh {} is not in the scene".format(mesh))
            return None
        mirror_axis = self.map_mirror_axis(rig_node, mesh)
        if mesh in self.index_meshes and len(map_.values) == target["vertices"]:
            return map_.values
        if not mirror_axis and len(map_.values) == target["vertices"] and self.same_topology(mesh):
            return map_.values
        if not mirror_axis and not self.interpolate:
            self.report.skip(label, "{} has another topology ({} vertices, {} values) and interpolation is "
                                    "off".format(target_name, target["vertices"], len(map_.values)))
            return None
        if not self.can_interpolate(mesh):
            self.report.skip(label, "{} has another topology and the rig stores no geometry to interpolate "
                                    "from".format(target_name))
            return None
        if mirror_axis and self.same_vertices(mesh, target_name, mirror_axis):
            return list(map_.values)
        values = self.correspondence(mesh, target_name, mirror_axis).apply(map_.values, binary=map_.binary)
        if not self.mirror_axis:
            what = "mirrored across {} (central mesh)".format(mirror_axis.upper()) if mirror_axis else                 "interpolated from {} to {} vertices".format(len(map_.values), len(values))
            self.report.remap(label, what)
        return values

    def write_map(self, node, rig_node, name, map_):
        if "maps" not in self.aspects:
            return
        if map_.values is None:
            # unpainted: every vertex at default. An existing node painted otherwise is reset (a new node, or one already
            # at default, is left untouched: the base tMaterial weights are locked)
            count = self.vertex_count(self.scene_name(rig_node.role_mesh(map_.role)))
            current = scene.read_weights(node, count, map_.index, map_.default) if count else None
            if current is not None and any(v != map_.default for v in current):
                scene.write_weights(node, [map_.default] * count, map_.index)
            return
        values = self.map_values(rig_node, name, map_)
        if values is not None:
            scene.write_weights(node, values, map_.index)

    def part_values(self, rig_node, name="weights", prefix=""):
        """
        Values of a map of a body over its target mesh (map_values), None when there are none. On a combined body the
        maps of the sources are put on the target sources and joined in tPart order: the one map of the sim mesh.
        """
        parts = rig_node.refs.get(prefix + "parts") or []
        if len(parts) < 2:
            map_ = rig_node.maps.get(name)
            return self.map_values(rig_node, name, map_) if map_ is not None and map_.values is not None else None
        mesh = self.scene_name(parts[0])
        target_parts = scene.part_meshes(mesh) if mesh else []
        if len(target_parts) < 2:
            self.report.skip("{} map {}".format(rig_node.label(), name),
                             "{} is not a combined body in the scene (fem -fat / -tissue -parts)".format(parts[0]))
            return None
        pieces = []
        for k, target in enumerate(target_parts):
            map_ = rig_node.maps.get(name if k == 0 else "{}_part{}".format(name, k))
            values = self.map_values(rig_node, name, map_) if map_ is not None and map_.values is not None else None
            pieces.append((values, self.vertex_count(target), map_.default if map_ is not None else 1.0))
        if all(values is None for values, _, _ in pieces):
            return None
        joined = []
        for values, count, default in pieces:
            joined.extend(values if values is not None else [default] * count)
        return joined

    def write_part_maps(self, node, rig_node, name="weights", prefix="", index=0):
        """Map of a deformer of a body (read_part_maps): written on the weights of the node, joined over the sources of
        a combined body."""
        if "maps" not in self.aspects:
            return
        values = self.part_values(rig_node, name, prefix)
        if values is not None:
            scene.write_weights(node, values, index)

    # solver -----------------------------------------------------------

    def solver_for(self, rig_node):
        """
        Scene solver of a rig node from its solver id: the solver node of the rig (built, or paired with the scene by
        name when left out of the build), else the solver given to the build, else the only scene solver of the same
        name without namespace. None when the node has no solver id or none of these exists (the default solver).
        """
        return self.solver_for_id(rig_node.refs.get(SOLVER_REF))

    def solver_for_id(self, solver_id, fallback=True):
        """
        Scene solver of a solver rig id (solver_for rules). fallback False: never the solver given to the build (a link
        joins two solvers, one fallback solver would give it the same solver twice).
        """
        if not solver_id:
            return None
        if self.built.get(solver_id):
            return self.built[solver_id]
        name = self.solver_names.get(solver_id)
        if name and self.existing.get(("tSolverTransform", name)):
            return self.existing[("tSolverTransform", name)]
        if self.solver_option and fallback:
            return self.solver_option
        leaf = solver_id.partition(":")[2]
        matches = [s for s in cmds.ls(type="tSolverTransform") or [] if naming.leaf(s) == leaf]
        return matches[0] if len(matches) == 1 else None

    def set_solver(self, xform):
        """Make a solver the target of the next `fem` commands, disabled until the end of the build."""
        self.solver = xform
        if xform not in self.solvers:
            self.solvers.append(xform)
        scene.run_fem('-defaultSolver "{}"'.format(xform))
        if self.suspended is not None:
            self.suspended.add(xform)
