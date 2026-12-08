"""
editor_actions.py - The actions of the Oz Editor in Maya: the column of buttons of an entry (and the right click of the tree), and the
pages of the groups. The Oz buttons of the shelf OzHome (oz_maya.shelf.oz) applied to the nodes of the entry, with the keys, icons
(oza:*) and menus of the Houdini host, so that both hosts show the same buttons.

    body          Enable / Disable, Inertial Damping 1
    mesh          Tet Size x 0.5 ... x 2, Refinement 0.5 (flood then paint), New Cut Plane (fem -cutPlane on the body)
    cut           Select Edges, Rebuild From Selection, Delete          region   Select Faces, Own Settings / tTets Settings
    material      Poisson 0.25 on the material of the row (base or layer) still at the default of the schema
    attachments   Paint Source / Target, Swap, Fixed / Sliding, Stiffness 1 / 5, Stiffness Exp 0 ... 10, Paint By Proximity 0.2 ... 10 cm
    every map     Flood 1 / 0, Brush Value 0.5 / 1 (the map the Artisan tool paints)

Pages of the groups (the creations of their kind): Material (New Layer, Glue Layer, Collision Map), Fibers (New Fiber, Line of Action),
Attachments (Min / Max, New Attachment), Control (New Set, New Override, New Probe), Mesh (the cut manager: Cut, Add Plane, Update
Planes, Own Settings For All, Paint Refinement, and the seam settings of the tets).
"""
import maya.cmds as cmds
import maya.mel as mel

from oz_editor import model

from oz.rig import create
from ..rig import scene

TET_SIZES = (0.5, 0.75, 0.9, 1.1, 1.25, 2.0)
PROXIMITY = (0.2, 0.5, 1.0, 2.0, 5.0, 10.0)
PROXIMITY_MIN = 0.1       # shelf.oz.attachment.paint_selected_by_proximity
# the proximity of New Attachment (cm): weight 1 up to min, 0 from max
GROUP_VALUES = {"min_distance": 0.5, "max_distance": 2.0}


class Action(object):
    """A button of the column of actions: a click runs `key`, the right click shows `menu` [(key, label)]; short: its label;
    icon: oza:<action> (oz_editor icons) or a Maya icon."""

    def __init__(self, key, short, icon, tip, menu=(), enabled=True):
        self.key = key
        self.short = short
        self.label = tip
        self.icon = icon
        self.tip = tip
        self.menu = list(menu)
        self.enabled = enabled


def default_poisson():
    """The default Poisson ratio of the schema (a layer at it was never set)."""
    return float(create.attribute_defaults("tMaterial")["poissonsRatio"])


def painting():
    """The Artisan attribute paint tool is the current tool."""
    if cmds.about(batch=True):
        return False
    ctx = mel.eval("currentCtx")
    return bool(ctx and cmds.contextInfo(ctx, exists=True) and cmds.contextInfo(ctx, c=True).startswith("artAttr"))


