"""
fem_actions.py - Logic behind the FEM main menu (one function per action).

Every action drives the `fem` / `femExport` plugin commands with the current
selection. No UI code here (see ui/fem_menu.py).
"""
import os
import re

import maya.cmds as cmds
import maya.api.OpenMaya as om
import maya.mel as mel

from ..utils.maya_utils import ensure_artisan, fem_log_path

_LOG_PREFIX = "[FEMSolver]"
_SOLVER_TRANSFORM_TYPE = "tSolverTransform"

# Proximity tool options (optionVar name, reference default)
PROXIMITY_RADIUS = ("femProximityRadius", 0.25)
PAINT_PROXIMITY_MIN = ("femPaintProximityMin", 0.5)
PAINT_PROXIMITY_MAX = ("femPaintProximityMax", 2.0)
MATERIAL_PROXIMITY_MIN = ("femMaterialProximityMin", 0.5)
MATERIAL_PROXIMITY_MAX = ("femMaterialProximityMax", 2.0)
MATERIAL_PROXIMITY_TARGETS = ("femMaterialProximityTargets", 0)   # 0 muscles and bones, 1 muscles, 2 bones
MATERIAL_PROXIMITY_REVERSE = ("femMaterialProximityReverse", 0)

# Rig transfer options (optionVar name, default): search regex / replacement of the mirror and of the paste
MIRROR_SEARCH = ("femMirrorSearch", "*_L")
MIRROR_REPLACE = ("femMirrorReplace", "*_R")
MIRROR_AXIS = ("femMirrorAxis", "x")
MIRROR_CENTER = ("femMirrorCenter", "")       # empty: every mesh matched by neither side is central
PASTE_SEARCH = ("femPasteSearch", "")
PASTE_REPLACE = ("femPasteReplace", "")
PASTE_CENTER = ("femPasteCenter", "")         # empty: every mesh left unchanged by the search is central
PASTE_AXIS = ("femPasteAxis", "x")            # mirror axis of the central maps, "off" pastes them as is
PASTE_ONTO_PARTS = ("femPasteOntoParts", "layers,fibers,tets,attachments")   # rig.paste_onto.PARTS, comma separated
PASTE_ONTO_PLACEMENT = ("femPasteOntoPlacement", "world")        # "world" (closest point) or "aligned" (bbox)

# Node types that can sit in a mesh deformation chain (tail -> head walk)
_CHAIN_TYPES = ("tEmbedder", "tAttachment", "tFiber", "tRestShape", "tCollisionMap", "tMaterial", "tTets", "tFatProject")
_INPUT_RE = re.compile(r"\.outputGeometry\[(\d+)\]")


# -----------------------------------------------------------------------
# Helpers
# -----------------------------------------------------------------------

def _error(msg):
    om.MGlobal.displayError("{} {}".format(_LOG_PREFIX, msg))


def _warn(msg):
    cmds.warning("{} {}".format(_LOG_PREFIX, msg))


def _quote(names):
    return " ".join('"{}"'.format(n) for n in names)


def _run_fem(command):
    """
    Execute a MEL command string and report failures in the Script Editor.
    :param command: MEL command to evaluate.
    :return: True on success, False if Maya raised an error.
    """
    try:
        mel.eval(command)
    except RuntimeError as exc:
        _error("'{}' failed: {}".format(command, exc))
        return False
    return True


def _selected_meshes(ordered=False):
    """
    Return the transforms of the selected meshes (selection order kept).
    Shapes are resolved to their parent transform.
    :param ordered: use the click order (orderedSelection) instead of the selection list order.
    """
    result = []
    selection = cmds.ls(orderedSelection=True, long=False) if ordered else cmds.ls(selection=True, long=False)
    for node in selection or []:
        if cmds.nodeType(node) == "mesh":
            node = (cmds.listRelatives(node, parent=True) or [node])[0]
        shapes = cmds.listRelatives(node, shapes=True, noIntermediate=True, type="mesh") or []
        if shapes and node not in result:
            result.append(node)
    return result


def _require_meshes(label):
    meshes = _selected_meshes()
    if not meshes:
        _warn("Select at least one mesh to {}.".format(label))
    return meshes


def _visible_shape(transform):
    shapes = cmds.listRelatives(transform, shapes=True, noIntermediate=True, type="mesh") or []
    return shapes[0] if shapes else None


def _sim_mesh(transform):
    """
    Mesh carrying the deformer stack of a body: the sim mesh of a combined body (fat, `-tissue -parts`) when one of its
    sources (inner, outer, part) is given, the mesh itself otherwise. The sources only hold a tSplit; every map is on the
    sim mesh (docs/theory/fat.rst, "One combined sim mesh").
    """
    from ..rig import scene
    return scene.sim_mesh_of(transform) or transform


def _chain_nodes(transform):
    """
    Walk the deformation chain upstream from the mesh visible shape.
    Only FEM chain node types are followed (never listHistory: it leaks into
    other meshes through shared attachments).
    :param transform: Mesh transform; a source of a combined body gives the chain of its sim mesh.
    :return: List of (node, node_type) from the tail (closest to the shape) to the head.
    """
    transform = _sim_mesh(transform)
    shape = _visible_shape(transform)
    if not shape:
        return []
    found = []
    plug = (cmds.listConnections(shape + ".inMesh", source=True, destination=False, plugs=True) or [None])[0]
    visited = set()
    while plug:
        node = plug.split(".")[0]
        node_type = cmds.nodeType(node)
        if node_type not in _CHAIN_TYPES or node in visited:
            break
        visited.add(node)
        found.append((node, node_type))
        match = _INPUT_RE.search(plug)
        index = int(match.group(1)) if match else 0
        plug = (cmds.listConnections("{}.input[{}].inputGeometry".format(node, index),
                                     source=True, destination=False, plugs=True) or [None])[0]
    return found


def _selected_paint_meshes():
    """
    Meshes to paint from the selection: the selected meshes (a source of a combined body gives its sim mesh) and the sim
    mesh of a selected tFat, tissue... node.
    """
    meshes = []
    for mesh in _selected_meshes():
        sim = _sim_mesh(mesh)
        if sim not in meshes:
            meshes.append(sim)
    for node in cmds.ls(selection=True, long=False) or []:
        if cmds.nodeType(node) in ("tFat", "tTissue"):
            for mesh in cmds.femQuery(node, mesh=True) or []:
                if mesh not in meshes:
                    meshes.append(mesh)
    return meshes


def _resolve_target(node_type, label):
    """
    Resolve (mesh_transform, node) to paint for a given FEM node type.
    Accepts either a selected mesh (the source of a combined body, the fat: its sim mesh is painted) or a selected node
    of that type.
    :param node_type: tMaterial, tAttachment or tTets.
    :param label: Human readable label for messages.
    :return: (transform, node) or (None, None).
    """
    selection = cmds.ls(selection=True, long=False) or []
    for node in selection:
        if cmds.nodeType(node) != node_type:
            continue
        if node_type == "tMaterial" and _is_base_material(node):
            _warn(_BASE_MATERIAL_MSG.format(node))
            return None, None
        geometry = cmds.deformer(node, query=True, geometry=True) or []
        if not geometry:
            _warn("{} has no output mesh: select the mesh instead.".format(node))
            return None, None
        shape = geometry[0]
        transform = (cmds.listRelatives(shape, parent=True) or [shape])[0]
        return transform, node

    meshes = _selected_paint_meshes()
    if not meshes:
        _warn("Select a mesh (or a {} node) to paint {}.".format(node_type, label))
        return None, None
    nodes = [n for n, t in _chain_nodes(meshes[0]) if t == node_type]
    if node_type == "tAttachment":
        nodes = _attachments_with_source(nodes, meshes[0])
    if node_type == "tMaterial":
        nodes = [n for n in nodes if not _is_base_material(n)]
        if not nodes:
            _warn(_BASE_MATERIAL_MSG.format(meshes[0]))
            return None, None
    if not nodes:
        _warn("{} has no {} node.".format(meshes[0], node_type))
        return None, None
    # _chain_nodes goes tail (shape side) -> head: the layer created last is the one nearest the shape.
    return meshes[0], nodes[0]


_BASE_MATERIAL_MSG = ("{}: the base material is uniform (weights always 1) and cannot be painted. "
                      "Add a layer with FEM > Material Layer and paint the layer.")


def _is_base_material(node):
    """The base tMaterial receives its payload from tTets (layers receive it from another tMaterial or a tFiber)."""
    sources = cmds.listConnections(node + ".iGeo", source=True, destination=False) or []
    return not any(cmds.nodeType(s) in ("tMaterial", "tFiber", "tRestShape", "tCollisionMap") for s in sources)


# Deformers of the sim mesh of a body: on a combined body (fat, -tissue -parts) their maps are painted on the combined sim mesh
_SIM_MAP_TYPES = ("tMaterial", "tAttachment", "tTets", "tFiber", "tCollisionMap", "tRestShape")
# Show Source Alone: the source shown alone (long name), its sim mesh, the panels isolated, the label of its paint mask
_SOLO = {"source": None, "sim": None, "panels": [], "label": ""}
_PAINT_GUARD = {"job": None}


def _paint_mesh(transform, node_type):
    """The mesh a map of node_type is painted on: the sim mesh of a combined body for the maps of its deformers (a source only
    holds a tSplit: Artisan would write its vertex ids into the map of the sim mesh), the mesh itself otherwise (the maps of a
    tFatProject / tRetopo are painted on the inner or its light mesh)."""
    return _sim_mesh(transform) if node_type in _SIM_MAP_TYPES else transform


def paint_selection(names):
    """
    The selection Artisan paints a map of the sim mesh on: a source of a combined body (the mesh or one of its components) is
    replaced by its sim mesh, the other names are kept, each name once.
    :param names: Selected objects or components.
    :return: List of names.
    """
    from ..rig import scene
    out = []
    for name in names:
        obj = name.split(".", 1)[0]
        if cmds.objExists(obj):
            transform = scene.transform_of(obj)
            sim = scene.sim_mesh_of(transform)
            if sim and scene.long_name(sim) != scene.long_name(transform):
                name = sim
        if name not in out:
            out.append(name)
    return out


def _guard_paint_selection():
    """SelectionChanged while a map of the sim mesh is painted: a source picked (the inner, the outer) gives its sim mesh."""
    from . import paint_mask
    if cmds.currentCtx() != paint_mask.CONTEXT:
        return
    painted = paint_mask._painted()
    if not painted or cmds.nodeType(painted[0]) not in _SIM_MAP_TYPES:
        return
    current = cmds.ls(selection=True) or []
    wanted = paint_selection(current)
    if wanted != current:
        cmds.select(wanted, replace=True)
        om.MGlobal.displayInfo("{} A map of a combined body is painted on its sim mesh: {} selected".format(
            _LOG_PREFIX, ", ".join(wanted)))


def _install_paint_guard():
    if cmds.about(batch=True):
        return
    job = _PAINT_GUARD["job"]
    if job is not None and cmds.scriptJob(exists=job):
        return
    _PAINT_GUARD["job"] = cmds.scriptJob(event=["SelectionChanged", _guard_paint_selection])


def source_range(source):
    """
    Range of a source in the sim mesh of its combined body (tPart order).
    :return: (sim mesh, first vertex, vertex count, first face, face count), None when source is not a source of a combined body.
    """
    from ..rig import scene
    parts = scene.part_meshes(source)
    sim = scene.sim_mesh_of(source)
    longs = [scene.long_name(p) for p in parts]
    if len(parts) < 2 or not sim or scene.long_name(source) not in longs:
        return None
    k = longs.index(scene.long_name(source))
    first_vertex = sum(cmds.polyEvaluate(p, vertex=True) for p in parts[:k])
    first_face = sum(cmds.polyEvaluate(p, face=True) for p in parts[:k])
    return sim, first_vertex, cmds.polyEvaluate(source, vertex=True), first_face, cmds.polyEvaluate(source, face=True)


def soloed_source():
    """The source shown alone by solo_source (short name), "" when none (its paint mask switched off elsewhere ends it too)."""
    from ..rig import scene
    from . import paint_mask
    if not _SOLO["source"]:
        return ""
    if not cmds.objExists(_SOLO["source"]) or paint_mask.mask_of(_SOLO["sim"]) is None or paint_mask.label() != _SOLO["label"]:
        _unsolo()
        return ""
    return scene.short(_SOLO["source"])


