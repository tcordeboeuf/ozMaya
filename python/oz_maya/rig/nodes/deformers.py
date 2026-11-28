"""
deformers.py - Rig nodes of the Maya deformers stacked on the rig meshes: skinCluster, blendShape, deltaMush, tension,
wrap.

They are found by walking the deformation chain of each mesh by geometry index (scene.chain_deformers), one rig node
per (deformer, mesh). Their per vertex maps are Map parameters: renamed, filtered and interpolated like the FEM ones.
They are built before the FEM nodes, in chain order (origin first).
"""
from .._maya import cmds
from .._maya import om
from .._maya import oma
from .._maya import mel

from .. import scene
from oz.rig.parameters import Map
from .base import RigNode, register
from oz.rig.model import deformers as _model

DEFORMER_TYPES = ("skinCluster", "blendShape", "deltaMush", "tension", "wrap")
_IN_BETWEEN_BASE = 5000


def geometry_index(node, mesh):
    """Geometry index of a mesh on a deformer, None when the deformer does not deform it."""
    long_mesh = scene.long_name(mesh)
    geometries = cmds.deformer(node, query=True, geometry=True) or []
    indices = cmds.deformer(node, query=True, geometryIndices=True) or []
    for shape, index in zip(geometries, indices):
        if scene.long_name(scene.transform_of(shape)) == long_mesh:
            return index
    return None


def _new_deformer(node_type, before):
    created = scene.new_nodes(node_type, before)
    return created[0] if created else None


class MayaDeformerNode(_model.MayaDeformerNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        mesh = found.refs["mesh"]
        node = cls("{}:{}:{}".format(cls.TYPE, mesh, scene.short(found.node)), scene.short(found.node))
        node.refs["mesh"] = mesh
        node.data["index"] = found.info.get("index", 0)
        rctx.read_attrs(node, found.node)
        node.read_extra(found.node, mesh, node.data["index"], rctx)
        return node

    def read_extra(self, node, mesh, index, rctx):
        """Weights and type specific data (default: the deformer weight map)."""
        self.maps["weights"] = rctx.read_map(node, mesh, index=index)

    def create_deformer(self, mesh, ctx):
        """Create the deformer on a mesh, return its name (subclasses)."""
        return None

    def create(self, ctx):
        mesh = ctx.scene_name(self.refs["mesh"])
        before = cmds.ls(type=self.TYPE) or []
        node = self.create_deformer(mesh, ctx)
        node = node or _new_deformer(self.TYPE, before)
        if not node:
            ctx.report.skip(self.label(), "no {} was created".format(self.TYPE))
            return None
        if self.name and not cmds.objExists(self.name):
            node = cmds.rename(node, self.name)
        return node

    def apply(self, node, ctx, created):
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps)
        index = geometry_index(node, ctx.scene_name(self.refs["mesh"]))
        if index is None:
            ctx.report.skip(self.label(), "{} does not deform {}".format(node, self.refs["mesh"]))
            return
        self.apply_extra(node, index, ctx)

    def apply_extra(self, node, index, ctx):
        weights = self.maps.get("weights")
        if weights and "maps" in ctx.aspects:
            values = ctx.map_values(self, "weights", weights)
            if values is not None:
                scene.write_weights(node, values, index)


# -----------------------------------------------------------------------
# skinCluster
# -----------------------------------------------------------------------

def _skin_fn(node):
    return oma.MFnSkinCluster(scene.depend_node(node))


def _mesh_components(mesh):
    path = scene.dag_path(scene.visible_shape(mesh))
    count = om.MFnMesh(path).numVertices
    component = om.MFnSingleIndexedComponent().create(om.MFn.kMeshVertComponent)
    om.MFnSingleIndexedComponent(component).addElements(list(range(count)))
    return path, component, count


