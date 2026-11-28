"""
ziva.py - Read a Ziva VFX rig (zBuilder) into FEM rig nodes.

The rig is captured with zBuilder, either from the open scene (Ziva().retrieve_from_scene()) or from a
.zBuilder file. zBuilder gives the nodes, their channel box attributes, the painted maps and the
associations. It does not capture the animation keys nor the attributes that are neither keyable nor in the
channel box. When the Ziva scene is open, the reader completes the description from the scene::

    - the animation keys of every converted attribute,
    - the listed attributes that zBuilder skipped (collisionVolume, collisionSets...),
    - the parent, rotate order and TRS of the solver transform,
    - the plugs driving the fiber excitation.

Enum values are converted to the FEMSolver ones, the description never refers to Ziva. The reader fills a
description of the legacy layout (sections solver / tissues / ... / keys) which serialize.from_description turns into
the rig nodes, like an old file. No rivet CV position is read (rig rule).

Every zSolver is read (zBuilder retrieves one solver at a time, from the scene at its start frame; a .zBuilder file is
split by the solver of each item): the description lists them in "solvers" (id "solver:<transform name>") and each
body, attachment, rest shape, rivet and field names its solver ("solver"). A mesh that is a zBone of two solvers gives
one bone per solver.
"""
from .._maya import cmds

from .. import scene as rig_scene
from .ziva_tables import ATTACH_ATTRS, BONE_ATTRS, CLOTH_ATTRS, FIBER_ATTRS, FIELD_ADAPTOR_ATTRS, FIELD_TYPES, LOA_ATTRS, MATERIAL_ATTRS, REST_SHAPE_ATTRS, RIVET_ATTRS, SOLVER_ATTRS, SOLVER_TRANSFORM_ATTRS, SOLVER_XFORM_CHANNELS, TET_ATTRS, TISSUE_ATTRS, _LEGACY_KEYED_SOLVER, _LEGACY_RUNUP, _REMAP_ATTACHMENT, disable_none_attachment, _REMAP_TISSUE, _key_name, _new_description, bone_entry_id, solver_id

_MISSING = object()


class _Capture(object):
    """
    State of the read of one zSolver: the zBuilder builder, whether the Ziva scene is open, the solver, and the state
    shared by the solvers of one read (description, nodes read).

    :param solver: zSolver item of the builder whose items are read (the items of another solver are left out), every
        item when None.
    :param split: The builder holds several solvers (a .zBuilder file): its items without solver go to the first
        capture only.
    """

    def __init__(self, builder, scene, solver=None, shared=None, split=False):
        self.builder = builder
        self.scene = scene
        self.solver = solver
        self.shared = shared if shared is not None else {"description": _new_description(), "nodes": {},
                                                         "captured": set(), "solver_ids": []}
        self.description = self.shared["description"]
        # Ziva node name without namespace -> [(entity id, converted attrs dict, node)]
        self.nodes = self.shared["nodes"]
        self.first = not self.shared["solver_ids"]
        self.split = split
        self.solver_id = "solver"

    def items(self, node_type):
        items = self.builder.get_scene_items(type_filter=node_type)
        if self.solver is None:
            return items
        name = _short(self.solver.name)
        return [i for i in items if (_short(i.solver.name) == name if getattr(i, "solver", None) is not None
                                     else self.first or not self.split)]


# -----------------------------------------------------------------------
# Helpers
# -----------------------------------------------------------------------

def _load_zbuilder():
    """
    Load the Ziva plugin and import zBuilder.
    :return: The zBuilder.builders.ziva module.
    """
    try:
        if not cmds.pluginInfo("ziva", query=True, loaded=True):
            cmds.loadPlugin("ziva", quiet=True)
        import zBuilder.builders.ziva as ziva_builder
    except (RuntimeError, ImportError) as exc:
        raise RuntimeError("Ziva VFX (plugin 'ziva' and the zBuilder python package) is required "
                           "to read a Ziva rig: {}".format(exc))
    return ziva_builder


def _short(name):
    return name.split("|")[-1]


def _transform_of(name):
    """Transform of a shape name; the name itself for a transform or a name unknown to the scene."""
    if cmds.objExists(name) and cmds.nodeType(name) in ("nurbsCurve", "mesh"):
        return cmds.listRelatives(name, parent=True)[0]
    return name


def _mesh_of(item):
    return _short(item.association[0])


def _map_values(item, suffix):
    """Values of the zBuilder map of the item whose name ends with suffix (None when there is no such map)."""
    for parameter in item.parameters.get("map", []):
        if parameter.name.endswith(suffix):
            if parameter.values is None:
                parameter.retrieve_values()
            return list(parameter.values)
    return None


