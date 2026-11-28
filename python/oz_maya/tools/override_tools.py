"""
override_tools.py - Logic of the override editor and the FEM menu actions of the attribute overrides / damping probes.

A tAttributeOverride holds dynamic attributes named <nodeType>_<attr> (tFiber_excitation...). The table of the
attributes that can be overridden comes from the plugin (femSetQuery -overrideAttrs).
"""
import json
from collections import OrderedDict

import maya.cmds as cmds
import maya.mel as mel
import maya.api.OpenMaya as om

from . import fem_actions
from . import rule_tools

_LOG_PREFIX = "[FEMSolver]"
SHARE_OVERRIDES_OPTION = ("femMirrorShareOverrides", 0)


# -----------------------------------------------------------------------
# Table of the overridable attributes
# -----------------------------------------------------------------------

def attribute_table():
    """Rows (id, nodeType, attr, name, default, min, max, hard) of femSetQuery -overrideAttrs."""
    try:
        return json.loads(mel.eval("femSetQuery -overrideAttrs;"))
    except (RuntimeError, ValueError):
        return []


def group_table(rows):
    """{nodeType: [rows]} in the order of the table."""
    groups = OrderedDict()
    for row in rows:
        groups.setdefault(row["nodeType"], []).append(row)
    return groups


def spec_of(row):
    """'tFiber.excitation' (the form of fem -overrideAttr -attr)."""
    return "{}.{}".format(row["nodeType"], row["attr"])


# -----------------------------------------------------------------------
# Override nodes
# -----------------------------------------------------------------------

def all_overrides():
    return cmds.ls(type="tAttributeOverride") or []


def entries_of(node, rows=None):
    """Entries present on an override: [(row, value)] in the order of the table (dynamic attribute <nodeType>_<attr>)."""
    rows = rows if rows is not None else attribute_table()
    result = []
    for row in rows:
        if cmds.attributeQuery(row["name"], node=node, exists=True):
            result.append((row, cmds.getAttr(node + "." + row["name"])))
    return result


def solver_of_override(node):
    """Full path of the tSolverTransform reading an override (oOverride -> sofaSolverShape -> parent), None when it is in no solver."""
    for shape in cmds.listConnections(node + ".oOverride", source=False, destination=True, shapes=True, type="sofaSolverShape") or []:
        parents = cmds.listRelatives(shape, parent=True, fullPath=True)
        if parents:
            return parents[0]
    return None


def query_of(node):
    """femSetQuery -json of the solver of an override ({} when the override is in no solver: never another solver's answer)."""
    solver = solver_of_override(node)
    return rule_tools.query_json(solver) if solver else {}


def create_override(solver=None, name=None):
    """fem -attributeOverride on the given (or the selected / only) solver. Returns the node name, None on failure."""
    command = "fem -attributeOverride"
    if name:
        command += ' -name "{}"'.format(name)
    if solver:
        command += ' "{}"'.format(solver)
    ok, result = fem_actions._eval_fem(command + ";")   # one fem command = one undo step (a caller may group it in its own chunk)
    return result if ok and result else None


def add_entry(node, spec, value=None):
    """fem -overrideAttr (default value of the attribute when value is None). Returns True on success."""
    command = 'fem -overrideAttr "{}" -attr "{}"'.format(node, spec)
    if value is not None:
        command += " -value {}".format(value)
    ok, _ = fem_actions._eval_fem(command + ";")
    return ok


def remove_entry(node, spec):
    ok, _ = fem_actions._eval_fem('fem -overrideAttrRemove "{}" -attr "{}";'.format(node, spec))
    return ok


def set_entry_value(node, row, value):
    cmds.setAttr("{}.{}".format(node, row["name"]), value)


def key_weight(node):
    """Key the weight at the current time (undoable). Driven by the controller: the key goes on its element."""
    driver = controller_element(node)
    if driver and driver["connected"]:
        cmds.setKeyframe(driver["plug"])
    else:
        cmds.setKeyframe(node + ".weight")


# -----------------------------------------------------------------------
# Override controller (tOverrideController, docs/theory/overrides_and_probes.rst)
# -----------------------------------------------------------------------

def all_controllers():
    """Shapes of every tOverrideController of the scene."""
    return cmds.ls(type="tOverrideController", long=True) or []


