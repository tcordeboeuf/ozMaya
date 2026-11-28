"""
muscle_rig.py - Logic of the Oz Muscle Builder window (reference shelf auto rig, MEL port):
bones / tissue / proximity attachments / fiber / line of action build, and the excitation controllers.
UI in shelf/ui/muscle_builder.py.
"""
import maya.cmds as cmds

from ...rig import scene
from .. import _common
from ..paint import weights
from . import attachment
from . import fiber
from . import line_of_action_utils
from . import rig_edit

# Fixed point bisection steps of proximity_vertices (radius precision: (max - 0) / 2^steps)
_PROXIMITY_STEPS = 24


# -----------------------------------------------------------------------
# Bodies, attachments, fibers
# -----------------------------------------------------------------------

def build_body(obj, kind):
    """
    Make obj an Oz body if it is none yet.
    :param kind: "tissue" or "bone".
    """
    if not _common.body_type(obj):
        _common.eval_mel("fem -{} {}".format(kind, _common.quote([obj])))


def _vertices_within(tissue, bone, radius):
    result = _common.eval_mel("femFindVerticesByProximity -radius {} {}".format(radius, _common.quote([tissue, bone])))
    return cmds.ls(result or [], flatten=True)


def proximity_vertices(bone, tissue, count, max_distance, start_distance):
    """
    About count tissue vertices closest to the bone: the smallest radius (<= max_distance) holding at least count
    vertices, found by bisection from start_distance (the reference tool stepped the radius by 0.001).
    :return: Vertex names (may hold fewer than count vertices when max_distance is reached).
    """
    vertices = _vertices_within(tissue, bone, start_distance)
    if len(vertices) >= count:
        low, high = 0.0, start_distance
    else:
        low, high = start_distance, float(max_distance)
        vertices = _vertices_within(tissue, bone, high)
        if len(vertices) < count:
            if not vertices:
                _common.warn("no vertex of {} within {} of {}".format(tissue, max_distance, bone))
            return vertices
    for _ in range(_PROXIMITY_STEPS):
        middle = 0.5 * (low + high)
        found = _vertices_within(tissue, bone, middle)
        if len(found) >= count:
            high, vertices = middle, found
        else:
            low = middle
    return vertices


def attach_vertices(tissue, bone, vertices):
    """
    Attach tissue -> bone, only on vertices (source weights 1 on them, 0 elsewhere: the reference attach command on a
    vertex selection).
    :return: The tAttachment.
    """
    node = attachment.create(tissue, bone)
    if not node:
        return None
    values = [0.0] * cmds.polyEvaluate(tissue, vertex=True)
    for index in weights.vertex_indices(vertices):
        values[index] = 1.0
    # weightList[0]: source side map of the tAttachment
    scene.write_weights(node, values, 0)
    return node


def create_fiber(tissue, strength, strength_exp):
    """fem -fiber on the tissue with its strength (S = strength * 10^strength_exp)."""
    result = _common.eval_mel("fem -fiber {}".format(_common.quote([tissue])))
    fibers = cmds.ls(result or [], type="tFiber")
    if not fibers:
        return None
    cmds.setAttr(fibers[0] + ".strength", strength)
    cmds.setAttr(fibers[0] + ".strengthExp", strength_exp)
    return fibers[0]


# -----------------------------------------------------------------------
# Lines of action
# -----------------------------------------------------------------------

def rivet_curve(curve, bone_in, bone_out):
    """
    Group the line of action curve under <curve>_grp and rivet its 2 CVs, each on its closest bone.
    The rivet locators are named <curve>_tRivetIn / _tRivetOut and parented under the group.
    """
    group = cmds.createNode("transform", name=curve + "_grp")
    cmds.parent(curve, group)
    bones = [b for b in (bone_in, bone_out) if b]
    for cv, suffix in ((0, "_tRivetIn"), (1, "_tRivetOut")):
        cv_name = "{}.cv[{}]".format(curve, cv)
        closest = fiber.closest_mesh_to_cv(cv_name, bones)
        if not closest:
            _common.warn("no bone found for {}".format(cv_name))
            continue
        created = fiber.rivet_cv(cv_name, closest)
        if len(created) >= 2:
            locator = cmds.rename(created[-1], curve + suffix)
            cmds.parent(locator, group)
    return group