def _attr_value(capture, item, name):
    """
    Value of an attribute: from zBuilder, else (scene open) from the Ziva node.
    :return: The value, or _MISSING.
    """
    entry = item.attrs.get(name)
    if entry is not None:
        return entry["value"]
    plug = "{}.{}".format(item.name, name)
    if capture.scene and cmds.objExists(plug):
        return cmds.getAttr(plug)
    return _MISSING


def _record_keys(capture, node, attr, entity_id, remap=None, key_attr=None):
    """
    Store the animation keys of node.attr in the description (scene only, zBuilder does not capture keys).
    :param key_attr: Attribute name used in the key name when it differs from attr.
    """
    if not capture.scene:
        return
    keys = _curve_keys("{}.{}".format(node, attr))
    if not keys:
        return
    if remap and attr in remap:
        for key in keys:
            key[1] = remap[attr](key[1])
    capture.description["keys"][_key_name(entity_id, key_attr or attr)] = keys


def _curve_keys(curve):
    """
    Keys of an animation curve, or of the curve driving a plug.
    :return: [[time, value, in_tangent, out_tangent, in_angle, out_angle], ...], [] when there is none.
    """
    return rig_scene.curve_keys(curve)


def _read_attrs(capture, item, entity_id, names, remap=None):
    """
    Read the listed attributes of an item (values and keys).
    :return: Dict attribute name -> value, in FEMSolver convention.
    """
    attrs = {}
    for name in names:
        value = _attr_value(capture, item, name)
        if value is _MISSING:
            continue
        attrs[name] = remap[name](value) if remap and name in remap else value
        _record_keys(capture, item.name, name, entity_id, remap)
    capture.nodes.setdefault(_short(item.name).split(":")[-1], []).append((entity_id, attrs, item.name))
    return attrs


# -----------------------------------------------------------------------
# Rig parts
# -----------------------------------------------------------------------

def _read_solver(capture):
    """Solver entry of the capture's zSolver in description "solvers" (the first one is also "solver")."""
    description = capture.description
    solvers = capture.items("zSolver")
    if not solvers:
        raise RuntimeError("No zSolver in the captured rig")
    transforms = capture.items("zSolverTransform")
    name = _short(transforms[0].name if transforms else solvers[0].name)
    capture.solver_id = solver_id(name, capture.shared["solver_ids"])
    capture.shared["solver_ids"].append(capture.solver_id)
    entry = {"id": capture.solver_id, "name": name, "attrs": {}, "transform": None}
    if capture.first:
        description["solver"] = entry
    description.setdefault("solvers", []).append(entry)
    entry["attrs"] = _read_attrs(capture, solvers[0], capture.solver_id, SOLVER_ATTRS)

    if not transforms:
        return
    item = transforms[0]
    xform = item.name
    transform_id = "solverTransform" + capture.solver_id[len("solver"):]
    transform = {"parent": None, "rotateOrder": 0}
    if capture.scene:
        for channel in SOLVER_XFORM_CHANNELS:
            plug = "{}.{}".format(xform, channel)
            source = cmds.listConnections(plug, source=True, destination=False)
            if source and not cmds.nodeType(source[0]).startswith("animCurve"):
                cmds.warning("[ZivaReader] {} is driven by {}: only its value at the start frame is copied".format(
                    plug, source[0]))
            _record_keys(capture, xform, channel, transform_id)
        parent = cmds.listRelatives(xform, parent=True, fullPath=True)
        transform["parent"] = parent[0] if parent else None
        transform["rotateOrder"] = cmds.getAttr(xform + ".rotateOrder")
        transform["t"] = list(cmds.getAttr(xform + ".translate")[0])
        transform["r"] = list(cmds.getAttr(xform + ".rotate")[0])
        transform["s"] = list(cmds.getAttr(xform + ".scale")[0])
    else:
        def vector(prefix, default):
            return [item.attrs.get(prefix + axis, {"value": default})["value"] for axis in "XYZ"]
        transform["t"] = vector("translate", 0.0)
        transform["r"] = vector("rotate", 0.0)
        transform["s"] = vector("scale", 1.0)
    transform["attrs"] = _read_attrs(capture, item, transform_id, SOLVER_TRANSFORM_ATTRS)
    entry["transform"] = transform