def controller_element(node):
    """
    The element of the controller that belongs to an override (kept while it is disconnected).
    :return: {controller, index, plug, alias, connected} or None when the override has no element.
    """
    for plug in cmds.listConnections(node + ".message", source=False, destination=True, plugs=True, type="tOverrideController") or []:
        if ".overrideNode[" not in plug:
            continue
        controller, _, rest = plug.partition(".overrideNode[")
        index = int(rest.rstrip("]"))
        element = "{}.overrideWeight[{}]".format(controller, index)
        aliases = cmds.aliasAttr(controller, query=True) or []
        alias = next((aliases[i] for i in range(0, len(aliases) - 1, 2) if aliases[i + 1] == "overrideWeight[{}]".format(index)), "")
        sources = cmds.listConnections(node + ".weight", source=True, destination=False, shapes=True) or []
        connected = any(cmds.nodeType(src) == "tOverrideController" for src in sources)
        return {"controller": controller, "index": index, "plug": element, "alias": alias, "connected": connected}
    return None


def controller_label(node):
    """Short text for the AE / editor: 'driven by <alias>', 'controller element <alias> (disconnected)' or ''."""
    driver = controller_element(node)
    if not driver:
        return ""
    if driver["connected"]:
        return "driven by controller: {}".format(driver["alias"])
    return "controller element {} (disconnected)".format(driver["alias"])


def connect_controller(node):
    """fem -overrideConnect (creates the controller when missing). Returns the alias, None on failure."""
    cmds.undoInfo(openChunk=True, chunkName="femOverrideConnect")
    try:
        ok, alias = fem_actions._eval_fem('fem -overrideConnect "{}";'.format(node))
    finally:
        cmds.undoInfo(closeChunk=True)
    return alias if ok else None


def disconnect_controller(node):
    """fem -overrideDisconnect (the element, its alias and keys stay). Returns True on success."""
    cmds.undoInfo(openChunk=True, chunkName="femOverrideDisconnect")
    try:
        ok, _ = fem_actions._eval_fem('fem -overrideDisconnect "{}";'.format(node))
    finally:
        cmds.undoInfo(closeChunk=True)
    return ok


def toggle_controller(node):
    """Connect the override to the controller, or release it when it is driven by it. Returns the new state (True = driven)."""
    driver = controller_element(node)
    if driver and driver["connected"]:
        disconnect_controller(node)
        return False
    return connect_controller(node) is not None


def controller_of(node=None):
    """
    Shape of the controller of an override: its element's controller, else the controller under the solver of the override.
    Without `node`: the controller of the scene when there is exactly one. None when it cannot be told (never a guess).
    """
    if node:
        driver = controller_element(node)
        if driver:
            return (cmds.ls(driver["controller"], long=True) or [driver["controller"]])[0]
        solver = solver_of_override(node)
        found = cmds.listRelatives(solver, allDescendents=True, type="tOverrideController", fullPath=True) or [] if solver else []
        return found[0] if found else None
    controllers = all_controllers()
    return controllers[0] if len(controllers) == 1 else None


def selected_controllers():
    """
    Controller shapes designated by the selection: a tOverrideController (shape or transform), a tAttributeOverride (its
    controller) or a tSolverTransform (the controller under it). Full paths, without duplicates.
    """
    found = []
    for node in cmds.ls(selection=True, long=True) or []:
        kind = cmds.nodeType(node)
        if kind == "tOverrideController":
            candidates = [node]
        elif kind == "tAttributeOverride":
            candidates = [controller_of(node)]
        elif kind == "tSolverTransform":
            candidates = cmds.listRelatives(node, allDescendents=True, type="tOverrideController", fullPath=True) or []
        else:
            candidates = cmds.listRelatives(node, shapes=True, type="tOverrideController", fullPath=True) or []
        for shape in candidates:
            if shape and shape not in found:
                found.append(shape)
    return found


