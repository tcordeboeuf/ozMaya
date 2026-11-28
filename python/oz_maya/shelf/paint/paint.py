"""
paint.py - Interactive Artisan attribute paint helpers (reference shelf: paint 0.5, flood, flood smooth).
Every entry point sources the Artisan scripts first (ensure_artisan): they are not loaded until the Paint
Attributes tool is opened once. Weight maps computed by script go through weights.py (no Artisan).
"""
import maya.cmds as cmds
import maya.mel as mel

from ...utils.maya_utils import ensure_artisan
from ...tools import fem_actions
from ...tools import paint_mask
from .. import _common


def _context():
    """Current Artisan attribute paint context, None (with a warning) when another tool is active."""
    ctx = mel.eval("currentCtx")
    # artAttr (attribute paint) only: artAttrSkin* (skin weights) are other tools
    if cmds.contextInfo(ctx, exists=True) and cmds.contextInfo(ctx, c=True) == "artAttr":
        return ctx
    _common.warn("The current tool is not an attribute paint tool.")
    return None


def set_value(value):
    """Set the paint value of the current attribute paint tool."""
    ctx = _context()
    if ctx:
        cmds.artAttrCtx(ctx, edit=True, value=value)


def flood(value):
    """Flood the painted attribute with value."""
    ctx = _context()
    if ctx:
        cmds.artAttrCtx(ctx, edit=True, value=value)
        with _common.undo_chunk():
            paint_mask.framed(lambda: cmds.artAttrCtx(ctx, edit=True, clear=True))


def flood_smooth():
    """One smooth flood pass, then back to the Replace operation."""
    ctx = _context()
    if ctx:
        ensure_artisan()
        with _common.undo_chunk():
            mel.eval("artAttrPaintOperation artAttrCtx Smooth;")   # takes the command name, not the context
            try:
                paint_mask.framed(lambda: cmds.artAttrCtx(ctx, edit=True, clear=True))
            finally:
                mel.eval("artAttrPaintOperation artAttrCtx Replace;")


def open_deformer_paint(deformer_type, deformer, attr="weights", mesh=None):
    """
    Open the attribute paint tool on deformer.attr.
    :param mesh: Mesh selected before opening the tool (Artisan paints the selected geometry); kept when None.
    """
    if deformer_type == "tMaterial" and fem_actions._is_base_material(deformer):
        _common.error(fem_actions._BASE_MATERIAL_MSG.format(deformer))
        return
    if mesh and paint_mask.mask_of(mesh) is not None:
        paint_mask.select_allowed()   # Cut Manager > Mask Paint
    elif mesh:
        cmds.select(mesh, replace=True)
    ensure_artisan()
    mel.eval("ArtPaintAttrTool")
    mel.eval('artSetToolAndSelectAttr("artAttrCtx", "{}.{}.{}");'.format(deformer_type, deformer, attr))
    mel.eval("artAttrInitPaintableAttr;")
    paint_mask.install()