@register
class SkinClusterNode(_model.SkinClusterNode, MayaDeformerNode):
    def read_extra(self, node, mesh, index, rctx):
        influences = [scene.short(i) for i in cmds.skinCluster(node, query=True, influence=True) or []]
        self.refs["influences"] = influences
        path, component, count = _mesh_components(mesh)
        weights, number = _skin_fn(node).getWeights(path, component)
        for position, influence in enumerate(influences):
            values = [weights[v * number + position] for v in range(count)]
            if any(values):
                self.maps["influence:{}".format(position)] = Map(values=values, default=0.0)
        indices = cmds.getAttr(node + ".blendWeights", multiIndices=True) or []
        if indices:
            blend = [0.0] * count
            for vertex in indices:
                if vertex < count:
                    blend[vertex] = cmds.getAttr("{}.blendWeights[{}]".format(node, vertex))
            self.maps["blendWeights"] = Map(values=blend, default=0.0)

    def create_deformer(self, mesh, ctx):
        influences = [ctx.scene_name(i) for i in self.refs.get("influences") or []]
        missing = [i for i, found in zip(self.refs.get("influences") or [], influences) if not found]
        if missing:
            ctx.report.warn("{}: influences {} are not in the scene, their weights are dropped".format(
                self.label(), missing))
        influences = [i for i in influences if i]
        if not influences:
            ctx.report.skip(self.label(), "no influence in the scene")
            return None
        kwargs = {"toSelectedBones": True}
        if "maxInfluences" in self.attrs:
            kwargs["maximumInfluences"] = self.attrs["maxInfluences"]
        if "skinningMethod" in self.attrs:
            kwargs["skinMethod"] = max(self.attrs["skinningMethod"], 0)
        # bound in the pose of the target scene: bindPreMatrix is computed there
        return cmds.skinCluster(influences, mesh, **kwargs)[0]

    def apply_extra(self, node, index, ctx):
        mesh = ctx.scene_name(self.refs["mesh"])
        stored = self.refs.get("influences") or []
        current = [scene.long_name(i) for i in cmds.skinCluster(node, query=True, influence=True) or []]
        for name in stored:
            found = ctx.scene_name(name)
            if found and scene.long_name(found) not in current:
                cmds.skinCluster(node, edit=True, addInfluence=found, weight=0.0)
        if "maps" not in ctx.aspects:
            return
        fn = _skin_fn(node)
        order = [p.fullPathName() for p in fn.influenceObjects()]
        path, component, count = _mesh_components(mesh)
        columns = {}
        for position, name in enumerate(stored):
            found = ctx.long_name(name)
            map_ = self.maps.get("influence:{}".format(position))
            if not found or found not in order or map_ is None:
                continue
            values = ctx.map_values(self, "influence:{}".format(position), map_)
            if values is not None:
                columns[order.index(found)] = values
        if not columns:
            return
        weights = om.MDoubleArray(count * len(order), 0.0)
        for vertex in range(count):
            total = sum(values[vertex] for values in columns.values())
            for column, values in columns.items():
                weights[vertex * len(order) + column] = values[vertex] / total if total > 0 else 0.0
        fn.setWeights(path, component, om.MIntArray(list(range(len(order)))), weights, False)
        blend = self.maps.get("blendWeights")
        if blend:
            values = ctx.map_values(self, "blendWeights", blend)
            if values is not None:
                cmds.setAttr("{}.blendWeights[0:{}]".format(node, len(values) - 1), *values)


# -----------------------------------------------------------------------
# blendShape
# -----------------------------------------------------------------------

def _aliases(node):
    """{weight index: alias} of a blendShape."""
    pairs = cmds.aliasAttr(node, query=True) or []
    aliases = {}
    for alias, plug in zip(pairs[::2], pairs[1::2]):
        if plug.startswith("weight["):
            aliases[int(plug[len("weight["):-1])] = alias
    return aliases


def _expand_components(components):
    """Vertex indices of a componentList (["vtx[0:3]", "vtx[7]"])."""
    indices = []
    for item in components or []:
        inside = item[item.index("[") + 1:item.index("]")]
        if ":" in inside:
            start, end = inside.split(":")
            indices.extend(range(int(start), int(end) + 1))
        elif inside != "*":
            indices.append(int(inside))
    return indices


