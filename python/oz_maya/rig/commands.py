"""
commands.py - High level rig commands (no UI): the FEM menu, the CLI and the scripts only call these. ::

    save(path, ...)                 rig of the scene (FEM or Ziva, or a filtered part) -> JSON
    load(path, ...)                 JSON -> rig in the scene (create what is missing, update the rest)
    retrieve_from_file(path)        JSON -> Builder (nothing built), retrieve_from_scene(...) scene -> Builder
    build(builder, ...)             Builder -> rig in the scene, bones=False... choose what is built
    update(path, ...)               JSON -> values written on the existing nodes only
    rebuild(solver)                 read, remove and build again the rig of a solver
    transfer(path, ...)             load on another creature: renamed (namespace, prefix, regex...), maps interpolated
    mirror(rule, axis, ...)         rig of one side -> other side (geometric symmetry of the maps and CVs, sets, overrides, probes)
    mirror_set(set, rule, axis)     collision set -> mirrored set with its overrides and probes (rules rewritten)
    mirror_probe(probe, rule, axis) damping probe -> mirrored probe on the mirrored bone
    set_center_bodies(set, rule)    members of a set matched by the center regex (not duplicated by a mirror)
    copy() / cut() / paste()        in memory clipboard of the rig of the selected meshes
    remove(meshes) / remove_solver(solver) / remove_all()
    merge_solvers(solvers, into)    move the rigs of several solvers into one
    rename_nodes(solvers)           FEM nodes named after their meshes (<mesh>_tTissue...)
    clean_scene()                   delete the FEM nodes connected to no solver
    convert_ziva(in_place)          Ziva rig of the scene -> FEM rig
    convert_ziva_utilities()        Ziva utility nodes of the scene -> their Oz clone (zPolyCombine -> tPolyCombine)
    convert_ziva_ma(path)           Ziva .ma file -> FEM rig, without the Ziva plugin (rig read from the file text)
    rebuild_from_zbuilder(path)     .zBuilder file -> FEM rig

Every command returns a Report (report.as_dict() for a plain dict) or (Builder, Report).
"""
import os
import re
import tempfile

from ._maya import cmds
from ._maya import om

from . import interpolate
from . import mirror_sets
from . import scene
from .builder import Builder, load_plugin, selected_meshes
from oz.rig.naming import NameMapper, SideRule, leaf
from . import paste_onto as paste_onto_module
from .nodes import links as link_nodes
from .nodes.base import ReadContext
from .readers import fem as fem_reader
from oz.rig.report import Report

_LOG_PREFIX = "[FemRig]"
# not copied / pasted / mirrored: one per solver
_SOLVER_CATEGORIES = ("solver", "embedders")
_COPY_CATEGORIES = tuple(c for c in ("maya_deformers", "bones", "fats", "tissues", "tets", "cloths", "materials", "attachments",
                                     "fibers", "rest_shapes", "rivets", "fields", "drivers", "sets"))

_clipboard = {"builder": None}


def _log(message):
    om.MGlobal.displayInfo("{} {}".format(_LOG_PREFIX, message))


def _builder(source, report):
    """Builder of a path, a Builder (used as is) or None (the rig of the scene)."""
    if isinstance(source, Builder):
        return source
    builder = Builder()
    if source is None:
        builder.retrieve_from_scene(report=report)
    else:
        builder.read(source, report)
    return builder


def _source_kind(source):
    if source != "auto":
        return source
    has_ziva = "zSolver" in (cmds.allNodeTypes() or []) and bool(cmds.ls(type="zSolver"))
    has_fem = bool(cmds.ls(type="tSolverTransform"))
    if has_ziva and has_fem:
        raise RuntimeError("The scene holds both a Ziva and a FEM rig: give source='ziva' or source='fem'")
    # no rig at all: FEM reading (Maya deformers of the given meshes only)
    return "ziva" if has_ziva else "fem"


# -----------------------------------------------------------------------
# Save / load
# -----------------------------------------------------------------------

def save(path, solvers=None, meshes=None, selection=False, categories=None, invert=False, store_points=True,
         source="auto", zbuilder_file=None):
    """
    Write the rig of the open scene to a JSON file.
    :param solvers: tSolverTransform names, every solver when None.
    :param meshes: Only what touches these meshes (with the Maya deformers of these meshes).
    :param selection: Only what touches the selected meshes / FEM nodes.
    :param categories: Categories / aspects saved (nodes.base.CATEGORIES, ASPECTS), everything when None.
    :param invert: Save what the filters reject.
    :param store_points: Store the rest geometry of meshes and curves (maps, missing geometry created); False: signature only.
    :param source: "fem", "ziva" or "auto" (the rig type of the scene).
    :param zbuilder_file: Read this .zBuilder file instead of the scene (Ziva).
    :return: (Builder, Report).
    """
    report = Report()
    builder = Builder()
    if selection:
        meshes = (meshes or []) + selected_meshes()
    if zbuilder_file or _source_kind(source) == "ziva":
        builder.retrieve_from_ziva(zbuilder_file=zbuilder_file, meshes=meshes, categories=categories, invert=invert,
                                   store_points=store_points, report=report)
    else:
        builder.retrieve_from_scene(solvers=solvers, meshes=meshes, categories=categories, invert=invert,
                                    store_points=store_points, report=report)
    builder.write(path)
    _log("saved {}: {}".format(path, builder.stats()))
    return builder, report