def _unsolo():
    from . import paint_mask
    for panel in _SOLO["panels"]:
        if cmds.modelPanel(panel, exists=True):
            mel.eval("enableIsolateSelect %s 0" % panel)
    sim = _SOLO["sim"]
    if paint_mask.is_active() and paint_mask.label() == _SOLO["label"]:
        paint_mask.disable()
        if sim and cmds.objExists(sim) and cmds.currentCtx() == paint_mask.CONTEXT:
            cmds.select(sim, replace=True)     # the paint goes on over the whole sim mesh
    _SOLO.update(source=None, sim=None, panels=[], label="")


def solo_source(source=None):
    """
    Show Source Alone: on the sim mesh of a combined body, only the faces of one source (the inner or the outer of a fat, a part)
    are shown (isolate select of every visible viewport) and a paint touches only its vertices (paint mask: the other vertices keep
    their values). Purely visual: no map, no node changes. Called again on the same source, the whole view comes back.
    :param source: A source mesh; else the selected one.
    :return: The source shown alone now (short name), "" when the view is whole again.
    """
    from ..rig import scene
    from . import paint_mask
    if source is None:
        picked = [m for m in _selected_meshes() if source_range(m)]
        if not picked:
            if _SOLO["source"]:
                _unsolo()
                return ""
            _warn("Select a source mesh of a combined body (the inner or the outer of a fat, a part) to show it alone.")
            return ""
        source = picked[0]
    current = soloed_source()
    _unsolo()
    if current and scene.long_name(current) == scene.long_name(source):
        om.MGlobal.displayInfo("{} The whole sim mesh is shown again".format(_LOG_PREFIX))
        return ""
    found = source_range(source)
    if not found:
        _warn("{} is not a source of a combined body.".format(source))
        return ""
    sim, first_vertex, vertices, first_face, faces = found
    label = "{} (alone)".format(scene.short(source))
    panels = []
    if not cmds.about(batch=True):
        panels = [p for p in cmds.getPanel(visiblePanels=True) or [] if cmds.getPanel(typeOf=p) == "modelPanel"]
        if panels and faces:
            # enableIsolateSelect (the View > Isolate Select of Maya) fills the view set from the selected faces; isolateSelect
            # state=1 + loadSelected leaves it empty for components (nothing shown)
            cmds.select("{}.f[{}:{}]".format(sim, first_face, first_face + faces - 1), replace=True)
            for panel in panels:
                mel.eval("enableIsolateSelect %s 1" % panel)
    paint_mask.enable(sim, range(first_vertex, first_vertex + vertices), label=label)
    _SOLO.update(source=scene.long_name(source), sim=scene.long_name(sim), panels=panels, label=label)
    om.MGlobal.displayInfo("{} {}: only {} is shown and painted (Show Source Alone again to see the whole mesh)".format(
        _LOG_PREFIX, sim, scene.short(source)))
    return scene.short(source)


def _open_paint(transform, node, node_type, attr="weights"):
    """
    Open the Artisan attribute paint tool on node.<attr> (weights by default).
    The mesh must be selected for Artisan to paint the deformer weights. A map of a deformer of a combined body is always painted
    on its sim mesh (a source given or picked gives the sim mesh); Show Source Alone limits it to one source.
    """
    from . import paint_mask
    transform = _paint_mesh(transform, node_type)
    masked = paint_mask.mask_of(transform) is not None
    if masked:
        paint_mask.select_allowed()   # Cut Manager > Mask Paint, Show Source Alone: Artisan paints the allowed vertices only
    else:
        cmds.select(transform, replace=True)
    ensure_artisan()
    mel.eval("ArtPaintAttrTool")
    mel.eval('artSetToolAndSelectAttr("artAttrCtx", "{0}.{1}.{2}")'.format(node_type, node, attr))
    paint_mask.install()
    if node_type in _SIM_MAP_TYPES:
        _install_paint_guard()
    om.MGlobal.displayInfo("{} Painting {}.{} on {}{}".format(_LOG_PREFIX, node, attr, transform,
                                                            " (masked to the chosen vertices)" if masked else ""))


def _paint(node_type, label, attr="weights"):
    transform, node = _resolve_target(node_type, label)
    if node:
        _open_paint(transform, node, node_type, attr)


# -----------------------------------------------------------------------
# Solver
# -----------------------------------------------------------------------

def clear_fem_log():
    """Empty the FEM crash log file."""
    path = fem_log_path()
    try:
        with open(path, "w") as f:
            f.write("")
    except OSError as exc:
        _error("Cannot clear the log {}: {}".format(path, exc))
        return
    cmds.inViewMessage(amg="[FEMSolver] Log cleared", pos="midCenter", fade=True)
    om.MGlobal.displayInfo("[FEMSolver] Log cleared: {}".format(path))


def create_solver():
    """
    Create a solver rig (tSolverTransform + sofaSolverShape + tSolverDraw + tSolverRunup).
    """
    _run_fem("fem -solver")


def select_solver():
    """Select the solver transform(s) of the scene."""
    solvers = cmds.ls(type=_SOLVER_TRANSFORM_TYPE) or []
    if not solvers:
        _warn("No solver in the scene.")
        return
    cmds.select(solvers, replace=True)


def _select_solver_node(node_type, label):
    """
    Select the node of a type under the selected solvers (every solver when none is selected) and show it in the
    Attribute Editor.
    :param node_type: tSolverDraw or tSolverRunup.
    """
    solvers = cmds.ls(selection=True, type=_SOLVER_TRANSFORM_TYPE) or cmds.ls(type=_SOLVER_TRANSFORM_TYPE) or []
    nodes = []
    if solvers:
        nodes = cmds.listRelatives(solvers, allDescendents=True, type=node_type, fullPath=True) or []
    if not nodes:
        _warn("No {} in the scene.".format(label))
        return
    cmds.select(nodes, replace=True)
    mel.eval('showEditor "{}"'.format(nodes[0]))


def select_solver_draw():
    """Select the tSolverDraw of the solver (hidden from the channel box) and edit it in the Attribute Editor."""
    _select_solver_node("tSolverDraw", "solver draw")


def select_solver_runup():
    """Select the tSolverRunup of the solver and edit it in the Attribute Editor."""
    _select_solver_node("tSolverRunup", "solver runup")


def select_solver_cache():
    """Select the tCache of the solver and edit it in the Attribute Editor."""
    _select_solver_node("tCache", "solver cache")


def _solver_draws():
    """tSolverDraw of the selected solvers (every solver when none is selected)."""
    solvers = cmds.ls(selection=True, type=_SOLVER_TRANSFORM_TYPE) or cmds.ls(type=_SOLVER_TRANSFORM_TYPE) or []
    if not solvers:
        return []
    return cmds.listRelatives(solvers, allDescendents=True, type="tSolverDraw", fullPath=True) or []


def solver_draw_flag(attr):
    """Value of a boolean tSolverDraw attribute on the first solver draw, None without a solver draw."""
    draws = _solver_draws()
    return bool(cmds.getAttr(draws[0] + "." + attr)) if draws else None


def toggle_solver_draw_flag(attr):
    """
    Toggle a boolean tSolverDraw attribute on the solver draws (selected solvers, every solver when none is selected).
    :param attr: attachmentsAlwaysVisible or attachmentsByProximity.
    """
    draws = _solver_draws()
    if not draws:
        _warn("No solver draw in the scene.")
        return
    value = not cmds.getAttr(draws[0] + "." + attr)
    for draw in draws:
        cmds.setAttr(draw + "." + attr, value)
    om.MGlobal.displayInfo("{} {} {}".format(_LOG_PREFIX, attr, "on" if value else "off"))


# -----------------------------------------------------------------------
# Simulation cache (tCache, femCache)
# -----------------------------------------------------------------------

def _cache_solvers():
    """
    Solver transforms targeted by the cache actions: the selected solvers (a selected solver shape, tCache or tCache
    transform counts for its solver), else every solver of the scene.
    """
    solvers = []
    for node in cmds.ls(selection=True, long=True) or []:
        for candidate in [node] + (cmds.listRelatives(node, allParents=True, fullPath=True) or []):
            if cmds.nodeType(candidate) == _SOLVER_TRANSFORM_TYPE:
                if candidate not in solvers:
                    solvers.append(candidate)
                break
    return solvers or cmds.ls(type=_SOLVER_TRANSFORM_TYPE, long=True) or []


def _caches_of(solvers):
    return cmds.listRelatives(solvers, allDescendents=True, type="tCache", fullPath=True) or [] if solvers else []


def create_cache():
    """Add a simulation cache (tCache) to the selected solvers, every solver when none is selected (fem -cache)."""
    solvers = _cache_solvers()
    if not solvers:
        _warn("No solver in the scene.")
        return
    for solver in solvers:
        _run_fem('fem -cache "{}"'.format(solver))


def clear_cache():
    """Clear every cached frame of the selected solvers, every solver when none is selected (femCache -clear)."""
    caches = _caches_of(_cache_solvers())
    if not caches:
        _warn("No solver cache in the scene (Create Cache first).")
        return
    for cache in caches:
        _run_fem('femCache -clear "{}"'.format(cache))


def _cache_file_dialog(cache, save):
    """File picked for a tCache (starts from its cacheFile, else the scene folder), None when cancelled."""
    current = cmds.getAttr(cache + ".cacheFile") or ""
    start = os.path.dirname(current) if current else os.path.dirname(cmds.file(query=True, sceneName=True) or "")
    solver = cmds.listRelatives(cmds.listRelatives(cache, parent=True, fullPath=True)[0], parent=True)[0]
    paths = cmds.fileDialog2(
        caption="{} Cache - {}".format("Save" if save else "Load", solver),
        fileMode=0 if save else 1,
        fileFilter="Oz Cache (*.ozcache)",
        startingDirectory=start or None,
        okCaption="Save" if save else "Load",
    )
    return paths[0] if paths else None


def save_cache():
    """Save the cache of the selected solvers (every solver when none is selected) to an .ozcache file each."""
    caches = _caches_of(_cache_solvers())
    if not caches:
        _warn("No solver cache in the scene (Create Cache first).")
        return
    for cache in caches:
        if not mel.eval('femCache -query "{}"'.format(cache)):
            _warn("{}: nothing cached, not saved.".format(cache))
            continue
        path = _cache_file_dialog(cache, save=True)
        if path:
            _run_fem('femCache -save "{}" "{}"'.format(path, cache))


def load_cache():
    """Replace the cache of the selected solvers (every solver when none is selected) with an .ozcache file."""
    caches = _caches_of(_cache_solvers())
    if not caches:
        _warn("No solver cache in the scene (Create Cache first).")
        return
    for cache in caches:
        path = _cache_file_dialog(cache, save=False)
        if path:
            _run_fem('femCache -load "{}" "{}"'.format(path, cache))


def delete_cache():
    """Delete the tCache of the selected solvers (every solver when none is selected) after confirmation."""
    caches = _caches_of(_cache_solvers())
    if not caches:
        _warn("No solver cache in the scene.")
        return
    answer = cmds.confirmDialog(
        title="FEM - Delete Cache",
        message="Delete {} solver cache(s)? The frames not saved with femCache -save are lost.".format(len(caches)),
        button=["Delete", "Cancel"],
        defaultButton="Cancel",
        cancelButton="Cancel",
        dismissString="Cancel",
    )
    if answer != "Delete":
        return
    transforms = [cmds.listRelatives(c, parent=True, fullPath=True)[0] for c in caches]
    cmds.delete(transforms)


# -----------------------------------------------------------------------
# Collision sets (tSet, fem -set)
# -----------------------------------------------------------------------

_SET_TYPE = "tSet"
_BODY_SET_TYPES = ("tTissue", "tFat", "tCloth", "tBone")


