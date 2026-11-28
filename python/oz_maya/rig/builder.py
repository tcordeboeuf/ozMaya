"""
builder.py - The Builder: the rig nodes of a FEM rig (and of the Maya deformers of its meshes) as plain data. ::

    retrieve_from_scene()   read the rig of the scene (solvers, meshes or the selection)
    read() / write()        JSON file (format v3, v1 / v2 read and migrated)
    items() / subset()      filters: category, aspect, type, name / regex, meshes, invert
    rename()                NameMapper on every reference
    build()                 create what is missing and write the values (update_only: only write), never duplicates
    diff() / stats()        comparison of two builders, counts

The stored geometry of the meshes (Builder.meshes) is the source of the map interpolation on another topology; it is
never written back to the scene (the target positions are the reference).
"""
import copy
import re
import time

from ._maya import cmds

from oz.rig import naming
from . import scene
from oz.rig import serialize
from .nodes import base
from oz.rig.model.rig import RigModel, _leaf  # noqa: F401 (_leaf also read from this module)
from .nodes.base import ASPECTS, CATEGORIES, CATEGORY_FLAGS, BuildContext, ReadContext
from .nodes.deformers import DEFORMER_TYPES
from .readers import fem as fem_reader
from oz.rig.report import Report
from .scene import UseSolver
from .suspend import SolverSuspended


def load_plugin():
    if not cmds.pluginInfo("femSolver", query=True, loaded=True):
        cmds.loadPlugin("femSolver", quiet=True)


_SOLVER_WIDE_TYPES = ("tSolverTransform", "tSolverDraw", "tSolverRunup", "tCache", "tAttributeOverride")


def selected_meshes():
    """Mesh / curve transforms of the selection (components and FEM nodes give their mesh)."""
    meshes = []
    for item in cmds.ls(selection=True, long=True) or []:
        node = item.split(".")[0]
        node_type = cmds.nodeType(node)
        if node_type in ("mesh", "nurbsCurve"):
            node = cmds.listRelatives(node, parent=True, fullPath=True)[0]
        elif node_type == "tSet":
            # a collision set stands for the bodies it holds
            found = fem_reader.set_found(node)
            meshes.extend(found.refs["members"] if found else [])
            continue
        elif node_type == "tDampingProbe":
            found = fem_reader.probe_found(node)
            meshes.extend([found.refs["bone"]] if found.refs.get("bone") else [])
            continue
        elif node_type != "transform":
            # a solver-wide node would give every mesh of its solver: it selects no mesh
            per_mesh = node_type.startswith("t") and node_type not in _SOLVER_WIDE_TYPES
            found = cmds.femQuery(node, mesh=True) or [] if per_mesh else []
            for mesh in found:
                meshes.append(scene.short(mesh))
                parts = scene.part_meshes(mesh)
                if parts and scene.long_name(mesh) not in [scene.long_name(p) for p in parts]:
                    meshes.extend(parts)
            continue
        if cmds.listRelatives(node, shapes=True, type=("mesh", "nurbsCurve")):
            meshes.append(scene.short(node))
            # the sim mesh of a combined body (fat, -parts) stands for its sources
            parts = scene.part_meshes(node)
            if parts and scene.long_name(node) not in [scene.long_name(p) for p in parts]:
                meshes.extend(parts)
    return meshes


