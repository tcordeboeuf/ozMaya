"""
solver.py - Solver rig node: tSolverTransform (attrs, TRS, parent), its solver shape, tSolverDraw, tSolverRunup and tCache
(parts). The tCache part holds the settings of the cache only (its frames and its cacheFile are not rig data): the
cache is recreated empty by `fem -cache` and records again.
"""
from .._maya import cmds

from .. import scene
from oz.rig import serialize
from .base import RigNode, register
from oz.rig.model import solver as _model

SOLVER_SHAPE_TYPES = ("sofaSolverShape",)
XFORM_CHANNELS = ("tx", "ty", "tz", "rx", "ry", "rz", "sx", "sy", "sz")
# Runup attributes: on tSolverRunup, on the solver shape in the rig files written before it (moved at build)
RUNUP_ATTRS = ("runupWeight", "affectInertialDamping", "affectSolverGravity", "affectRestShapeEnvelope",
               "affectRestScaleEnvelope", "affectPressureEnvelope", "affectSurfaceTensionEnvelope",
               "affectFiberExcitation", "affectIntegratorHistory", "affectGlueEnvelope", "affectNumericalDamping",
               "affectFieldEnvelope", "runupInertialLaw")
_TRS_ATTRS = ("translate", "rotate", "scale", "rotateOrder") + XFORM_CHANNELS + (
    "translateX", "translateY", "translateZ", "rotateX", "rotateY", "rotateZ", "scaleX", "scaleY", "scaleZ")
# tCache attributes that are not settings: the file of its frames and the internal revision
_CACHE_SKIP = ("cacheFile", "revision")


def solver_shape(xform):
    """Solver shape (sofaSolverShape) of a tSolverTransform, None when it has none."""
    for node_type in SOLVER_SHAPE_TYPES:
        shapes = cmds.listRelatives(xform, children=True, type=node_type) or []
        if shapes:
            return shapes[0]
    return None


def solver_draw(shape):
    """tSolverDraw locator of a solver shape (shapes: not its transform, the solver transform)."""
    draws = scene.destinations(shape + ".oDraw", node_type="tSolverDraw")
    return draws[0] if draws else None


def solver_runup(shape):
    """tSolverRunup feeding a solver shape (iRunup), None when it has none."""
    runups = scene.sources(shape + ".iRunup", node_type="tSolverRunup") if shape else []
    return runups[0] if runups else None


def solver_cache(shape):
    """tCache feeding a solver shape (iCache), None when it has none."""
    caches = scene.sources(shape + ".iCache", node_type="tCache") if shape else []
    return caches[0] if caches else None


def _split_runup(part):
    """(shape part without the runup attributes, runup part) of a solver shape part written before tSolverRunup."""
    shape, runup = {}, {}
    for key in ("attrs", "keys"):
        values = part.get(key) or {}
        shape[key] = dict((k, v) for k, v in values.items() if k not in RUNUP_ATTRS)
        runup[key] = dict((k, v) for k, v in values.items() if k in RUNUP_ATTRS)
    if part.get("ramps"):
        shape["ramps"] = part["ramps"]
    return shape, runup