def _body_set_node(node):
    """
    Node standing for a body in a collision set: a fat its tFat, else its tTissue / tCloth / tBone.
    :param node: a mesh (transform or shape, any part of the body) or a body node.
    :return: the body node, None when node is not a simulated body.
    """
    node_type = cmds.nodeType(node)
    if node_type in ("tFat", "tCloth", "tBone"):
        return node
    tgeo = None
    if node_type == "tTissue":
        current = node
        for _ in range(16):
            if cmds.nodeType(current) == "tGeo":
                tgeo = current
                break
            upstream = cmds.listConnections(current + ".iGeo", source=True, destination=False) or []
            if not upstream:
                break
            current = upstream[0]
    else:
        if cmds.objectType(node, isAType="shape"):
            node = (cmds.listRelatives(node, parent=True, fullPath=True) or [node])[0]
        for shape in cmds.listRelatives(node, shapes=True, fullPath=True, type="mesh") or []:
            bones = cmds.listConnections(shape + ".worldMesh", source=False, destination=True, type="tBone") or []
            if bones:
                return bones[0]
            tgeos = cmds.listConnections(shape + ".outMesh", source=False, destination=True, type="tGeo") or []
            if not tgeos:
                # A source mesh of a combined body (fat, -tissue -parts): its tSplit points at the sim mesh
                splits = cmds.listConnections(shape + ".inMesh", source=True, destination=False, type="tSplit") or []
                for split in splits:
                    for sim in cmds.listConnections(split + ".iSimMesh", source=True, destination=False, shapes=True) or []:
                        # The tGeo reads the Orig (rest) shape of the sim mesh, a sibling of the visible shape
                        sim_xform = (cmds.listRelatives(sim, parent=True, fullPath=True) or [None])[0]
                        for sim_shape in cmds.listRelatives(sim_xform, shapes=True, fullPath=True, type="mesh") or []:
                            tgeos = cmds.listConnections(sim_shape + ".outMesh", source=False, destination=True, type="tGeo") or []
                            if tgeos:
                                break
                        if tgeos:
                            break
                    if tgeos:
                        break
            if tgeos:
                tgeo = tgeos[0]
                break
    if not tgeo:
        return node if node_type == "tTissue" else None
    fats = cmds.listConnections(tgeo + ".iFatData", source=True, destination=False, type="tFat") or []
    if fats:
        return fats[0]
    if node_type == "tTissue":
        return node
    for dst in cmds.listConnections(tgeo + ".oGeo", source=False, destination=True) or []:
        if cmds.nodeType(dst) in ("tTissue", "tCloth", "tBone"):
            return dst
    return None


def _selected_bodies():
    """Body nodes of the selection: the selected body nodes, and the body node of each selected mesh."""
    result = []
    for node in (cmds.ls(selection=True, type=_BODY_SET_TYPES) or []) + _selected_meshes():
        body = _body_set_node(node)
        if body is None:
            cmds.warning("{} {} is not a simulated body: left out".format(_LOG_PREFIX, node))
        elif body not in result:
            result.append(body)
    return result


def _is_master_set(node):
    return bool(cmds.attributeQuery("master", node=node, exists=True) and cmds.getAttr(node + ".master"))


def _selected_sets():
    return cmds.ls(selection=True, type=_SET_TYPE) or []


def _parent_sets(node):
    """tSets holding node: a body node or a set through message (dnSetMembers), a legacy mesh through instObjGroups."""
    plug = ".instObjGroups" if cmds.objectType(node, isAType="dagNode") else ".message"
    parents = cmds.listConnections(node + plug, source=False, destination=True, type=_SET_TYPE) or []
    return list(dict.fromkeys(parents))


def _child_sets(node):
    return [m for m in cmds.sets(node, query=True) or [] if cmds.nodeType(m) == _SET_TYPE]


def _set_bodies(node):
    """Body nodes held by a set (its child sets left out)."""
    return [m for m in cmds.sets(node, query=True) or [] if cmds.nodeType(m) in _BODY_SET_TYPES]


def _master_of(node):
    """Master set above a set (the set itself when it is the master), None when the set hangs under no master."""
    seen = []
    pending = [node]
    while pending:
        current = pending.pop(0)
        if current in seen:
            continue
        seen.append(current)
        if _is_master_set(current):
            return current
        pending.extend(_parent_sets(current))
    return None


def _move_to_set(body, target):
    """A body is in one set only: it leaves every other tSet, then joins target."""
    for other in _parent_sets(body):
        if other != target:
            cmds.sets(body, remove=other)
    if not cmds.sets(body, isMember=target):
        cmds.sets(body, add=target)


def create_collision_set():
    """
    Create a collision set (fem -set) holding the bodies of the selected meshes / body nodes, nested in the selected tSet
    (else in the master).
    """
    bodies = _selected_bodies()
    sets = _selected_sets()
    if len(sets) > 1:
        _warn("Select at most one parent set.")
        return
    answer = cmds.promptDialog(title="FEM - Create Collision Set", message="Set name:", text="collisionSet",
                               button=["Create", "Cancel"], defaultButton="Create", cancelButton="Cancel",
                               dismissString="Cancel")
    if answer != "Create":
        return
    name = cmds.promptDialog(query=True, text=True).strip()
    command = "fem -set"
    if name:
        command += ' -name "{}"'.format(name)
    if sets:
        command += ' -setParent "{}"'.format(sets[0])
    ok, result = _eval_fem("{} {}".format(command, _quote(bodies)))
    if ok and result:
        cmds.select(result, replace=True, noExpand=True)
        om.MGlobal.displayInfo("{} Collision set {} created ({} body(ies))".format(_LOG_PREFIX, result, len(bodies)))


def add_to_collision_set():
    """Select meshes or body nodes then one tSet: their body nodes move into the set (out of every other set)."""
    bodies = _selected_bodies()
    sets = _selected_sets()
    if not bodies or len(sets) != 1:
        _warn("Select simulated meshes (or their body nodes) then one collision set (tSet) to move them to.")
        return
    cmds.undoInfo(openChunk=True, chunkName="femAddToSet")
    try:
        for body in bodies:
            _move_to_set(body, sets[0])
    finally:
        cmds.undoInfo(closeChunk=True)
    om.MGlobal.displayInfo("{} {} body(ies) moved to {}".format(_LOG_PREFIX, len(bodies), sets[0]))


def remove_from_collision_set():
    """
    Select meshes or body nodes (then optionally one tSet): their body nodes leave that set, else every set, and go back
    to the master.
    """
    bodies = _selected_bodies()
    sets = _selected_sets()
    if not bodies or len(sets) > 1:
        _warn("Select simulated meshes or body nodes (then optionally one collision set) to remove them from.")
        return
    cmds.undoInfo(openChunk=True, chunkName="femRemoveFromSet")
    try:
        moved = 0
        for body in bodies:
            holders = _parent_sets(body)
            if sets and sets[0] not in holders:
                continue
            master = None
            for holder in holders:
                master = master or _master_of(holder)
            if master is None or master in holders:
                continue   # already in the master, or in no solver set tree
            _move_to_set(body, master)
            moved += 1
    finally:
        cmds.undoInfo(closeChunk=True)
    om.MGlobal.displayInfo("{} {} body(ies) back in the master".format(_LOG_PREFIX, moved))


def delete_collision_sets():
    """
    Delete the selected tSets (never the master). Their bodies go back to the master, their child sets move to the
    parent of the deleted set, so they stay reached from the master.
    """
    sets = _selected_sets()
    masters = [s for s in sets if _is_master_set(s)]
    if masters:
        _warn("The master set cannot be deleted ({}): fem -remove -all removes the whole rig.".format(", ".join(masters)))
    sets = [s for s in sets if s not in masters]
    if not sets:
        if not masters:
            _warn("Select the collision sets (tSet) to delete.")
        return
    cmds.undoInfo(openChunk=True, chunkName="femDeleteSets")
    try:
        for node in sets:
            parents = _parent_sets(node)
            master = _master_of(node)
            if master is not None:
                for body in _set_bodies(node):
                    cmds.sets(body, remove=node)
                    if not _parent_sets(body):   # in no set any more (one set per body): back to the master
                        cmds.sets(body, add=master)
            for child in _child_sets(node):
                for parent in parents:
                    if parent not in sets:
                        cmds.sets(child, add=parent)
            cmds.delete(node)
    finally:
        cmds.undoInfo(closeChunk=True)
    om.MGlobal.displayInfo("{} {} collision set(s) deleted".format(_LOG_PREFIX, len(sets)))


# -----------------------------------------------------------------------
# Create
# -----------------------------------------------------------------------

def add_tissues():
    """Add each selected mesh as a tissue."""
    meshes = _require_meshes("add as tissue")
    if meshes:
        _run_fem("fem -tissue {}".format(_quote(meshes)))


def _inside_bbox(inner, outer):
    """True when the world bounding box of `inner` lies inside the one of `outer` (2 % of its diagonal of margin)."""
    a = cmds.exactWorldBoundingBox(inner)
    b = cmds.exactWorldBoundingBox(outer)
    margin = 0.02 * sum((b[k + 3] - b[k]) ** 2 for k in range(3)) ** 0.5
    return all(a[k] >= b[k] - margin and a[k + 3] <= b[k + 3] + margin for k in range(3))


def add_fat():
    """
    Create a fat between two meshes: select the inner (fascia side) then the outer (skin side) (fem -fat). The inner is
    modelled (Create Inner makes one from the outer and the targets); an inner model (``*_model``, or with its Create Inner
    history) feeds a FEM inner copy, so that it stays a modelling mesh (docs/theory/fat.rst, "The inner as a modeling step").
    """
    meshes = _selected_meshes(ordered=True)
    if len(meshes) != 2:
        _error("Create Fat: select the inner mesh then the outer mesh ({} mesh(es) selected). No inner yet: FEM > Create "
               "Inner (outer then the targets).".format(len(meshes)))
        return
    if not _inside_bbox(meshes[0], meshes[1]) and _inside_bbox(meshes[1], meshes[0]):
        om.MGlobal.displayInfo("{} {} lies inside {}: taken as the inner".format(_LOG_PREFIX, meshes[1], meshes[0]))
        meshes = [meshes[1], meshes[0]]
    _run_fem("fem -fat {}".format(_quote(meshes)))


def create_fat_inner(history=True):
    """
    Create Inner (modelling, no solver): select the outer then the target meshes (muscles, bones; none = every tissue
    and bone of the scene). With history: <outer>_fatInner_model fed live by a tFatProject (settings, Retopo Inner and
    the projection maps on it); without: a plain <outer>_fatInner. Then Create Fat: the inner then the outer.
    """
    meshes = _selected_meshes(ordered=True)
    if not meshes:
        _warn("Create Inner: select the outer mesh (skin side), then the target meshes (none = every tissue and bone).")
        return
    try:
        result = mel.eval("fem -fatCreateInner -constructionHistory {} {};".format("on" if history else "off",
                                                                                 _quote(meshes)))
    except RuntimeError as exc:
        _error("fem -fatCreateInner failed: {}".format(exc))
        return
    if result:
        cmds.select(result[0], replace=True)


def extract_fat_inner_model():
    """Take the inner of the selected projected fat out of the simulation asset: <inner>_model (its tFatProject as
    history) feeds the simulated inner; model, mirror or Delete History on the _model only."""
    fat = _selected_fat_project()
    if not fat:
        _warn("Select a projected fat (tFatProject, outer or inner mesh).")
        return
    try:
        model = mel.eval("fem -fatInnerModel {};".format(fat))
    except RuntimeError as exc:
        _error("fem -fatInnerModel failed: {}".format(exc))
        return
    cmds.select(model, replace=True)


def add_fat_project():
    """Create a fat without a modelled inner: select the outer (skin side) then the target meshes (muscles, bones)."""
    meshes = _selected_meshes(ordered=True)
    if not meshes:
        _warn("Select the outer mesh (skin side), then the target meshes (none = every tissue and bone of the scene).")
        return
    _run_fem("fem -fat -fatProject {}".format(_quote(meshes)))


def _model_fat_project(mesh):
    """tFatProject feeding an inner model mesh directly (its history: Create Inner, Extract Inner Model), else None."""
    for shape in cmds.listRelatives(mesh, shapes=True, noIntermediate=True, fullPath=True) or [mesh]:
        if cmds.nodeType(shape) != "mesh":
            continue
        src = cmds.listConnections(shape + ".inMesh", source=True, destination=False, type="tFatProject") or []
        if src:
            return src[0]
    return None


def _selected_fat_project():
    """tFatProject of the selection: the node, the inner / outer mesh of a projected fat or an inner model with its
    history (None when not found)."""
    for node in cmds.ls(selection=True, long=False) or []:
        if cmds.nodeType(node) == "tFatProject":
            return node
    for mesh in _selected_meshes():
        nodes = cmds.femQuery(mesh, type="tFatProject") or []
        if nodes:
            return nodes[0]
        model = _model_fat_project(mesh)
        if model:
            return model
    return None