def actions(entry, pair, items):
    """[Action] of an entry (items: its Found or Part), grouped as the buttons of the shelf OzHome."""
    out = []
    first = items[0]
    kind = first.type
    if kind in ("tTissue", "tCloth", "tBone"):
        menu = [("enable", "Enable"), ("disable", "Disable")]
        if kind == "tTissue":
            menu.append(("inertial_damping", "Inertial Damping 1"))
        out.append(Action("toggle_enable", "Enable", "oza:enable", "Enable / disable the body (right click: more)", menu))
    elif kind == "tTets":
        out.append(Action("tet_size:0.9", "Size", "oza:size", "Tet size x 0.9 (right click: x 0.5 ... x 2)",
                          [("tet_size:%g" % m, "Tet Size x %g" % m) for m in TET_SIZES]))
        out.append(Action("refinement", "Refine", "oza:refine", "The refinement map of the muscle filled with 0.5, then painted"))
        out.append(Action("cut_plane", "Cut", "oza:cut", "A cut plane on the muscle (fem -cutPlane)"))
    elif kind == "cut":
        out.append(Action("select_edges", "Edges", "fatCutSelect.png", "Select the edges of the cut (edit them, then Rebuild)"))
        out.append(Action("rebuild", "Rebuild", "fatCut.png", "The selected edges replace those of the cut (its seam and settings stay)"))
        out.append(Action("delete_cut", "Delete", "fatCutDelete.png", "Delete the cut (its plane stays)"))
    elif kind == "region":
        out.append(Action("select_faces", "Faces", "fatRegions.png", "Select the faces of the region"))
        out.append(Action("own_settings", "Own", "oza:size", "The region gets its own tet settings (right click: back to the tTets)",
                          [("own_settings", "Own Settings"), ("remove_settings", "tTets Settings")]))
    elif kind == "tMaterial":
        # only the material of the row (base or layer): the other materials of the body are left as they are
        out.append(Action("poisson", "Poisson", "oza:layer", "Poisson 0.25 on this material (%s) if it is at the default %g"
                          % ("layer" if first.info.get("layer") else "base", round(default_poisson(), 3))))
    elif kind == "tAttachment":
        out.append(Action("paint_source", "Paint", "oza:paint", "Paint the source map (right click: source, target, swap)",
                          [("paint_source", "Paint Source"), ("paint_target", "Paint Target"), ("swap", "Swap Source / Target")]))
        out.append(Action("proximity:2", "Prox", "oza:prox", "Paint the source map by proximity, 2 cm (right click: 0.2 ... 10 cm)",
                          [("proximity:%g" % d, "Paint By Proximity %g cm" % d) for d in PROXIMITY]))
        out.append(Action("toggle_mode", "Mode", "oza:mode", "Fixed / sliding (right click: fixed, sliding)",
                          [("fixed", "Fixed"), ("sliding", "Sliding")]))
        out.append(Action("stiffness_1", "Stiff", "oza:stiff", "Stiffness 1 (right click: 5, exponent 10^0 ... 10^10)",
                          [("stiffness_1", "Stiffness 1"), ("stiffness_5", "Stiffness 5")]
                          + [("stiffness_exp:%d" % e, "Stiffness Exp 10^%d" % e) for e in range(11)]))
    if entry.maps:
        out.append(Action("flood:1", "Flood", "oza:flood", "Flood the map being painted with 1 (right click: 0, brush value)",
                          [("flood:1", "Flood 1"), ("flood:0", "Flood 0"), ("brush_value:0.5", "Brush Value 0.5"),
                           ("brush_value:1", "Brush Value 1")], painting()))
    return out


def run(entry, pair, items, key):
    """Run the action `key` (an action key, or a choice key "action:value") on the nodes of the entry. Returns the key of an entry to
    show after it, or None."""
    from . import cut_tools
    from . import editor_host
    from . import fem_actions
    from ..shelf.oz import attachment
    from ..shelf.paint import paint
    from ..shelf.paint import weights
    name, _sep, value = key.partition(":")
    first = items[0]
    node = first.node
    if name == "toggle_enable":
        cmds.setAttr(node + ".enable", not cmds.getAttr(node + ".enable"))
    elif name in ("enable", "disable"):
        cmds.setAttr(node + ".enable", name == "enable")
    elif name == "inertial_damping":
        cmds.setAttr(node + ".inertialDamping", 1.0)
    elif name == "tet_size":
        size = cmds.getAttr(node + ".tetSize")
        if size <= 0.0:
            raise RuntimeError("%s.tetSize is 0 (automatic): set a size first" % node)
        cmds.setAttr(node + ".tetSize", size * float(value))
    elif name == "refinement":
        mesh = fem_actions._paint_mesh(first.refs["mesh"], "tTets")     # a combined body: its whole sim mesh
        weights.flood_weights(node, mesh, 0.5, index=0)
        fem_actions._open_paint(mesh, node, "tTets", "weights")
        editor_host.paint_started()
    elif name == "cut_plane":
        cut_tools.add_cut_plane(node)
        editor_host.invalidate()
    elif name == "select_edges":
        cut_tools.select_cuts(node, [first.info["index"]])
    elif name == "rebuild":
        cut_tools.rebuild_cut(node, first.info["index"])
    elif name == "delete_cut":
        cut_tools.delete_cuts(node, [first.info["index"]])
    elif name == "select_faces":
        cut_tools.select_regions(node, [first.info["index"]])
    elif name == "own_settings":
        cut_tools.add_region_setting(cut_tools.region_tets(node), first.info["index"])
    elif name == "remove_settings":
        cut_tools.remove_region_settings(cut_tools.region_tets(node), [first.info["index"]])
    elif name == "poisson":
        default = default_poisson()
        if abs(cmds.getAttr(node + ".poissonsRatio") - default) < 1e-6:
            cmds.setAttr(node + ".poissonsRatio", 0.25)
    elif name in ("paint_source", "paint_target"):
        (fem_actions.paint_attachment_source if name == "paint_source" else fem_actions.paint_attachment_target)(node)
        editor_host.paint_started()
    elif name == "swap":
        return swap(first)
    elif name == "toggle_mode":
        cmds.setAttr(node + ".attachmentMode", 1 - int(cmds.getAttr(node + ".attachmentMode")))
    elif name in ("fixed", "sliding"):
        cmds.setAttr(node + ".attachmentMode", attachment.MODE_FIXED if name == "fixed" else attachment.MODE_SLIDING)
    elif name in ("stiffness_1", "stiffness_5"):
        cmds.setAttr(node + ".stiffness", 1.0 if name == "stiffness_1" else 5.0)
    elif name == "stiffness_exp":
        cmds.setAttr(node + ".stiffnessExp", int(value))
    elif name == "proximity":
        # a combined body: the whole sim mesh, or only the source shown alone (Show Source Alone: the other sources keep their values)
        soloed = fem_actions.soloed_source()
        kept = fem_actions.source_range(soloed) if soloed and soloed in (first.refs.get("source_parts") or []) else None
        if kept:
            total = cmds.polyEvaluate(kept[0], vertex=True)
            before = scene.read_weights(node, total, 0, 1.0) or [1.0] * total
        attachment.paint_by_proximity(node, PROXIMITY_MIN, float(value))
        if kept:
            after = scene.read_weights(node, total, 0, 1.0) or [1.0] * total
            inside = range(kept[1], kept[1] + kept[2])
            scene.write_weights(node, [a if i in inside else b for i, (a, b) in enumerate(zip(after, before))], 0)
    elif name == "brush_value":
        paint.set_value(float(value))
    elif name == "flood":
        paint.flood(float(value))
    return None