def _mirrored_or_same(name, source, target):
    mirrored = name.replace(source, target, 1)
    return mirrored if cmds.objExists(mirrored) else name


def mirror_curve(curve, bone_in, bone_out, source, target):
    """Duplicate the curve mirrored across X, name it source -> target and rivet it on the mirrored bones."""
    duplicate = cmds.duplicate(curve)[0]
    if cmds.listRelatives(duplicate, parent=True):
        duplicate = cmds.parent(duplicate, world=True)[0]
    temp = cmds.createNode("transform")
    duplicate = cmds.parent(duplicate, temp)[0]
    cmds.setAttr(temp + ".scaleX", -1)
    cmds.makeIdentity(temp, apply=True, translate=True, rotate=True, scale=True, normal=0, preserveNormals=True,
                      jointOrient=True)
    duplicate = cmds.parent(duplicate, world=True)[0]
    cmds.delete(temp)
    mirrored = cmds.rename(duplicate, curve.split("|")[-1].replace(source, target, 1))
    rivet_curve(mirrored, _mirrored_or_same(bone_in, source, target), _mirrored_or_same(bone_out, source, target))
    return mirrored


def create_line_of_action(tissue, fiber_node, bone_in, bone_out, pos_sensitivity, attach=True, mirror=False,
                          source="_L", target="_R"):
    """
    Line of action curve between the fiber end points, named <tissue>_cv. With attach: rivet its CVs on the bones and
    create the tLineOfAction (posSensitivity set), mirrored when asked.
    :return: The curve.
    """
    curve = _common.eval_mel("fem -lineOfActionCurve {}".format(_common.quote([fiber_node])))
    if not curve:
        return None
    curve = cmds.rename(curve, tissue + "_cv")
    if not attach:
        return curve
    rivet_curve(curve, bone_in, bone_out)
    result = _common.eval_mel("fem -lineOfAction {}".format(_common.quote([fiber_node, curve])))
    for loa in cmds.ls(result or [], type="tLineOfAction"):
        cmds.setAttr(loa + ".posSensitivity", pos_sensitivity)
    if mirror:
        mirror_curve(curve, bone_in, bone_out, source, target)
    return curve


def attach_selected_curve(bone_in, bone_out, mirror=False, source="_L", target="_R"):
    """Rivet the selected curve on the bones (no tLineOfAction created), mirrored when asked."""
    curves = cmds.ls(selection=True, type="transform") or []
    if not curves:
        _common.warn("Select a line of action curve.")
        return
    rivet_curve(curves[0], bone_in, bone_out)
    if mirror:
        mirror_curve(curves[0], bone_in, bone_out, source, target)


# -----------------------------------------------------------------------
# Full build
# -----------------------------------------------------------------------

def build(bone_in, bone_out, tissue, attach=True, vertex_count=15, start_distance=0.25, max_distance=10,
          add_fiber=True, line_of_action=True, attach_line_of_action=True, pos_sensitivity=1.0,
          mirror_line_of_action=True, strength=12.0, strength_exp=3, mirror=True, source="_L", target="_R"):
    """
    Build a muscle: bones + tissue, proximity attachments tissue -> each bone, fiber, line of action,
    then rename the Oz nodes and mirror the rig source -> target.
    """
    bones = [b for b in (bone_in, bone_out) if b]
    for bone in bones:
        build_body(bone, "bone")
    if not tissue:
        _common.warn("No muscle given.")
        return
    build_body(tissue, "tissue")

    if attach:
        for bone in bones:
            vertices = proximity_vertices(bone, tissue, vertex_count, max_distance, start_distance)
            if vertices:
                attach_vertices(tissue, bone, vertices)

    if add_fiber:
        fiber_node = create_fiber(tissue, strength, strength_exp)
        if fiber_node and line_of_action:
            create_line_of_action(tissue, fiber_node, bone_in, bone_out, pos_sensitivity, attach_line_of_action,
                                  mirror_line_of_action, source, target)

    rig_edit.rename_nodes()
    if mirror:
        rig_edit.mirror_replace(source, target, [m for m in (bone_in, bone_out, tissue) if m])


# -----------------------------------------------------------------------
# Muscle helper
# -----------------------------------------------------------------------

# Node types listed by the helper, with their paint mode: 0 none, 1 weights, 2 weights + endPoints
HELPER_TYPES = (("tBone", 0), ("tTissue", 0), ("tCloth", 0), ("tMaterial", 1), ("tTets", 1), ("tFiber", 2),
                ("tAttachment", 1))