def _ordered_layers(capture, materials):
    """Material layers of one body, base first (the iGeo / oGeo chain in a scene, the zBuilder order in a file)."""
    if not capture.scene or len(materials) < 2:
        return materials
    by_name = dict((m.name, m) for m in materials)

    def is_base(name):
        sources = cmds.listConnections(name + ".iGeo", source=True, destination=False) or []
        return bool(sources) and cmds.nodeType(sources[0]) in ("zTet", "zCloth")

    bases = [m for m in materials if is_base(m.name)]
    if not bases:
        return materials
    chain = [bases[0]]
    while True:
        following = [by_name[n] for n in (cmds.listConnections(chain[-1].name + ".oGeo", source=False,
                                                                 destination=True) or [])
                     if n in by_name]
        if not following:
            break
        chain.append(following[0])
    return chain + [m for m in materials if m not in chain]


def _read_layers(capture, body_id, materials):
    layers = []
    for index, item in enumerate(_ordered_layers(capture, materials)):
        layer_id = "layer:{}:{}".format(body_id, index)
        layers.append({"id": layer_id, "attrs": _read_attrs(capture, item, layer_id, MATERIAL_ATTRS),
                       "weights": _map_values(item, "weightList[0].weights") if index else None})
    return layers


def _group_by_mesh(items):
    groups = {}
    for item in items:
        groups.setdefault(_mesh_of(item), []).append(item)
    return groups


def _parent_tissue_mesh(capture, item, mesh_of_node):
    """
    Mesh of the parent tissue of a zTissue (Ziva subtissue: parent.oChildTissue -> child.iParentTissue).
    zBuilder resolves the parent into item.parent_tissue (scene or file); the scene connection is the fallback.
    :param mesh_of_node: Dict zTissue node name -> mesh name.
    :return: Parent mesh name, or None for a full tissue.
    """
    parent = getattr(item, "parent_tissue", None)
    if parent is not None and not isinstance(parent, str):
        return _mesh_of(parent)
    if isinstance(parent, str) and _short(parent) in mesh_of_node:
        return mesh_of_node[_short(parent)]
    plug = item.name + ".iParentTissue"
    if capture.scene and cmds.objExists(plug):
        for source in cmds.listConnections(plug, source=True, destination=False) or []:
            if _short(source) in mesh_of_node:
                return mesh_of_node[_short(source)]
            cmds.warning("[ZivaReader] parent tissue {} of {} is not in the captured rig".format(source, item.name))
    return None


def _read_bodies(capture):
    description = capture.description
    mesh_of_node = dict((_short(i.name), _mesh_of(i)) for i in capture.items("zTissue"))
    materials = _group_by_mesh(capture.items("zMaterial"))
    tets = _group_by_mesh(capture.items("zTet"))
    cloths = _group_by_mesh(capture.items("zCloth"))
    for item in capture.items("zTissue"):
        mesh = _mesh_of(item)
        tissue_id = "tissue:" + mesh
        tet_attrs = {}
        tet_weights = None
        tet_id = "tets:" + mesh
        if mesh in tets:
            tet_attrs = _read_attrs(capture, tets[mesh][0], tet_id, TET_ATTRS)
            # surface refinement map: per vertex multiplier of surfaceRefinement (Ziva: unpainted = 0)
            tet_weights = _map_values(tets[mesh][0], "weightList[0].weights")
        description["tissues"].append({
            "id": tissue_id, "mesh": mesh, "solver": capture.solver_id,
            "parent_tissue": _parent_tissue_mesh(capture, item, mesh_of_node),
            "attrs": _read_attrs(capture, item, tissue_id, TISSUE_ATTRS, _REMAP_TISSUE),
            "tets": {"id": tet_id, "attrs": tet_attrs, "weights": tet_weights},
            "layers": _read_layers(capture, mesh, materials.get(mesh, [])),
            "fibers": []})
    for item in capture.items("zCloth"):
        mesh = _mesh_of(item)
        cloth_id = "cloth:" + mesh
        description["cloths"].append({
            "id": cloth_id, "mesh": mesh, "solver": capture.solver_id,
            "attrs": _read_attrs(capture, item, cloth_id, CLOTH_ATTRS),
            "layers": _read_layers(capture, mesh, materials.get(mesh, []))})
    for item in capture.items("zBone"):
        mesh = _mesh_of(item)
        bone_id = bone_entry_id(description, mesh, capture.solver_id)
        description["bones"].append({"id": bone_id, "mesh": mesh, "solver": capture.solver_id,
                                     "attrs": _read_attrs(capture, item, bone_id, BONE_ATTRS)})
    for item in capture.items("zAttachment"):
        attachment_id = "attachment:{}".format(len(description["attachments"]))
        attrs = _read_attrs(capture, item, attachment_id, ATTACH_ATTRS, _REMAP_ATTACHMENT)
        if disable_none_attachment(attrs):
            cmds.warning("[ZivaReader] {} has attachmentMode none: converted with envelope 0 (it does not pull)".format(
                item.name))
        description["attachments"].append({
            "id": attachment_id, "source": _short(item.association[0]), "target": _short(item.association[1]),
            "solver": capture.solver_id, "attrs": attrs, "weights": _map_values(item, "weightList[0].weights")})


