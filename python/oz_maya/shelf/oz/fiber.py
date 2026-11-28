"""
fiber.py - Fibers, lines of action, rivets and line of action remaps (reference shelf: Zfiber, LOA buttons and menus).
"""
import maya.cmds as cmds

from .. import _common
from . import line_of_action_utils

# Index of the next fiber selected by the cycle button (reference shelf fiber index)
_fiber_index = 0
# Connections stored by get_remap_connections, restored by set_remap_connections
_remap_connections = ([], [])


# -----------------------------------------------------------------------
# Fibers
# -----------------------------------------------------------------------

def create():
    """Add a fiber on the selected tissues (fem -fiber) and select it."""
    meshes = cmds.ls(selection=True, transforms=True) or []
    if not meshes:
        _common.warn("Select tissue meshes.")
        return
    result = _common.eval_mel("fem -fiber {}".format(_common.quote(meshes)))
    _common.select_or_warn(cmds.ls(result or [], type="tFiber"), "No fiber created.")


def select_all():
    _common.select_or_warn(_common.query("tFiber"), "No tFiber found.")


def select_next():
    """Select the fibers one after the other (each click selects the next one)."""
    global _fiber_index
    # whole scene: a selection-based query would only return the fiber selected by the previous click
    fibers = cmds.ls(type="tFiber") or []
    if not fibers:
        _common.warn("No tFiber found.")
        return
    if _fiber_index >= len(fibers):
        _fiber_index = 0
    cmds.select(fibers[_fiber_index], replace=True)
    _fiber_index += 1


def fiber_of(obj):
    """The tFiber of obj (a tFiber node or a tissue mesh), None when there is none."""
    if cmds.nodeType(obj) == "tFiber":
        return obj
    fibers = _common.query("tFiber", [obj])
    return fibers[0] if fibers else None


# -----------------------------------------------------------------------
# Lines of action
# -----------------------------------------------------------------------

def create_line_of_action():
    """Select a fiber (or its mesh) then curves: create the line of action and select it."""
    selection = cmds.ls(selection=True) or []
    if len(selection) < 2:
        _common.warn("Select a fiber (or its mesh) followed by one or more curves.")
        return
    result = _common.eval_mel("fem -lineOfAction {}".format(_common.quote(selection)))
    _common.select_or_warn(cmds.ls(result or [], type="tLineOfAction"), "No line of action created.")


def select_lines_of_action():
    _common.select_or_warn(cmds.ls(type="tLineOfAction") or [], "No tLineOfAction in the scene.")


def add_curve_to_line_of_action(curves=None, fiber=None):
    """
    Plug more curves into the line of action of a fiber. Default: the first selected curve, the fiber (or its
    mesh) selected last.
    """
    selection = cmds.ls(selection=True) or []
    if not curves and not fiber:
        if len(selection) < 2:
            _common.warn("Select a curve then the fiber (or its mesh).")
            return
        curves = [selection[0]]
        fiber = selection[-1]
    fiber = fiber_of(fiber)
    if not fiber:
        _common.warn("No tFiber found.")
        return
    loas = cmds.listConnections(fiber, source=True, destination=False, type="tLineOfAction") or []
    if not loas:
        _common.warn("{} has no line of action.".format(fiber))
        return
    attr = loas[0] + ".curves"
    for curve in curves:
        used = cmds.getAttr(attr, multiIndices=True) or []
        index = used[-1] + 1 if used else 0
        shape = (cmds.listRelatives(curve, shapes=True) or [curve])[0]
        cmds.connectAttr(shape + ".worldSpace[0]", "{}[{}]".format(attr, index), force=True)
        _common.info("{} -> {}[{}]".format(curve, attr, index))


# -----------------------------------------------------------------------
# Rivets
# -----------------------------------------------------------------------

def rivet_cv(cv, mesh):
    """
    Pin one curve CV to a bone mesh (fem -rivetToBone).
    :return: [tRivetToBone, rivet locator] (empty on failure).
    """
    return list(_common.eval_mel("fem -rivetToBone {}".format(_common.quote([cv, mesh]))) or [])


def closest_mesh_to_cv(cv, meshes):
    """Closest mesh to a CV (temporary cluster + line_of_action_utils.find_closest_mesh)."""
    cluster = cmds.cluster(cv)
    closest = line_of_action_utils.find_closest_mesh([cluster[1]] + list(meshes))
    cmds.delete(cluster)
    return closest


def rivets_of(curve):
    """tRivetToBone nodes deforming the curve."""
    shapes = cmds.listRelatives(curve, shapes=True, fullPath=True) or []
    found = []
    for rivet in cmds.ls(type="tRivetToBone") or []:
        geometry = cmds.ls(cmds.deformer(rivet, query=True, geometry=True) or [], long=True)
        if set(geometry) & set(shapes):
            found.append(rivet)
    return found