class Builder(RigModel):
    # -------------------------------------------------------------------
    # Retrieve
    # -------------------------------------------------------------------

    def retrieve_from_scene(self, solvers=None, meshes=None, selection=False, categories=None, invert=False,
                            store_points=True, report=None):
        """
        Read the rig of the open scene at the start frame.
        :param solvers: tSolverTransform names, every solver when None.
        :param meshes: Keep only what touches these meshes (with the Maya deformers of these meshes).
        :param selection: Use the selected meshes / FEM nodes as the meshes filter.
        :param categories: Categories (base.CATEGORIES) and aspects (base.ASPECTS) kept, everything when None.
        :param invert: Keep what the filters reject.
        :param store_points: Store the rest geometry of the meshes and curves (interpolated maps, geometry created again).
        :return: Report.
        """
        report = report or Report()
        load_plugin()
        if selection:
            meshes = (meshes or []) + selected_meshes()
            if not meshes:
                raise RuntimeError("Nothing selected")
        found = fem_reader.scan(solvers, report)
        xforms = [f.node for f in found if f.type == "tSolverTransform"]
        start = _start_frame(xforms[0]) if xforms else cmds.playbackOptions(query=True, minTime=True)
        ids = solver_ids(xforms)
        rctx = ReadContext(report)
        nodes = []
        # solver by solver, each one read at its start frame
        for xform in xforms:
            cmds.currentTime(_start_frame(xform))
            for item in found:
                if item.solver != xform:
                    continue
                cls = base.node_class(item.type)
                if cls is None:
                    report.skip("{} {}".format(item.type, item.node), "no rig node type")
                    continue
                node = cls.read(item, rctx)
                if node.TYPE in base.BODY_TYPES and scene.oz_id_of(item.node):
                    # Oz id of the body (rig v5): given back to the body a build creates when the scene has it nowhere
                    node.data["oz_id"] = scene.oz_id_of(item.node)
                if node.TYPE == "tSolverTransform":
                    node.id = ids[xform]
                elif node.TYPE == "tSolverLink":
                    # a link joins two solvers: their rig ids (a solver outside this read gets its plain id)
                    for side in ("A", "B"):
                        end = item.info.get("solver" + side)
                        node.data["solver" + side] = ids.get(end) or (serialize.solver_id(end) if end else None)
                else:
                    node.refs[base.SOLVER_REF] = ids[xform]
                nodes.append(node)
        _unique_ids(nodes)
        cmds.currentTime(start)
        rig_meshes = []
        for node in nodes:
            rig_meshes.extend(m for m in node.meshes() if m and m not in rig_meshes)
        for mesh in meshes or []:
            if mesh not in rig_meshes:
                rig_meshes.append(mesh)
        deformers = []
        for item in fem_reader.scan_deformers(rig_meshes, DEFORMER_TYPES, report):
            deformers.append(base.node_class(item.type).read(item, rctx))
        self.nodes = deformers + nodes
        if meshes or categories or invert:
            self.nodes = self.items(categories=categories, meshes=meshes, invert=invert)
        self.store_geometry(store_points, report)
        self.meta = {"source": "fem", "scene": cmds.file(query=True, sceneName=True) or "",
                     "maya": cmds.about(version=True), "date": time.strftime("%Y-%m-%d %H:%M:%S"),
                     "plugin": cmds.pluginInfo("femSolver", query=True, version=True), "start_frame": start,
                     "solvers": xforms, "time_unit": scene.frames_per_second()}
        if categories:
            self.strip_aspects(categories)
        report.note("retrieved {}".format(self.stats()))
        return report

    def retrieve_from_ziva(self, zbuilder_file=None, meshes=None, categories=None, invert=False, store_points=True,
                           report=None, description=None):
        """
        Read a Ziva rig (scene through zBuilder, or a .zBuilder file) into FEMSolver rig nodes: same nodes, attribute
        names and enum values as a FEMSolver rig (the Ziva -> FEMSolver conversion is a build of this builder).

        :param zbuilder_file: .zBuilder file (no animation keys, no geometry stored), the open scene when None.
        :param description: Rig already read from a .ma file (readers.ziva_ma.read_ma), the open scene being that file
                            without its Ziva nodes (readers.ziva_ma.strip_ziva): no Ziva plugin needed.
        :return: Report.
        """
        from .readers import ziva
        report = report or Report()
        from_scene = False
        if description is not None:
            first = (description.get("solvers") or [description["solver"]])[0]
            start = ((first.get("transform") or {}).get("attrs") or {}).get("startFrame")
            kind, solvers = "ziva", []
        elif zbuilder_file:
            description = ziva.read_zbuilder_file(zbuilder_file)
            kind, start, solvers = "zbuilder", None, []
        else:
            solvers = cmds.ls(type="zSolverTransform") or []
            start = cmds.getAttr(solvers[0] + ".startFrame") if solvers and \
                cmds.objExists(solvers[0] + ".startFrame") else cmds.playbackOptions(query=True, minTime=True)
            # each zSolver read at its start frame
            description = ziva.read_scene()
            from_scene = True
            kind = "ziva"
        description["source"] = {"kind": kind, "scene": cmds.file(query=True, sceneName=True) or "",
                                  "maya_version": cmds.about(version=True), "date": time.strftime("%Y-%m-%d %H:%M:%S"),
                                  "start_frame": start, "solver": solvers[0] if solvers else None}
        meta, _, nodes = serialize.from_description(description, report)
        self.meta = meta
        self.meta["source"] = kind
        if from_scene:
            self.meta["time_unit"] = scene.frames_per_second()
        self.nodes = [base.node_class(n["type"]).from_dict(n) for n in nodes]
        if kind == "ziva":
            rig_meshes = []
            for node in self.nodes:
                rig_meshes.extend(m for m in node.meshes() if m and m not in rig_meshes)
            rctx = ReadContext(report)
            deformers = [base.node_class(f.type).read(f, rctx) for f in
                         fem_reader.scan_deformers(rig_meshes, DEFORMER_TYPES, report)]
            self.nodes = deformers + self.nodes
        if meshes or categories or invert:
            self.nodes = self.items(categories=categories, meshes=meshes, invert=invert)
        if kind == "ziva":
            self.store_geometry(store_points, report)
        else:
            report.warn("{} is a file: no geometry stored, the maps need the same topology".format(zbuilder_file))
        report.note("retrieved {} rig: {}".format(kind, self.stats()))
        return report

    def store_geometry(self, store_points=True, report=None):
        """Read the rest geometry of every mesh / curve the nodes refer to (and the meshes of their maps)."""
        wanted = {}
        for node in self.nodes:
            for name, kind in node.geometry().items():
                wanted.setdefault(name, kind)
            for map_ in node.maps.values():
                mesh = node.role_mesh(map_.role)
                if mesh:
                    wanted.setdefault(mesh, "simulated")
        for name, kind in wanted.items():
            if name in self.meshes or not cmds.objExists(name):
                continue
            data = scene.curve_data(name, store_points) if kind == "curve" else scene.mesh_data(name, kind, store_points)
            if data is None and report is not None:
                report.warn("{} has no {}: no geometry stored".format(name, kind))
            elif data is not None:
                self.meshes[name] = data

    # -------------------------------------------------------------------
    # Build
    # -------------------------------------------------------------------

    def _resolve(self, report):
        resolved = {}
        fields = set(n.refs.get("field") for n in self.nodes if n.TYPE == "tFieldAdaptor")
        names, created = set(), set()
        for node in self.nodes:
            names.update(node.ref_names())
            created.update(node.created_names())
        for name in sorted(names):
            stored = (self.meshes.get(name) or {}).get("path")
            found, reason = scene.resolve_name(name, stored, report)
            resolved[name] = found
            if not found and name in fields and reason == "not in the scene":
                report.note("field {} is not in the scene: created by the build".format(name))
            elif not found and name in created and reason == "not in the scene":
                report.note("{} is not in the scene: created by the build".format(name))
            elif not found:
                report.warn("unresolved name {}: {} (the rig parts using it are skipped)".format(name, reason))
        return resolved

    def _create_missing(self, report):
        """
        Create the meshes and curves the nodes refer to that are stored with their geometry (points, polygons / knots) and that
        the scene does not have, at the root with the stored world points (the group a node had is not recreated; a namespace
        is). A name the scene has is never touched. A stored geometry without points (store_points=False) is not created:
        _resolve reports the name and the nodes using it are skipped.
        """
        referenced = set()
        for node in self.nodes:
            referenced.update(node.ref_names())
        self.created_geometry = set()
        for name in sorted(self.meshes.keys() & referenced):
            stored = self.meshes[name]
            curve = stored.get("kind") == "curve"
            if "points" not in stored or not (curve and "knots" in stored or not curve and "counts" in stored):
                continue
            if scene.resolve_name(name, stored.get("path"))[1] != "not in the scene":
                continue
            if "|" in name:
                report.warn("{} is not in the scene and its name is a path: not created".format(name))
                continue
            namespace = name.rpartition(":")[0]
            if namespace and not cmds.namespace(exists=":" + namespace):
                cmds.namespace(add=namespace)
            try:
                created = scene.create_curve(stored, name) if curve else scene.create_mesh(stored, name)
            except RuntimeError as error:   # the stored geometry is not a valid curve / mesh: reported, the build goes on
                report.warn("{} {} could not be created from the stored geometry: {}".format(
                    "curve" if curve else "mesh", name, error))
                continue
            self.created_geometry.add(name)
            report.created_node("{} from the stored geometry".format("curve" if curve else "mesh"), created)

    def _check_geometry(self, resolved, report, strict=True):
        """
        Compare the stored signature of every geometry with the scene one. A difference is a warning (the rig is not built on
        the geometry it was made on); strict=False (mirror build or transfer with a mapper, the geometry differs by design)
        makes it a note.
        """
        for name, stored in self.meshes.items():
            target = resolved.get(name)
            if not target:
                continue
            for severity, text in scene.compare_geometry(name, stored, target):
                if severity not in ("topology", "info"):
                    continue
                if strict:
                    report.warn("geometry {}".format(text))
                elif severity == "topology":
                    report.note("geometry {} (maps interpolated)".format(text))
                else:
                    report.note("geometry {} (the scene geometry is the rest)".format(text))

    def build(self, mapper=None, update_only=False, interpolate="auto", align=True, aspects=ASPECTS,
              keep_drivers=False, backend="sofa", solver=None, mirror_axis=None, center_mirror=None,
              append_counted=False, categories=None, report=None, types=None, names=None, name_regex=None,
              meshes=None, invert=False, maya_deformers=True, solvers=True, bones=True, fats=True, tissues=True,
              tets=True, cloths=True, materials=True, attachments=True, fibers=True, rest_shapes=True, rivets=True,
              fields=True, embedders=True, drivers=True, sets=True, links=True, migrate_collision_sets=True,
              create_missing=True):
        """
        Build the rig in the open scene: every node is paired with the scene (structural key), created when missing
        (unless update_only), then its values are written. The scene geometry is never changed, but a mesh or curve stored with
        its geometry (points) that the scene does not have is created first (_create_missing); a stored geometry that differs
        from the scene one is a warning.

        :param mapper: NameMapper applied to a copy of the builder before the build.
        :param update_only: Only write on the existing nodes.
        :param interpolate: "auto" interpolates the maps when the topology differs, False requires the same topology.
        :param align: Align the stored mesh on the target bounding box before interpolating.
        :param aspects: Aspects written (attributes, keys, maps).
        :param keep_drivers: Reconnect the external plugs driving the fiber excitation.
        :param backend: Backend of a created solver.
        :param solver: Solver receiving the nodes whose solver is not in the rig nor in the scene (default solver /
            first one when None). Each node goes in its solver (refs "solver"), the nodes of a solver are built at its
            start frame with `fem -useSolver`.
        :param mirror_axis: Mirror build: every map goes through the mirror correspondence on this axis.
        :param center_mirror: (axis, mesh names, node ids), names after the mapper: only the maps of these nodes on
            these meshes are mirrored (BuildContext).
        :param append_counted: Attachments / rest shapes always created, never paired with the scene ones.
        :param categories: Only build these categories (and these aspects when some are listed).
        :param types: Only these Maya node types.
        :param names: Only these node names or ids.
        :param name_regex: Only the nodes whose name or id matches.
        :param meshes: Only the nodes touching these meshes (rig names, before the mapper).
        :param invert: Build what the filters reject.
        :param maya_deformers: (also solvers, bones, fats, tissues, tets, cloths, materials, attachments, fibers,
            rest_shapes, rivets, fields, embedders, drivers = overrides and damping probes, sets, links = tSolverLink) False leaves the
            nodes of this category out (base.CATEGORY_FLAGS). Only these nodes: the nodes referring to their meshes are still built (an attachment to a bone left out goes on the
            body that mesh is in the scene, a tissue for instance).
        :param migrate_collision_sets: Move the integer collisionSets the rig writes to collision sets (a master set
            ignores them); False leaves the integers as written (tests of the reader).
        :param create_missing: Create the meshes and curves stored with their geometry that the scene does not have.
        :return: Report.
        """
        report = report or Report()
        load_plugin()
        filters = dict(categories=categories, types=types, names=names, name_regex=name_regex, meshes=meshes,
                       invert=invert)
        flags = dict(maya_deformers=maya_deformers, solvers=solvers, bones=bones, fats=fats, tissues=tissues, tets=tets,
                     cloths=cloths, materials=materials, attachments=attachments, fibers=fibers,
                     rest_shapes=rest_shapes, rivets=rivets, fields=fields, embedders=embedders, drivers=drivers,
                     sets=sets, links=links)
        off = set(CATEGORY_FLAGS[flag] for flag, on in flags.items() if not on)
        filtered = any(filters.values()) or bool(off)
        rig = self.copy() if mapper is not None or filtered else self
        if filtered:
            # filtered with the names of the file, before the mapper (a line of action follows its owner's category)
            rig.nodes = [n for n in rig.items(**filters) if n.category not in off]
            listed = [c for c in categories or [] if c in ASPECTS]
            aspects = listed or aspects
        if mapper is not None:
            rig.rename(mapper)
        start = self.meta.get("start_frame")
        if start is not None:
            cmds.currentTime(start)
        mirrored = bool(mirror_axis or center_mirror)
        rig.created_geometry = set()
        if create_missing and not update_only and not mirrored:
            rig._create_missing(report)
        resolved = rig._resolve(report)
        # a mirror or a transfer onto other names (mapper): the geometry differs by design, a difference is a note
        rig._check_geometry(resolved, report, strict=not mirrored and mapper is None)
        existing = dict((f.key, f.node) for f in fem_reader.scan(None))
        targets = [resolved.get(n.refs.get("mesh")) for n in rig.nodes if n.CATEGORY == "maya_deformers"]
        existing.update((f.key, f.node) for f in fem_reader.scan_deformers([t for t in targets if t],
                                                                         DEFORMER_TYPES))
        ctx = BuildContext(rig, existing, resolved, report, aspects=aspects, update_only=update_only,
                           interpolate=interpolate, align=align, mirror_axis=mirror_axis, center_mirror=center_mirror,
                           append_counted=append_counted, keep_drivers=keep_drivers, backend=backend)
        # every solver of the rig, the ones the filters leave out included (their nodes go in their scene solver)
        ctx.solver_names = dict((n.id, mapper(n.name) if mapper is not None and n.name else n.name)
                                for n in self.nodes if n.TYPE == "tSolverTransform")
        ctx.solver_option = solver
        # key times are frames of the time unit of the source scene (meta "time_unit" = frames per second, absent = same unit)
        rig_fps = rig.meta.get("time_unit")
        if rig_fps and abs(rig_fps - scene.frames_per_second()) > 1e-6:
            ctx.time_scale = scene.frames_per_second() / rig_fps
            report.note("the rig keys are in {:g} fps, the scene is in {:g} fps: key times converted".format(
                rig_fps, scene.frames_per_second()))
        ordered = sorted(rig.nodes, key=lambda n: (n.ORDER, rig.nodes.index(n)))
        first = [n for n in ordered if n.CATEGORY == "maya_deformers" or n.TYPE == "tSolverTransform"]
        with SolverSuspended() as suspended:
            ctx.suspended = suspended
            for node in first:
                _guarded(node.build, node, ctx)
            # the other nodes solver by solver (each one at its start frame, every fem command on it: -useSolver)
            groups, solver_of, default = [], {}, []
            for node in ordered:
                if node in first or node.CATEGORY == "links":
                    continue
                xform = ctx.solver_for(node)
                if xform is None:
                    if not default:
                        default.append(self._default_solver(ctx, solver))
                    xform = default[0]
                group = next((g for g in groups if g[0] == xform), None)
                if group is None:
                    group = (xform, [])
                    groups.append(group)
                group[1].append(node)
                solver_of[node.id] = xform
            for xform, nodes in groups:
                if xform:
                    ctx.set_solver(xform)
                    if len(groups) > 1:
                        cmds.currentTime(_start_frame(xform))
                with UseSolver(xform):
                    for node in nodes:
                        _guarded(node.build, node, ctx)
            for node in sorted(ordered, key=lambda n: _depth(n, rig)):
                xform = solver_of.get(node.id)
                ctx.solver = xform or ctx.solver
                with UseSolver(xform):
                    _guarded(node.post_build, node, ctx)
            # the links last: they join solvers, each one needs both built
            with UseSolver(None):
                for node in ordered:
                    if node.CATEGORY == "links":
                        _guarded(node.build, node, ctx)
            # The rig writes the integer collisionSets (reference values): a master set ignores them, so each solver that received
            # nodes moves them to sets now (no silent loss)
            if migrate_collision_sets:
                scene.migrate_collision_sets(ctx.solvers, report)
        if start is not None:
            cmds.currentTime(start)
        # {rig node id: scene node} of the last build (mirror: the target side nodes updated or created)
        self.last_built = dict(ctx.built)
        report.note("built: {}".format(report.summary()))
        return report

    def _default_solver(self, ctx, solver):
        """
        Solver of the nodes without a solver of the rig: the given one, the default / only one, or a new one.
        :return: The solver transform, None when there is none (update only).
        """
        if solver:
            return solver
        solvers = cmds.ls(type="tSolverTransform") or []
        current = cmds.getAttr("femGlobals.defaultSolver") if cmds.objExists("femGlobals.defaultSolver") else ""
        if current and current in solvers:
            return current
        if solvers:
            return solvers[0]
        if ctx.update_only:
            return None
        before = cmds.ls(type="tSolverTransform") or []
        scene.run_fem('-backend "{}"'.format(ctx.backend))
        scene.run_fem("-solver")
        created = scene.new_nodes("tSolverTransform", before)
        if created:
            ctx.report.created_node("solver", created[0])
            return created[0]
        return None