def load(path, categories=None, meshes=None, mapper=None, namespace=None, interpolate="auto", align=True,
         update_only=False, keep_drivers=False, backend="sofa", solver=None, invert=False, report=None,
         types=None, names=None, name_regex=None, migrate_collision_sets=True, **flags):
    """
    Build a rig file (or a Builder) in the open scene: what is missing is created, what exists is updated.

    :param categories: Categories / aspects built, everything when None.
    :param meshes: Only the nodes touching these meshes.
    :param types: Only these Maya node types.
    :param names: Only these node names or ids.
    :param name_regex: Only the nodes whose name or id matches.
    :param mapper: NameMapper of the names (namespace, prefix, regex...).
    :param namespace: Shortcut for NameMapper(namespace=...).
    :param interpolate: "auto" interpolates the maps on another topology, False requires the same topology.
    :param align: Align the stored mesh bounding box on the target one before interpolating.
    :param update_only: Never create, only write values on the existing nodes.
    :param keep_drivers: Reconnect the external fiber excitation drivers.
    :param backend: Backend of a created solver.
    :param solver: Solver receiving the nodes when the file holds no solver.
    :param migrate_collision_sets: Integer collisionSets of the rig -> collision sets (Builder.build).
    :param flags: Category flags of Builder.build, all True by default (bones=False: the attachments to the bones go
        on the body their mesh is in the scene).
    :return: Report.
    """
    report = report or Report()
    builder = _builder(path, report)
    if mapper is None and namespace is not None:
        mapper = NameMapper(namespace=namespace)
    builder.build(mapper=mapper, update_only=update_only, interpolate=interpolate, align=align,
                  keep_drivers=keep_drivers, backend=backend, solver=solver, categories=categories, report=report,
                  types=types, names=names, name_regex=name_regex, meshes=meshes, invert=invert,
                  migrate_collision_sets=migrate_collision_sets, **flags)
    _log("loaded: {}".format(report.summary()))
    return report


def retrieve_from_file(path, report=None):
    """Rig JSON file -> Builder, nothing built (then build(builder, bones=False...))."""
    builder = Builder()
    builder.retrieve_from_file(path, report)
    return builder


def retrieve_from_scene(solvers=None, meshes=None, selection=False, categories=None, invert=False, store_points=True,
                        report=None):
    """Rig of the open scene -> Builder (Builder.retrieve_from_scene)."""
    builder = Builder()
    builder.retrieve_from_scene(solvers=solvers, meshes=meshes, selection=selection, categories=categories,
                                invert=invert, store_points=store_points, report=report)
    return builder


def build(builder, **options):
    """Build a Builder in the open scene, options of Builder.build (filters: bones=False..., categories, types,
    names, name_regex, meshes, invert). :return: Report."""
    report = builder.build(**options)
    _log("built: {}".format(report.summary()))
    return report


def update(path, categories=None, meshes=None, mapper=None, interpolate="auto", align=True):
    """Write the values of a rig file (or Builder) on the existing nodes only (nothing is created)."""
    return load(path, categories=categories, meshes=meshes, mapper=mapper, interpolate=interpolate, align=align,
                update_only=True)


def rebuild(solver=None):
    """Read the rig of a solver, remove it, build it again (refresh after a geometry change)."""
    report = Report()
    solver = solver or (cmds.ls(type="tSolverTransform") or [None])[0]
    if not solver:
        raise RuntimeError("No tSolverTransform in the scene")
    builder = Builder()
    builder.retrieve_from_scene(solvers=[solver], report=report)
    remove_solver(solver, report)
    builder.build(report=report)
    return report


def transfer(path, namespace=None, prefix="", suffix="", regex=None, table=None, categories=None, meshes=None,
             interpolate="auto", align=True, solver=None, keep_drivers=False):
    """
    Load a rig on another creature: names renamed, the target geometry is the rest (never the stored one), maps
    interpolated where the topology differs, rivets bound where the CVs are on the target.
    :param regex: [(pattern, replacement)] applied on each path element.
    :param table: {old name: new name}.
    :return: Report.
    """
    mapper = NameMapper(namespace=namespace, prefix=prefix, suffix=suffix, regex=regex, table=table)
    return load(path, categories=categories, meshes=meshes, mapper=mapper, interpolate=interpolate, align=align,
                solver=solver, keep_drivers=keep_drivers)


# -----------------------------------------------------------------------
# Mirror
# -----------------------------------------------------------------------

def _mirror_rivet_cvs(node, source_curve, target_curve, axis, report):
    """
    CV indices of a mirrored rivet: the target CV closest to the mirror of each source CV when that pairs every CV
    (target curve already about symmetric, maybe drawn the other way), else the same indices (target curve not placed
    yet, same CV count). The mirror of the source rivet position (CV as seen, handle included) goes in data
    "placement": the build puts the target CVs there, so the mirrored line of action is placed (scene only, never
    stored).
    """
    source = scene.curve_rest_points(source_curve) if cmds.objExists(source_curve) else None
    target = scene.curve_rest_points(target_curve) if cmds.objExists(target_curve) else None
    if not source or not target:
        return
    mirror = interpolate.mirror_transform(axis)
    seen = scene.curve_world_points(source_curve)
    node.data["placement"] = [mirror(seen[i]) for i in node.data["cvs"] if i < len(source)]
    nearest = [interpolate.nearest_point_index(mirror(p), target) for p in source]
    if len(source) == len(target) and len(set(nearest)) != len(nearest):
        return
    cvs = [nearest[i] for i in node.data["cvs"] if i < len(source)]
    if cvs != node.data["cvs"]:
        report.remap("{} CVs".format(node.label()), "{} {} -> {} {} (symmetry)".format(
            source_curve, node.data["cvs"], target_curve, cvs))
        node.data["cvs"] = cvs


