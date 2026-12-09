"""
paste_onto.py - Paste the copied rig of one or several tissues onto another body (tissue or fat), whatever the names.
A target mesh that is no body yet gets a tissue first (the attributes, base material and tets of the copied tissue).

Maps are carried to the target surfaces (a combined body, fat or -parts: each of its sources, the maps are cut by
source as the rig stores them). A target surface of the same topology as a source (same polygons, same vertex order)
takes its maps by vertex index, wherever it is; the others are reprojected: "world" takes the closest point of the
source surface, "aligned" (one source only) first fits the source bounding box on the target one. With several
sources every target vertex belongs to its closest source, which paints it.
Several sources are merged by properties (attributes, keys, ramps)::

    material layers   equal properties: one layer, paints added (clamped to 0-1); different: one layer each;
    base materials    equal: the target base material; different: the first one, the others as layers painted on
                      the region of their tissue;
    attachments       same other object and equal properties: one attachment, maps added; different: kept split;
    fibers            one fiber per source fiber, weighted on the region of its tissue (end points are not merged);
    tissue / tets     the attributes of the first source (warned when the sources differ), tets refinement maps
                      joined by region.

Existing nodes of the target are updated, not created again: a pasted layer / fiber / attachment (same other object)
whose properties equal an existing one of the target is written on it (maps replaced); the others are added.
"""
import json

from ._maya import cmds

from . import interpolate
from . import scene
from .builder import Builder
from oz.rig.parameters import Map
from .readers import fem as fem_reader
from oz.rig.report import Report

PARTS = ("tissue", "base_material", "layers", "fibers", "tets", "attachments")
DEFAULT_PARTS = ("layers", "fibers", "tets", "attachments")


def _rounded(value):
    if isinstance(value, float):
        return round(value, 6)
    if isinstance(value, dict):
        return dict((k, _rounded(v)) for k, v in value.items())
    if isinstance(value, (list, tuple)):
        return [_rounded(v) for v in value]
    return value


def signature(node):
    """Properties of a rig node compared by the merge (attributes, keys, ramps)."""
    return json.dumps(_rounded([node.attrs, node.keys, node.ramps]), sort_keys=True, default=str)


def body_of(mesh):
    """
    Source meshes of the body a mesh belongs to, in tPart order: [mesh] for a tissue, [inner, outer] for a fat,
    the parts of a `-tissue -parts` body. The mesh can be the sim mesh, a source or an inner model. [] otherwise.
    """
    parts = scene.part_meshes(mesh)
    if parts:
        mesh = parts[0]
    long_mesh = scene.long_name(mesh)
    # an inner model (docs/theory/fat.rst, "The inner as a modeling step"): the simulated inner it feeds
    shape = scene.visible_shape(mesh)
    for orig in scene.destinations(shape + ".outMesh", node_type="mesh") if shape else []:
        if cmds.getAttr(orig + ".intermediateObject"):
            long_mesh = scene.long_name(scene.transform_of(orig))
            break
    for item in fem_reader.scan():
        if item.type == "tTissue" and scene.long_name(item.refs["mesh"]) == long_mesh:
            return list(item.refs.get("parts") or [item.refs["mesh"]])
    return []


def _other_body(mesh):
    """Body type (tBone, tCloth) a mesh already is, None when it is none of them."""
    long_mesh = scene.long_name(mesh)
    for item in fem_reader.scan():
        if item.type in ("tBone", "tCloth") and scene.long_name(item.refs.get("mesh")) == long_mesh:
            return item.type
    return None


def _solver_of(mesh):
    """tSolverTransform of the body of a mesh, None when the mesh is no body (or is not in the scene)."""
    if not cmds.objExists(mesh) or not body_of(mesh):
        return None
    return (cmds.femQuery(mesh, type="tSolverTransform") or [None])[0]


def _slot(node):
    """What a pasted node can update on the target: added layers, fibers, attachments to the same other object."""
    if node.TYPE == "tMaterial":
        return ("tMaterial",) if node.data.get("layer") else None
    if node.TYPE == "tFiber":
        return ("tFiber",)
    if node.TYPE == "tAttachment":
        return ("tAttachment", scene.long_name(node.refs.get("source")), scene.long_name(node.refs.get("target")))
    return None


