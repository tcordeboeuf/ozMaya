"""
constraints.py - Rig nodes linking bodies or driving them: tAttachment, tFiber, tLineOfAction, tRestShape.

Attachments and rest shapes are paired with the scene by their meshes and their occurrence (two attachments between
the same meshes), fibers by tissue and index, lines of action by their owner (fiber, or rest shape plug).
On a combined body (fat, -parts) the map of a deformer is one map over the sim mesh: stored cut by source (refs "parts",
"source_parts" / "target_parts" for the source / target map of an attachment), joined in tPart order at the build
(BuildContext.part_values). The target map of an attachment (weightList[1], 0 = the vertex refuses the attachment) is
saved only when painted.
"""
from .._maya import cmds

from .. import scene
from oz.rig.parameters import Map
from .base import RigNode, register
from oz.rig.model import constraints as _model


@register
class AttachmentNode(_model.AttachmentNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        node = cls("attachment:{}".format(found.info["position"]), scene.short(found.node))
        node.refs["source"] = found.refs["source"]
        node.refs["target"] = found.refs["target"]
        if found.info.get("target_body"):
            node.data["target_body"] = found.info["target_body"]
        rctx.read_attrs(node, found.node)
        parts = found.refs.get("source_parts")
        if parts:
            values = scene.read_weights(found.node, sum(rctx.vertex_count(p) for p in parts), 0, 1.0)
            rctx.split_map(node, parts, values, "weights", 1.0, mesh_role="source", prefix="source_")
        else:
            node.maps["weights"] = rctx.read_map(found.node, found.refs["source"], role="source")
        # target map (weightList[1]): kept only when painted, the pairing never projects onto a vertex at 0
        parts = found.refs.get("target_parts")
        if parts:
            values = scene.read_weights(found.node, sum(rctx.vertex_count(p) for p in parts), 1, 1.0)
            if values is not None:
                rctx.split_map(node, parts, values, "target_weights", 1.0, binary=True, mesh_role="target", prefix="target_")
        else:
            map_ = rctx.read_map(found.node, found.refs["target"], role="target", index=1)
            map_.binary = True
            if map_.values is not None:
                node.maps["target_weights"] = map_
        return node

    def apply(self, node, ctx, created):
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps)
        if self.refs.get("source_parts"):
            ctx.write_part_maps(node, self, prefix="source_")
        elif "weights" in self.maps:
            ctx.write_map(node, self, "weights", self.maps["weights"])
        if self.refs.get("target_parts"):
            ctx.write_part_maps(node, self, "target_weights", "target_", index=1)
        elif "target_weights" in self.maps:
            ctx.write_map(node, self, "target_weights", self.maps["target_weights"])

    def create(self, ctx):
        bodies = {}
        for role in ("source", "target"):
            bodies[role] = ctx.body_type(self.refs[role])
            if not bodies[role]:
                ctx.report.skip(self.label(), "{} {} is not a body of the rig".format(role, self.refs[role]))
                return None
        # the target body of the file may be left out (build bones=False...): the attachment goes on the body of the scene
        stored = self.data.get("target_body")
        if stored and stored != bodies["target"]:
            ctx.report.remap(self.label(), "target {} was a {}, attached to its {}".format(
                self.refs["target"], stored, bodies["target"]))
        before = cmds.ls(type="tAttachment") or []
        scene.run_fem("-attachment {}".format(scene.quote([ctx.scene_name(self.refs["source"]),
                                                           ctx.scene_name(self.refs["target"])])))
        created = scene.new_nodes("tAttachment", before)
        if not created:
            ctx.report.skip(self.label(), "fem -attachment created no tAttachment")
            return None
        return created[0]