_DELETED_CATEGORIES = {"tAttachment": "attachments", "tFiber": "fibers", "tRestShape": "rest_shapes",
                       "tMaterial": "materials"}


def _delete_target_side(builder, rule, report, scope=None, categories=None):
    """
    After a mirror: delete the attachments, fibers (and lines of action), rest shapes and added material layers of
    the target side meshes that the mirror did not update (extra nodes, without source side counterpart).

    :param scope: Long names of the source meshes the mirror was filtered on: only a target node whose mirror touches
        one of them is deleted (None: the whole rig was mirrored).
    :param categories: Categories mirrored: the nodes of the other categories are kept.
    """
    kept = set(scene.long_name(n) for n in (getattr(builder, "last_built", None) or {}).values() if cmds.objExists(n))
    swap = rule.mapper(swap=True)
    targets = set()
    for node in builder.nodes:
        targets.update(scene.long_name(m) for m in node.meshes() if m and cmds.objExists(m))
    doomed = []
    for found in fem_reader.scan():
        meshes = [m for m in found.refs.values() if isinstance(m, str)]
        if found.type in ("tAttachment", "tFiber", "tRestShape") or \
                (found.type == "tMaterial" and found.info.get("layer")):
            if scene.long_name(found.node) in kept:
                continue
            if categories and _DELETED_CATEGORIES[found.type] not in categories:
                continue
            # the refs the selection filter looks at (not fat_outer: a fat layer belongs to the inner)
            primary = [found.refs.get(r) for r in ("mesh", "source", "target") if isinstance(found.refs.get(r), str)]
            if scope is not None and not any(cmds.objExists(swap(m)) and scene.long_name(swap(m)) in scope
                                             for m in primary if m):
                continue
            if any(rule.side(m) == "target" and scene.long_name(m) in targets for m in meshes if m):
                doomed.append(found.node)
                if found.type == "tFiber":
                    doomed.extend(scene.sources(found.node + ".iLineOfActionData", node_type="tLineOfAction"))
    # a line of action shared with a kept fiber stays
    doomed = [n for n in doomed if cmds.objExists(n) and (cmds.nodeType(n) != "tLineOfAction" or all(
        d in doomed for d in cmds.listConnections([n + ".oLineOfActionData", n + ".oExcitation"],
                                                  source=False, destination=True) or []))]
    if doomed:
        for node in doomed:
            _delete_chain_node(node)
        _prune_solver_inputs()
        report.note("mirror: deleted {} target side node(s): {}".format(len(doomed), doomed))


def _delete_chain_node(node):
    """
    Delete a FEM node, reconnecting the payload chain around it first (upstream iGeo -> every consumer of oGeo, as
    fem -remove does for a tRestShape): a material layer or a fiber deleted alone would cut its body from the solver.
    """
    if not cmds.objExists(node):
        return
    if cmds.nodeType(node) == "tRestShape":
        scene.run_fem("-remove {}".format(scene.quote([node])))
        return
    if cmds.objExists(node + ".iGeo") and cmds.objExists(node + ".oGeo"):
        upstream = cmds.listConnections(node + ".iGeo", source=True, destination=False, plugs=True) or []
        consumers = cmds.listConnections(node + ".oGeo", source=False, destination=True, plugs=True) or []
        if upstream:
            for plug in consumers:
                cmds.connectAttr(upstream[0], plug, force=True)
    cmds.delete(node)