def _match_existing(nodes, inner, report):
    """
    Pair the pasted layers / fibers / attachments with the existing nodes of the target of equal properties (updated:
    same layer / fiber index, same attachment occurrence); the others get the next free indices (created).
    """
    existing = Builder()
    existing.retrieve_from_scene(meshes=[inner], categories=["materials", "fibers", "attachments"], store_points=False,
                                 report=Report(verbose=False))
    occurrences = dict((scene.long_name(f.node), f.key[-1]) for f in fem_reader.scan() if f.type == "tAttachment")
    pool = [e for e in existing.nodes if _slot(e) and (e.TYPE != "tMaterial" or scene.long_name(e.refs.get("mesh"))
                                                       == scene.long_name(inner))]
    # layer 0 is the base material, also on a body the paste creates (fem -tissue adds it)
    next_layer = max(1, sum(1 for e in existing.nodes if e.TYPE == "tMaterial"
                            and scene.long_name(e.refs.get("mesh")) == scene.long_name(inner)))
    next_fiber = sum(1 for e in existing.nodes if e.TYPE == "tFiber")
    used = []
    for node in nodes:
        slot = _slot(node)
        if slot is None:
            continue
        match = next((e for e in pool if e not in used and _slot(e) == slot and signature(e) == signature(node)), None)
        if match is not None:
            used.append(match)
        if node.TYPE == "tMaterial":
            if match is not None:
                node.data["layer"] = match.data["layer"]
            else:
                node.data["layer"] = next_layer
                next_layer += 1
            node.id = "layer:{}:{}".format(inner, node.data["layer"])
        elif node.TYPE == "tFiber":
            if match is not None:
                node.data["index"] = match.data["index"]
            else:
                node.data["index"] = next_fiber
                next_fiber += 1
        elif match is not None:
            # BuildContext.occurrence_key: the existing attachment is the one updated
            node.scene_occurrence = occurrences.get(scene.long_name(match.name))
        if match is not None:
            report.note("paste onto: {} updates {} (equal properties)".format(node.label(), match.name))


def _clamped_sum(maps):
    return [min(1.0, max(0.0, sum(values))) for values in zip(*maps)]


class _Projector(object):
    """Correspondences of every source mesh on the target surfaces, and the closest source of each target vertex."""

    def __init__(self, meshes, sources, surfaces, placement):
        self.meshes = meshes
        self.sources = list(sources)
        self.targets = dict((s, scene.mesh_data(s, "simulated")) for s in surfaces)
        self._corr = {}
        self.owner = {}
        # (source, surface) pairs of the same topology: maps copied by vertex order, the others by closest point
        self.by_index = set()
        for surface, target in self.targets.items():
            for source in self.sources:
                stored = meshes[source]
                if interpolate.same_topology(stored, target):
                    self._corr[(source, surface)] = interpolate.IndexCorrespondence(len(target["points"]))
                    self.by_index.add((source, surface))
                    continue
                transform = interpolate.align_transform(stored["bbox"], target["bbox"]) if placement == "aligned" \
                    else interpolate.identity_transform
                self._corr[(source, surface)] = interpolate.Correspondence(stored, target["points"], transform)
            distances = [self._corr[(s, surface)].distances for s in self.sources]
            self.owner[surface] = [min(range(len(self.sources)), key=lambda i: d[i]) for d in zip(*distances)]

    def owned(self, source, surface):
        index = self.sources.index(source)
        return [1.0 if o == index else 0.0 for o in self.owner[surface]]

    def project(self, source, surface, map_, masked=True):
        """Values of a source map on a target surface, 0 outside the region of the source when masked."""
        values = map_.values if map_.values is not None else [map_.default] * len(self.meshes[source]["points"])
        projected = self._corr[(source, surface)].apply(values, binary=map_.binary)
        if not masked:
            return projected
        return [v * m for v, m in zip(projected, self.owned(source, surface))]


def _copy_on(node, surfaces):
    """Copy of a source body node moved on the target body (no maps, no stored scene specifics)."""
    copied = node.copy()
    copied.refs = {"mesh": surfaces[0]}
    if len(surfaces) > 1:
        copied.refs["parts"] = list(surfaces)
    copied.maps = {}
    return copied


def _set_maps(node, name, per_surface, default=1.0, binary=False, mesh_role="mesh", prefix=""):
    """Map of a pasted node over the target surfaces, cut by source as the rig stores it (Builder: split_map)."""
    for k, values in enumerate(per_surface):
        node.maps[name if k == 0 else "{}_part{}".format(name, k)] = Map(
            role=mesh_role if k == 0 else "{}part_{}".format(prefix, k), values=values, default=default, binary=binary)


def _warn_different(nodes, what, report):
    if len(set(signature(n) for n in nodes)) > 1:
        report.warn("paste onto: the {} of {} differ, the first one is pasted".format(
            what, [n.refs.get("mesh") for n in nodes]))