@register
class BlendShapeNode(_model.BlendShapeNode, MayaDeformerNode):
    def read_extra(self, node, mesh, index, rctx):
        count = rctx.vertex_count(mesh)
        aliases = _aliases(node)
        group = "{}.inputTarget[{}]".format(node, index)
        targets, target_meshes = [], []
        for target in cmds.getAttr(node + ".weight", multiIndices=True) or []:
            items = []
            item_root = "{}.inputTargetGroup[{}].inputTargetItem".format(group, target)
            for item in cmds.getAttr(item_root, multiIndices=True) or []:
                plug = "{}[{}]".format(item_root, item)
                sources = scene.sources(plug + ".inputGeomTarget")
                entry = {"item": item, "mesh": None}
                if sources:
                    entry["mesh"] = len(target_meshes)
                    target_meshes.append(scene.transform_of(sources[0]))
                else:
                    points = cmds.getAttr(plug + ".inputPointsTarget") or []
                    vertices = _expand_components(cmds.getAttr(plug + ".inputComponentsTarget"))
                    entry["deltas"] = [[v] + list(p[:3]) for v, p in zip(vertices, points)]
                items.append(entry)
            weight_plug = "{}.weight[{}]".format(node, target)
            alias = aliases.get(target, "weight[{}]".format(target))
            targets.append({"index": target, "alias": alias, "weight": cmds.getAttr(weight_plug), "items": items})
            keys = scene.curve_keys(weight_plug) if scene.sources(weight_plug) else []
            if keys:
                self.keys[alias] = keys
                self.data.setdefault("curves", {})[alias] = scene.curve_info(weight_plug)
            values = self._read_multi("{}.inputTargetGroup[{}].targetWeights".format(group, target), count)
            if values is not None:
                self.maps["target:{}".format(target)] = Map(values=values)
        for alias in [t["alias"] for t in targets]:
            self.attrs.pop(alias, None)
        self.refs["targets"] = target_meshes
        self.data["targets"] = targets
        base = self._read_multi(group + ".baseWeights", count)
        if base is not None:
            self.maps["base"] = Map(values=base)

    @staticmethod
    def _read_multi(plug, count, default=1.0):
        indices = cmds.getAttr(plug, multiIndices=True) or []
        if not indices:
            return None
        values = [default] * count
        for vertex in indices:
            if vertex < count:
                values[vertex] = cmds.getAttr("{}[{}]".format(plug, vertex))
        return values

    def create_deformer(self, mesh, ctx):
        return cmds.blendShape(mesh)[0]

    def apply(self, node, ctx, created):
        # the target weights (aliases) are written by apply_extra, once the targets exist
        aliases = set(t["alias"] for t in self.data.get("targets") or [])
        keys = dict((k, v) for k, v in self.keys.items() if k not in aliases)
        ctx.write_attrs(node, self.attrs, keys, self.ramps)
        index = geometry_index(node, ctx.scene_name(self.refs["mesh"]))
        if index is None:
            ctx.report.skip(self.label(), "{} does not deform {}".format(node, self.refs["mesh"]))
            return
        self.apply_extra(node, index, ctx)

    def apply_extra(self, node, index, ctx):
        mesh = ctx.scene_name(self.refs["mesh"])
        target_meshes = self.refs.get("targets") or []
        aliases = dict((a, i) for i, a in _aliases(node).items())
        group = "{}.inputTarget[{}]".format(node, index)
        same = ctx.same_topology(self.refs["mesh"])
        used = set(cmds.getAttr(node + ".weight", multiIndices=True) or [])
        for target in self.data.get("targets") or []:
            label = "{} target {}".format(self.label(), target["alias"])
            weight_index = aliases.get(target["alias"])
            if weight_index is None:
                weight_index = target["index"] if target["index"] not in used else max(used | {-1}) + 1
                used.add(weight_index)
            for item in target["items"]:
                plug = "{}.inputTargetGroup[{}].inputTargetItem[{}]".format(group, weight_index, item["item"])
                if item.get("mesh") is not None:
                    source = ctx.scene_name(target_meshes[item["mesh"]])
                    if not source:
                        ctx.report.skip(label, "target mesh {} is not in the scene".format(target_meshes[item["mesh"]]))
                        continue
                    if not scene.sources(plug + ".inputGeomTarget"):
                        cmds.blendShape(node, edit=True, target=(mesh, weight_index, source,
                                                                 (item["item"] - _IN_BETWEEN_BASE) / 1000.0))
                elif not same:
                    ctx.report.skip(label, "stored deltas need the same topology as {}".format(mesh))
                else:
                    deltas = item.get("deltas") or []
                    cmds.setAttr(plug + ".inputPointsTarget", len(deltas), *[d[1:] + [1.0] for d in deltas],
                                 type="pointArray")
                    cmds.setAttr(plug + ".inputComponentsTarget", len(deltas),
                                 *["vtx[{}]".format(d[0]) for d in deltas], type="componentList")
            weight_plug = "{}.weight[{}]".format(node, weight_index)
            if not cmds.objExists(weight_plug):
                continue
            if target["alias"] not in aliases and not target["alias"].startswith("weight["):
                if not cmds.attributeQuery(target["alias"], node=node, exists=True):
                    cmds.aliasAttr(target["alias"], weight_plug)
            keys = self.keys.get(target["alias"])
            if keys and "keys" in ctx.aspects:
                ctx.write_keys(node, "weight[{}]".format(weight_index), keys)
            elif "attributes" in ctx.aspects and cmds.getAttr(weight_plug, settable=True):
                cmds.setAttr(weight_plug, target["weight"])
            map_ = self.maps.get("target:{}".format(target["index"]))
            values = ctx.map_values(self, "target:{}".format(target["index"]), map_) if map_ and \
                "maps" in ctx.aspects else None
            if values is not None:
                cmds.setAttr("{}.inputTargetGroup[{}].targetWeights[0:{}]".format(group, weight_index,
                                                                                   len(values) - 1), *values)
        base = self.maps.get("base")
        values = ctx.map_values(self, "base", base) if base and "maps" in ctx.aspects else None
        if values is not None:
            cmds.setAttr("{}.baseWeights[0:{}]".format(group, len(values) - 1), *values)