def add_fat_targets(remove=False):
    """Select a projected fat (tFatProject, outer or inner) then target meshes: add (or remove) them as targets."""
    selection = cmds.ls(selection=True, long=False) or []
    fat = _selected_fat_project()
    if not fat or len(selection) < 2:
        _warn("Select a projected fat (tFatProject, outer or inner mesh) then the target meshes.")
        return
    _run_fem("fem {} {} {}".format("-fatTargetRemove" if remove else "-fatTarget", fat, _quote(selection[1:])))


def remove_fat_targets_under_selection():
    """
    Select vertices of a projected fat (outer or inner): remove the targets their projection reached (oHitTarget),
    e.g. a muscle of another area caught by mistake. Undoable (fem -fatTargetRemove).
    """
    vertices = cmds.ls(selection=True, flatten=True) or []
    vertices = [v for v in vertices if ".vtx[" in v]
    if not vertices:
        _warn("Select vertices of a projected fat (outer or inner) where a wrong target is reached.")
        return
    fat = None
    for mesh in sorted(set(v.split(".")[0] for v in vertices)):
        nodes = cmds.femQuery(mesh, type="tFatProject") or []
        fat = nodes[0] if nodes else _model_fat_project(mesh)
        if fat:
            break
    if not fat:
        _warn("The selected vertices are not on a projected fat.")
        return
    hits = cmds.getAttr(fat + ".oHitTarget") or []
    logical = set()
    for v in vertices:
        i = int(v.split(".vtx[")[1].rstrip("]"))
        if i < len(hits) and hits[i] >= 0:
            logical.add(hits[i])
    meshes = []
    for idx in sorted(logical):
        src = cmds.listConnections("{}.iTarget[{}].iTargetMesh".format(fat, idx), source=True, destination=False,
                                   shapes=True) or []
        # an inner model's tFatProject reads an Orig through a hidden rest proxy: the real mesh is behind it
        if src and cmds.attributeQuery("ozRestProxy", node=src[0], exists=True):
            src = cmds.listConnections(src[0] + ".inMesh", source=True, destination=False, shapes=True) or []
        if src:
            meshes.append((cmds.listRelatives(src[0], parent=True) or [src[0]])[0])
    if not meshes:
        _warn("No target is reached under the selected vertices (fill, overlap or thin vertices).")
        return
    if _run_fem("fem -fatTargetRemove {} {}".format(fat, _quote(meshes))):
        print("[fem] {}: targets removed: {}".format(fat, ", ".join(meshes)))


def fat_auto_attach(min_hits=10):
    """One sliding attachment per target of the selected projected fat reached by min_hits projected vertices."""
    fat = _selected_fat_project()
    if not fat:
        _warn("Select a projected fat (tFatProject, outer or inner mesh).")
        return
    _run_fem("fem -fatAutoAttach -minHits {} {}".format(int(min_hits), fat))


def prune_fat_targets(min_hits=1):
    """Remove the targets of the selected projected fat reached by fewer than min_hits projected vertices."""
    fat = _selected_fat_project()
    if not fat:
        _warn("Select a projected fat (tFatProject, outer or inner mesh).")
        return
    _run_fem("fem -fatTargetPrune -minHits {} {}".format(int(min_hits), fat))


def extract_fat_sculpt():
    """Copy the light mesh of the selected projected fat (its tRetopo output) to <outer>_fatInnerSculpt and select it, ready to sculpt."""
    fat = _selected_fat_project()
    if not fat:
        _warn("Select a projected fat (tFatProject, outer or inner mesh).")
        return
    try:
        mesh = mel.eval("fem -fatExtract {};".format(fat))
    except RuntimeError as exc:
        _error("fem -fatExtract failed: {}".format(exc))
        return
    cmds.select(mesh, replace=True)


def connect_fat_sculpt():
    """Select a projected fat (tFatProject, outer or inner) then the sculpted mesh: connect it (live)."""
    selection = cmds.ls(selection=True, long=False) or []
    if len(selection) != 2:
        _warn("Select a projected fat (tFatProject, outer or inner mesh) then the sculpted mesh.")
        return
    _run_fem("fem -fatSculpt {}".format(_quote(selection)))


def remove_fat_sculpt():
    """Disconnect the sculpt of the selected projected fat (the sculpt mesh can be selected too); the mesh stays."""
    # a sculpt mesh is resolved by the command itself
    fat = _selected_fat_project() or (cmds.ls(selection=True) or [None])[0]
    if not fat:
        _warn("Select a projected fat (tFatProject, outer, inner or sculpt mesh).")
        return
    _run_fem("fem -fatSculptRemove {}".format(fat))


def bake_fat_project():
    """Bake the inner of the selected projected fat (sculpt included) and delete its tFatProject."""
    fat = _selected_fat_project()
    if not fat:
        _warn("Select a projected fat (tFatProject, outer or inner mesh).")
        return
    _run_fem("fem -fatBake {}".format(fat))


def retopo_fat_project(remove=False):
    """Lighter inner of the selected projected fat (tRetopo.retopoRatio / retopoMethod / retopoSymmetry), or back to
    the outer topology."""
    fat = _selected_fat_project()
    if not fat:
        _warn("Select a projected fat (tFatProject, outer or inner mesh).")
        return
    _run_fem("fem {} {}".format("-fatRetopoRemove" if remove else "-fatRetopo", fat))


def mirror_fat_retopo():
    """Carry the retopo of the first selected projected fat onto the second one (mirrored outers)."""
    sel = cmds.ls(selection=True) or []
    if len(sel) != 2:
        _warn("Select the source projected fat then the mirrored destination fat.")
        return
    _run_fem("fem -fatRetopoMirror {} {}".format(sel[0], sel[1]))


def retopo_fat_outer():
    """Move the fat of the selected outer onto a light copy of it (cuts kept) and wrap the outer on it."""
    from . import fat_retopo
    sel = cmds.ls(selection=True, objectsOnly=True) or []
    if len(sel) != 1:
        _warn("Select the outer of a fat (or its light outer to rebuild it).")
        return
    light, report = fat_retopo.retopo_fat_outer(sel[0])
    for line in report.warnings:
        _warn(line)
    cmds.select(sel[0], replace=True)


def cut_fat_on_source():
    """Cut a fat along edges selected on its original outer (the light outer is rebuilt to keep the cut)."""
    from . import fat_retopo
    edges = cmds.filterExpand(selectionMask=32) or []
    if not edges:
        _warn("Select edges of a fat outer (original topology).")
        return
    fat_retopo.cut_fat_on_source(edges)


def remove_fat_outer_retopo():
    """Move the fat of the selected outer back from its light outer onto it."""
    from . import fat_retopo
    sel = cmds.ls(selection=True, objectsOnly=True) or []
    if len(sel) != 1:
        _warn("Select the outer of a fat (or its light outer).")
        return
    fat_retopo.remove_fat_outer_retopo(sel[0])


def _fat_project_inner(fat):
    """Inner mesh of a tFatProject: the mesh fed by its oMesh (generated or modelled inner), or by the outMesh of its tRetopo
    (light inner)."""
    plugs = [fat + ".oMesh"]
    for rt in cmds.listConnections(fat + ".oProjected", source=False, destination=True, type="tRetopo") or []:
        plugs.append(rt + ".outMesh")
    dsts = []
    for plug in plugs:
        dsts += cmds.listConnections(plug, source=False, destination=True, plugs=True) or []
    for dst in dsts:
        node = dst.split(".")[0]
        if cmds.nodeType(node) == "mesh":
            return (cmds.listRelatives(node, parent=True) or [None])[0]
    return None


def paint_fat_project_map(attr, fat=None):
    """
    Paint a map of a tFatProject on its inner mesh (one value per inner vertex, retopo included): the generated inner is
    the reference (docs/theory/fat.rst, "Projection").
    :param attr: depthMap, tensionMap, offsetMap or relaxMap.
    :param fat: tFatProject node, else the one of the selection.
    """
    fat = fat or _selected_fat_project()
    if not fat:
        _warn("Select a projected fat (tFatProject, outer or inner mesh) to paint its {}.".format(attr))
        return
    # with a tRetopo the map is painted on it (light mesh) and drives the tFatProject one
    driver = cmds.listConnections("{}.{}".format(fat, attr), source=True, destination=False, type="tRetopo") or []
    if driver:
        paint_retopo_map(attr, driver[0])
        return
    inner = _fat_project_inner(fat)
    if not inner:
        _warn("{} feeds no inner mesh (oMesh not connected).".format(fat))
        return
    # Artisan only paints a visible surface (the sources of a combined body are hidden by their sim mesh)
    if not cmds.getAttr(inner + ".visibility"):
        cmds.setAttr(inner + ".visibility", True)
        om.MGlobal.displayInfo("{} {} shown to paint it".format(_LOG_PREFIX, inner))
    _fill_map_for_paint("{}.{}".format(fat, attr), cmds.polyEvaluate(inner, vertex=True))
    _open_paint(inner, fat, "tFatProject", attr)


def _retopo_light_mesh(retopo):
    """Transform of the light mesh a tRetopo feeds (its rest Orig through outMesh, else the mesh at the end of outputGeometry[0])."""
    for plug in (retopo + ".outMesh", retopo + ".outputGeometry[0]"):
        for dst in cmds.listConnections(plug, source=False, destination=True, shapes=True) or []:
            if cmds.nodeType(dst) == "mesh":
                return (cmds.listRelatives(dst, parent=True) or [None])[0]
    history = cmds.listFuture(retopo, type="mesh") or []
    return (cmds.listRelatives(history[0], parent=True) or [None])[0] if history else None


def _fill_map_for_paint(plug, count):
    """A per vertex map about to be painted gets one value per vertex (unpainted = 1, values kept): Artisan shows what the node reads
    and writes a full array."""
    values = list(cmds.getAttr(plug) or [])
    if len(values) == count:
        return
    values = (values + [1.0] * count)[:count]
    cmds.setAttr(plug, values, type="doubleArray")


def clear_fat_project_map(attr, fat):
    """Reset a map of a tFatProject to 1 on every vertex (unpainted): on its tRetopo when one drives it (light mesh)."""
    driver = cmds.listConnections("{}.{}".format(fat, attr), source=True, destination=False, type="tRetopo") or []
    if driver:
        clear_retopo_map(attr, driver[0])
        return
    inner = _fat_project_inner(fat)
    count = cmds.polyEvaluate(inner, vertex=True) if inner else len(cmds.getAttr("{}.{}".format(fat, attr)) or [])
    cmds.setAttr("{}.{}".format(fat, attr), [1.0] * count, type="doubleArray")


def clear_retopo_map(attr, retopo):
    """Reset a map of a tRetopo to 1 on every light vertex (unpainted)."""
    light = _retopo_light_mesh(retopo)
    count = cmds.polyEvaluate(light, vertex=True) if light else len(cmds.getAttr("{}.{}".format(retopo, attr)) or [])
    cmds.setAttr("{}.{}".format(retopo, attr), [1.0] * count, type="doubleArray")


def paint_retopo_map(attr, retopo):
    """
    Paint a map of a tRetopo on its light mesh (one value per light vertex): it drives the map of the same name of the node before it
    (the tFatProject of a fat), docs/theory/fat.rst "Retopo".
    :param attr: depthMap, tensionMap, offsetMap or relaxMap.
    :param retopo: tRetopo node.
    """
    light = _retopo_light_mesh(retopo)
    if not light:
        _warn("{} feeds no light mesh.".format(retopo))
        return
    if not cmds.getAttr(light + ".visibility"):
        cmds.setAttr(light + ".visibility", True)
        om.MGlobal.displayInfo("{} {} shown to paint it".format(_LOG_PREFIX, light))
    _fill_map_for_paint("{}.{}".format(retopo, attr), cmds.polyEvaluate(light, vertex=True))
    _open_paint(light, retopo, "tRetopo", attr)


def _selected_cut_planes():
    """Transforms of the selected tCutPlane rectangles."""
    planes = []
    for node in cmds.ls(selection=True, long=False) or []:
        shapes = [node] if cmds.nodeType(node) == "tCutPlane" else \
            cmds.listRelatives(node, shapes=True, type="tCutPlane") or []
        for shape in shapes:
            xform = cmds.listRelatives(shape, parent=True)[0]
            if xform not in planes:
                planes.append(xform)
    return planes