def _start_frame(xform):
    if xform and cmds.objExists(xform + ".startFrame"):
        return cmds.getAttr(xform + ".startFrame")
    return cmds.playbackOptions(query=True, minTime=True)


def solver_ids(names):
    """{solver name: rig id "solver:<name without namespace>"}, a clash numbered (solver:tSolver1_2)."""
    ids = {}
    for name in names:
        ids[name] = serialize.solver_id(name, list(ids.values()))
    return ids


def _unique_ids(nodes):
    """Number the clashing node ids (a bone of several solvers: bone:<mesh>, bone:<mesh>@<solver id>)."""
    seen = set()
    for node in nodes:
        if node.id in seen and node.refs.get(base.SOLVER_REF):
            node.id = "{}@{}".format(node.id, node.refs[base.SOLVER_REF])
        seen.add(node.id)


def _guarded(call, node, ctx):
    """Build step of one node: a failing Maya command skips this node (reported), not the whole build."""
    try:
        call(ctx)
    except RuntimeError as exc:
        ctx.report.skip(node.label(), "Maya error: {}".format(str(exc).strip()))


def _depth(node, rig):
    """Subtissue depth of a tissue node (parents linked first), 0 for the other nodes."""
    if node.TYPE != "tTissue":
        return 0
    meshes = dict((n.refs.get("mesh"), n) for n in rig.nodes if n.TYPE == "tTissue")
    depth, seen = 0, set()
    while node.refs.get("parent_tissue") in meshes and node.refs["parent_tissue"] not in seen:
        seen.add(node.refs["parent_tissue"])
        node = meshes[node.refs["parent_tissue"]]
        depth += 1
    return depth
