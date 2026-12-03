"""
paint_mask.py - paint limited to some vertices of a mesh (the regions of a cut body, Cut Manager > Mask Paint; one source of a
combined sim mesh, Show Source Alone).

While a mask is on:
- the Oz paint tools (_open_paint) select the allowed vertices instead of the mesh, so Artisan paints them only;
- every stroke of the attribute paint context is framed: the values of the other vertices are read before the stroke and
  written back after it (beforeStrokeCmd / afterStrokeCmd), so the mask holds whatever Artisan does; the shelf floods
  are framed the same way.
The write-back is not recorded in the undo queue: undoing a stroke restores the values Artisan saved before it, which
are the masked values already. Redoing a stroke applies the values it recorded, those of the vertices outside the mask
included, so a Redo script job writes the kept values back. A scene change switches the mask off.
"""
import maya.cmds as cmds
import maya.api.OpenMaya as om

CONTEXT = "artAttrContext"   # the attribute paint context created by ArtPaintAttrTool (artAttrToolScript.mel)
_BEFORE = 'python("from oz_maya.tools import paint_mask; paint_mask.before_stroke()")'
_AFTER = 'python("from oz_maya.tools import paint_mask; paint_mask.after_stroke()")'

# mesh: shape long name; allowed: set of vertex ids; locked: sorted ids of the other vertices; label: for the messages
_STATE = {"mesh": None, "allowed": None, "locked": None, "label": "", "snapshot": None, "kept": None, "jobs": []}


def _shape(mesh):
    if cmds.nodeType(mesh) == "mesh":
        return cmds.ls(mesh, long=True)[0]
    shapes = cmds.listRelatives(mesh, shapes=True, noIntermediate=True, fullPath=True, type="mesh") or []
    return shapes[0] if shapes else None


def is_active():
    return _STATE["mesh"] is not None and cmds.objExists(_STATE["mesh"])


def label():
    """The label of the mask on ("" when off): tells whose mask it is (the Cut Manager, Show Source Alone)."""
    return _STATE["label"] if is_active() else ""


def mask_of(transform):
    """Allowed vertex ids when the mask is on this mesh, None otherwise."""
    if not is_active() or not transform or not cmds.objExists(transform):
        return None
    return sorted(_STATE["allowed"]) if _shape(transform) == _STATE["mesh"] else None


def enable(mesh, vertices, label=""):
    """Paint limited to the given vertices of mesh (transform or shape) from now on."""
    shape = _shape(mesh)
    if not shape:
        return False
    allowed = set(int(v) for v in vertices)
    count = cmds.polyEvaluate(shape, vertex=True)
    _STATE.update(mesh=shape, allowed=allowed, locked=[v for v in range(count) if v not in allowed], label=label,
                  snapshot=None, kept=None)
    _watch_scene()
    install()
    select_allowed()
    om.MGlobal.displayInfo("[FEMSolver] Paint masked to {} ({} of {} vertices)".format(label or shape, len(allowed), count))
    return True


def disable():
    """Paint on the whole mesh again."""
    was = is_active()
    _kill_jobs()
    _STATE.update(mesh=None, allowed=None, locked=None, label="", snapshot=None, kept=None)
    if cmds.about(batch=True):
        return
    if cmds.artAttrCtx(CONTEXT, exists=True):
        for flag in ("beforeStrokeCmd", "afterStrokeCmd"):
            if cmds.artAttrCtx(CONTEXT, query=True, **{flag: True}) in (_BEFORE, _AFTER):
                cmds.artAttrCtx(CONTEXT, edit=True, **{flag: ""})
    if was:
        om.MGlobal.displayInfo("[FEMSolver] Paint mask off")


def _watch_scene():
    """Script jobs of an active mask: off when another scene is opened, kept values written back after a Redo."""
    _kill_jobs()
    if cmds.about(batch=True):
        return
    for event in ("SceneOpened", "NewSceneOpened"):
        _STATE["jobs"].append(cmds.scriptJob(event=[event, disable]))
    _STATE["jobs"].append(cmds.scriptJob(event=["Redo", restore_kept]))


def _kill_jobs():
    for job in _STATE["jobs"]:
        if cmds.scriptJob(exists=job):
            cmds.scriptJob(kill=job, force=True)
    _STATE["jobs"] = []


def restore_kept():
    """Writes the values of the vertices outside the mask back (a redone stroke applies its own values to all of them)."""
    if not is_active() or not _STATE["kept"] or cmds.currentCtx() != CONTEXT:
        return
    for (node, attr), values in _STATE["kept"].items():
        if cmds.objExists(node):
            write_values(node, attr, _STATE["mesh"], _STATE["locked"], values)