def mirror(source=None, rule=None, axis="x", replace=True, meshes=None, selection=False, categories=None):
    """
    Mirror the rig of one side onto the other: names by side rule, maps and components by geometric symmetry on the
    target meshes (closest mirrored point, not by index), central nodes not duplicated.

    :param source: Builder or file, the rig of the scene when None.
    :param rule: SideRule (default "_L$" -> "_R"; its center regex names the central meshes, whose maps are mirrored
        in space on the same mesh).
    :param axis: Mirror axis "x", "y" or "z" (plane through the world origin).
    :param replace: The existing target side nodes are updated; also delete the target side attachments / fibers /
        rest shapes / added layers left without source side counterpart.
    :param meshes: Only the source side nodes touching these meshes.
    :param selection: Use the selection as the meshes filter.
    :return: Report.
    """
    report = Report()
    rule = rule or SideRule()
    if selection:
        # read before the rig: retrieving the scene changes the Maya selection
        meshes = (meshes or []) + selected_meshes()
        # an empty filter means the whole rig: a selection without mesh must not mirror everything
        if not meshes:
            report.warn("mirror: select the meshes to mirror (or their FEM nodes): nothing mirrored")
            return report
    builder = _builder(source, report)
    picked, set_nodes = [], []
    for node in builder.items(meshes=meshes, categories=categories or _COPY_CATEGORIES):
        sides = set(rule.side(m) for m in node.meshes() if m)
        if node.CATEGORY in ("sets", "drivers"):
            # mirrored apart (mirror_sets): the names cited by their rules need the scene
            set_nodes.append(node)
            continue
        if node.TYPE == "tLineOfAction":
            continue
        if "none" in sides and "source" in sides:
            report.warn("mirror: {} touches {} matched by no side nor by the center regex {} (mirrored as central)"
                        .format(node.label(), [m for m in node.meshes() if m and rule.side(m) == "none"],
                                rule.center.pattern))
        if node.CATEGORY == "maya_deformers":
            report.skip(node.label(), "the Maya deformers are not mirrored")
        elif "source" in sides and "target" not in sides:
            picked.append(node)
    ids = set(n.id for n in picked)
    picked.extend(n for n in builder.nodes if n.TYPE == "tLineOfAction" and n.data.get("owner") in ids)
    set_nodes = [n for n in set_nodes if _set_node_side(n, rule) == "source"]
    if not picked and not set_nodes:
        if meshes and all(rule.side(m) == "target" for m in meshes):
            report.warn("mirror: the selection is on the target side of the rule {} -> {}: swap Search and Replace "
                        "(option box) to mirror it the other way".format(rule.source.pattern, rule.replacement))
        else:
            report.warn("mirror: no source side node (rule {} -> {})".format(rule.source.pattern, rule.replacement))
        return report
    sub = Builder()
    sub.meta = dict(builder.meta)
    sub.nodes = [n.copy() for n in picked]
    if picked:
        # the source side geometry is renamed to the target side names: the target side one is not kept
        sub.meshes = dict((k, v) for k, v in builder.meshes.items() if rule.side(k) != "target")
        source_curves = dict((n.id, n.refs.get("curve")) for n in sub.nodes if n.TYPE == "tRivetToBone")
        # swap: a source side node referencing a target side mesh (fat projected across the middle) gets its mirror
        sub.rename(rule.mapper(swap=True))
        for node in sub.nodes:
            if node.TYPE == "tRivetToBone":
                _mirror_rivet_cvs(node, source_curves[node.id], node.refs["curve"], axis, report)
                node.drop_exact_placement()
        sub.build(mirror_axis=axis, report=report)
        if replace:
            scope = set(scene.long_name(m) for m in meshes if cmds.objExists(m)) if meshes else None
            _delete_target_side(sub, rule, report, scope=scope, categories=categories)
    if set_nodes:
        _mirror_set_nodes(set_nodes, builder, source is None, rule, axis, report)
    _log("mirrored {} node(s): {}".format(len(sub.nodes) + len(set_nodes), report.summary()))
    return report


def _set_node_side(node, rule):
    """Side of a set / override / probe rig node: "source" when it belongs to the source side of the rule."""
    if node.TYPE == "tSet":
        return mirror_sets.members_side(rule, node.meshes(), node.name)
    if node.TYPE == "tDampingProbe":
        bone_side = rule.side(node.refs["bone"]) if node.refs.get("bone") else "center"
        if bone_side in ("source", "target"):
            return bone_side
        return rule.side(node.name) if rule.side(node.name) in ("source", "target") else "source"
    return "source" if rule.side(node.name) == "source" else None


def _mirror_set_nodes(nodes, builder, from_scene, rule, axis, report):
    """
    The sets, overrides and probes picked by mirror(). From the scene (source None): each set through mirror_set (its overrides
    and probes with it), then the source side probes no set cites through mirror_probe. From a file or a Builder: copies
    renamed by the side rule and built (a name without side token cannot be renamed on both sides without the scene: the node
    is shared, a probe is not mirrored).
    """
    sets = [n for n in nodes if n.TYPE == "tSet"]
    if from_scene:
        done = set()
        for node in sets:
            if not cmds.objExists(node.name):
                continue
            result = mirror_sets.mirror_set(node.name, rule, axis, False, report)
            for own, _ in (getattr(result, "result", None) or {}).get("probes", []):
                done.add(own)
        for node in nodes:
            if node.TYPE == "tDampingProbe" and cmds.objExists(node.name) and node.name not in done:
                mirror_sets.mirror_probe(node.name, rule, axis, report)
        return
    swap = rule.mapper(swap=True)
    mirror = interpolate.mirror_transform(axis)
    cited = set()
    for node in sets:
        cited.update(node.cited("overrideRule") + node.cited("dampingRule"))
    sub = Builder()
    sub.meta = dict(builder.meta)
    for node in nodes:
        if node.TYPE == "tAttributeOverride" and node.name not in cited:
            continue
        copy = node.copy()
        copy.rename(swap)
        if node.TYPE == "tSet" and copy.name == node.name:
            # the copy would be matched by name to the source set: its rules and members rewritten with the target side
            report.warn("mirror: set {} has no side token, not mirrored (mirror from the scene to rename both sides)".format(node.name))
            continue
        if node.TYPE == "tDampingProbe":
            if copy.name == node.name:
                report.warn("mirror: probe {} has no side token, not mirrored (mirror from the scene to rename both sides)".format(node.name))
                continue
            copy.data["position"] = mirror(node.data["position"])
            copy.drop_exact_placement()
        sub.nodes.append(copy)
    sub.build(report=report)


def mirror_probe(probe, rule=None, axis="x"):
    """
    Mirror a damping probe: the target bone is found by the side rule (a middle bone stays), the bound point is mirrored across
    the axis plane and the probe is rebound to the closest point of the bone (`fem -probeBind`), settings and response ramp
    copied. The mirror takes the mirrored name; a probe name without side token is renamed on both sides ("probe" ->
    "probe_L" + "probe_R"), the dampingRule citing it are updated. An existing probe of the mirror name is updated.
    One undo chunk.

    :param probe: The probe transform (or its tDampingProbe shape).
    :param rule: SideRule (default "_L$" -> "_R").
    :param axis: "x", "y" or "z" (plane through the world origin).
    :return: Report; report.result = {"probe": source name, "mirror": mirror name}.
    """
    return mirror_sets.mirror_probe(probe, rule, axis)