def _excitation_driver(capture, item):
    """Plug driving the fiber excitation (utility node, not an animation curve nor a Ziva node), or None."""
    plug = item.name + ".excitation"
    if capture.scene:
        sources = cmds.listConnections(plug, source=True, destination=False, plugs=True,
                                       skipConversionNodes=True) or []
        sources = [s for s in sources if not cmds.nodeType(s).startswith(("animCurve", "z"))]
    else:
        sources = list(getattr(item, "connections", {}).get(plug, []))
        sources = [s for s in sources if s.split(".")[0] != item.name + "_excitation"]     # Maya's animation curve
    return sources[0] if sources else None


def _read_fibers(capture):
    description = capture.description
    tissues = dict((t["mesh"], t) for t in description["tissues"])
    loas = {}
    for item in capture.items("zLineOfAction"):
        if item.fiber_item is not None:
            loas.setdefault(item.fiber_item.name, []).append(item)
    for item in capture.items("zFiber"):
        mesh = _mesh_of(item)
        if mesh not in tissues:
            cmds.warning("[ZivaReader] fiber {} is on {} which is not a tissue, skipped".format(item.name, mesh))
            continue
        fiber_id = "fiber:{}:{}".format(mesh, len(tissues[mesh]["fibers"]))
        loa = None
        if loas.get(item.name):
            loa_item = loas[item.name][0]
            loa_id = "loa:{}:{}".format(mesh, len(tissues[mesh]["fibers"]))
            curves = [_short(_transform_of(c)) for c in loa_item.association]
            loa = {"id": loa_id, "curves": curves, "attrs": _read_attrs(capture, loa_item, loa_id, LOA_ATTRS)}
        tissues[mesh]["fibers"].append({
            "id": fiber_id, "name": item.name,
            "attrs": _read_attrs(capture, item, fiber_id, FIBER_ATTRS),
            "end_points": _map_values(item, "endPoints") or [],
            "weights": _map_values(item, "weightList[0].weights") or [],
            "driver": _excitation_driver(capture, item), "line_of_action": loa})


def _painted_weights(capture, item, mesh):
    """Per vertex weights painted on a node, read from the scene (zBuilder has no map for zRestShape). None when unpainted."""
    if not capture.scene:
        return None
    # a sparse multi (Maya does not store the weights left at 1) is read by its indices, not as a dense range
    values = rig_scene.read_weights(item.name, cmds.polyEvaluate(mesh, vertex=True))
    return None if values is None or all(v == 1.0 for v in values) else values


def _body_solver(description, mesh):
    """Solver id of the tissue / cloth / first bone of a mesh in the description, None when it is no body."""
    for section in ("tissues", "cloths", "bones"):
        for body in description[section]:
            if body["mesh"] == mesh:
                return body.get("solver")
    return None


def _read_rest_shapes(capture):
    description = capture.description
    for item in capture.items("zRestShape"):
        capture.shared["captured"].add(item.name)
        rest_id = "restShape:{}".format(_mesh_of(item))
        targets = [_short(t) for t in item.targets]
        weights = []
        if capture.scene:
            indices = cmds.getAttr(item.name + ".target", multiIndices=True) or []
            for position, target_index in enumerate(indices):
                attr = "targetWeight[{}]".format(target_index)
                weights.append(cmds.getAttr("{}.{}".format(item.name, attr)))
                _record_keys(capture, item.name, attr, rest_id, key_attr="targetWeight[{}]".format(position))
        else:
            for target in targets:
                entry = item.attrs.get(target)
                weights.append(entry["value"] if entry else 1.0)
        description["rest_shapes"].append({
            "id": rest_id, "mesh": _mesh_of(item), "solver": capture.solver_id, "targets": targets,
            "target_weights": weights,
            "attrs": _read_attrs(capture, item, rest_id, REST_SHAPE_ATTRS),
            "weights": _painted_weights(capture, item, _mesh_of(item))})