def _layer_maps(node, entries, projector, surfaces):
    """Layer maps on the target: the paints of the merged entries added, on each surface of the body."""
    per_surface = []
    for surface in surfaces:
        maps = []
        for source, member in entries:
            weights = member.maps.get("weights")
            maps.append(projector.project(source, surface, weights) if weights is not None
                        else projector.owned(source, surface))
        per_surface.append(_clamped_sum(maps))
    _set_maps(node, "weights", per_surface)


def _pick(builder, sources, parts, report):
    """Source nodes by kind: {tissues, tets, bases, layers, fibers, attachments}, lists of (source mesh, node)."""
    picked = dict((k, []) for k in ("tissues", "tets", "bases", "layers", "fibers", "attachments"))
    kinds = {"tTissue": "tissues", "tTets": "tets", "tFiber": "fibers"}
    for node in builder.nodes:
        mesh = node.refs.get("mesh")
        if node.TYPE == "tAttachment":
            if "attachments" in parts:
                picked["attachments"].append((None, node))
        elif node.TYPE == "tMaterial" and mesh in sources:
            picked["layers" if node.data.get("layer") else "bases"].append((mesh, node))
        elif node.TYPE in kinds and mesh in sources:
            picked[kinds[node.TYPE]].append((mesh, node))
        elif node.CATEGORY in ("sets", "drivers"):
            # collision sets, overrides and probes name bodies of the copied rig: they are not carried to another body
            report.note("{} is not pasted onto another body".format(node.label()))
        elif node.TYPE not in ("tLineOfAction", "tTissue", "tBone", "tCloth"):
            # bodies and lines of action are handled with their owners
            report.skip(node.label(), "not pasted onto another body")
    return picked


def _attachment_nodes(picked, sources, projector, surfaces, report):
    """Attachments of the sources moved on the target: same other object + equal properties merged."""
    groups = {}
    order = []
    for _, node in picked:
        source, target = node.refs.get("source"), node.refs.get("target")
        if source in sources and target in sources:
            report.skip(node.label(), "between two copied tissues: it would attach the target to itself")
            continue
        role = "source" if source in sources else "target"
        tissue, other = (source, target) if role == "source" else (target, source)
        if scene.long_name(other) in [scene.long_name(m) for m in surfaces]:
            report.skip(node.label(), "{} is the paste target itself".format(other))
            continue
        key = (role, other, signature(node))
        if key not in groups:
            groups[key] = []
            order.append(key)
        groups[key].append((tissue, node))
    nodes = []
    for key in order:
        role, other, _ = key
        entries = groups[key]
        merged = entries[0][1].copy()
        inner = surfaces[0]
        merged.refs = {"source": inner, "target": other} if role == "source" else {"source": other, "target": inner}
        weights = [(t, n.maps.get("weights")) for t, n in entries]
        if role == "source":
            # the map is on the copied tissue: reprojected, each tissue on its region, on each surface of the body
            per_surface = [_clamped_sum([projector.project(t, surface, m) if m is not None
                                         else projector.owned(t, surface) for t, m in weights])
                           for surface in surfaces]
            values = per_surface[0]
            if len(surfaces) > 1:
                merged.refs["source_parts"] = list(surfaces)
        else:
            # the map is on the other object: same mesh, the paints added (an unpainted one is 1 everywhere)
            painted = [m.values for _, m in weights if m is not None and m.values is not None]
            values = _clamped_sum(painted) if len(painted) == len(weights) else None
        merged.maps = {}
        if values and role == "source":
            _set_maps(merged, "weights", per_surface, mesh_role="source", prefix="source_")
        elif values:
            merged.maps = {"weights": Map(role="source", values=values, default=1.0)}
        if len(entries) > 1:
            report.note("paste onto: {} attachments to {} merged (equal properties)".format(len(entries), other))
        nodes.append(merged)
    return nodes