@register
class FiberNode(_model.FiberNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        mesh = found.refs["mesh"]
        index = found.info["index"]
        node = cls("fiber:{}:{}".format(mesh, index), scene.short(found.node))
        node.refs["mesh"] = mesh
        node.data["index"] = index
        rctx.read_attrs(node, found.node, driven_ok=("excitation",))
        rctx.read_part_maps(node, found.node, found.refs)
        if cmds.objExists(found.node + ".endPoints"):
            end_points = cmds.getAttr(found.node + ".endPoints")
            if end_points and found.refs.get("parts"):
                rctx.split_map(node, found.refs["parts"], list(end_points), "endPoints", 0.5, binary=True)
            elif end_points:
                node.maps["endPoints"] = Map(values=list(end_points), default=0.5, binary=True)
        drivers = [s for s in scene.sources(found.node + ".excitation", plugs=True)
                   if not cmds.nodeType(s).startswith(("animCurve", "unitConversion"))
                   and cmds.nodeType(s) != "tLineOfAction"]
        node.data["driver"] = drivers[0] if drivers else None
        return node

    def create(self, ctx):
        before = cmds.ls(type="tFiber") or []
        scene.run_fem("-fiber {}".format(scene.quote([ctx.scene_name(self.refs["mesh"])])))
        created = scene.new_nodes("tFiber", before)
        if not created:
            ctx.report.skip(self.label(), "fem -fiber created no tFiber")
            return None
        return created[0]

    def apply(self, node, ctx, created):
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps)
        if "weights" in self.maps:
            ctx.write_part_maps(node, self)
        if "endPoints" in self.maps and "maps" in ctx.aspects:
            values = ctx.part_values(self, "endPoints")
            if values is not None:
                cmds.setAttr(node + ".endPoints", values, type="doubleArray")
        driver = self.data.get("driver")
        if not driver:
            return
        if ctx.keep_drivers and cmds.objExists(driver):
            cmds.connectAttr(driver, node + ".excitation", force=True)
            ctx.report.note("{}: excitation driven by {} (reconnected)".format(node, driver))
        else:
            ctx.report.skip("{} excitation driver {}".format(self.label(), driver),
                            "external driver not reconnected (keep_drivers)")


@register
class LineOfActionNode(_model.LineOfActionNode, RigNode):
    def scene_key(self, ctx):
        owner = ctx.built.get(self.data.get("owner"))
        return (self.TYPE, scene.long_name(owner) if owner else None, self.data.get("plug"))

    @classmethod
    def read(cls, found, rctx):
        owner_id = found.info["owner_id"]
        plug = found.info.get("plug")
        suffix = plug or "loa"
        node = cls("loa:{}:{}".format(owner_id, suffix), scene.short(found.node))
        node.refs["curves"] = found.refs["curves"]
        node.data["owner"] = owner_id
        node.data["owner_type"] = found.info["owner_type"]
        node.data["plug"] = plug
        rctx.read_attrs(node, found.node)
        return node

    def create(self, ctx):
        owner = ctx.built.get(self.data.get("owner"))
        if not owner:
            ctx.report.skip(self.label(), "its owner {} is not built".format(self.data.get("owner")))
            return None
        target = owner
        plug = self.data.get("plug")
        if plug and plug.startswith("targetWeight["):
            position = int(plug[len("targetWeight["):-1])
            index = ctx.rest_targets.get((self.data["owner"], position))
            if index is None:
                ctx.report.skip(self.label(), "its rest shape target {} was not built".format(position))
                return None
            target = "{}.targetWeight[{}]".format(owner, index)
        elif plug:
            target = "{}.{}".format(owner, plug)
        curves = [ctx.scene_name(c) for c in self.refs["curves"]]
        # a line of action read once per fiber it drives: the fibers after the first one share the built node
        shared_key = (self.name, tuple(curves))
        shared = ctx.lines_of_action.get(shared_key)
        if not plug and shared and cmds.objExists(shared):
            scene.run_fem("-lineOfAction {}".format(scene.quote([shared, target])))
            return shared
        before = cmds.ls(type="tLineOfAction") or []
        scene.run_fem("-lineOfAction {}".format(scene.quote([target] + curves)))
        created = scene.new_nodes("tLineOfAction", before)
        if not created:
            ctx.report.skip(self.label(), "fem -lineOfAction created no tLineOfAction")
            return None
        if not plug:
            ctx.lines_of_action[shared_key] = created[0]
        return created[0]