# -----------------------------------------------------------------------
# deltaMush, tension, wrap
# -----------------------------------------------------------------------

@register
class DeltaMushNode(_model.DeltaMushNode, MayaDeformerNode):
    def create_deformer(self, mesh, ctx):
        return cmds.deltaMush(mesh)[0]


@register
class TensionNode(_model.TensionNode, MayaDeformerNode):
    def create_deformer(self, mesh, ctx):
        return cmds.tension(mesh)[0]


_WRAP_DRIVER_ATTRS = ("dropoff", "smoothness", "inflType", "wrapSamples")


@register
class WrapNode(_model.WrapNode, MayaDeformerNode):
    def read_extra(self, node, mesh, index, rctx):
        MayaDeformerNode.read_extra(self, node, mesh, index, rctx)
        drivers, settings = [], []
        for slot in cmds.getAttr(node + ".driverPoints", multiIndices=True) or []:
            sources = scene.sources("{}.driverPoints[{}]".format(node, slot))
            if not sources:
                continue
            driver = scene.transform_of(sources[0])
            drivers.append(driver)
            settings.append(dict((a, cmds.getAttr("{}.{}".format(driver, a))) for a in _WRAP_DRIVER_ATTRS
                                 if cmds.attributeQuery(a, node=driver, exists=True)))
        self.refs["drivers"] = drivers
        self.data["driver_settings"] = settings

    def create_deformer(self, mesh, ctx):
        drivers = [ctx.scene_name(d) for d in self.refs.get("drivers") or []]
        if not drivers or not drivers[0]:
            ctx.report.skip(self.label(), "wrap driver {} is not in the scene".format(self.refs.get("drivers")))
            return None
        if len(drivers) > 1:
            ctx.report.skip("{} drivers {}".format(self.label(), drivers[1:]), "only the first wrap driver is rebuilt")
        settings = (self.data.get("driver_settings") or [{}])[0]
        attrs = self.attrs
        args = ["1", str(attrs.get("weightThreshold", 0.0)), str(attrs.get("maxDistance", 1.0)),
                str(settings.get("inflType", 2)), str(int(attrs.get("exclusiveBind", 0))),
                str(int(attrs.get("autoWeightThreshold", 1))), "0", str(int(attrs.get("falloffMode", 0)))]
        cmds.select(mesh, drivers[0], replace=True)
        # bound in the pose of the target scene (Maya duplicates the driver as its base mesh)
        created = mel.eval('doWrapArgList "7" {{{}}}'.format(", ".join('"{}"'.format(a) for a in args)))
        cmds.select(clear=True)
        for attr, value in settings.items():
            if cmds.attributeQuery(attr, node=drivers[0], exists=True):
                scene.set_value(drivers[0], attr, value, ctx.report)
        return created[0] if created else None