def mirror_set(set_node, rule=None, axis="x", share_overrides=False):
    """
    Mirror a collision set (not the master) with the overrides and probes its rules cite: a mirrored set (child of the mirrored
    parent set when it exists, else of the same parent) holding the members renamed by the rule (middle bodies not duplicated: they stay
    in the source set only, a body is in one set only), the overrides duplicated (share_overrides: the same override nodes on both sides, one weight for both) and the
    probes mirrored (mirror_probe), the three rules rewritten with the mirrored names. A name without side token is renamed on
    both sides (the source node takes the source suffix, every rule citing it is updated). The existing nodes of the target side
    are updated (members, entries and rules replaced), not duplicated. One undo chunk.

    :param set_node: The tSet.
    :param rule: SideRule (default "_L$" -> "_R"; its center regex names the middle bodies).
    :param axis: "x", "y" or "z".
    :param share_overrides: Keep the same override nodes on both sides.
    :return: Report; report.result = {"set", "mirror", "overrides": [(source, mirror)], "probes": [(source, mirror)],
        "center_bodies"}.
    """
    return mirror_sets.mirror_set(set_node, rule, axis, share_overrides)


def set_center_bodies(set_node, rule=None):
    """
    Member meshes of a set matched by the center regex of the rule: the middle bodies that mirror_set does not duplicate (the
    mirrored set takes them as they are). Meant for the warning shown before a mirror.

    :return: List of mesh names (as the set members are named), [] when there are none.
    """
    return mirror_sets.center_bodies(set_node, rule)


# -----------------------------------------------------------------------
# Copy / cut / paste
# -----------------------------------------------------------------------

def copy(meshes=None, selection=True):
    """Copy the rig of the selected (or given) meshes to the clipboard (the solver itself is not copied)."""
    report = Report()
    if selection and not meshes:
        meshes = selected_meshes()
    if not meshes:
        raise RuntimeError("Nothing to copy: select meshes or give meshes")
    builder = Builder()
    builder.retrieve_from_scene(meshes=meshes, categories=_COPY_CATEGORIES, report=report)
    _clipboard["builder"] = builder
    _log("copied {}".format(builder.stats()))
    return builder, report


def cut(meshes=None, selection=True):
    """Copy, then remove the FEM nodes of the meshes."""
    builder, report = copy(meshes, selection)
    remove([n.refs["mesh"] for n in builder.nodes if n.TYPE in ("tTissue", "tCloth", "tBone")], report)
    return builder, report


def _center_mirror(builder, mapper, axis, center=None):
    """
    (axis, mesh names, node ids) of a paste with substitution: the nodes linking a renamed mesh to a central one
    (not renamed, and matched by the center regex when given) get the maps of the central meshes mirrored in space.
    """
    center = re.compile(center) if center else None
    meshes, ids = set(), set()
    for node in builder.nodes:
        names = [m for m in node.meshes() if m]
        middle = [m for m in names if mapper(m) == m and (center is None or center.search(leaf(m)))]
        if middle and any(mapper(m) != m for m in names):
            ids.add(node.id)
            meshes.update(middle)
    return (axis, meshes, ids) if ids else None


def clipboard_meshes():
    """Meshes of the bodies held by the rig clipboard (empty when nothing was copied)."""
    builder = _clipboard["builder"]
    if builder is None:
        return []
    return [n.refs["mesh"] for n in builder.nodes if n.TYPE in ("tTissue", "tCloth", "tBone") and n.refs.get("mesh")]


def paste(mapper=None, update_only=False, interpolate="auto", solver=None, mirror_axis=None, center=None):
    """
    Build the clipboard in the scene (renamed by a NameMapper: paste onto other meshes).

    :param mirror_axis: With a mapper (copy / paste with substitution: ``^l_ -> r_``), the maps on the central
        meshes of the nodes linking them to renamed meshes are mirrored in space across this axis; the maps on the
        renamed meshes are pasted as is.
    :param center: Regex of the central meshes, None: every mesh the mapper leaves unchanged.
    """
    if _clipboard["builder"] is None:
        raise RuntimeError("The rig clipboard is empty (copy first)")
    report = Report()
    builder = _clipboard["builder"]
    center_mirror = _center_mirror(builder, mapper, mirror_axis, center) if mapper and mirror_axis else None
    builder.build(mapper=mapper, update_only=update_only, interpolate=interpolate, solver=solver,
                  center_mirror=center_mirror, report=report)
    return report


def paste_onto(targets=None, parts=None, placement="world", selection=True):
    """
    Paste the clipboard rig of one or several tissues onto other bodies (tissues or fats), whatever their names:
    layers / attachments of equal properties merged, maps reprojected (paste_onto.py).
    :param targets: Target meshes (tissue mesh, fat inner or outer), the selection when None.
    :param parts: paste_onto.PARTS pasted, paste_onto.DEFAULT_PARTS when None.
    :param placement: "world" (closest point) or "aligned" (bounding box, one source only).
    :return: Report.
    """
    if _clipboard["builder"] is None:
        raise RuntimeError("The rig clipboard is empty (copy the rig of tissues first)")
    if selection and not targets:
        targets = selected_meshes()
    if not targets:
        raise RuntimeError("No target: select the tissue or the fat (inner or outer mesh) to paste onto")
    report = paste_onto_module.paste_onto(_clipboard["builder"], targets, parts=parts, placement=placement)
    _log("pasted onto {}: {}".format(targets, report.summary()))
    return report


# -----------------------------------------------------------------------
# Remove / merge / rename / clean
# -----------------------------------------------------------------------