def connected_nodes(obj):
    """
    Oz nodes of obj for the helper, with their paint mode (lines of action of the fibers included).
    :return: [(node, paint mode)].
    """
    found = []
    loas = []
    for node_type, paint_mode in HELPER_TYPES:
        for node in _common.query(node_type, [obj]):
            found.append((node, paint_mode))
            if node_type == "tFiber":
                loas += cmds.listConnections(node, source=True, destination=False, type="tLineOfAction") or []
    # the lines of action are listed after the fibers, before the attachments (reference helper order)
    index = len([f for f in found if cmds.nodeType(f[0]) != "tAttachment"])
    found[index:index] = [(loa, 0) for loa in dict.fromkeys(loas)]
    return found


def editable_attributes(node):
    """Channel box + keyable attributes of node, paint maps excluded."""
    attrs = (cmds.listAttr(node, channelBox=True) or []) + (cmds.listAttr(node, keyable=True) or [])
    excluded = set(cmds.listAttr(node, string="weights") or [])
    return [a for a in dict.fromkeys(attrs) if a not in excluded]


# -----------------------------------------------------------------------
# Excitation controllers
# -----------------------------------------------------------------------

_CONTROLLER_POINTS = ((0, 2, 1), (0, 2, -1), (0, 1, -1), (0, 1, -2), (0, -1, -2), (0, -1, -1), (0, -2, -1),
                      (0, -2, 1), (0, -1, 1), (0, -1, 2), (0, 1, 2), (0, 1, 1), (0, 2, 1))
_HIDDEN_CHANNELS = ("tx", "ty", "tz", "rx", "ry", "rz", "sx", "sy", "sz", "v")


def create_controller(frame_in, frame_out):
    """
    Controller curve ctr_<first selected> riveted on the first selected muscle, driving the excitation of the fibers
    and the inertialDamping of the tissues of the selection, with a time ramp that removes them at the first frames.
    """
    selection = cmds.ls(selection=True) or []
    tissues = _common.query("tTissue", selection) if selection else []
    if not tissues:
        _common.warn("no tTissue on this object")
        return None
    fibers = _common.query("tFiber", selection)
    ctr = cmds.curve(degree=1, point=_CONTROLLER_POINTS, knot=list(range(len(_CONTROLLER_POINTS))))
    ctr = cmds.rename(ctr, "ctr_" + selection[0])
    attach_controller(ctr, selection[0])
    cmds.select(ctr, replace=True)
    hide_transform_attributes([ctr])
    connect_controller(ctr, fibers, tissues, frame_in, frame_out)
    return ctr


def attach_controller(ctr, obj):
    """Place the controller on the mesh center, rivet it on the mesh (uvPin) and constrain it to the rivet."""
    if not cmds.listRelatives(obj, shapes=True, type="mesh"):
        return
    cluster = cmds.cluster(obj)
    cmds.delete(cmds.parentConstraint(cluster[1], ctr))
    cmds.delete(cluster)
    rivets = line_of_action_utils.auto_rivet_transforms_to_meshes([ctr, obj])
    if rivets:
        ctr = cmds.parent(ctr, world=True)[0]
        cmds.parentConstraint(rivets[0], ctr, maintainOffset=True)
    else:
        _common.warn("{} is not riveted on {}".format(ctr, obj))


