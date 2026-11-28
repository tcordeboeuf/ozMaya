"""
attachment.py - Attachment creation, mode, stiffness, source / target paint and proximity paint (reference shelf: attachment, power, fat_attach).

Reference -> Oz enum remap: attachmentMode fixed=1 / sliding=2 -> tAttachment fixed=0 / sliding=1.
"""
import maya.cmds as cmds

from ...tools import fem_actions
from .. import _common

MODE_FIXED = 0
MODE_SLIDING = 1

# Selection stored by the fat attach double click (reference shelf $fatSelelections global)
_fat_selection = []


def create(source, target):
    """
    fem -attachment source target.
    :return: The created tAttachment, None on failure.
    """
    result = _common.eval_mel("fem -attachment {}".format(_common.quote([source, target])))
    nodes = cmds.ls(result or [], type="tAttachment")
    return nodes[0] if nodes else None


def create_from_selection():
    """Attach the 2 selected objects (source then target) and select the attachment."""
    selection = cmds.ls(selection=True, transforms=True) or []
    if len(selection) != 2:
        _common.warn("Select exactly 2 objects: source then target.")
        return
    node = create(selection[0], selection[1])
    if node:
        cmds.select(node, replace=True)


def select_all():
    """Select the attachments connected to the selection (whole scene when nothing is selected)."""
    _common.select_or_warn(_common.query("tAttachment"), "No tAttachment found.")


def _keep_source_range(node, source):
    """
    The source of an attachment can be one mesh of a combined body (the outer of a fat): its weights are one map over the
    sim mesh, so the proximity paint also reached the other meshes (the inner under the outer): back to 0 there.
    """
    from ...rig import scene
    parts = scene.part_meshes(source)
    if len(parts) < 2:
        return
    longs = [scene.long_name(p) for p in parts]
    if scene.long_name(source) not in longs:
        return  # the sim mesh itself (or a mesh outside the body): the whole map is the source, nothing to clear
    counts = [cmds.polyEvaluate(p, vertex=True) for p in parts]
    index = longs.index(scene.long_name(source))
    start = sum(counts[:index])
    total = sum(counts)
    values = scene.read_weights(node, total, 0, 0.0) or [0.0] * total
    kept = [v if start <= i < start + counts[index] else 0.0 for i, v in enumerate(values)]
    scene.write_weights(node, kept, 0)


def paint_by_proximity(node, min_distance=0.1, max_distance=0.5, source=None):
    """
    femPaintAttachmentsByProximity on one attachment (source weights: 1 under min, 0 from max, cm).
    :param source: Source mesh of the attachment when it is one mesh of a combined body: only its range is painted.
    """
    _common.eval_mel("femPaintAttachmentsByProximity -min {} -max {} {}".format(
        min_distance, max_distance, _common.quote([node])))
    if source:
        _keep_source_range(node, source)


def multi_attachment(min_distance=0.1, max_distance=0.5):
    """Attach every selected tissue to every selected bone, painted by proximity, and select the attachments."""
    tissues = []
    bones = []
    for obj in cmds.ls(selection=True, transforms=True) or []:
        if _common.query("tTissue", [obj]):
            tissues.append(obj)
        if _common.query("tBone", [obj]):
            bones.append(obj)
    if not tissues or not bones:
        _common.warn("Select tissues and bones.")
        return
    created = []
    for tissue in tissues:
        for bone in bones:
            node = create(tissue, bone)
            if node:
                paint_by_proximity(node, min_distance, max_distance, source=tissue)
                created.append(node)
    _common.select_or_warn(created, "No attachment created.")


def _selected_attachments():
    return cmds.ls(selection=True, type="tAttachment") or []


def set_mode(mode):
    """attachmentMode of the selected attachments (MODE_FIXED / MODE_SLIDING)."""
    _common.set_attr_all(_selected_attachments(), "attachmentMode", mode)


def set_stiffness(value):
    _common.set_attr_all(_selected_attachments(), "stiffness", value)


def set_stiffness_exp(value):
    """stiffnessExp enum index (10^value)."""
    _common.set_attr_all(_selected_attachments(), "stiffnessExp", value)


def paint_source(node=None):
    """Paint the source weights of the selected attachment (or node) on its source mesh."""
    fem_actions.paint_attachment_source(node)


def paint_target(node=None):
    """Paint the target weights of the selected attachment (or node) on its target mesh."""
    fem_actions.paint_attachment_target(node)


def swap(node=None):
    """Swap the source and the target of the selected attachment (or node), settings and paint kept."""
    return fem_actions.swap_attachment(node)


def paint_selected_by_proximity(max_distance, min_distance=0.1):
    """Repaint each selected attachment (or the attachment of each selected source mesh) by proximity."""
    selection = cmds.ls(selection=True) or []
    for obj in selection:
        cmds.select(obj, replace=True)
        fem_actions.paint_attachments_by_proximity(min_distance, max_distance)
    if selection:
        cmds.select(selection, replace=True)


# -----------------------------------------------------------------------
# Fat attach: double click stores the fat mesh, click attaches the selection to it
# -----------------------------------------------------------------------

def store_fat_selection():
    global _fat_selection
    _fat_selection = cmds.ls(selection=True) or []
    _common.info("fat target stored: {}".format(", ".join(_fat_selection) or "(none)"))


def attach_to_fat(mode, stiffness, stiffness_exp, min_distance=0.1, max_distance=0.5):
    """
    Attach each selected mesh to the stored fat mesh (double click first).
    :param mode: MODE_FIXED or MODE_SLIDING.
    """
    if not _fat_selection:
        _common.warn("No fat mesh stored: select it and double click the button first.")
        return
    created = []
    for obj in cmds.ls(selection=True) or []:
        node = create(obj, _fat_selection[0])
        if not node:
            continue
        cmds.setAttr(node + ".attachmentMode", mode)
        cmds.setAttr(node + ".stiffness", stiffness)
        cmds.setAttr(node + ".stiffnessExp", stiffness_exp)
        paint_by_proximity(node, min_distance, max_distance, source=obj)
        created.append(node)
    _common.select_or_warn(created, "No attachment created.")


def attach_to_fat_fixed():
    attach_to_fat(MODE_FIXED, 0.25, 5)


def attach_to_fat_sliding():
    attach_to_fat(MODE_SLIDING, 5.0, 6)