def _read_uncaptured_rest_shapes(capture):
    """
    zRestShape nodes zBuilder failed to capture ("Failed to populate node ... skipped", e.g. on a target weight
    alias it cannot parse): read them straight from the scene so that no rest shape is dropped silently.
    """
    if not capture.scene:
        return
    for node in cmds.ls(type="zRestShape") or []:
        if node in capture.shared["captured"]:
            continue
        geometry = cmds.deformer(node, query=True, geometry=True) or []
        if not geometry:
            cmds.warning("[ZivaReader] {} deforms no geometry, skipped".format(node))
            continue
        mesh = _short(_transform_of(geometry[0]))
        rest_id = "restShape:{}".format(mesh)
        targets, weights = [], []
        for position, target_index in enumerate(cmds.getAttr(node + ".target", multiIndices=True) or []):
            sources = cmds.listConnections("{}.target[{}]".format(node, target_index), source=True,
                                           destination=False) or []
            targets.append(_short(sources[0]) if sources else "")
            attr = "targetWeight[{}]".format(target_index)
            weights.append(cmds.getAttr("{}.{}".format(node, attr)))
            _record_keys(capture, node, attr, rest_id, key_attr="targetWeight[{}]".format(position))
        attrs = {}
        for name in REST_SHAPE_ATTRS:
            if cmds.attributeQuery(name, node=node, exists=True):
                attrs[name] = cmds.getAttr("{}.{}".format(node, name))
                _record_keys(capture, node, name, rest_id)
        values = rig_scene.read_weights(node, cmds.polyEvaluate(mesh, vertex=True))
        painted = None if values is None or all(v == 1.0 for v in values) else values
        capture.shared["captured"].add(node)
        cmds.warning("[ZivaReader] {} read from the scene (zBuilder could not capture it): mesh {}, targets {}, "
                     "weights {}".format(node, mesh, targets, weights))
        capture.description["rest_shapes"].append({
            "id": rest_id, "mesh": mesh, "solver": _body_solver(capture.description, mesh), "targets": targets,
            "target_weights": weights, "attrs": attrs, "weights": painted})


def _rivet_locator(node):
    """
    Locator of a zRivetToBone (zRivetToBone.segments -> zRivetToBoneLocator shape), display only in Ziva.

    :return: {"name", "parent", "t", "r", "s"} with the name ending "_zRivet" turned into "_tRivet" and no handle
             offset (t / r / s None), None when the scene has no such locator.
    """
    if not cmds.objExists(node + ".segments"):
        return None
    shapes = cmds.listConnections(node + ".segments", source=False, destination=True, shapes=True,
                                  type="zRivetToBoneLocator") or []
    if not shapes:
        return None
    xform = cmds.listRelatives(shapes[0], parent=True, fullPath=True)[0]
    name = _short(xform)
    if name.endswith("_zRivet"):
        name = name[:-len("_zRivet")] + "_tRivet"
    parent = cmds.listRelatives(xform, parent=True, fullPath=True)
    return {"name": name, "parent": _short(parent[0]) if parent else None, "t": None, "r": None, "s": None}


def _rivet_solver(capture, curve, bone):
    """
    Solver id of a rivet: the solver of the tissue whose fiber line of action uses the curve, else the solver of the
    first bone of its bone mesh, else the first solver.
    """
    description = capture.description
    for tissue in description["tissues"]:
        for fiber in tissue["fibers"]:
            if curve in ((fiber.get("line_of_action") or {}).get("curves") or []):
                return tissue.get("solver")
    return _body_solver(description, bone) or capture.shared["solver_ids"][0]


def _read_rivets(capture):
    captured = capture.shared["captured"]
    for item in capture.items("zRivetToBone"):
        if not item.association:
            # rivetMesh disconnected: its bone mesh is no longer in the scene (Ziva keeps a copy in the rivet)
            cmds.warning("[ZivaReader] rivet {} skipped: its bone mesh is no longer in the scene".format(item.name))
            captured.add(item.name)
            continue
        rivet_id = "rivet:{}".format(len(capture.description["rivets"]))
        cvs = [int(i) for i in item.cv_indices]
        rivet = {"id": rivet_id, "curve": _short(item.curve), "cvs": cvs,
                 "bone": _short(_transform_of(item.association[0])),
                 "attrs": _read_attrs(capture, item, rivet_id, RIVET_ATTRS)}
        rivet["solver"] = _rivet_solver(capture, rivet["curve"], rivet["bone"])
        if capture.scene:
            rivet["locator"] = _rivet_locator(item.name)
        captured.add(item.name)
        capture.description["rivets"].append(rivet)