@register
class SolverNode(_model.SolverNode, RigNode):
    def scene_key(self, ctx):
        return (self.TYPE, self.name or self.id)

    @classmethod
    def read(cls, found, rctx):
        xform = found.node
        node = cls(serialize.solver_id(scene.short(xform)), scene.short(xform))
        shape = solver_shape(xform)
        node.data["backend"] = "sofa"
        node.data["rotateOrder"] = cmds.getAttr(xform + ".rotateOrder")
        for key, attr in (("t", "translate"), ("r", "rotate"), ("s", "scale")):
            node.data[key] = list(cmds.getAttr("{}.{}".format(xform, attr))[0])
        parent = cmds.listRelatives(xform, parent=True, fullPath=True)
        node.refs["parent"] = parent[0] if parent else None
        rctx.read_attrs(node, xform, skip=_TRS_ATTRS)
        for channel in XFORM_CHANNELS:
            plug = "{}.{}".format(xform, channel)
            source = scene.sources(plug)
            if source and not cmds.nodeType(source[0]).startswith(("animCurve", "unitConversion")):
                rctx.report.warn("{} is driven by {}: only its value at the start frame is copied".format(
                    plug, source[0]))
            keys = scene.curve_keys(plug) if source else []
            if keys:
                node.keys[channel] = keys
                node.data.setdefault("curves", {})[channel] = scene.curve_info(plug)
        node.parts["shape"] = rctx.read_part(shape)
        draw = solver_draw(shape)
        if draw:
            node.parts["draw"] = rctx.read_part(draw)
        runup = solver_runup(shape)
        if runup:
            node.parts["runup"] = rctx.read_part(runup)
        cache = solver_cache(shape)
        if cache:
            part = rctx.read_part(cache, skip=_CACHE_SKIP)
            if part.pop("keys", None):
                rctx.report.warn("{}: the keys of the cache settings are not kept, only their values".format(cache))
            part.pop("curves", None)
            node.parts["cache"] = part
        return node

    def create(self, ctx):
        backend = self.data.get("backend") or ctx.backend
        before = cmds.ls(type="tSolverTransform") or []
        scene.run_fem('-backend "{}"'.format(backend))
        scene.run_fem("-solver")
        created = scene.new_nodes("tSolverTransform", before)
        if not created:
            ctx.report.skip(self.label(), "fem -solver created no solver")
            return None
        xform = created[0]
        if self.name and not cmds.objExists(self.name):
            xform = cmds.rename(xform, self.name)
        return xform

    def apply(self, xform, ctx, created):
        parent = self.refs.get("parent")
        if parent:
            target = ctx.scene_name(parent)
            current = cmds.listRelatives(xform, parent=True, fullPath=True)
            if target and (not current or current[0] != scene.long_name(target)):
                xform = cmds.parent(xform, target, relative=True)[0]
                ctx.built[self.id] = xform
            elif not target:
                ctx.report.warn("solver parent {} is not in the scene, solver left in place".format(parent))
        if "attributes" in ctx.aspects:
            cmds.setAttr(xform + ".rotateOrder", self.data.get("rotateOrder", 0))
            for key, attr in (("t", "translate"), ("r", "rotate"), ("s", "scale")):
                if key in self.data and cmds.getAttr("{}.{}".format(xform, attr), settable=True):
                    cmds.setAttr("{}.{}".format(xform, attr), *self.data[key])
        ctx.write_attrs(xform, self.attrs, self.keys, self.ramps)
        if "worldScale" not in self.attrs and cmds.objExists(xform + ".worldScale") and created:
            cmds.setAttr(xform + ".worldScale", 1)               # hidden, the transform scale carries the unit
        shape = solver_shape(xform)
        shape_part, runup_part = _split_runup(self.parts.get("shape") or {})
        for key in ("attrs", "keys"):
            runup_part[key].update((self.parts.get("runup") or {}).get(key) or {})
        if "shape" in self.parts:
            ctx.write_part(shape, shape_part)
        draw = solver_draw(shape)
        if draw and "draw" in self.parts:
            ctx.write_part(draw, self.parts["draw"])
        runup = solver_runup(shape)
        if runup_part["attrs"] or runup_part["keys"]:
            if runup:
                ctx.write_part(runup, runup_part)
            else:
                ctx.report.warn("{} has no tSolverRunup: its runup values are not written".format(shape))
        if "cache" in self.parts:
            cache = solver_cache(shape)
            if not cache:
                scene.run_fem('-cache "{}"'.format(xform))
                cache = solver_cache(shape)
            if cache:
                ctx.write_part(cache, self.parts["cache"])
            else:
                ctx.report.warn("{}: fem -cache created no tCache, its settings are not written".format(xform))
        ctx.set_solver(xform)


def find_solvers():
    return cmds.ls(type="tSolverTransform") or []