def _prune_solver_inputs():
    """Remove the solver iGeo / iAttachment elements left without source by a deletion."""
    for shape in cmds.ls(type="sofaSolverShape") or []:
        for array in ("iGeo", "iAttachment"):
            for index in cmds.getAttr("{}.{}".format(shape, array), multiIndices=True) or []:
                plug = "{}.{}[{}]".format(shape, array, index)
                if not scene.sources(plug):
                    cmds.removeMultiInstance(plug, b=True)


def _loas(solvers=None, meshes=None):
    """Lines of action of solvers (or driving the nodes of meshes)."""
    long_meshes = set(scene.long_name(m) for m in meshes or [] if cmds.objExists(m))
    found = fem_reader.scan(solvers)
    owners = dict((f.node, f) for f in found)
    loas = []
    for item in found:
        if item.type != "tLineOfAction":
            continue
        owner = [o for o in owners.values() if scene.long_name(o.node) == item.key[1]]
        mesh = owner[0].refs.get("mesh") if owner else None
        if meshes is None or (mesh and scene.long_name(mesh) in long_meshes):
            loas.append(item.node)
    return loas


def _delete_orphan_loas(loas, report):
    """Delete the lines of action that drive nothing anymore (fem -remove frees the rest shape drivers only)."""
    orphans = [l for l in loas if cmds.objExists(l) and not cmds.listConnections(
        [l + ".oExcitation", l + ".oLineOfActionData"], source=False, destination=True)]
    if orphans:
        cmds.delete(orphans)
        report.note("deleted {} line(s) of action left without owner: {}".format(len(orphans), orphans))


def _solver_of(mesh):
    found = cmds.femQuery(mesh, type="tSolverTransform") or []
    return found[0] if found else None


def remove(meshes=None, report=None, selection=False):
    """Remove the FEM nodes of meshes (fem -remove, solver by solver)."""
    report = report or Report()
    if selection:
        meshes = (meshes or []) + selected_meshes()
    by_solver = {}
    for mesh in meshes or []:
        solver = _solver_of(mesh) if cmds.objExists(mesh) else None
        if solver:
            by_solver.setdefault(solver, []).append(mesh)
        else:
            report.skip("remove {}".format(mesh), "no FEM body on it")
    for solver, items in by_solver.items():
        loas = _loas([solver], items)
        scene.run_fem('-defaultSolver "{}"'.format(solver))
        scene.run_fem("-remove {}".format(scene.quote(items)))
        _delete_orphan_loas(loas, report)
        report.note("removed the FEM nodes of {} ({})".format(items, solver))
    return report


def remove_solver(solver, report=None):
    """Remove the whole rig of a solver and the solver (fem -remove -all on it)."""
    report = report or Report()
    loas = _loas([solver])
    # a removed solver would leave its links with an empty side
    link_nodes.unlink_solver(solver, report)
    scene.run_fem('-defaultSolver "{}"'.format(solver))
    scene.run_fem("-remove -all")
    _delete_orphan_loas(loas, report)
    report.note("removed solver {}".format(solver))
    return report


def remove_all():
    report = Report()
    for solver in cmds.ls(type="tSolverTransform") or []:
        remove_solver(solver, report)
    return report


def merge_solvers(solvers, into=None):
    """
    Move the rigs of several solvers into one: each other solver is read, removed, and its nodes are built in the
    target solver (its solver settings are not kept).
    :param solvers: tSolverTransform names.
    :param into: Solver receiving the rigs, the first of solvers when None.
    The links (tSolverLink) between two of the merged solvers become internal: they are removed (fem -unlink, noted in the
    report). A link between a merged solver and another solver is moved to the resulting solver (same values and keys); when
    that solver is already linked to the other one, the link is removed with a warning.
    """
    report = Report()
    into = into or solvers[0]
    group = set(scene.long_name(s) for s in solvers)
    moved = _detach_links([s for s in solvers if s != into], into, group, report)
    for solver in solvers:
        if solver == into:
            continue
        builder = Builder()
        builder.retrieve_from_scene(solvers=[solver], report=report)
        builder.nodes = builder.items(categories=_SOLVER_CATEGORIES + ("links",), invert=True)
        remove_solver(solver, report)
        builder.build(solver=into, report=report)
    for link_node, other, into_is_b in moved:
        ends = (other, into) if into_is_b else (into, other)
        link_nodes.restore(link_node, ends[0], ends[1], report)
    return report


def _detach_links(merged, into, group, report):
    """
    Remove the links of the merged solvers before they go: the ones joining two solvers of the merge (internal now) with a
    note, the others read as rig nodes to be created again on the resulting solver.
    :return: [(SolverLinkNode, other solver transform, the resulting solver is its B side)] to restore.
    """
    moved, seen = [], set()
    # solvers the resulting solver is linked to: a second link to one of them is refused by fem -link
    taken = set(scene.long_name(link_nodes.other_end(l, into)) for l in link_nodes.links_of(into)
                if link_nodes.other_end(l, into))
    for solver in merged:
        for link in link_nodes.links_of(solver):
            if scene.long_name(link) in seen:
                continue
            seen.add(scene.long_name(link))
            other = link_nodes.other_end(link, solver)
            if other is not None and scene.long_name(other) in group:
                link_nodes.unlink(link, report, "it joins two merged solvers, it is internal now")
            elif other is None:
                link_nodes.unlink(link, report, "it has no solver on its other side")
            elif scene.long_name(other) in taken:
                report.warn("link {} not moved: {} is already linked to {}".format(link, into, other))
                link_nodes.unlink(link, report, "{} is already linked to {}".format(into, other))
            else:
                found = fem_reader.link_found(link)
                node = link_nodes.SolverLinkNode.read(found, ReadContext(report))
                into_is_b = scene.long_name(found.info["solverB"]) == scene.long_name(solver)
                link_nodes.unlink(link, report, "moved to {}".format(into))
                moved.append((node, other, into_is_b))
                taken.add(scene.long_name(other))
    return moved