def _read_other_rivets(capture):
    """
    zBuilder only finds the rivets in the solver's history (curves already driving a line of action): read the
    other zRivetToBone of the scene directly, once every solver is read.
    """
    if not capture.scene:
        return
    captured = capture.shared["captured"]
    for node in cmds.ls(type="zRivetToBone") or []:
        if node in captured:
            continue
        geometry = cmds.deformer(node, query=True, geometry=True) or []
        bone = cmds.listConnections(node + ".rivetMesh", source=True, destination=False, shapes=True) or []
        cvs = [int(i) for i in (cmds.getAttr(node + ".cvIndices") or [])]
        if not (geometry and bone and cvs):
            cmds.warning("[ZivaConverter] rivet {} skipped: no curve, bone or CV".format(node))
            continue
        curve = _transform_of(geometry[0])
        attrs = dict((a, cmds.getAttr("{}.{}".format(node, a))) for a in RIVET_ATTRS
                     if cmds.attributeQuery(a, node=node, exists=True))
        capture.description["rivets"].append({
            "id": "rivet:{}".format(len(capture.description["rivets"])), "curve": _short(curve), "cvs": cvs,
            "bone": _short(_transform_of(bone[0])), "attrs": attrs, "locator": _rivet_locator(node),
            "solver": _rivet_solver(capture, _short(curve), _short(_transform_of(bone[0])))})


def _field_attrs(capture, field_item, field):
    """
    Scalar attributes needed to recreate a Maya field: the keyable / channel box attributes of the field node and
    the TRS of its transform when the field is in the scene, else the zBuilder attributes of the Field item.
    :param field_item: zBuilder Field item or None.
    :param field: Field node name.
    :return: Dict attribute name -> value.
    """
    attrs = {}
    if cmds.objExists(field):
        nodes = [field]
        parent = cmds.listRelatives(field, parent=True) if cmds.objectType(field) != "transform" else None
        if parent:
            nodes.append(parent[0])
        for node in nodes:
            names = set(cmds.listAttr(node, keyable=True, scalar=True) or [])
            names.update(cmds.listAttr(node, channelBox=True, scalar=True) or [])
            for name in sorted(names):
                # ramp / compound children (axialMagnitude.axialMagnitude_FloatValue) are not plain plugs
                if "." in name or not cmds.objExists("{}.{}".format(node, name)):
                    continue
                value = cmds.getAttr("{}.{}".format(node, name))
                if isinstance(value, (int, float, bool)):
                    attrs[name] = value
        return attrs
    if field_item is not None:
        for name, entry in field_item.attrs.items():
            if isinstance(entry["value"], (int, float, bool)):
                attrs[name] = entry["value"]
    return attrs


def _field_nodes(field):
    """The field node and, when it is a shape, its transform (the attributes may live on either)."""
    nodes = [field]
    if cmds.objectType(field) != "transform":
        nodes.extend(cmds.listRelatives(field, parent=True) or [])
    return nodes


def _field_ramps(field):
    """
    Ramp attributes of a field in the scene (falloffCurve, axialMagnitude, curveRadius...): multi compounds whose
    children are <ramp>_Position / <ramp>_FloatValue / <ramp>_Interp.
    :return: Dict ramp name -> [[position, value, interpolation], ...] in logical index order.
    """
    ramps = {}
    if not cmds.objExists(field):
        return ramps
    for name in cmds.listAttr(field) or []:
        if "." in name or not cmds.attributeQuery(name, node=field, multi=True):
            continue
        children = cmds.attributeQuery(name, node=field, listChildren=True) or []
        suffixes = [name + "_Position", name + "_FloatValue", name + "_Interp"]
        if any(s not in children for s in suffixes):
            continue
        entries = []
        for index in cmds.getAttr("{}.{}".format(field, name), multiIndices=True) or []:
            element = "{}.{}[{}]".format(field, name, index)
            entries.append([cmds.getAttr("{}.{}".format(element, s)) for s in suffixes])
        ramps[name] = entries
    return ramps


def _record_field_keys(capture, field, attrs, node_id):
    """Animation keys of the scalar attributes of a field (magnitude, translate...), stored under node_id."""
    if not cmds.objExists(field):
        return
    for name in attrs:
        for node in _field_nodes(field):
            if cmds.attributeQuery(name, node=node, exists=True):
                _record_keys(capture, node, name, node_id)
                break