def resolve_controller():
    """
    Controller the menu actions act on: the one the selection designates, else the only one of the scene. A warning (and
    None) when there is none or several to choose from.
    """
    chosen = selected_controllers()
    if len(chosen) == 1:
        return chosen[0]
    if chosen:
        fem_actions._warn("Several override controllers are selected: select a single one.")
        return None
    designating = cmds.ls(selection=True, type=("tAttributeOverride", "tSolverTransform", "tOverrideController"))
    if designating:
        fem_actions._warn("The selection has no override controller ({}).".format(", ".join(designating)))
        return None
    controllers = all_controllers()
    if not controllers:
        fem_actions._warn("No override controller in the scene.")
        return None
    if len(controllers) > 1:
        fem_actions._warn("Several override controllers in the scene: select the controller, one of its overrides or its solver.")
        return None
    return controllers[0]


def delete_controller(shape=None):
    """
    Delete the override controller (its transform) after releasing every override it drives: each keeps the weight it has now.
    A plain delete would take the driven overrides with it (Maya deletes the DG nodes driven by a deleted node), so use this.
    Without `shape`, the controller of the selection (resolve_controller). One undo brings everything back.
    Returns the number of overrides released, None when there is no controller to act on.
    """
    shape = shape or resolve_controller()
    if not shape:
        return None
    transform = (cmds.listRelatives(shape, parent=True, fullPath=True) or [shape])[0]
    released = 0
    cmds.undoInfo(openChunk=True, chunkName="femDeleteOverrideController")
    try:
        for node in cmds.ls(type="tAttributeOverride") or []:
            driver = controller_element(node)
            if driver and driver["connected"] and cmds.ls(driver["controller"], long=True) == cmds.ls(shape, long=True):
                released += 1 if disconnect_controller(node) else 0
        cmds.delete(transform)
    finally:
        cmds.undoInfo(closeChunk=True)
    _info("Override controller deleted ({} override(s) released)".format(released))
    return released


def select_controller(node=None):
    """Select the override controller shape (the channel box then lists one keyable attribute per driven override)."""
    shape = controller_of(node)
    if not shape:
        fem_actions._warn("No override controller found: connect an override to a controller first (Override Editor).")
        return None
    cmds.select(shape, replace=True)
    return shape


def citing_sets(node, query=None):
    """Names of the tSets whose overrideRule cites the node (femSetQuery resolution)."""
    query = query if query is not None else query_of(node)
    return [s["name"] for s in query.get("sets", []) if any(t.get("driver") == node for t in s.get("overrideTokens", []))]


def reached_bodies(node, query=None):
    """Transforms of the bodies the override reaches (direct members of the citing sets), from the body overrides[]."""
    query = query if query is not None else query_of(node)
    result = []
    for body in query.get("bodies", []):
        if any(o.get("node") == node for o in body.get("overrides", [])):
            result.extend(body.get("transforms", [])[:1])
    return list(dict.fromkeys(result))


# -----------------------------------------------------------------------
# Damping probes
# -----------------------------------------------------------------------

def all_probes():
    """Transforms of every tDampingProbe of the scene."""
    result = []
    for shape in cmds.ls(type="tDampingProbe") or []:
        parents = cmds.listRelatives(shape, parent=True) or []
        if parents:
            result.append(parents[0])
    return result


def probe_shape(probe):
    if cmds.nodeType(probe) == "tDampingProbe":
        return probe
    shapes = cmds.listRelatives(probe, shapes=True, type="tDampingProbe") or []
    return shapes[0] if shapes else None


def selected_probes():
    """Transforms of the selected tDampingProbe (transform or shape)."""
    result = []
    for node in cmds.ls(selection=True) or []:
        shape = probe_shape(node)
        if shape:
            xf = (cmds.listRelatives(shape, parent=True) or [shape])[0]
            if xf not in result:
                result.append(xf)
    return result


def calibrate_probe(probe, first=None, last=None):
    """
    fem -probeCalibrate over the range (default: the playback range). Returns {min, median, max, mode} or None.
    """
    command = 'fem -probeCalibrate "{}"'.format(probe)
    if first is not None and last is not None:
        command += " -range {} {}".format(int(first), int(last))
    ok, res = fem_actions._eval_fem(command + ";")
    if not ok or not res or len(res) < 3:
        return None
    shape = probe_shape(probe)
    mode = cmds.getAttr(shape + ".mode") if shape else 0
    return {"probe": probe, "min": res[0], "median": res[1], "max": res[2], "mode": mode}


def describe_calibration(result):
    unit = "m/s" if result["mode"] == 1 else "m/s^2"
    return "{}: min {:.3g}, median {:.3g}, max {:.3g} {} -> thresholdMin {:.3g}, thresholdMax {:.3g}".format(
        result["probe"], result["min"], result["median"], result["max"], unit, result["median"], result["max"])