def install():
    """Frame the strokes of the attribute paint context (no-op without the context: done again when a paint opens)."""
    if not is_active() or cmds.about(batch=True) or not cmds.artAttrCtx(CONTEXT, exists=True):
        return
    cmds.artAttrCtx(CONTEXT, edit=True, beforeStrokeCmd=_BEFORE, afterStrokeCmd=_AFTER)


def select_allowed():
    """Select the allowed vertices (Artisan paints the selected components of a mesh)."""
    if not is_active():
        return
    cmds.select(_components(_STATE["mesh"], sorted(_STATE["allowed"])), replace=True)
    cmds.hilite(_transform(_STATE["mesh"]), replace=True)


def _transform(shape):
    return cmds.listRelatives(shape, parent=True, fullPath=True)[0]


def _components(shape, ids):
    """Compact vertex ranges: mesh.vtx[3:9]."""
    out = []
    start = prev = None
    for v in ids:
        if start is None:
            start = prev = v
        elif v == prev + 1:
            prev = v
        else:
            out.append((start, prev))
            start = prev = v
    if start is not None:
        out.append((start, prev))
    xf = _transform(shape)
    return ["{}.vtx[{}]".format(xf, a) if a == b else "{}.vtx[{}:{}]".format(xf, a, b) for a, b in out]


# -----------------------------------------------------------------------
# Values of the painted attribute
# -----------------------------------------------------------------------

def _painted():
    """(node, attr) painted by the attribute paint context, None when none."""
    if cmds.about(batch=True) or not cmds.artAttrCtx(CONTEXT, exists=True):
        return None
    selected = cmds.artAttrCtx(CONTEXT, query=True, attrSelected=True) or ""
    parts = selected.split(".")
    if len(parts) < 3 or not cmds.objExists(parts[1]):
        return None
    return parts[1], parts[2]


def _plug(name):
    sel = om.MSelectionList()
    sel.add(name)
    return sel.getPlug(0)


def _weights_plug(node, shape):
    """node.weightList[i].weights of the geometry shape of a deformer, None when shape is not one of its geometries."""
    if not cmds.attributeQuery("weightList", node=node, exists=True):
        return None
    geometries = cmds.deformer(node, query=True, geometry=True) or []
    indices = cmds.deformer(node, query=True, geometryIndices=True) or []
    for geometry, index in zip(geometries, indices):
        if _shape(geometry) == shape:
            return _plug("{}.weightList[{}].weights".format(node, index))
    return None


def read_values(node, attr, shape, ids):
    """Values of node.attr at the vertices ids of shape: deformer weights or a per-vertex doubleArray. None if neither."""
    if attr == "weights":
        plug = _weights_plug(node, shape)
        if plug is None:
            return None
        return [plug.elementByLogicalIndex(v).asFloat() for v in ids]
    if cmds.getAttr("{}.{}".format(node, attr), type=True) == "doubleArray":
        if shape not in [_shape(g) for g in cmds.deformer(node, query=True, geometry=True) or []]:
            return None
        values = cmds.getAttr("{}.{}".format(node, attr)) or []
        return [values[v] if v < len(values) else None for v in ids]
    return None


def write_values(node, attr, shape, ids, values):
    """Writes values at the vertices ids (only where they differ), outside the undo queue. Returns the count written."""
    current = read_values(node, attr, shape, ids)
    if current is None:
        return 0
    changed = [(v, x) for v, x, c in zip(ids, values, current) if x is not None and c != x]
    if not changed:
        return 0
    if attr == "weights":
        plug = _weights_plug(node, shape)
        for v, x in changed:
            plug.elementByLogicalIndex(v).setFloat(x)   # MPlug.set*: not in the undo queue
    else:
        plug = _plug("{}.{}".format(node, attr))
        array = list(om.MFnDoubleArrayData(plug.asMObject()).array())
        for v, x in changed:
            array[v] = x
        plug.setMObject(om.MFnDoubleArrayData().create(array))
    return len(changed)


# -----------------------------------------------------------------------
# Stroke frame
# -----------------------------------------------------------------------

def before_stroke():
    _STATE["snapshot"] = None
    painted = _painted()
    if not is_active() or not painted:
        return
    values = read_values(painted[0], painted[1], _STATE["mesh"], _STATE["locked"])
    if values is not None:
        _STATE["snapshot"] = (painted, values)


def after_stroke():
    snapshot = _STATE["snapshot"]
    _STATE["snapshot"] = None
    if not is_active() or not snapshot:
        return
    (node, attr), values = snapshot
    _STATE["kept"] = dict(_STATE["kept"] or {})
    _STATE["kept"][(node, attr)] = values
    restored = write_values(node, attr, _STATE["mesh"], _STATE["locked"], values)
    if restored:
        om.MGlobal.displayInfo("[FEMSolver] Paint mask: {} vertices outside {} kept".format(restored, _STATE["label"]))


def framed(func):
    """Runs func (a flood...) inside a stroke frame."""
    before_stroke()
    try:
        func()
    finally:
        after_stroke()