def swap(found):
    """Swap the source and the target of an attachment (a new node, settings and paint kept). Returns the key of its entry."""
    from . import editor_host
    from . import fem_actions
    new = fem_actions.swap_attachment(found.node)
    editor_host.invalidate()
    return scene.long_name(new) if new else None


def attach_selected(min_distance, max_distance):
    """The selection (sources then the target) attached, each source painted by proximity (cm); a bone on a bone is refused.
    Returns the new tAttachment nodes."""
    from . import editor_host
    from ..shelf.oz import attachment
    picked = cmds.ls(selection=True, transforms=True) or []
    if len(picked) < 2:
        raise RuntimeError("Select the source mesh(es) then the target mesh")
    ix = editor_host.index()
    target = picked[-1]
    kinds = dict((m, ix.bodies.get(b)) for m, b in ix.mesh_body.items())
    created = []
    for source in picked[:-1]:
        if kinds.get(scene.long_name(source)) == "bone" and kinds.get(scene.long_name(target)) == "bone":
            cmds.warning("Oz Editor: %s and %s are bones: a bone is not attached to a bone" % (source, target))
            continue
        node = attachment.create(source, target)
        if node:
            attachment.paint_by_proximity(node, min_distance, max_distance, source=source)
            created.append(node)
    editor_host.invalidate()
    return created


# --------------------------------------------------------------------------------------------------------------------
# Pages of the groups
# --------------------------------------------------------------------------------------------------------------------

def tets_of(body):
    from . import editor_host
    return next((f.node for f in editor_host.index().of_type("tTets") if f.refs.get("mesh") == body), None)