def _cut_body(node):
    """Body a cut acts on, from a node or a mesh: its tFat (fat), else its tTets (tissue); None when neither."""
    if cmds.nodeType(node) in ("tFat", "tTets"):
        return node
    if cmds.nodeType(node) == "tCutPlane" or cmds.listRelatives(node, shapes=True, type="tCutPlane"):
        return None
    for node_type in ("tFat", "tTets"):
        found = cmds.femQuery(node, type=node_type) or []
        if found:
            return found[0]
    return None


def _selected_cut_body():
    """Cut body (tFat or tTets) of the selection: a node, a mesh or the owner of selected components (None if none)."""
    for node in cmds.ls(selection=True, objectsOnly=True, long=False) or []:
        body = _cut_body(node)
        if body:
            return body
    return None


def add_cut_plane():
    """
    Add a cut plane (rectangle, fem -cutPlane) to the selected tissue or fat: no cut until Update Cut Planes. With cut
    planes selected too, they are (re)linked to that body instead.
    """
    body = _selected_cut_body()
    if not body:
        _warn("Select a tissue or a fat (mesh, tTets or tFat), and optionally cut planes to link to it.")
        return
    planes = _selected_cut_planes()
    if planes:
        for plane in planes:
            _run_fem("fem -cutPlane {}".format(_quote([plane, body])))
        return
    _run_fem("fem -cutPlane {}".format(_quote([body])))


def update_cut_planes(planes=None):
    """
    Cut the bodies where their planes cross them (fem -cutPlaneUpdate): the selected planes, else every plane of the
    selected body, else every plane of the scene.
    """
    planes = planes or _selected_cut_planes()
    if not planes:
        body = _selected_cut_body()
        planes = [body] if body else []
    _run_fem("fem -cutPlaneUpdate {}".format(_quote(planes)))


def delete_cut_plane(planes=None):
    """Delete the selected cut planes; their cuts stay (Delete Cut removes a cut), fem -cutPlaneRemove."""
    planes = planes or _selected_cut_planes()
    if not planes:
        _warn("Select the cut plane(s) to delete.")
        return
    _run_fem("fem -cutPlaneRemove {}".format(_quote(planes)))


def _edge_vertices_of(mesh):
    """{edge id: (vertex a, vertex b)} of a mesh."""
    from ..rig import scene
    fn = om.MFnMesh(scene.dag_path(scene.visible_shape(mesh)))
    return dict((e, tuple(fn.getEdgeVertices(e))) for e in range(fn.numEdges))


def _edges_to_sources(components):
    """
    Edge components on the sim mesh of a combined body (fat) -> the same edges of its sources (inner, outer): the cuts of
    a fat are edges of its sources, which are hidden. The sim mesh holds the vertices of the sources one after the other
    (tPart), so an edge is found again by its vertices. Other components are kept.
    """
    from ..rig import scene
    out = []
    tables = {}
    for comp in components:
        mesh = comp.split(".")[0]
        match = re.search(r"\.e\[(\d+)\]$", comp)
        parts = scene.part_meshes(mesh) if match else []
        sim = scene.sim_mesh_of(mesh) if parts else None
        if not parts or not sim or scene.long_name(sim) != scene.long_name(mesh):
            out.append(comp)
            continue
        if mesh not in tables:
            offsets, start = [], 0
            for part in parts:
                offsets.append(start)
                start += cmds.polyEvaluate(part, vertex=True)
            by_vertices = []
            for part in parts:
                by_vertices.append(dict((frozenset(v), e) for e, v in _edge_vertices_of(part).items()))
            tables[mesh] = (parts, offsets, by_vertices, _edge_vertices_of(mesh))
        parts, offsets, by_vertices, sim_edges = tables[mesh]
        a, b = sim_edges[int(match.group(1))]
        index = max(k for k, offset in enumerate(offsets) if offset <= a)
        edge = by_vertices[index].get(frozenset((a - offsets[index], b - offsets[index])))
        if edge is not None:
            out.append("{}.e[{}]".format(parts[index], edge))
    return out


def _edges_to_sim(sim, components):
    """Edge components of the sources of a combined body -> the same edges of its sim mesh (the opposite of _edges_to_sources)."""
    from ..rig import scene
    parts = scene.part_meshes(sim)
    offsets, start = {}, 0
    for part in parts:
        offsets[scene.long_name(part)] = start
        start += cmds.polyEvaluate(part, vertex=True)
    by_vertices = dict((frozenset(v), e) for e, v in _edge_vertices_of(sim).items())
    out = []
    source_edges = {}
    for comp in components:
        mesh, edge = comp.split(".e[")
        offset = offsets.get(scene.long_name(mesh))
        found = None
        if offset is not None:
            if mesh not in source_edges:
                source_edges[mesh] = _edge_vertices_of(mesh)
            a, b = source_edges[mesh][int(edge.rstrip("]"))]
            found = by_vertices.get(frozenset((a + offset, b + offset)))
        out.append("{}.e[{}]".format(sim, found) if found is not None else comp)
    return out


def cut(depth=1.0):
    """
    Cut the body of the selected edges, fem -cut. Tissue: closed edge loops that split it in pieces (tTets.cut[]). Fat:
    outer edges (and optionally the inner edges facing them); the edges can be selected on the sim mesh of the fat.

    :param depth: fat only: 1 = through cut (splits the fat into regions when the edges close or run border to border),
                  < 1 = partial cut (fraction of the thickness).
    """
    edges = [c for c in cmds.ls(selection=True, flatten=False) or [] if ".e[" in c]
    if not edges:
        _warn("Select edges: closed loops on a tissue, outer edges (+ inner edges facing them) on a fat.")
        return
    command = "fem -cut" if depth >= 1.0 else "fem -cut -cutDepth {}".format(depth)
    _run_fem("{} {}".format(command, _quote(edges)))


def _cut_targets():
    """
    Cut body of the selection (tFat or tTets) and the cut indices it designates: the cuts sharing an edge with the
    selected edges, every cut when no edge is selected. (None, []) when no body is selected.
    """
    body = _selected_cut_body()
    if not body:
        return None, []
    indices = cmds.getAttr(body + ".cut", multiIndices=True) or []
    edges = [c for c in cmds.ls(selection=True, flatten=True) or [] if ".e[" in c]
    if not edges:
        return body, indices
    if cmds.nodeType(body) == "tFat":
        # edges of the sources (inner, outer), as tFat.cut[] stores them
        picked = {}
        for comp in _edges_to_sources(edges):
            picked.setdefault(comp.split(".")[0], set()).add(int(re.search(r"\.e\[(\d+)\]$", comp).group(1)))
        outer, inner = _fat_mesh(body, "iOuter"), _fat_mesh(body, "iInner")
        wanted = (("cutOuterEdges", picked.get(outer, set())), ("cutInnerEdges", picked.get(inner, set())))
    else:
        # edges of the mesh the tTets deforms (an edge of a source of a combined body -> its sim mesh)
        ids = set()
        for comp in edges:
            mesh = comp.split(".")[0]
            sim = _sim_mesh(mesh)
            if sim != mesh:
                comp = _edges_to_sim(sim, [comp])[0]
            ids.add(int(re.search(r"\.e\[(\d+)\]$", comp).group(1)))
        wanted = (("cutEdges", ids),)
    chosen = []
    for i in indices:
        for attr, ids in wanted:
            if ids & set(cmds.getAttr("{}.cut[{}].{}".format(body, i, attr)) or []):
                chosen.append(i)
                break
    return body, chosen


def set_cut_seam(mode):
    """Seam of the lips of the cuts (cuts of the selected edges, else every cut of the selected body): 0 off, 1 fixed
    (fem -cutSeam)."""
    if not _selected_cut_body():
        _warn("Select a cut tissue or fat (or edges of one of its cuts).")
        return
    _run_fem("fem -cutSeam {}".format(("off", "fixed")[mode]))


def _fat_mesh(fat, plug):
    """Transform of the inner (iInner) or outer (iOuter) rest mesh of a tFat."""
    src = cmds.listConnections("{}.{}".format(fat, plug), source=True, destination=False) or []
    if not src:
        return None
    node = src[0]
    if cmds.nodeType(node) == "mesh":
        node = (cmds.listRelatives(node, parent=True) or [node])[0]
    return node


def _tets_mesh(tets):
    """Transform of the mesh a tTets deforms (the sim mesh of a combined body)."""
    # the geometry of the deformer itself: walking outputGeometry downstream can leave the body through a deformer that
    # also deforms another mesh (a tAttachment on the bone)
    geometries = [g for g in cmds.deformer(tets, query=True, geometry=True) or [] if cmds.nodeType(g) == "mesh"]
    if geometries:
        return cmds.listRelatives(geometries[0], parent=True)[0]
    nodes, seen = [tets], set()
    while nodes:
        node = nodes.pop(0)
        if node in seen:
            continue
        seen.add(node)
        for dst in cmds.listConnections(node + ".outputGeometry", source=False, destination=True, shapes=True) or []:
            if cmds.nodeType(dst) == "mesh":
                return cmds.listRelatives(dst, parent=True)[0]
            if cmds.attributeQuery("outputGeometry", node=dst, exists=True):
                nodes.append(dst)
    return None


def select_cut_edges():
    """Select the edges of the cuts of the selected body (cuts sharing a selected edge, else all)."""
    body, cuts = _cut_targets()
    if not body or not cuts:
        _warn("Select a cut tissue or fat (mesh, tTets or tFat).")
        return
    comps = []
    if cmds.nodeType(body) == "tFat":
        outer, inner = _fat_mesh(body, "iOuter"), _fat_mesh(body, "iInner")
        for i in cuts:
            for mesh, attr in ((outer, "cutOuterEdges"), (inner, "cutInnerEdges")):
                if mesh:
                    comps += ["{}.e[{}]".format(mesh, e) for e in cmds.getAttr("{}.cut[{}].{}".format(body, i, attr)) or []]
        if comps:
            # the sources are hidden: the edges are selected on the visible sim mesh of the fat
            sim = _sim_mesh(outer or inner)
            comps = _edges_to_sim(sim, comps) if outer and sim != outer else comps
    else:
        mesh = _tets_mesh(body)
        for i in cuts:
            comps += ["{}.e[{}]".format(mesh, e) for e in cmds.getAttr("{}.cut[{}].cutEdges".format(body, i)) or []]
    if comps:
        cmds.select(comps, replace=True)


def delete_cut():
    """Delete the cuts using the selected edges (tFat.cut[] or tTets.cut[]); their planes, if any, stay."""
    if not [c for c in cmds.ls(selection=True) or [] if ".e[" in c]:
        _warn("Select edges of the cut(s) to delete (Select Cut Edges selects them).")
        return
    body, cuts = _cut_targets()
    if not body or not cuts:
        _warn("No cut uses the selected edges.")
        return
    for i in cuts:
        cmds.removeMultiInstance("{}.cut[{}]".format(body, i), b=True)
    print("[fem] {}: cut(s) {} deleted".format(body, cuts))


def add_cut_regions():
    """Give every piece of the selected cut body its own tet settings (tTets.region[r]), then select its tTets."""
    body = _selected_cut_body()
    if not body:
        _warn("Select a cut tissue or fat (mesh, tTets or tFat).")
        return
    command = "fem -cutRegions {}".format(body)
    try:
        tets = mel.eval(command)
    except RuntimeError as exc:
        _error("'{}' failed: {}".format(command, exc))
        return
    if tets:
        cmds.select(tets)


def add_cloths():
    """Add each selected mesh as a cloth (surface simulated directly, no tets)."""
    meshes = _require_meshes("add as cloth")
    if meshes:
        _run_fem("fem -cloth {}".format(_quote(meshes)))


def add_bones():
    """Add each selected mesh as a bone collider."""
    meshes = _require_meshes("add as bone")
    if meshes:
        _run_fem("fem -bone {}".format(_quote(meshes)))


def add_material_layer():
    """Add a material layer on each selected tissue mesh."""
    meshes = _require_meshes("add a material layer")
    if meshes:
        _run_fem("fem -material {}".format(_quote(meshes)))


def add_glue_layer():
    """Add a glue layer (a material layer with weights 0 = nothing sticks) on each selected tissue or cloth mesh."""
    meshes = _require_meshes("add a glue layer")
    if meshes:
        _run_fem("fem -material -glue {}".format(_quote(meshes)))


def add_collision_map():
    """Add a collision map (tCollisionMap, paint 1 = no contact) on each selected tissue mesh."""
    meshes = _require_meshes("add a collision map")
    if meshes:
        _run_fem("fem -collisionMap {}".format(_quote(meshes)))