def paste_onto(builder, targets, parts=None, placement="world", report=None):
    """
    Paste the rig of the tissues of a builder (the clipboard) onto target bodies.
    :param builder: Builder holding the rig of one or several tissues (commands.copy).
    :param targets: Target meshes (tissue mesh, fat inner or outer, sim mesh of a combined body, or a mesh that is no
        body yet: a tissue is created on it).
    :param parts: PARTS pasted, DEFAULT_PARTS when None.
    :param placement: "world" or "aligned" (one source only).
    :return: Report.
    """
    report = report or Report()
    parts = set(parts or DEFAULT_PARTS)
    sources = [n.refs["mesh"] for n in builder.nodes if n.TYPE == "tTissue" and not n.refs.get("parts")]
    if not sources:
        raise RuntimeError("The clipboard holds no tissue (a fat or a -parts tissue cannot be the source)")
    missing = [s for s in sources if not (builder.meshes.get(s) or {}).get("points")]
    if missing:
        raise RuntimeError("The clipboard stores no geometry for {}".format(missing))
    if placement == "aligned" and len(sources) > 1:
        report.warn("paste onto: aligned placement needs one source tissue, world placement used")
        placement = "world"
    all_parts = parts
    picked = _pick(builder, set(sources), parts, report)
    for target in targets or []:
        surfaces = body_of(target)
        parts = all_parts
        if not surfaces:
            body = _other_body(target)
            if body or not cmds.listRelatives(target, shapes=True, type="mesh", noIntermediate=True):
                report.skip("paste onto {}".format(target), "already a {}".format(body) if body else "not a mesh")
                continue
            # a mesh without body: the copied tissue creates one on it (its attributes, base material and tets)
            surfaces = [target]
            parts = all_parts | {"tissue", "base_material", "tets"}
        inner = surfaces[0]
        if scene.long_name(inner) in set(scene.long_name(s) for s in sources):
            report.skip("paste onto {}".format(target), "a copied tissue itself")
            continue
        projector = _Projector(builder.meshes, sources, surfaces, placement)
        for source in sources:
            for surface in surfaces:
                report.note("paste onto {}: maps of {} {}".format(surface, source, "by vertex order (same topology)"
                            if (source, surface) in projector.by_index else "by closest point ({})".format(placement)))
        nodes = []
        if "tissue" in parts and picked["tissues"]:
            _warn_different([n for _, n in picked["tissues"]], "tissue attributes", report)
            nodes.append(_copy_on(picked["tissues"][0][1], surfaces))
        if "tets" in parts and picked["tets"]:
            _warn_different([n for _, n in picked["tets"]], "tets settings", report)
            tets = _copy_on(picked["tets"][0][1], surfaces)
            for key in ("user_tet_mesh", "regions", "region_centroids"):
                tets.data.pop(key, None)
            _set_maps(tets, "weights", [[sum(v) for v in zip(*[
                projector.project(s, surface, n.maps["weights"]) if n.maps.get("weights") is not None
                else projector.owned(s, surface) for s, n in picked["tets"]])] for surface in surfaces])
            nodes.append(tets)
        # material layers: (source, node) entries grouped by properties
        entries = list(picked["layers"]) if "layers" in parts else []
        if "base_material" in parts and picked["bases"]:
            bases = picked["bases"]
            first = signature(bases[0][1])
            nodes.append(_copy_on(bases[0][1], surfaces))
            # a different base material becomes a layer over the region of its tissue
            entries.extend((s, n) for s, n in bases if signature(n) != first)
        groups, order = {}, []
        for source, node in entries:
            key = signature(node)
            if key not in groups:
                groups[key] = []
                order.append(key)
            groups[key].append((source, node))
        for key in order:
            # layer index given by _match_existing
            layer = _copy_on(groups[key][0][1], surfaces)
            _layer_maps(layer, groups[key], projector, surfaces)
            if len(groups[key]) > 1:
                report.note("paste onto: {} layers merged (equal properties): {}".format(
                    len(groups[key]), [s for s, _ in groups[key]]))
            nodes.append(layer)
        fibers = set()
        if "fibers" in parts:
            for source, node in picked["fibers"]:
                # fiber index given by _match_existing
                fiber = _copy_on(node, surfaces)
                for name, map_ in node.maps.items():
                    _set_maps(fiber, name, [projector.project(source, surface, map_, masked=name == "weights")
                                            for surface in surfaces], default=map_.default, binary=map_.binary)
                fibers.add(node.id)
                nodes.append(fiber)
            nodes.extend(n.copy() for n in builder.nodes if n.TYPE == "tLineOfAction" and n.data.get("owner") in fibers)
        nodes.extend(_attachment_nodes(picked["attachments"], set(sources), projector, surfaces, report))
        if not nodes:
            report.warn("paste onto {}: nothing to paste".format(target))
            continue
        _match_existing(nodes, inner, report)
        sub = Builder()
        sub.meta = dict(builder.meta)
        sub.nodes = nodes
        # the target geometry itself: the maps above are already on its vertices
        sub.meshes = dict(projector.targets)
        for node in nodes:
            if node.TYPE == "tAttachment":
                for ref in node.refs.values():
                    if isinstance(ref, str) and ref in builder.meshes and ref not in sub.meshes:
                        sub.meshes[ref] = builder.meshes[ref]
        # the nodes go in the solver of the target body; a created body goes in the solver of the copied tissues
        solver = _solver_of(inner) or next((s for s in (_solver_of(m) for m in sources) if s), None)
        for node in nodes:
            node.refs.pop("solver", None)
        sub.build(append_counted=True, solver=solver, report=report)
        report.note("pasted {} onto {} ({})".format(sources, " / ".join(surfaces), placement))
    return report