def group_page(body, group):
    """The GroupPage of a group of the body, None when the group has none."""
    from . import editor_host
    kind = editor_host.index().bodies.get(body)
    if group == "material" and kind in ("tissue", "cloth"):
        actions = [Action("new_layer", "New Layer", "tMaterial.png", "A material layer on the muscle (fem -material), paintable"),
                   Action("glue_layer", "Glue Layer", "tMaterial.png", "A glue layer (fem -material -glue): the painted part sticks")]
        if kind == "tissue":
            actions.append(Action("collision_map", "Collision Map", "tCollisionMap.png",
                                  "A collision map (fem -collisionMap): paint 1 = the vertex takes no part in any contact"))
        return model.GroupPage(group, "the materials of %s" % body, [], actions)
    if group == "fibers" and kind == "tissue":
        return model.GroupPage(group, "the fibers of %s" % body, [], [
            Action("new_fiber", "New Fiber", "tFiber.png", "A muscle fiber on the muscle (fem -fiber)"),
            Action("line_of_action", "Line of Action", "tLineOfAction.png",
                   "Select curves first: a line of action of the last fiber of the muscle driven by their length")])
    if group == "attachments":
        fields = [model.Field("min_distance", "Proximity Min (cm)", "float", GROUP_VALUES["min_distance"]),
                  model.Field("max_distance", "Proximity Max (cm)", "float", GROUP_VALUES["max_distance"])]
        return model.GroupPage(group, "select the source mesh(es) then the target", [model.Section("New Attachment", fields)], [
            Action("new_attachment", "New Attachment", "tAttachment.png",
                   "Each selected source attached to the last selected mesh, its map painted by proximity (Min / Max)")])
    if group == "control":
        return model.GroupPage(group, "sets, overrides and probes of %s" % body, [], [
            Action("new_set", "New Set", "tSet.png", "A set holding the muscle (it leaves its set)"),
            Action("new_override", "New Override", "tAttributeOverride.png", "A new attribute override (fem -attributeOverride)"),
            Action("new_probe", "New Probe", "tDampingProbe.png", "Select a bone vertex or a bone mesh: a damping probe there")])
    if group == "mesh" and kind == "tissue":
        tets = tets_of(body)
        if not tets:
            return None
        from . import cut_tools
        seam = model.Section("Seam", [f for f in (editor_host.field_of(tets, a) for a in cut_tools.SEAM_BODY_ATTRS
                                                  if cmds.attributeQuery(a, node=tets, exists=True)) if f is not None])
        return model.GroupPage(group, "the cut manager of %s" % body, [seam], [
            Action("cut", "Cut", "fatCut.png", "Cut the muscle along the selected edges (closed loops: one tet mesh per piece)"),
            Action("add_plane", "Add Plane", "fatClipPlane.png", "A cut plane on the muscle: place it across, then Update Planes"),
            Action("update_planes", "Update Planes", "fatCutPartial.png", "Cut the muscle where its planes cross it"),
            Action("own_settings_all", "Own Settings For All", "fatRegions.png", "Every region gets its own tet settings"),
            Action("paint_refinement", "Paint Refinement", "oza:refine", "Paint the tet refinement weights of the muscle")])
    return None


def set_group_field(body, group, field, value):
    from . import editor_host
    if field.key in GROUP_VALUES:
        GROUP_VALUES[field.key] = float(value)
    else:
        editor_host.set_value(field.key, field.kind, value)


def run_group(body, group, key):
    """Run an action of a group page. Returns the key of an entry to show after it, or None."""
    from . import cut_tools
    from . import editor_host
    from . import fem_actions
    tets = tets_of(body)
    shown = None
    if key in ("new_layer", "glue_layer", "collision_map"):
        before = set(cmds.ls(type=("tMaterial", "tCollisionMap")) or [])
        flags = {"new_layer": "-material", "glue_layer": "-material -glue", "collision_map": "-collisionMap"}[key]
        mel.eval("fem %s %s" % (flags, fem_actions._quote([body])))
        new = [n for n in cmds.ls(type=("tMaterial", "tCollisionMap")) or [] if n not in before]
        shown = scene.long_name(new[0]) if new else None
    elif key == "new_fiber":
        before = set(cmds.ls(type="tFiber") or [])
        mel.eval("fem -fiber %s" % fem_actions._quote([body]))
        new = [n for n in cmds.ls(type="tFiber") or [] if n not in before]
        shown = scene.long_name(new[0]) if new else None
    elif key == "line_of_action":
        curves = [c for c in cmds.ls(selection=True, transforms=True) or [] if cmds.listRelatives(c, shapes=True, type="nurbsCurve")]
        if not curves:
            raise RuntimeError("Select the curves of the line of action first")
        mel.eval("fem -lineOfAction %s" % fem_actions._quote([body] + curves))
    elif key == "new_attachment":
        created = attach_selected(GROUP_VALUES["min_distance"], GROUP_VALUES["max_distance"])
        shown = scene.long_name(created[0]) if created else None
    elif key == "new_set":
        shown = editor_host.host().new_set("%s_set" % body.rsplit(":", 1)[-1].rsplit("|", 1)[-1], [body])
    elif key == "new_override":
        mel.eval("fem -attributeOverride")
    elif key == "new_probe":
        fem_actions._run_fem("fem -dampingProbe {}".format(fem_actions._quote(cmds.ls(selection=True) or [])))
    elif key == "cut":
        cut_tools.new_cut()
    elif key == "add_plane" and tets:
        cut_tools.add_cut_plane(tets)
    elif key == "update_planes" and tets:
        fem_actions._run_fem("fem -cutPlaneUpdate {}".format(fem_actions._quote(cut_tools.body_planes(tets) or [tets])))
    elif key == "own_settings_all" and tets:
        cut_tools.create_region_settings(tets)
    elif key == "paint_refinement" and tets:
        cut_tools.paint_refinement(tets)
        editor_host.paint_started()
    editor_host.invalidate()
    return shown