@register
class RestShapeNode(_model.RestShapeNode, RigNode):
    @classmethod
    def read(cls, found, rctx):
        mesh = found.refs["mesh"]
        occurrence = found.info.get("occurrence", 0)
        node = cls("restShape:{}".format(mesh) + (":{}".format(occurrence) if occurrence else ""),
                   scene.short(found.node))
        node.refs["mesh"] = mesh
        targets, weights = [], []
        for position, index in enumerate(cmds.getAttr(found.node + ".target", multiIndices=True) or []):
            sources = scene.sources("{}.target[{}]".format(found.node, index))
            targets.append(scene.transform_of(sources[0]) if sources else "")
            plug = "{}.targetWeight[{}]".format(found.node, index)
            weights.append(cmds.getAttr(plug))
            driven = scene.sources(plug)
            keys = scene.curve_keys(plug) if driven else []
            if keys:
                node.keys["targetWeight[{}]".format(position)] = keys
            # a driver other than a curve (expression...) too: a scene export samples the weight per frame
            info = scene.curve_info(plug) if driven else None
            if info:
                node.data.setdefault("curves", {})["targetWeight[{}]".format(position)] = info
        node.refs["targets"] = targets
        node.data["target_weights"] = weights
        rctx.read_attrs(node, found.node)
        rctx.read_part_maps(node, found.node, found.refs)
        return node

    def create(self, ctx):
        mesh = ctx.scene_name(self.refs["mesh"])
        parts = self.refs.get("parts") or []
        # a combined body: the targets have the vertices of all its sources
        count = sum(ctx.vertex_count(ctx.scene_name(p)) for p in parts) if len(parts) > 1 else ctx.vertex_count(mesh)
        targets = []
        for target in self.refs.get("targets") or []:
            found = ctx.scene_name(target) if target else None
            if not found:
                ctx.report.skip("{} target {}".format(self.label(), target), "not in the scene")
            elif ctx.vertex_count(found) != count:
                ctx.report.skip("{} target {}".format(self.label(), target), "another topology than " + mesh)
            else:
                targets.append(found)
        if not targets:
            ctx.report.skip(self.label(), "no usable target")
            return None
        before = cmds.ls(type="tRestShape") or []
        scene.run_fem("-restShape {}".format(scene.quote([mesh] + targets)))
        created = scene.new_nodes("tRestShape", before)
        if not created:
            ctx.report.skip(self.label(), "fem -restShape created no tRestShape")
            return None
        return created[0]

    def _target_indices(self, node, ctx):
        """Stored target position -> target index of the scene node (matched by the connected target mesh)."""
        connected = {}
        for index in cmds.getAttr(node + ".target", multiIndices=True) or []:
            sources = scene.sources("{}.target[{}]".format(node, index))
            if sources:
                connected[scene.long_name(scene.transform_of(sources[0]))] = index
        indices = {}
        for position, target in enumerate(self.refs.get("targets") or []):
            found = ctx.long_name(target) if target else None
            if found in connected:
                indices[position] = connected[found]
        return indices

    def apply(self, node, ctx, created):
        target_keys = dict((k, v) for k, v in self.keys.items() if k.startswith("targetWeight["))
        other_keys = dict((k, v) for k, v in self.keys.items() if k not in target_keys)
        ctx.write_attrs(node, self.attrs, other_keys, self.ramps)
        indices = self._target_indices(node, ctx)
        for position, index in indices.items():
            ctx.rest_targets[(self.id, position)] = index
            attr = "targetWeight[{}]".format(index)
            weights = self.data.get("target_weights") or []
            keys = target_keys.get("targetWeight[{}]".format(position))
            if scene.sources("{}.{}".format(node, attr), node_type="tLineOfAction"):
                continue
            if keys and "keys" in ctx.aspects:
                ctx.write_keys(node, attr, keys)
            elif position < len(weights) and "attributes" in ctx.aspects:
                scene.set_value(node, attr, weights[position], ctx.report)
        if "weights" in self.maps:
            ctx.write_part_maps(node, self)