# -----------------------------------------------------------------------
# Menu actions
# -----------------------------------------------------------------------

def _info(msg):
    om.MGlobal.displayInfo("{} {}".format(_LOG_PREFIX, msg))


def _solver_arg():
    """The selected solver transform, else None (the command picks the only solver of the scene)."""
    solvers = cmds.ls(selection=True, type="tSolverTransform") or []
    return solvers[0] if solvers else None


def create_attribute_override(select=True):
    """Create a tAttributeOverride on the selected solver (the only one of the scene) and select it."""
    node = create_override(_solver_arg())
    if not node:
        return None
    if select:
        cmds.select(node, replace=True)
    _info("Attribute override {} created".format(node))
    return node


def select_override_controller():
    """FEM Tools > Select Override Controller: the controller of the selection (override, solver), else the only one of the scene."""
    shape = resolve_controller()
    if shape:
        cmds.select(shape, replace=True)
    return shape


def select_attribute_overrides():
    """Select every attribute override of the scene."""
    overrides = all_overrides()
    if not overrides:
        fem_actions._warn("No attribute override in the scene.")
        return []
    cmds.select(overrides, replace=True)
    return overrides


def _in_solver(mesh, solver):
    """True when the body mesh belongs to the solver (tSolverTransform): a bone can belong to several solvers."""
    shapes = cmds.femQuery(mesh, type="sofaSolverShape") or []
    mine = cmds.listRelatives(solver, children=True, type="sofaSolverShape", fullPath=True) or []
    return bool(set(cmds.ls(shapes, long=True) or []) & set(mine))


def create_damping_probe(solver=None):
    """
    fem -dampingProbe on the selected bone vertex (else on the selected bone mesh, closest point to the origin).
    :param solver: tSolverTransform the probe must belong to (-useSolver); the bone has to be one of its bodies. None: the
        solver the command resolves from the bone.
    One fem command, so one undo step (the caller groups it with citing the probe). Returns the probe, None after a message.
    """
    selection = cmds.ls(selection=True, flatten=True) or []
    target = [s for s in selection if ".vtx[" in s] or [s for s in selection if cmds.nodeType(s) in ("transform", "mesh")]
    if not target:
        where = " of the solver {}".format(solver) if solver else ""
        fem_actions._warn("Select a vertex of a bone mesh{} (or the bone mesh) to pin the damping probe to: the selection is "
                          "the set while the Attribute Editor shows it, select the bone vertex first.".format(where))
        return None
    if solver and not _in_solver(target[0].split(".")[0], solver):
        fem_actions._warn("{} is not a body of the solver {}: select a bone of that solver.".format(target[0].split(".")[0], solver))
        return None
    command = 'fem -dampingProbe {}"{}";'.format('-useSolver "{}" '.format(solver) if solver else "", target[0])
    ok, node = fem_actions._eval_fem(command)
    if not ok or not node:
        return None
    cmds.select(node, replace=True)
    _info("Damping probe {} created".format(node))
    return node


def calibrate_selected_probes(show=True):
    """Calibrate the selected probes over the playback range and show the result."""
    probes = selected_probes()
    if not probes:
        fem_actions._warn("Select the damping probes to calibrate.")
        return []
    first = int(cmds.playbackOptions(query=True, minTime=True))
    last = int(cmds.playbackOptions(query=True, maxTime=True))
    results = []
    for probe in probes:
        res = calibrate_probe(probe, first, last)
        if res:
            results.append(res)
            _info("Calibrated " + describe_calibration(res) + " (frames {}-{})".format(first, last))
    if show and results:
        cmds.confirmDialog(title="FEM - Calibrate Damping Probe", button=["OK"], defaultButton="OK",
                           message="Frames {}-{}\n\n".format(first, last) + "\n".join(describe_calibration(r) for r in results))
    return results


def select_damping_probes():
    """Select every damping probe of the scene (those of the selected solvers when a solver is selected)."""
    probes = all_probes()
    solvers = cmds.ls(selection=True, type="tSolverTransform") or []
    if solvers:
        wired = []
        for solver in solvers:
            for shape in cmds.listRelatives(solver, children=True, type="sofaSolverShape") or []:
                wired.extend(rule_tools.probe_transforms(shape))
        probes = [p for p in probes if p in wired]
    if not probes:
        fem_actions._warn("No damping probe in the scene.")
        return []
    cmds.select(probes, replace=True)
    return probes