def add_muscle_fiber():
    """Add a muscle fiber (tFiber) on each selected tissue mesh."""
    meshes = _require_meshes("add a muscle fiber")
    if meshes:
        _run_fem("fem -fiber {}".format(_quote(meshes)))


def add_rest_shape():
    """Select the tissue first, then the target meshes: add them as rest shape targets (tRestShape, weight 1)."""
    meshes = _selected_meshes()
    if not meshes:
        _warn("Select a tissue followed by one or more target meshes.")
        return
    if len(meshes) == 1:
        _warn("Only a tissue is selected: an empty tRestShape is created (add targets later).")
    _run_fem("fem -restShape {}".format(_quote(meshes)))


def remove_rest_shape_target():
    """Select the tissue first, then the target meshes to remove from its tRestShape."""
    meshes = _selected_meshes()
    if len(meshes) < 2:
        _warn("Select a tissue followed by the target meshes to remove.")
        return
    _run_fem("fem -restShape -removeTargets {}".format(_quote(meshes)))


def remove_disconnected_rest_shape_targets():
    """Remove, on each selected tissue, the rest shape targets whose mesh connection is gone."""
    meshes = _require_meshes("remove its disconnected rest shape targets")
    for mesh in meshes:
        _run_fem("fem -restShape -removeDisconnected {}".format(_quote([mesh])))


def add_line_of_action():
    """Select a fiber (or its mesh) then one or more curves: drive the fiber excitation from the curve length."""
    selection = cmds.ls(selection=True, long=False) or []
    if len(selection) < 2:
        _warn("Select a fiber (or its mesh) followed by one or more curves.")
        return
    _run_fem("fem -lineOfAction {}".format(_quote(selection)))


def add_line_of_action_curve():
    """Create a 2-CV line of action curve between the in / out end points of the selected fiber (or its mesh)."""
    selection = cmds.ls(selection=True, long=False) or []
    if len(selection) != 1:
        _warn("Select exactly one fiber (or its mesh).")
        return
    command = "fem -lineOfActionCurve {}".format(_quote(selection))
    try:
        curve = mel.eval(command)
    except RuntimeError as exc:
        _error("'{}' failed: {}".format(command, exc))
        return
    if curve:
        cmds.select(curve)


def add_rivet_to_bone():
    """
    One rivet per curve CV: select curves (every CV) or CVs (curve.cv[i]), optionally with bone meshes (any order).
    Each rivet is linked to its closest selected bone; no bone: unlinked rivets (link them later). CVs rivetted already
    are skipped.
    """
    selection = cmds.ls(selection=True, long=False) or []
    if not selection:
        _warn("Select curves or curve CVs, optionally with the bone meshes.")
        return
    _run_fem("fem -rivetToBone {}".format(_quote(selection)))


def link_rivets_to_mesh():
    """Select rivet locators (or tRivetToBone / curves) then the mesh last: link the rivets to the mesh."""
    selection = cmds.ls(selection=True, long=False) or []
    if len(selection) < 2:
        _warn("Select rivet locators (or curves) followed by the mesh (last).")
        return
    _run_fem("fem -rivetLink {}".format(_quote(selection)))


def update_rivets(snap=None):
    """
    Update the selected rivets (locators, tRivetToBone or curves; every linked rivet when nothing is selected) on
    their bone, at the start frame.

    :param snap: None: kept in place and linked to the closest vertex; "point": snapped on the closest surface point;
        "vertex": snapped on the closest vertex.
    """
    selection = cmds.ls(selection=True, long=False) or []
    flag = {"point": " -snapOnClosestPoint", "vertex": " -snapVertex"}.get(snap, "")
    _run_fem("fem -rivetUpdate{} {}".format(flag, _quote(selection)))


def add_attachment():
    """Create an attachment between two selected objects (source then target)."""
    selection = cmds.ls(selection=True, long=False, transforms=True) or []
    if len(selection) != 2:
        _warn("Select exactly 2 objects: source then target.")
        return
    _run_fem("fem -attachment {}".format(_quote(selection)))


def add_subtissue():
    """Make the selected tissues (all but the first) subtissues of the first selected tissue."""
    meshes = _selected_meshes()
    if len(meshes) < 2:
        _warn("Select a parent tissue followed by one or more child tissues.")
        return
    _run_fem("fem -addSubtissue {}".format(_quote(meshes)))


def remove_subtissue():
    """Remove the subtissue connection of each selected tissue (they become full tissues again)."""
    meshes = _require_meshes("remove the subtissue connection of")
    if meshes:
        _run_fem("fem -removeSubtissue {}".format(_quote(meshes)))


# -----------------------------------------------------------------------
# Fields
# -----------------------------------------------------------------------

def add_field(field_type):
    """
    Create a Maya field and connect it to the selected tissues / cloths (like the reference attach field tool).
    :param field_type: Maya field command: air, drag, gravity, newton, radial, turbulence, uniform or vortex.
    """
    meshes = _require_meshes("connect a field to")
    if not meshes:
        return
    # clear the selection so that the field is not created as a child of / connected to a mesh
    cmds.select(clear=True)
    created = getattr(cmds, field_type)()
    field = created[0] if isinstance(created, (list, tuple)) else created
    cmds.select(meshes, replace=True)
    if _run_fem("fem -connectField {}".format(_quote([field] + meshes))):
        cmds.select(field, replace=True)


def connect_selected_fields():
    """Connect the selected fields to the selected tissues / cloths (fields then meshes in the selection)."""
    _run_fem("fem -connectField")


# -----------------------------------------------------------------------
# Remove
# -----------------------------------------------------------------------

def remove_selected():
    """Remove the FEM nodes of the selected meshes."""
    meshes = _require_meshes("remove from FEM")
    if meshes:
        _run_fem("fem -remove {}".format(_quote(meshes)))


def _is_cloth(transform):
    """True when the mesh was built with fem -cloth (its base tMaterial is fed by a tCloth)."""
    for node, node_type in _chain_nodes(transform):
        if node_type != "tMaterial":
            continue
        sources = cmds.listConnections(node + ".iGeo", source=True, destination=False) or []
        if any(cmds.nodeType(src) == "tCloth" for src in sources):
            return True
    return False


def remove_cloths():
    """Remove the FEM nodes of the selected cloth meshes."""
    meshes = [m for m in _require_meshes("remove cloth") if _is_cloth(m)]
    if not meshes:
        _warn("No selected mesh is a cloth.")
        return
    _run_fem("fem -remove {}".format(_quote(meshes)))


def remove_all():
    """Remove the whole FEM rig after confirmation."""
    answer = cmds.confirmDialog(
        title="FEM - Remove All",
        message="Remove the entire FEM rig of the current solver?",
        button=["Remove", "Cancel"],
        defaultButton="Cancel",
        cancelButton="Cancel",
        dismissString="Cancel",
    )
    if answer == "Remove":
        _run_fem("fem -remove -all")


# -----------------------------------------------------------------------
# Paint
# -----------------------------------------------------------------------

def paint_material_weights():
    """Paint the weights of the last tMaterial layer of the selected mesh."""
    _paint("tMaterial", "material weights")


def paint_collision_map_weights():
    """Paint the collision map of the selected mesh (created at 0 = collides, 1 = the vertex takes no part in any contact)."""
    _paint("tCollisionMap", "collision map weights")


def paint_fiber_weights():
    """Paint the weights of the last tFiber of the selected mesh."""
    _paint("tFiber", "fiber weights")


def paint_fiber_end_points():
    """Paint the endPoints (0 = in, 1 = out, 0.5 = free) of the last tFiber of the selected mesh."""
    _paint("tFiber", "fiber endPoints", attr="endPoints")


def paint_rest_shape_weights():
    """Paint the per-vertex multiplier of the tRestShape of the selected mesh (1 = full effect)."""
    _paint("tRestShape", "rest shape weights")


def paint_attachment_weights():
    """Paint the weights of the tAttachment of the selected mesh."""
    _paint("tAttachment", "attachment weights")


# Last tAttachment painted by paint_attachment_source / _target: while painting the mesh is selected, the other side of
# the same attachment is found from it
_last_painted_attachment = None


def _attachment_mesh(node, index):
    """Mesh transform deformed by input[index] of a tAttachment (0 source, 1 target), None when not connected."""
    shapes = cmds.deformer(node, query=True, geometry=True) or []
    indices = cmds.deformer(node, query=True, geometryIndices=True) or []
    for shape, geometry_index in zip(shapes, indices):
        if geometry_index == index:
            return (cmds.listRelatives(shape, parent=True) or [shape])[0]
    return None


def _attachment_to_paint():
    """
    tAttachment to paint: the selected one, else the last painted one when its source or target mesh is selected (the
    paint tool keeps the mesh selected), else the attachment of the selected source mesh.
    """
    nodes = cmds.ls(selection=True, type="tAttachment") or []
    if nodes:
        return nodes[0]
    last = _last_painted_attachment
    if last and cmds.objExists(last):
        meshes = [m for m in (_attachment_mesh(last, 0), _attachment_mesh(last, 1)) if m]
        selected = set(cmds.ls(selection=True, long=True) or [])
        if any(m in selected for m in cmds.ls(meshes, long=True)):
            return last
    nodes = _selected_attachments()
    return nodes[0] if nodes else None


def _paint_attachment_side(node, index):
    global _last_painted_attachment
    side = "source" if index == 0 else "target"
    node = node or _attachment_to_paint()
    if not node:
        _warn("Select a tAttachment node (or its source mesh) to paint its {} weights.".format(side))
        return
    transform = _attachment_mesh(node, index)
    if not transform:
        _warn("{} has no {} mesh.".format(node, side))
        return
    _last_painted_attachment = node
    _open_paint(transform, node, "tAttachment")


def paint_attachment_source(node=None):
    """
    Paint the source weights (weightList[0]) of a tAttachment on its source mesh.
    :param node: tAttachment; the selected one (or the one being painted) when None.
    """
    _paint_attachment_side(node, 0)


def paint_attachment_target(node=None):
    """
    Paint the target weights (weightList[1], > 0 counts as 1) of a tAttachment on its target mesh.
    :param node: tAttachment; the selected one (or the one being painted) when None.
    """
    _paint_attachment_side(node, 1)


def _mesh_fn(transform):
    """(MFnMesh of the visible shape, world points)."""
    fn = om.MFnMesh(om.MSelectionList().add(_visible_shape(transform)).getDagPath(0))
    return fn, fn.getPoints(om.MSpace.kWorld)


def _closest_on_mesh(intersector, fn, points, matrix, position):
    """
    (distance, [(vertex, barycentric weight) x 3]) of the closest point of a mesh.
    :param matrix: (world matrix, its inverse) of the mesh: the intersector works in object space.
    """
    hit = intersector.getClosestPoint(om.MPoint(position) * matrix[1])
    p = om.MPoint(hit.point) * matrix[0]
    tri = fn.getPolygonTriangleVertices(hit.face, hit.triangle)
    a, b, c = (points[v] for v in tri)
    # barycentric coordinates of p in the triangle (computed here: no convention of MPointOnMesh to rely on)
    v0, v1, v2 = b - a, c - a, p - a
    d00, d01, d11 = v0 * v0, v0 * v1, v1 * v1
    d20, d21 = v2 * v0, v2 * v1
    den = d00 * d11 - d01 * d01
    if abs(den) < 1e-20:
        bary = (1.0, 0.0, 0.0)
    else:
        v = (d11 * d20 - d01 * d21) / den
        w = (d00 * d21 - d01 * d20) / den
        bary = (1.0 - v - w, v, w)
    return position.distanceTo(p), list(zip(tri, bary))


def _intersector(transform):
    shape = _visible_shape(transform)
    path = om.MSelectionList().add(shape).getDagPath(0)
    intersector = om.MMeshIntersector()
    # identity: the intersector works in object space, the points are converted by _closest_on_mesh
    intersector.create(path.node(), om.MMatrix())
    matrix = path.inclusiveMatrix()
    return intersector, (matrix, matrix.inverse())