def _read_fields(capture):
    """Fields connected to the bodies through zFieldAdaptor nodes (one adaptor per Maya field)."""
    description = capture.description
    mesh_of_node = {}
    for item in capture.items("zTissue") + capture.items("zCloth"):
        mesh_of_node[_short(item.name)] = _mesh_of(item)
    field_items = dict((_short(item.name), item) for item in capture.items(list(FIELD_TYPES)))
    for item in capture.items("zFieldAdaptor"):
        field = item.input_field
        if not field:
            cmds.warning("[ZivaReader] field adaptor {} has no field, skipped".format(item.name))
            continue
        bodies = [mesh_of_node[_short(b)] for b in item.output_bodies if _short(b) in mesh_of_node]
        if not bodies:
            cmds.warning("[ZivaReader] field adaptor {} drives no tissue or cloth, skipped".format(item.name))
            continue
        field_item = field_items.get(_short(field))
        if cmds.objExists(field):
            field_type = cmds.nodeType(field)
        elif field_item is not None:
            field_type = field_item.type
        else:
            cmds.warning("[ZivaReader] field {} is neither in the scene nor captured, skipped".format(field))
            continue
        field_id = "field:" + _short(item.name)
        if any(f["id"] == field_id for f in description["fields"]):
            cmds.warning("[ZivaReader] field adaptor {} drives bodies of several solvers: read in the first "
                         "one".format(item.name))
            continue
        node_id = "fieldnode:" + _short(field)
        field_attrs = _field_attrs(capture, field_item, field)
        _record_field_keys(capture, field, field_attrs, node_id)
        description["fields"].append({
            "id": field_id, "node_id": node_id, "field": _short(field), "field_type": field_type,
            "solver": capture.solver_id,
            "field_attrs": field_attrs, "field_ramps": _field_ramps(field), "bodies": bodies,
            "attrs": _read_attrs(capture, item, field_id, FIELD_ADAPTOR_ATTRS)})


def _orphan_curves():
    """Time animation curves connected to nothing, as (curve, node part, attribute part) of '<node>_<attribute>'."""
    for curve in cmds.ls(type=("animCurveTU", "animCurveTL", "animCurveTA")) or []:
        if cmds.listConnections(curve + ".output", source=False, destination=True):
            continue
        base, _, attr = curve.split(":")[-1].rpartition("_")
        if base:
            yield curve, base, attr


def _legacy_target(capture, base, attr):
    """
    Converted attribute of the Ziva node named base (without namespace) matching an orphan curve.
    :return: (entity id, attrs dict, attribute), None when the node has no such converted, undriven attribute.
    """
    for entity_id, attrs, node in capture.nodes.get(base, []):
        # Maya numbers the clashing curve names: '<node>_<attribute>1'
        for name in (attr, attr.rstrip("0123456789")):
            if name in attrs and not cmds.listConnections("{}.{}".format(node, name), source=True, destination=False):
                return entity_id, attrs, name
    return None


def _recover_legacy_runup(capture):
    """
    Rigs made before zSolver.runupWeight keyed their runup on every node; importing such a rig under a namespace leaves
    the curves ('<node>_<attribute>') connected to nothing, and the nodes at their value of the runup start. Every
    attribute takes the value of its curve at the end of the animation, the runup ramps (from the neutral value of
    _LEGACY_RUNUP) become the solver runupWeight and its affect flags, the per-frame solver attributes keep their keys.
    """
    description = capture.description
    end = cmds.playbackOptions(query=True, animationEndTime=True)
    ramps = []
    flags = set()
    reduced = set()
    count = 0
    for curve, base, attr in _orphan_curves():
        target = _legacy_target(capture, base, attr)
        if target is None:
            if base in capture.nodes:
                cmds.warning("[ZivaReader] animation curve {} connected to nothing: {}.{} is not converted or "
                             "already driven, curve ignored".format(curve, base, attr))
            continue
        entity_id, attrs, attr = target
        keys = _curve_keys(curve)
        if not keys:
            continue
        count += 1
        final = cmds.keyframe(curve, query=True, eval=True, time=(end,))[0]
        attrs[attr] = type(attrs[attr])(final) if isinstance(attrs[attr], (bool, int)) else final
        if len(set(k[1] for k in keys)) == 1:
            continue
        neutral, flag = _LEGACY_RUNUP.get(attr, (None, None))
        if flag and abs(keys[0][1] - neutral) < 1e-6 and abs(final - neutral) < 1e-6:
            cmds.warning("[ZivaReader] {}: the legacy runup ramp {} ends at its neutral value, it cannot be normalised: "
                         "ramp ignored".format(curve, attr))
            reduced.add(attr)
        elif flag and abs(keys[0][1] - neutral) < 1e-6:
            ramps.append((curve, keys, neutral, final))
            flags.add(flag)
        elif entity_id in capture.shared["solver_ids"] and attr in _LEGACY_KEYED_SOLVER:
            description["keys"][_key_name(entity_id, attr)] = keys
        else:
            reduced.add(attr)
    if not count:
        return
    message = "{} animation curves connected to nothing read back (legacy runup), values taken at frame {}".format(
        count, end)
    weight_key = _key_name(capture.shared["solver_ids"][0], "runupWeight")
    if ramps and weight_key in description["keys"]:
        cmds.warning("[ZivaReader] zSolver.runupWeight is keyed: the legacy runup ramps are not folded into it")
    elif ramps:
        # one runupWeight for every ramp: the longest one, normalised to [0, 1]
        curve, keys, neutral, final = max(ramps, key=lambda r: (r[1][-1][0] - r[1][0][0], r[1][-1][0]))
        description["keys"][weight_key] = [[k[0], (k[1] - neutral) / (final - neutral)] + k[2:] for k in keys]
        for flag in flags:
            description["solver"]["attrs"][flag] = True
        spans = sorted(set((r[1][0][0], r[1][-1][0]) for r in ramps))
        message += "; runupWeight keyed {} -> {} from {}, {}".format(keys[0][0], keys[-1][0], curve, sorted(flags))
        if len(spans) > 1:
            message += "; the ramps span {}: all follow the longest one".format(spans)
    if reduced:
        message += "; {} keep only their final value (not animated by FEMSolver)".format(sorted(reduced))
    cmds.warning("[ZivaReader] " + message)