def _mirror_rule():
    """(SideRule, axis) from the Mirror Rig options, None after an error message."""
    search = fem_actions.get_option(fem_actions.MIRROR_SEARCH)
    replace = fem_actions.get_option(fem_actions.MIRROR_REPLACE)
    axis = fem_actions.get_option(fem_actions.MIRROR_AXIS)
    center = fem_actions.get_option(fem_actions.MIRROR_CENTER)
    from oz.rig.naming import replacement_text, search_regex
    from oz.rig.naming import SideRule
    search, replace, center = search_regex(search), replacement_text(replace), search_regex(center)
    problem = "empty search" if not search else fem_actions._check_regex(search) or (fem_actions._check_regex(center) if center else None)
    if problem:
        fem_actions._error("Mirror failed: {}".format(problem))
        return None
    return SideRule(search, replace, center=center or None), axis.lower()


def _show_report(label, report):
    fem_actions._rig_report(label, report)
    lines = []
    for kind in ("skipped", "remapped", "warnings"):
        lines.extend("{}: {}".format(kind, x) for x in getattr(report, kind))
    if lines:
        cmds.confirmDialog(title="FEM - " + label, button=["OK"], defaultButton="OK",
                           message=label + "\n" + report.summary() + "\n\n" + "\n".join(lines[:25]))


def mirror_selected_probes():
    """Mirror the selected damping probes across the axis of the Mirror Rig options (rig.commands.mirror_probe)."""
    probes = selected_probes()
    if not probes:
        fem_actions._warn("Select the damping probes to mirror.")
        return
    mirror = _mirror_rule()
    if mirror is None:
        return
    rule, axis = mirror
    from ..rig import commands
    for probe in probes:
        try:
            report = commands.mirror_probe(probe, rule=rule, axis=axis)
        except RuntimeError as exc:
            fem_actions._error("Mirror probe {} failed: {}".format(probe, exc))
            continue
        _show_report("probe {} mirrored".format(probe), report)


def center_warning_text(bodies):
    """Text of the confirmation shown before mirroring a set that holds middle bodies."""
    return ("These middle bodies are not duplicated: a body belongs to one set only, so they stay in the source set only and the mirrored set will not contain them.\n\n"
            + "\n".join(bodies[:20]) + ("\n..." if len(bodies) > 20 else ""))


def mirror_selected_sets(share_overrides=None, confirm=True):
    """
    Mirror the selected collision sets (rig.commands.mirror_set). A set holding middle bodies asks a confirmation first.
    :param share_overrides: both sides keep the same overrides (default: the menu option).
    :param confirm: show the confirmation popup of the middle bodies (False in batch tests).
    """
    sets = [s for s in fem_actions._selected_sets() if not fem_actions._is_master_set(s)]
    if not sets:
        fem_actions._warn("Select the collision sets (tSet, not the master) to mirror.")
        return
    mirror = _mirror_rule()
    if mirror is None:
        return
    rule, axis = mirror
    if share_overrides is None:
        share_overrides = bool(fem_actions.get_option(SHARE_OVERRIDES_OPTION))
    from ..rig import commands
    for set_node in sets:
        centers = commands.set_center_bodies(set_node, rule=rule)
        if centers and confirm:
            answer = cmds.confirmDialog(title="FEM - Mirror Collision Set", message=center_warning_text(list(centers)),
                                        button=["Mirror", "Skip", "Cancel"], defaultButton="Mirror",
                                        cancelButton="Cancel", dismissString="Cancel")
            if answer == "Cancel":
                return
            if answer == "Skip":
                continue
        try:
            report = commands.mirror_set(set_node, rule=rule, axis=axis, share_overrides=share_overrides)
        except RuntimeError as exc:
            fem_actions._error("Mirror set {} failed: {}".format(set_node, exc))
            continue
        _show_report("set {} mirrored".format(set_node), report)


def set_share_overrides(on):
    cmds.optionVar(intValue=(SHARE_OVERRIDES_OPTION[0], 1 if on else 0))