def rename_nodes(solvers=None):
    """Name the FEM nodes after their meshes (<mesh>_tTissue, <mesh>_tMaterial1, <source>__<target>_tAttachment...)."""
    report = Report()
    for found in fem_reader.scan(solvers):
        mesh = found.refs.get("mesh") or found.refs.get("curve") or found.refs.get("field")
        if found.type == "tAttachment":
            base_name = "{}__{}".format(_leaf(found.refs["source"]), _leaf(found.refs["target"]))
        elif found.type == "tLineOfAction":
            base_name = "{}_{}".format(found.info["owner_id"].split(":")[1], found.info.get("plug") or "fiber")
            base_name = base_name.replace("[", "").replace("]", "")
        elif found.type in ("tSolverTransform", "tEmbedder") or not mesh:
            continue
        else:
            base_name = _leaf(mesh)
        suffix = found.info.get("layer") or found.info.get("index") or found.info.get("occurrence") or ""
        wanted = "{}_{}{}".format(base_name, found.type, suffix or "")
        if scene.short(found.node) != wanted and cmds.objExists(found.node):
            if cmds.lockNode(found.node, query=True, lock=True)[0]:
                report.skip("rename {}".format(found.node), "locked node")
                continue
            renamed = cmds.rename(found.node, wanted)
            report.note("{} -> {}".format(found.node, renamed))
    return report


def _leaf(name):
    return name.split("|")[-1].split(":")[-1]


_FEM_TYPES = ("tGeo", "tTissue", "tFat", "tTets", "tMaterial", "tCloth", "tBone", "tAttachment", "tFiber", "tLineOfAction",
              "tRestShape", "tCollisionMap", "tRivetToBone", "tFieldAdaptor", "tEmbedder")


def clean_scene():
    """Delete the FEM nodes connected to no solver (left by a hand deletion), and the empty solver inputs."""
    report = Report()
    used = set(f.node for f in fem_reader.scan())
    for found in fem_reader.scan():
        if found.type in ("tTissue", "tCloth", "tBone"):
            geo = fem_reader.geo_of(found.node)
            if geo:
                used.add(geo)
    orphans = [n for n in cmds.ls(type=list(_FEM_TYPES)) or [] if n not in used]
    if orphans:
        cmds.delete(orphans)
        report.note("deleted {} orphan FEM node(s): {}".format(len(orphans), orphans))
    _prune_solver_inputs()
    return report


# -----------------------------------------------------------------------
# Ziva
# -----------------------------------------------------------------------

# Deletion order of the Ziva nodes (deformers first, the solver transform last). The Maya fields are kept.
_ZIVA_NODE_TYPES = ["zRivetToBone", "zFieldAdaptor", "zEmbedder", "zAttachment", "zFiber", "zLineOfAction", "zRestShape",
                    "zMaterial", "zTet", "zCloth", "zTissue", "zBone", "zGeo", "zCacheTransform"]


def delete_ziva():
    """Delete every Ziva node of the scene (rivet locators included)."""
    for locator in cmds.ls(type="zRivetToBoneLocator") or []:
        cmds.delete(cmds.listRelatives(locator, parent=True) or locator)
    for node_type in _ZIVA_NODE_TYPES:
        nodes = cmds.ls(type=node_type) or []
        if nodes:
            cmds.delete(nodes)
    solvers = cmds.ls(type="zSolverTransform") or []
    if solvers:
        cmds.delete(solvers)


def _ziva_nodes_of_type(node_type):
    """Nodes of a Ziva type, with or without the Ziva plugin (an unknown node keeps its real class name)."""
    nodes = list(cmds.ls(type=node_type) or []) if node_type in (cmds.allNodeTypes() or []) else []
    for node in cmds.ls(type="unknown") or []:
        if cmds.unknownNode(node, query=True, realClassName=True) == node_type:
            nodes.append(node)
    return nodes