def _describe(capture, with_fibers):
    """Read the rig of the capture's solver into the shared description."""
    _read_solver(capture)
    _read_bodies(capture)
    if with_fibers:
        _read_fibers(capture)
    _read_rest_shapes(capture)
    if with_fibers:
        _read_rivets(capture)
    _read_fields(capture)
    return capture.description


def _finish(capture, with_fibers):
    """Once every solver is read (first capture): what zBuilder does not capture, the legacy runup."""
    if capture.scene:
        _read_uncaptured_rest_shapes(capture)
        if with_fibers:
            _read_other_rivets(capture)
        _recover_legacy_runup(capture)
    return capture.description


def _solver_start(solver):
    """Start frame of a zSolver (its zSolverTransform), the playback minimum time without one."""
    parent = cmds.listRelatives(solver, parent=True) or []
    if parent and cmds.objExists(parent[0] + ".startFrame"):
        return cmds.getAttr(parent[0] + ".startFrame")
    return cmds.playbackOptions(query=True, minTime=True)


# -----------------------------------------------------------------------
# Entry points
# -----------------------------------------------------------------------

def read_scene(with_fibers=True, start_frame=None):
    """
    Capture the Ziva rig of the open scene with zBuilder, at the start frame.
    :param with_fibers: False to skip the fibers, lines of action and rivets.
    :param start_frame: Capture frame of every solver, the start frame of each zSolverTransform when None.
    :return: Description (legacy layout, see serialize.from_description), animation keys included.
    """
    ziva_builder = _load_zbuilder()
    solvers = cmds.ls(type="zSolver") or []
    if not solvers:
        raise RuntimeError("No zSolver in the scene")
    selection = cmds.ls(selection=True, long=True)
    captures = []
    for solver in solvers:
        # zBuilder retrieves the items of one solver (its history), at the solver's start frame
        cmds.currentTime(start_frame if start_frame is not None else _solver_start(solver))
        builder = ziva_builder.Ziva()
        builder.retrieve_from_scene(solver)
        item = [i for i in builder.get_scene_items(type_filter="zSolver") if _short(i.name) == _short(solver)]
        capture = _Capture(builder, True, item[0] if item else None, captures[0].shared if captures else None)
        _describe(capture, with_fibers)
        captures.append(capture)
    cmds.currentTime(start_frame if start_frame is not None else _solver_start(solvers[0]))
    if selection:
        cmds.select(selection, replace=True)
    else:
        cmds.select(clear=True)
    return _finish(captures[0], with_fibers)


def read_zbuilder_file(path, with_fibers=True):
    """
    Read a .zBuilder file (no Ziva scene needed, but the Ziva plugin must load). The animation keys and the
    attributes that zBuilder does not store are not available in a file.
    :param path: .zBuilder file.
    :param with_fibers: False to skip the fibers, lines of action and rivets.
    :return: Description (legacy layout, see serialize.from_description).
    """
    ziva_builder = _load_zbuilder()
    import zBuilder.builders.serialize as serialize
    builder = ziva_builder.Ziva()
    serialize.read(path, builder)
    captures = []
    for solver in builder.get_scene_items(type_filter="zSolver") or [None]:
        capture = _Capture(builder, False, solver, captures[0].shared if captures else None, split=True)
        _describe(capture, with_fibers)
        captures.append(capture)
    return _finish(captures[0], with_fibers)