def rivet_mesh_of(rivet):
    return (cmds.listConnections(rivet + ".rivetMesh", source=True, destination=False) or [None])[0]


def mirror_line_of_action_rivets(curves=None, source="l_", target="r_"):
    """
    Rivet the mirrored curves (source -> target names) of the selected line of action curves on the mirrored bones,
    each CV on its closest mirrored bone. The rivet locators go under <mirrored curve>_grp.
    """
    issues = []
    for curve in curves or cmds.ls(selection=True) or []:
        rivets = rivets_of(curve)
        mirrored = curve.replace(source, target, 1)
        if not rivets or not cmds.objExists(mirrored):
            issues.append(curve)
            continue
        meshes = []
        for rivet in rivets:
            mesh = rivet_mesh_of(rivet)
            if mesh and "m_" not in mesh:
                mesh = mesh.replace(source, target, 1)
            if mesh and mesh not in meshes:
                meshes.append(mesh)
        group = mirrored + "_grp"
        for cv, suffix in ((0, "_tRivetIn"), (1, "_tRivetOut")):
            cv_name = "{}.cv[{}]".format(mirrored, cv)
            closest = closest_mesh_to_cv(cv_name, meshes)
            created = rivet_cv(cv_name, closest) if closest else []
            if len(created) < 2:
                issues.append(cv_name)
                continue
            if cmds.objExists(group):
                cmds.parent(created[-1], group)
            cmds.rename(created[-1], mirrored + suffix)
    if issues:
        _common.warn("not mirrored: {}".format(", ".join(issues)))


def cluster_curve_ends(curves=None):
    """Cluster the 2 CVs of each selected line of action curve (<name>In_cls / <name>Out_cls, '_cv' stripped)."""
    for curve in curves or cmds.ls(selection=True) or []:
        # the reference shelf used strip('_cv'), which also ate leading / trailing c, v, _ characters of the name
        name = curve[:-3] if curve.endswith("_cv") else curve
        for cv, side in ((0, "In"), (1, "Out")):
            cluster = cmds.cluster("{}.cv[{}]".format(curve, cv), name="{}{}_cls".format(name, side))
            cmds.rename(cluster[1], "{}{}_clsh".format(name, side))


def rivet_selection_to_meshes():
    """Rivet the selected transforms (clusters...) on the closest selected mesh (uvPin locators)."""
    line_of_action_utils.auto_rivet_transforms_to_meshes(cmds.ls(selection=True) or [])


def rivet_curve_ends():
    """
    Rivet the first and last CV of the selected curves (fem -rivetCurveEnds): unlinked rivets, or linked to the
    closest selected mesh when meshes are selected too. The rivet locators are selected.
    """
    selection = cmds.ls(selection=True) or []
    if not selection:
        _common.warn("Select one or more curves (optionally followed by the bone meshes).")
        return
    created = _common.eval_mel("fem -rivetCurveEnds {}".format(_common.quote(selection))) or []
    locators = cmds.ls(created, type="transform")
    if locators:
        cmds.select(locators)


def select_rivet_ends(end="in"):
    """
    Select the rivet locators of the first CV ("in") or of the last CV ("out", CV 1 of a 2 CV line of action) of the
    selected curves (curves or their rivet locators selected), of every curve when none is selected.
    """
    curves = set()
    for obj in cmds.ls(selection=True, long=True) or []:
        shapes = cmds.listRelatives(obj, shapes=True, fullPath=True, type="nurbsCurve") or []
        if shapes:
            curves.add(obj)
            continue
        # a rivet locator: the curve of its rivet
        if not cmds.objExists(obj + ".offsetParentMatrix"):
            continue
        for rivet in cmds.listConnections(obj + ".offsetParentMatrix", source=True, destination=False,
                                          type="tRivetToBone") or []:
            curves.update(_rivet_curve(rivet))
    found = []
    for rivet in cmds.ls(type="tRivetToBone") or []:
        curve = _rivet_curve(rivet)
        if not curve or (curves and curve[0] not in curves):
            continue
        count = len(cmds.ls("{}.cv[*]".format(curve[0]), flatten=True) or [])
        wanted = 0 if end == "in" else count - 1
        if wanted not in (cmds.getAttr(rivet + ".cvIndices") or []):
            continue
        found.extend(cmds.listConnections(rivet + ".oAnchorMatrix", source=False, destination=True,
                                          type="transform") or [])
    if found:
        cmds.select(found, replace=True)
    else:
        cmds.select(clear=True)
        _common.warn("no rivet on the {} CV of {}".format("first" if end == "in" else "last",
                                                           sorted(curves) if curves else "the scene"))


def _rivet_curve(rivet):
    """[curve transform (long name)] deformed by a rivet, empty when none."""
    shapes = cmds.ls(cmds.deformer(rivet, query=True, geometry=True) or [], long=True)
    if not shapes:
        return []
    return cmds.listRelatives(shapes[0], parent=True, fullPath=True) or []