def convert_ziva_utilities(report=None):
    """
    Replace the Ziva utility nodes of the scene that have an Oz clone (zPolyCombine -> tPolyCombine), with or without
    the Ziva plugin: same name, same inputs at the same logical indices, same output connections. A Ziva node left
    without its plugin keeps the output stored in the file: a mesh it feeds (e.g. a combined bone) stops moving.
    The Ziva utility nodes without a clone are reported, not changed.
    :return: Report.
    """
    from .readers.ziva_tables import ZIVA_UTILITY_CLONES, ZIVA_UTILITY_OTHERS
    report = report or Report()
    load_plugin()
    for ziva_type, (oz_type, renamed) in sorted(ZIVA_UTILITY_CLONES.items()):
        for node in _ziva_nodes_of_type(ziva_type):
            if cmds.referenceQuery(node, isNodeReferenced=True):
                report.skip("{} {}".format(ziva_type, node), "referenced node, convert it in the referenced file")
                continue
            connections = []
            for ziva_attr, oz_attr in renamed.items():
                pairs = cmds.listConnections(node + "." + ziva_attr, source=True, destination=False, plugs=True,
                                             connections=True) or []
                for destination, source in zip(pairs[0::2], pairs[1::2]):
                    index = re.search(r"\[(\d+)\]$", destination)
                    connections.append((source, "{{}}.{}[{}]".format(oz_attr, index.group(1)) if index
                                        else "{{}}.{}".format(oz_attr)))
            pairs = cmds.listConnections(node + ".output", source=False, destination=True, plugs=True,
                                         connections=True) or []
            outputs = [destination for destination in pairs[1::2]]
            name = node.split("|")[-1]
            # outputs moved before the delete: a node left without input (e.g. a groupParts) is deleted with it
            clone = cmds.createNode(oz_type, name=name + "_oz")
            for source, destination in connections:
                cmds.connectAttr(source, destination.format(clone), force=True)
            for destination in outputs:
                cmds.connectAttr(clone + ".output", destination, force=True)
            cmds.lockNode(node, lock=False)
            cmds.delete(node)
            clone = cmds.rename(clone, name)
            report.created_node("{} {} ({} inputs, {} outputs)".format(ziva_type, name, len(connections),
                                                                        len(outputs)), clone)
    for ziva_type in ZIVA_UTILITY_OTHERS:
        nodes = _ziva_nodes_of_type(ziva_type)
        if nodes:
            report.warn("{} {} left as is (no Oz clone): {}".format(len(nodes), ziva_type, nodes[:10]))
    return report


def convert_ziva(in_place=True, keep_drivers=False, backend="sofa", categories=None, invert=False):
    """
    Convert the Ziva rig of the open scene into a FEM rig.
    In place, the Ziva nodes are deleted; the riveted curves are frozen first in the shape Ziva holds at the start
    frame (a deleted zRivetToBone lets its curve go back to its bind shape): a scene step, nothing is stored.
    :param in_place: Delete the Ziva rig and build the FEM one in the same scene; False only builds next to it.
    :return: (Builder, Report).
    """
    report = Report()
    load_plugin()
    builder = Builder()
    builder.retrieve_from_ziva(categories=categories, invert=invert, report=report)
    if in_place:
        curves = set(n.refs["curve"] for n in builder.nodes if n.TYPE == "tRivetToBone")
        frozen = dict((c, [cmds.xform("{}.cv[{}]".format(c, i), query=True, worldSpace=True, translation=True)
                           for i in range(len(cmds.getAttr(c + ".cv[*]")))]) for c in curves if cmds.objExists(c))
        for node in builder.nodes:
            driver = node.data.get("driver") if node.TYPE == "tFiber" else None
            plug = node.name + ".excitation"
            if driver and cmds.objExists(plug) and cmds.isConnected(driver, plug):
                # Maya deletes such utility nodes together with the zFiber otherwise
                cmds.disconnectAttr(driver, plug)
        delete_ziva()
        convert_ziva_utilities(report)
        moved = 0
        for curve, positions in frozen.items():
            for index, position in enumerate(positions):
                component = "{}.cv[{}]".format(curve, index)
                current = cmds.xform(component, query=True, worldSpace=True, translation=True)
                if max(abs(a - b) for a, b in zip(current, position)) > 1e-6:
                    cmds.xform(component, worldSpace=True, translation=position)
                    moved += 1
        if moved:
            report.note("{} riveted CVs frozen in their Ziva start frame shape".format(moved))
    builder.build(backend=backend, keep_drivers=keep_drivers, report=report)
    return builder, report


def convert_ziva_ma(path, keep_drivers=True, backend="sofa", categories=None, invert=False):
    """
    Convert the Ziva rig of a Maya ASCII file without the Ziva plugin: the rig is read from the file text
    (readers.ziva_ma.read_ma), a copy without the Ziva nodes (readers.ziva_ma.strip_ziva, temporary folder) is opened
    and the FEM rig is built in it. The native Maya nodes are kept: the excitation drivers are reconnected to the
    fibers by default. The riveted curves keep their bind shape (Ziva is not there to evaluate the rivets).
    :param path: Ziva scene (.ma).
    :return: (Builder, Report); the open scene is the converted one, unsaved.
    """
    from .readers import ziva_ma
    report = Report()
    description, notes = ziva_ma.read_ma(path)
    for note in notes:
        report.warn(note)
    stripped = os.path.join(tempfile.mkdtemp(prefix="oz_ziva_ma_"), os.path.basename(path))
    summary = ziva_ma.strip_ziva(path, stripped)
    report.note("{} Ziva nodes stripped from the file, {} geometry connections rewired".format(
        sum(summary["removed"].values()), summary["rewired"]))
    for node_type, count in sorted(summary["cloned"].items()):
        report.note("{} {} converted to their Oz clone".format(count, node_type))
    if summary["utility_removed"]:
        report.warn("Ziva utility nodes without an Oz clone, removed with the rig: {}".format(
            summary["utility_removed"][:10]))
    load_plugin()
    cmds.file(stripped, open=True, force=True)
    builder = Builder()
    builder.retrieve_from_ziva(categories=categories, invert=invert, report=report, description=description)
    builder.build(backend=backend, keep_drivers=keep_drivers, report=report)
    return builder, report


def rebuild_from_zbuilder(path, keep_drivers=False, backend="sofa", categories=None):
    """Build a FEM rig from a .zBuilder file, in a scene that holds the meshes (and curves) of the rig."""
    report = Report()
    load_plugin()
    builder = Builder()
    builder.retrieve_from_ziva(zbuilder_file=path, categories=categories, report=report)
    builder.build(backend=backend, keep_drivers=keep_drivers, report=report)
    return builder, report