def _projected_weights(source, source_weights, target, target_mask):
    """
    Source weights carried over to the target mesh: each target vertex takes the weight interpolated at its closest
    point on the source, within the reach of the attachment (farthest painted source vertex to the target, x 1.5).
    :param target_mask: Painted target weights (0 = not attachable), None when not painted.
    """
    source_fn, source_points = _mesh_fn(source)
    target_fn, target_points = _mesh_fn(target)
    source_hit, source_matrix = _intersector(source)
    target_hit, target_matrix = _intersector(target)
    reach = 0.0
    for vertex, weight in enumerate(source_weights):
        if weight > 0.0:
            distance = _closest_on_mesh(target_hit, target_fn, target_points, target_matrix, source_points[vertex])[0]
            reach = max(reach, distance)
    bbox = cmds.exactWorldBoundingBox(target)
    reach = max(reach * 1.5, 1e-3 * om.MVector(bbox[3] - bbox[0], bbox[4] - bbox[1], bbox[5] - bbox[2]).length())
    weights = [0.0] * len(target_points)
    for vertex, position in enumerate(target_points):
        if target_mask is not None and target_mask[vertex] <= 0.0:
            continue
        distance, corners = _closest_on_mesh(source_hit, source_fn, source_points, source_matrix, position)
        if distance <= reach:
            weights[vertex] = min(1.0, max(0.0, sum(source_weights[v] * b for v, b in corners)))
    return weights


def _copy_attachment_settings(old, new):
    """Values of the keyable / channel box attributes of old on new, and their incoming connections (keys...)."""
    attrs = (cmds.listAttr(old, keyable=True) or []) + (cmds.listAttr(old, channelBox=True) or [])
    for attr in attrs:
        # children of the deformer array input[] (input.componentTagExpression, Maya 2022+) belong to the deformer
        # wiring, not to the settings, and have no plug without an index
        if "." in attr or not cmds.attributeQuery(attr, node=new, exists=True):
            continue
        plug, new_plug = "{}.{}".format(old, attr), "{}.{}".format(new, attr)
        sources = cmds.listConnections(plug, source=True, destination=False, plugs=True) or []
        if sources:
            cmds.connectAttr(sources[0], new_plug, force=True)
        elif cmds.getAttr(new_plug, settable=True):
            cmds.setAttr(new_plug, cmds.getAttr(plug))


def _geometry_index(node, transform):
    """Geometry index of a mesh in a deformer (0 source / 1 target for a tAttachment)."""
    for index in (0, 1):
        if _attachment_mesh(node, index) == transform:
            return index
    return None


def swap_attachment(node=None):
    """
    Swap the source and the target of a tAttachment: a new attachment target -> source with the same settings, the
    old one deleted. Paint kept: the source weights become the target weights of the new attachment, and its source
    weights are the old source weights projected on the old target (closest point, within the attachment reach).
    :param node: tAttachment; the selected one (or the one being painted) when None.
    :return: The new tAttachment, None on failure.
    """
    global _last_painted_attachment
    from ..rig import scene as rig_scene

    node = node or _attachment_to_paint()
    if not node:
        _warn("Select a tAttachment node (or its source mesh) to swap.")
        return None
    source, target = _attachment_mesh(node, 0), _attachment_mesh(node, 1)
    if not source or not target:
        _warn("{} has no source or no target mesh.".format(node))
        return None
    source_count = cmds.polyEvaluate(source, vertex=True)
    target_count = cmds.polyEvaluate(target, vertex=True)
    source_weights = rig_scene.read_weights(node, source_count, 0) or [1.0] * source_count
    target_mask = rig_scene.read_weights(node, target_count, 1)
    new_source_weights = _projected_weights(source, source_weights, target, target_mask)

    cmds.undoInfo(openChunk=True, chunkName="femSwapAttachment")
    try:
        before = cmds.ls(type="tAttachment") or []
        if not _run_fem("fem -attachment {}".format(_quote([target, source]))):
            return None
        created = [n for n in cmds.ls(type="tAttachment") or [] if n not in before]
        if not created:
            _error("fem -attachment {} {} created no tAttachment.".format(target, source))
            return None
        new = created[0]
        _copy_attachment_settings(node, new)
        # fem -attachment target source: target is input[0] (source weights), source input[1] (target weights)
        target_index = _geometry_index(new, target)
        rig_scene.write_weights(new, new_source_weights, 0 if target_index is None else target_index)
        rig_scene.write_weights(new, source_weights, 1 if target_index is None else 1 - target_index)
        cmds.delete(node)
    finally:
        cmds.undoInfo(closeChunk=True)
    _last_painted_attachment = new
    cmds.select(new, replace=True)
    om.MGlobal.displayInfo("{} {} swapped: {} (source {}, target {})".format(_LOG_PREFIX, node, new, target, source))
    return new


def paint_fat_depth_map():
    """Paint the depthMap of the projected fat of the selection (0 = on the projection, 1 = minThickness under the outer, a blend weight)."""
    paint_fat_project_map("depthMap")


def paint_fat_tension_map():
    """Paint the tensionMap of the projected fat of the selection (0 = follows the valleys, 1 = spans them)."""
    paint_fat_project_map("tensionMap")


def paint_fat_offset_map():
    """Paint the offsetMap of the projected fat of the selection (multiplies the offset above the targets)."""
    paint_fat_project_map("offsetMap")


def paint_fat_relax_map():
    """Paint the relaxMap of the projected fat of the selection (relax step multiplier: 0 = the raw projection)."""
    paint_fat_project_map("relaxMap")


def paint_tet_refinement_weights():
    """Paint the tetrahedra refinement weights (tTets) of the selected mesh."""
    _paint("tTets", "tet refinement weights")


# -----------------------------------------------------------------------
# Tools
# -----------------------------------------------------------------------

def export_scene():
    """Export the current solver scene as an OzSim study (.json) or recording (.ozrec) (femExport)."""
    paths = cmds.fileDialog2(
        caption="Export FEM Scene",
        fileMode=0,
        fileFilter="OzSim study (*.json);;OzSim recording (*.ozrec)",
        okCaption="Export",
    )
    if not paths:
        return
    path = paths[0].replace("\\", "/")
    _run_fem('femExport -file "{}" -backend sofa'.format(path))


def _rig_report(label, report):
    """Log the summary of a rig command (the skipped / remapped lines are already Maya warnings)."""
    om.MGlobal.displayInfo("{} {}: {}".format(_LOG_PREFIX, label, report.summary()))


def _rig_file(caption, mode, ok):
    # .ozrig: the block container (rig.serialize, chosen by the extension), .json: the same rig as plain JSON
    paths = cmds.fileDialog2(caption=caption, fileMode=mode, fileFilter="Oz Rig (*.ozrig);;FEM Rig JSON (*.json)", okCaption=ok)
    return paths[0] if paths else None


def export_rig(selection=False):
    """Save the rig of the open scene (FEM, or of another solver through its transfer package) to a .ozrig or JSON file
    (rig.commands.save)."""
    path = _rig_file("Export Rig", 0, "Export")
    if not path:
        return
    from ..rig import commands
    try:
        _, report = commands.save(path, selection=selection)
    except RuntimeError as exc:
        _error("Rig export failed: {}".format(exc))
        return
    _rig_report("rig exported", report)


def export_selected_rig():
    """Save the rig of the selected meshes only; refused (nothing written) when no mesh is selected, like Mirror Rig."""
    from ..rig.builder import selected_meshes
    if not selected_meshes():
        _warn("rig export: select the meshes to export (or their FEM nodes): nothing written")
        return
    export_rig(selection=True)


def import_rig(update_only=False):
    """Build a rig file in the open scene: missing nodes created, existing ones updated (rig.commands.load)."""
    path = _rig_file("Update Rig" if update_only else "Import Rig", 1, "Update" if update_only else "Import")
    if not path:
        return
    from ..rig import commands
    try:
        report = commands.load(path, update_only=update_only)
    except RuntimeError as exc:
        _error("Rig import failed: {}".format(exc))
        return
    _rig_report("rig updated" if update_only else "rig imported", report)


def update_rig():
    """Write the values of a rig file on the existing nodes only."""
    import_rig(update_only=True)


def scene_mesh_names():
    """Transform names of the scene meshes (intermediate shapes skipped): names scanned for the side convention."""
    shapes = cmds.ls(type="mesh", noIntermediate=True, long=True) or []
    return sorted(set(cmds.listRelatives(s, parent=True)[0] for s in shapes))


def scan_side_naming():
    """
    Side naming convention of the scene meshes (Scan button of the Mirror / Paste Rig option boxes).
    :return: ([(search, replace, pair count)], [(center, count)]), best first (``*_L`` / ``*_R`` forms).
    """
    from oz.rig.naming import scan_sides
    return scan_sides(scene_mesh_names())


def _check_regex(pattern):
    """Error message of an invalid search regex, None when valid."""
    try:
        re.compile(pattern)
    except re.error as exc:
        return "invalid search regex '{}': {}".format(pattern, exc)
    return None


def mirror_rig(search=None, replace=None, axis=None, center=None):
    """
    Mirror the rig of the selected meshes (never the whole rig) onto the meshes named by search / replace:
    source side names matched by the search regex, maps mirrored geometrically across the axis, the maps
    on the central meshes (center regex, or matched by no side) mirrored in space on the same mesh.
    Defaults come from the Mirror Rig option box.
    """
    search = get_option(MIRROR_SEARCH) if search is None else search
    replace = get_option(MIRROR_REPLACE) if replace is None else replace
    axis = get_option(MIRROR_AXIS) if axis is None else axis
    center = get_option(MIRROR_CENTER) if center is None else center
    from oz.rig.naming import replacement_text, search_regex
    search, replace, center = search_regex(search), replacement_text(replace), search_regex(center)
    problem = "empty search" if not search else _check_regex(search) or (_check_regex(center) if center else None)
    if problem:
        _error("Rig mirror failed: {}".format(problem))
        return
    from ..rig import commands
    from oz.rig.naming import SideRule
    try:
        report = commands.mirror(rule=SideRule(search, replace, center=center or None), axis=axis.lower(),
                                 selection=True)
    except RuntimeError as exc:
        _error("Rig mirror failed: {}".format(exc))
        return
    _rig_report("rig mirrored ({} -> {}, {})".format(search, replace, axis.upper()), report)


def copy_rig():
    """Copy the rig of the selected meshes to the rig clipboard."""
    from ..rig import commands
    try:
        builder, _ = commands.copy()
    except RuntimeError as exc:
        _error("Rig copy failed: {}".format(exc))
        return
    om.MGlobal.displayInfo("{} rig copied: {}".format(_LOG_PREFIX, builder.stats()))


def paste_rig(search=None, replace=None, center=None, axis=None):
    """
    Build the rig clipboard in the scene, the names renamed by search / replace (copy / paste with
    substitution: copy the rig of ``l_*`` meshes, paste it with ``^l_`` -> ``r_``). An empty search pastes on the same names.
    The maps on the central meshes (center regex, or left unchanged by the search) of the nodes linking them to a
    renamed mesh are mirrored in space across axis ("off": pasted as is).
    Defaults come from the Paste Rig option box.
    """
    search = get_option(PASTE_SEARCH) if search is None else search
    replace = get_option(PASTE_REPLACE) if replace is None else replace
    center = get_option(PASTE_CENTER) if center is None else center
    axis = get_option(PASTE_AXIS) if axis is None else axis
    from oz.rig.naming import replacement_text, search_regex
    search, replace, center = search_regex(search), replacement_text(replace), search_regex(center)
    problem = (_check_regex(search) if search else None) or (_check_regex(center) if center else None)
    if problem:
        _error("Rig paste failed: {}".format(problem))
        return
    from ..rig import commands
    from oz.rig.naming import NameMapper
    mapper = NameMapper(regex=[(search, replace)]) if search else None
    try:
        report = commands.paste(mapper=mapper, mirror_axis=None if axis == "off" else axis.lower(),
                                center=center or None)
    except RuntimeError as exc:
        _error("Rig paste failed: {}".format(exc))
        return
    label = "rig pasted ({} -> {})".format(search, replace) if search else "rig pasted"
    _rig_report(label, report)
    if not search:
        from ..rig import scene
        from ..rig.builder import selected_meshes
        copied = set(scene.long_name(m) for m in commands.clipboard_meshes() if cmds.objExists(m))
        others = [m for m in selected_meshes() if scene.long_name(m) not in copied]
        if others:
            _warn("Paste Rig pasted the copied rig back on its own meshes; to paste it onto {} use "
                  "FEM Transfer > Paste Rig onto Selected".format(others))