def link_rivets_to_mesh():
    """Link the selected rivet locators (or curves) to the mesh selected last (fem -rivetLink)."""
    selection = cmds.ls(selection=True) or []
    if len(selection) < 2:
        _common.warn("Select rivet locators (or curves) followed by the mesh (last).")
        return
    _common.eval_mel("fem -rivetLink {}".format(_common.quote(selection)))


# -----------------------------------------------------------------------
# Curve length remaps (curveInfo -> remapValue -> tRestShape target weights...)
# -----------------------------------------------------------------------

def create_line_of_action_remap(curves=None):
    """curveInfo + remapValue driven by the arc length of the first selected curve; selects the 3 nodes."""
    curves = curves or cmds.ls(selection=True) or []
    if not curves:
        _common.warn("Select a curve.")
        return []
    curve = curves[0]
    # full path: shape names (curveShape1...) are often not unique
    shape = cmds.listRelatives(curve, shapes=True, fullPath=True)[0]
    info = cmds.createNode("curveInfo", name=curve + "_cvi")
    remap = cmds.createNode("remapValue", name=curve + "_rmp")
    cmds.connectAttr(shape + ".worldSpace[0]", info + ".inputCurve", force=True)
    cmds.connectAttr(info + ".arcLength", remap + ".inputValue", force=True)
    cmds.select([shape, info, remap], replace=True)
    return [shape, info, remap]


def mirror_rest_shape_remaps(curves=None, source="l_", target="r_"):
    """
    Rebuild on the mirrored curves the curveInfo -> remapValue -> tRestShape connections of the selected curves
    (remap ranges copied).
    :return: Nodes created because their mirror was missing.
    """
    created = []
    for curve in curves or cmds.ls(selection=True) or []:
        mirrored = curve.replace(source, target, 1)
        shape = cmds.listRelatives(curve, shapes=True, fullPath=True)[0]
        for info in cmds.listConnections(shape, type="curveInfo") or []:
            m_info = info.replace(source, target, 1)
            if not cmds.objExists(m_info):
                m_info = cmds.createNode("curveInfo", name=m_info)
                created.append(m_info)
            if not cmds.isConnected(mirrored + ".worldSpace[0]", m_info + ".inputCurve", ignoreUnitConversion=True):
                cmds.connectAttr(mirrored + ".worldSpace[0]", m_info + ".inputCurve", force=True)
            for remap in cmds.listConnections(info, type="remapValue") or []:
                m_remap = remap.replace(source, target, 1)
                if not cmds.objExists(m_remap):
                    m_remap = cmds.createNode("remapValue", name=m_remap)
                    created.append(m_remap)
                if not cmds.isConnected(m_info + ".arcLength", m_remap + ".inputValue", ignoreUnitConversion=True):
                    cmds.connectAttr(m_info + ".arcLength", m_remap + ".inputValue", force=True)
                for attr in ("inputMin", "inputMax", "outputMin", "outputMax"):
                    cmds.setAttr("{}.{}".format(m_remap, attr), cmds.getAttr("{}.{}".format(remap, attr)))
                for plug in cmds.listConnections(remap, type="tRestShape", plugs=True) or []:
                    node, _, attr = plug.rpartition(".")
                    m_plug = "{}.{}".format(node.replace(source, target, 1), attr.replace(source, target, 1))
                    if cmds.objExists(m_plug) and not cmds.isConnected(m_remap + ".outValue", m_plug):
                        cmds.connectAttr(m_remap + ".outValue", m_plug)
    if created:
        _common.info("created: {}".format(", ".join(created)))
    return created


def get_remap_connections():
    """Store the remapValue outputs and curveInfo inputs of the scene (namespaced nodes excluded)."""
    global _remap_connections
    remaps = []
    infos = []
    for remap in cmds.ls(type="remapValue") or []:
        if ":" not in remap:
            for plug in cmds.listConnections(remap + ".outValue", plugs=True) or []:
                remaps.append([remap + ".outValue", plug])
    for info in cmds.ls(type="curveInfo") or []:
        if ":" not in info:
            for plug in cmds.listConnections(info + ".inputCurve", plugs=True) or []:
                infos.append([plug, info + ".inputCurve"])
    _remap_connections = (remaps, infos)
    _common.info("stored {} remap and {} curveInfo connection(s)".format(len(remaps), len(infos)))


def set_remap_connections():
    """Restore the connections stored by get_remap_connections."""
    count = 0
    for group in _remap_connections:
        for source, destination in group:
            if cmds.objExists(source) and cmds.objExists(destination):
                cmds.connectAttr(source, destination, force=True)
                count += 1
    _common.info("restored {} connection(s)".format(count))