def connect_controller(ctr, fibers, tissues, frame_in, frame_out):
    """
    ctr.excitation / ctr.inertialDamping drive the fibers / tissues through a 1 -> 0 time ramp (frame_in -> frame_out):
    excitation = ctr.excitation * (1 - ramp), inertialDamping = ctr.inertialDamping + (1 - ctr.inertialDamping) * ramp.
    """
    reverse01 = cmds.createNode("reverse", name=ctr + "_reverse01")
    reverse02 = cmds.createNode("reverse", name=ctr + "_reverse02")
    plus = cmds.createNode("plusMinusAverage", name=ctr + "_plusMinusAverage")
    cmds.setAttr(plus + ".operation", 1)
    mdv01 = cmds.createNode("multiplyDivide", name=ctr + "_multiplyDivide01")
    mdv02 = cmds.createNode("multiplyDivide", name=ctr + "_multiplyDivide02")
    ramp = cmds.createNode("animCurveTU", name=ctr + "_animCurveTU")
    cmds.setKeyframe(ramp, time=frame_in, value=1)
    cmds.setKeyframe(ramp, time=frame_out, value=0)

    for attr in ("excitation", "inertialDamping"):
        cmds.addAttr(ctr, longName=attr, attributeType="double", defaultValue=0)
        cmds.setAttr("{}.{}".format(ctr, attr), edit=True, keyable=True)
    if fibers:
        cmds.setAttr(ctr + ".excitation", cmds.getAttr(fibers[0] + ".excitation"))
    cmds.setAttr(ctr + ".inertialDamping", cmds.getAttr(tissues[0] + ".inertialDamping"))

    cmds.connectAttr(ctr + ".inertialDamping", reverse01 + ".inputX")
    cmds.connectAttr(ctr + ".inertialDamping", plus + ".input3D[0].input3Dx")
    cmds.connectAttr(reverse01 + ".outputX", mdv01 + ".input1X")
    cmds.connectAttr(mdv01 + ".outputX", plus + ".input3D[1].input3Dx", force=True)
    cmds.connectAttr(ctr + ".excitation", mdv02 + ".input1X")
    cmds.connectAttr(reverse02 + ".outputX", mdv02 + ".input2X")
    cmds.connectAttr(ramp + ".output", reverse02 + ".inputX")
    cmds.connectAttr(ramp + ".output", mdv01 + ".input2X")
    for node in fibers:
        cmds.connectAttr(mdv02 + ".outputX", node + ".excitation", force=True)
    for node in tissues:
        cmds.connectAttr(plus + ".output3Dx", node + ".inertialDamping", force=True)


def hide_transform_attributes(objects):
    for obj in objects:
        for channel in _HIDDEN_CHANNELS:
            cmds.setAttr("{}.{}".format(obj, channel), keyable=False, channelBox=False)


def edit_time_ramp(frame_in, frame_out):
    """Move the keys of the controller ramps (ctr_*_animCurveTU): value 1 to frame_in, value 0 to frame_out."""
    for curve in cmds.ls("ctr_*_animCurveTU", type="animCurveTU") or []:
        for value, frame in ((1, frame_in), (0, frame_out)):
            for index, key_value in enumerate(cmds.keyframe(curve, query=True, valueChange=True) or []):
                if key_value == value:
                    cmds.keyframe(curve, option="over", index=(index, index), absolute=True, timeChange=frame,
                                  valueChange=value)


def mirror_controllers(controllers, source, target):
    """Copy the CV positions of each controller on its source -> target counterpart, mirrored across X."""
    for ctr in controllers:
        mirrored = ctr.replace(source, target, 1)
        shapes = cmds.listRelatives(mirrored, shapes=True) or []
        if not shapes:
            _common.warn("{} has no mirror {}".format(ctr, mirrored))
            continue
        count = len(cmds.ls("{}.cv[*]".format(ctr), flatten=True))
        for index in range(count):
            x, y, z = cmds.getAttr("{}.controlPoints[{}]".format(ctr, index))[0]
            cmds.setAttr("{}.controlPoints[{}]".format(shapes[0], index), -x, y, z)
    cmds.select(controllers, replace=True)


def swap_curve_shape():
    """Replace the shapes of the selected controllers by a copy of the last selected curve shape."""
    selection = cmds.ls(selection=True) or []
    if len(selection) < 2:
        cmds.error("Selected both controls to replace, and the new curve to use")
    for obj in selection:
        shapes = cmds.listRelatives(obj, shapes=True) or []
        if not shapes or cmds.objectType(shapes[0]) not in ("nurbsCurve", "nurbsSurface"):
            cmds.error('selected object:"{}" is not a nurbsCurve'.format(obj))
    new_curve = selection[-1]
    cmds.select(new_curve, replace=True)
    cmds.delete(new_curve, constructionHistory=True)
    for ctr in selection[:-1]:
        cmds.delete(cmds.listRelatives(ctr, shapes=True))
        temp = cmds.duplicate(new_curve, name="tempXform")[0]
        for shape in cmds.listRelatives(temp, shapes=True, fullPath=True) or []:
            shape = cmds.rename(shape, ctr + "Shape")
            cmds.parent(shape, ctr, add=True, shape=True)
        cmds.delete(temp)
    cmds.dgdirty(allPlugs=True)