def paste_rig_onto(parts=None, placement=None):
    """
    Paste the copied rig of one or several tissues onto the selected tissues / fats, whatever their names
    (materials, fibers, tets settings, attachments; layers / attachments of equal properties merged; on a fat the
    maps go on the inner and the outer). Defaults come from the option box.
    """
    parts = get_option(PASTE_ONTO_PARTS).split(",") if parts is None else parts
    placement = get_option(PASTE_ONTO_PLACEMENT) if placement is None else placement
    if not [p for p in parts if p]:
        _error("Rig paste onto failed: nothing to paste (check a part in the option box)")
        return
    from ..rig import commands
    try:
        report = commands.paste_onto(parts=[p for p in parts if p], placement=placement)
    except RuntimeError as exc:
        _error("Rig paste onto failed: {}".format(exc))
        return
    _rig_report("rig pasted onto the selection", report)


def rename_rig_nodes():
    """Name the FEM nodes after their meshes."""
    from ..rig import commands
    _rig_report("FEM nodes renamed", commands.rename_nodes())


def clean_rig_scene():
    """Delete the FEM nodes connected to no solver."""
    from ..rig import commands
    _rig_report("scene cleaned", commands.clean_scene())


def show_help():
    """Print the `fem` command help in the Script Editor."""
    _run_fem("fem -help")


def open_user_guide():
    """Open the Oz user guide (the site OZ_HELP points at) in the web browser, in the language of the system."""
    from oz import docs
    if not docs.open_user_guide(docs.system_language()):
        cmds.warning("Oz: no user guide found: OZ_HELP (set by the ozSolver package) must point at the built HTML site")


# -----------------------------------------------------------------------
# Mesh inspection / proximity (reference tools clones)
# -----------------------------------------------------------------------

def get_option(option):
    """
    Read a tool option stored as an optionVar.
    :param option: (optionVar name, default value) tuple, e.g. PROXIMITY_RADIUS.
    :return: The stored float, or the default.
    """
    name, default = option
    if cmds.optionVar(exists=name):
        return cmds.optionVar(query=name)
    return default


def set_option(option, value):
    """Store a tool option (optionVar, persistent across sessions)."""
    if isinstance(option[1], str):
        cmds.optionVar(stringValue=(option[0], value))
    else:
        cmds.optionVar(floatValue=(option[0], value))


def _eval_fem(command):
    """
    Evaluate a MEL command and return its result.
    :return: (True, result) on success, (False, None) if Maya raised an error.
    """
    try:
        return True, mel.eval(command)
    except RuntimeError as exc:
        _error("'{}' failed: {}".format(command, exc))
        return False, None


def _select_result(result, found_msg, empty_msg):
    """Select the returned components (or clear the selection) and report it."""
    if result:
        cmds.select(result, replace=True)
        om.MGlobal.displayInfo("{} {}".format(_LOG_PREFIX, found_msg.format(len(cmds.ls(result, flatten=True)))))
    else:
        cmds.select(clear=True)
        om.MGlobal.displayInfo("{} {}".format(_LOG_PREFIX, empty_msg))


def run_mesh_analysis():
    """Check the selected meshes (femMeshCheck, all checks) and select the problem areas."""
    meshes = _require_meshes("analyse")
    if not meshes:
        return
    ok, result = _eval_fem("femMeshCheck -select {}".format(_quote(meshes)))
    if not ok:
        return
    if result:
        om.MGlobal.displayInfo("{} Mesh analysis: problems selected (failed checks listed above)".format(_LOG_PREFIX))
    else:
        om.MGlobal.displayInfo("{} Mesh analysis: no problem found on {}".format(_LOG_PREFIX, ", ".join(meshes)))


def find_intersections():
    """Select the faces of the selected meshes that intersect another selected mesh."""
    meshes = _selected_meshes()
    if len(meshes) < 2:
        _warn("Select at least 2 meshes to find their intersections.")
        return
    ok, result = _eval_fem("femFindIntersections -excludeSelf {}".format(_quote(meshes)))
    if ok:
        _select_result(result, "{} intersecting faces selected.", "No intersection between the selected meshes.")


def find_self_intersections():
    """Select the faces of each selected mesh that intersect the same mesh."""
    meshes = _require_meshes("find its self intersections")
    if not meshes:
        return
    ok, result = _eval_fem("femFindIntersections -excludeOthers {}".format(_quote(meshes)))
    if ok:
        _select_result(result, "{} self intersecting faces selected.", "No self intersection found.")


def select_vertices_by_proximity(radius=None):
    """
    Select the vertices of the first selected mesh within the radius of the second one.
    :param radius: Distance (cm); the stored option when None.
    """
    meshes = _selected_meshes()
    if len(meshes) != 2:
        _warn("Select exactly 2 meshes: the mesh whose vertices are selected, then the reference mesh.")
        return
    if radius is None:
        radius = get_option(PROXIMITY_RADIUS)
    ok, result = _eval_fem("femFindVerticesByProximity -radius {} {}".format(radius, _quote(meshes)))
    if ok:
        _select_result(result, "{{}} vertices of {} within {} of {}.".format(meshes[0], radius, meshes[1]),
                       "No vertex of {} within {} of {}.".format(meshes[0], radius, meshes[1]))


def _attachments_with_source(nodes, mesh):
    """
    The tAttachment nodes whose source (input[0]) is the sim mesh of mesh: an attachment also sits in the chain of its
    target mesh (input[1]), and painting it from there would repaint the source weights of another mesh.
    """
    sim = cmds.ls(_sim_mesh(mesh), long=True)
    return [n for n in nodes if cmds.ls(_attachment_mesh(n, 0) or [], long=True) == sim]


def _selected_attachments():
    """
    tAttachment nodes to repaint: the selected tAttachment nodes, else the attachment of each
    selected source mesh (a mesh with several attachments must be resolved by selecting the node).
    """
    selection = cmds.ls(selection=True, long=False) or []
    nodes = [n for n in selection if cmds.nodeType(n) == "tAttachment"]
    if nodes:
        return nodes
    for mesh in _selected_meshes():
        found = _attachments_with_source([n for n, t in _chain_nodes(mesh) if t == "tAttachment"], mesh)
        if not found:
            _warn("{} is not the source of any attachment.".format(mesh))
        elif len(found) > 1:
            _warn("{} has several attachments ({}): select the one to paint.".format(mesh, ", ".join(found)))
        else:
            nodes.append(found[0])
    return nodes


def _run_and_select(command, created_label):
    """Run a creation command returning [node, mesh, node, mesh...] and select the created meshes."""
    ok, result = _eval_fem(command)
    if ok and result:
        meshes = result[1::2]
        cmds.select(meshes, replace=True)
        om.MGlobal.displayInfo("{} {}: {}".format(_LOG_PREFIX, created_label, ", ".join(meshes)))


def create_iso_mesh():
    """Remesh each selected mesh into a quality isosurface triangle mesh (femIsoMesh)."""
    meshes = _require_meshes("remesh")
    if meshes:
        _run_and_select("femIsoMesh {}".format(_quote(meshes)), "Isosurface mesh")


def create_delaunay_tet_mesh():
    """Build a Delaunay tet mesh (4 triangles per tet) of each selected closed mesh (femDelaunayTetMesh)."""
    meshes = _require_meshes("tetrahedralize")
    if meshes:
        _run_and_select("femDelaunayTetMesh {}".format(_quote(meshes)), "Delaunay tet mesh")


def poly_combine():
    """Combine the selected meshes into one live mesh (femPolyCombine)."""
    meshes = _selected_meshes()
    if not meshes:
        _warn("Select the meshes to combine.")
        return
    _run_and_select("femPolyCombine {}".format(_quote(meshes)), "Combined mesh")


def set_user_tet_mesh():
    """Select the tissue then a tet mesh (4 triangles per tet): the tissue uses it instead of its generated tets."""
    meshes = _selected_meshes()
    if len(meshes) != 2:
        _warn("Select the tissue, then the tet mesh (e.g. a Delaunay tet mesh).")
        return
    _run_fem("fem -userTetMesh {}".format(_quote(meshes)))


def remove_user_tet_mesh():
    """The selected tissues go back to their generated tets."""
    meshes = _require_meshes("remove its user tet mesh")
    if meshes:
        _run_fem("fem -removeUserTetMesh {}".format(_quote(meshes)))


def extract_rest_shape(smoothing=3):
    """
    Select the neutral mesh, the simulated mesh and the sculpted mesh (in that order): create the
    rest shape corrective <sculpted>_rest_shape_corrective (fem -restShape -pullBackGeo).
    :param smoothing: Smoothing passes of the pull back.
    """
    meshes = _selected_meshes()
    if len(meshes) != 3:
        _warn("Select 3 meshes: the neutral shape, the simulated shape, then the sculpted shape.")
        return
    ok, result = _eval_fem("fem -restShape -pullBackGeo -smoothing {} {}".format(smoothing, _quote(meshes)))
    if ok and result:
        cmds.select(result, replace=True)


def select_connected(node_type):
    """
    Select the FEM nodes of a type connected to the selection (whole scene when nothing is selected).
    :param node_type: tTissue, tCloth, tBone, tRestShape, tTets, tAttachment, tMaterial or tFiber.
    """
    ok, result = _eval_fem("femQuery -type {}".format(node_type))
    if ok:
        _select_result(result, "{} " + node_type + " node(s) selected.",
                       "No {} connected to the selection.".format(node_type))


def select_in_hierarchy(node_type):
    """
    Select the meshes of the selected hierarchies that are FEM bodies of a type.
    :param node_type: tTissue, tCloth or tBone.
    """
    roots = cmds.ls(selection=True, long=True) or []
    if not roots:
        _warn("Select the root of a hierarchy.")
        return
    shapes = cmds.listRelatives(roots, allDescendents=True, type="mesh", fullPath=True, noIntermediate=True) or []
    shapes += cmds.ls(roots, type="mesh", long=True) or []
    transforms = []
    for shape in shapes:
        parent = (cmds.listRelatives(shape, parent=True, fullPath=True) or [None])[0]
        if parent and parent not in transforms:
            transforms.append(parent)
    result = None
    if transforms:
        ok, result = _eval_fem("femQuery -longNames -mesh -type {} {}".format(node_type, _quote(transforms)))
        if not ok:
            return
    _select_result(result, "{} " + node_type + " mesh(es) selected.", "No {} in the hierarchy.".format(node_type))


def paint_material_by_proximity(min_distance=None, max_distance=None, targets=None, reverse=None):
    """
    Repaint the last material layer of the selected mesh (or the selected tMaterial) from the distance to the muscles,
    the bones or both: 1 up to min_distance, 0 from max_distance (reverse: 1 - weight). Other selected meshes are used
    as the targets instead. The base material is not paintable.
    :param targets: 0 muscles and bones, 1 muscles, 2 bones; the stored option when None.
    :param reverse: 1 far from the targets, 0 on them; the stored option when None.
    """
    if min_distance is None:
        min_distance = get_option(MATERIAL_PROXIMITY_MIN)
    if max_distance is None:
        max_distance = get_option(MATERIAL_PROXIMITY_MAX)
    if targets is None:
        targets = int(get_option(MATERIAL_PROXIMITY_TARGETS))
    if reverse is None:
        reverse = bool(get_option(MATERIAL_PROXIMITY_REVERSE))
    transform, node = _resolve_target("tMaterial", "material weights")
    if not node:
        return
    others = [m for m in _selected_meshes() if _sim_mesh(m) != transform]
    flags = {1: " -muscles", 2: " -bones"}.get(int(targets), "") + (" -reverse" if reverse else "")
    _run_fem("femPaintMaterialByProximity -min {} -max {}{} {} {}".format(min_distance, max_distance, flags, node,
                                                                           _quote(others)))


def paint_attachments_by_proximity(min_distance=None, max_distance=None):
    """
    Repaint the source weights of the selected attachments from the distance to their target:
    1 up to min_distance, 0 from max_distance, linear in between.
    :param min_distance: Distance (cm); the stored option when None.
    :param max_distance: Distance (cm); the stored option when None.
    """
    if min_distance is None:
        min_distance = get_option(PAINT_PROXIMITY_MIN)
    if max_distance is None:
        max_distance = get_option(PAINT_PROXIMITY_MAX)
    nodes = _selected_attachments()
    if not nodes:
        _warn("Select a tAttachment node (or its source mesh).")
        return
    for node in nodes:
        _run_fem("femPaintAttachmentsByProximity -min {} -max {} {}".format(min_distance, max_distance, node))
