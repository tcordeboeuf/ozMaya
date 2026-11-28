"""
mirror_sets.py - Mirror of the collision sets, the overrides and the damping probes (commands.mirror_set / mirror_probe).

A probe is mirrored like a rivet: the target bone is found by the side rule, the bound point is mirrored across the axis plane
and the probe is rebound to the closest point of the mirrored bone (`fem -probeBind`), settings copied. A set is mirrored with
the overrides and probes its rules cite: the members are renamed by the rule (middle bodies are not duplicated: they stay in the source set, a body is in one set only),
the cited overrides are duplicated (or shared), the cited probes mirrored, and the three rules rewritten with the mirrored
names. The nodes of the target side that already exist are updated, never duplicated.

A name without side token (an override "contract" cited by "arm_L") is renamed on BOTH sides: the source node takes the source
suffix (or prefix) and every rule citing it is updated, the copy takes the target one ("contract_L" + "contract_R").
Nothing here reads the Builder files: the source is always the open scene.
"""
import contextlib

from ._maya import cmds

from . import interpolate
from . import scene
from .builder import Builder
from oz.rig.naming import SideRule
from .nodes import sets as sets_nodes
from .nodes.base import ReadContext
from .nodes.sets import OverrideNode, ProbeNode, SetNode, RULE_ATTRS, map_rule, qualify, rule_names
from .readers import fem as fem_reader
from oz.rig.report import Report


@contextlib.contextmanager
def undo_chunk():
    """One undo step for everything the block does."""
    cmds.undoInfo(openChunk=True)
    try:
        yield
    finally:
        cmds.undoInfo(closeChunk=True)


@contextlib.contextmanager
def at_start_frame(solver):
    """Current time on the start frame of a solver (the bind is read there), restored without an undo entry."""
    current = cmds.currentTime(query=True)
    start = cmds.getAttr(solver + ".startFrame") if solver and cmds.objExists(solver + ".startFrame") else current
    cmds.undoInfo(stateWithoutFlush=False)
    try:
        cmds.currentTime(start)
        yield start
    finally:
        cmds.currentTime(current)
        cmds.undoInfo(stateWithoutFlush=True)


# -----------------------------------------------------------------------
# Names
# -----------------------------------------------------------------------

def _forms(rule):
    """(source text, target text, "prefix" | "suffix"): how a name without side token takes a side. None when the source side is a
    regex that is not a plain text."""
    text = rule.source_text()
    if text is None:
        return None
    return text, rule.replacement, "prefix" if rule.source.pattern.startswith("^") else "suffix"


def with_side(name, rule, side):
    """name with the source or the target side text of the rule added (after the namespace for a prefix)."""
    forms = _forms(rule)
    if forms is None:
        return None
    text = forms[0] if side == "source" else forms[1]
    if forms[2] == "suffix":
        return name + text
    namespace, colon, leaf_name = name.rpartition(":")
    return namespace + colon + text + leaf_name


def other_side(side):
    return "target" if side == "source" else "source"


def solver_of_set(set_node):
    """Solver transform whose iSets holds a tSet (the first one), None when it is wired to none."""
    long_set = scene.long_name(set_node)
    for shape in cmds.ls(type="sofaSolverShape") or []:
        if long_set in [scene.long_name(s) for s in scene.sources(shape + ".iSets", node_type="tSet")]:
            return scene.short(cmds.listRelatives(shape, parent=True, fullPath=True)[0])
    return None


def solver_of_driver(node):
    """Solver transform a tAttributeOverride (oOverride) or a probe (shape oProbe) is wired to."""
    shape = node if cmds.nodeType(node) == "tDampingProbe" else None
    shape = shape or (cmds.listRelatives(node, children=True, type="tDampingProbe", fullPath=True) or [node])[0]
    plug = shape + (".oProbe" if cmds.nodeType(shape) == "tDampingProbe" else ".oOverride")
    for dest in scene.destinations(plug):
        if cmds.nodeType(dest) == "sofaSolverShape":
            return scene.short(cmds.listRelatives(dest, parent=True, fullPath=True)[0])
    return None


def _live_sets():
    """Non-master tSets of the scene."""
    return [s for s in cmds.ls(type="tSet") or [] if not cmds.getAttr(s + ".master")]


def rename_cited(old, new, kinds):
    """
    Rename the node `old` to `new` and rewrite every rule that cites it (kinds: the rule attributes to look at). The names stay
    relative to the namespace of each set when they were. :return: the name the node ended up with.
    """
    old_q = old.split("|")[-1].lstrip(":")
    node = cmds.rename(old, new) if old != new else old
    new_leaf = node.split("|")[-1]
    for set_node in _live_sets():
        for attr in kinds:
            text = cmds.getAttr("{}.{}".format(set_node, attr))
            if not text:
                continue

            def function(atom, set_node=set_node):
                if qualify(atom, set_node) != old_q:
                    return atom
                if atom.startswith(":"):
                    return ":" + new_leaf
                if ":" in atom:
                    return new_leaf
                return new_leaf.rpartition(":")[2] if sets_nodes.namespace_of(new_leaf) == sets_nodes.namespace_of(set_node) else new_leaf
            rewritten = map_rule(text, attr, function)
            if rewritten != text:
                cmds.setAttr("{}.{}".format(set_node, attr), rewritten, type="string")
    return node


# -----------------------------------------------------------------------
# Plan of the names
# -----------------------------------------------------------------------

class _Plan(object):
    """Names of one mirror: the node renames on the source side and the mirror name of each node."""

    def __init__(self, rule, from_side, report):
        self.rule = rule
        self.from_side = from_side
        self.report = report
        self.swap = rule.mapper(swap=True)
        self.own = {}       # qualified old name -> name of the source node after the plan
        self.mirror = {}    # qualified own name -> mirror name

    def plan(self, name, share=False):
        """Register a node: its own (source side) name and its mirror name. :return: (own, mirror)."""
        side = self.rule.side(name)
        if share:
            own, mirror = name, name
        elif side == self.from_side:
            own, mirror = name, self.swap(name)
        elif side in ("source", "target"):
            # a node of the other side cited across the middle: shared
            own, mirror = name, name
        else:
            own, mirror = with_side(name, self.rule, self.from_side), with_side(name, self.rule, other_side(self.from_side))
            if own is None:
                own, mirror = name, name + "_mirror"
                self.report.warn("{}: the side rule is not a plain text, the copy is named {}".format(name, mirror))
        self.own[name.lstrip(":")] = own
        self.mirror[own.lstrip(":")] = mirror
        return own, mirror

    def mapper(self):
        """Callable giving the mirror name of any name: the planned nodes first, then the side rule."""
        mirror, swap = self.mirror, self.swap

        def function(name):
            return mirror[name.lstrip(":")] if name.lstrip(":") in mirror else swap(name)
        return function


def members_side(rule, meshes, fallback_name):
    """Side a set (or any node known by meshes) belongs to: "source", "target", None when mixed, "center" when it holds only
    middle bodies and its name gives nothing."""
    sides = set(rule.side(m) for m in meshes if m)
    if "source" in sides and "target" not in sides:
        return "source"
    if "target" in sides and "source" not in sides:
        return "target"
    if "source" in sides and "target" in sides:
        return None
    name_side = rule.side(fallback_name)
    return name_side if name_side in ("source", "target") else "center"


# -----------------------------------------------------------------------
# Probe
# -----------------------------------------------------------------------

def _read_probe(probe, report):
    found = fem_reader.probe_found(probe)
    solver = solver_of_driver(found.node)
    with at_start_frame(solver):
        node = ProbeNode.read(found, ReadContext(report))
    return node, solver


def _probe_side(rule, node):
    bone_side = rule.side(node.refs["bone"]) if node.refs.get("bone") else "center"
    if bone_side in ("source", "target"):
        return bone_side
    name_side = rule.side(node.name)
    return name_side if name_side in ("source", "target") else "source"


def _mirror_probe_node(node, plan, axis):
    """Copy of a probe rig node on the other side: renamed with the plan, the bound point mirrored across the axis plane."""
    mirrored = node.copy()
    mirrored.rename(plan.mapper())
    if node.data.get("position"):
        mirrored.data["position"] = interpolate.mirror_transform(axis)(node.data["position"])
    mirrored.drop_exact_placement()
    return mirrored


def mirror_probe(probe, rule=None, axis="x", report=None):
    """See commands.mirror_probe."""
    report = report or Report()
    rule = rule or SideRule()
    if not cmds.objExists(probe):
        report.warn("mirror_probe: {} is not in the scene".format(probe))
        return report
    found = fem_reader.probe_found(probe)
    if found.refs.get("bone") is None:
        report.warn("mirror_probe: {} is bound to no bone, nothing mirrored".format(probe))
        return report
    with undo_chunk():
        node, solver = _read_probe(probe, report)
        side = _probe_side(rule, node)
        if rule.source_text() is None and side == "target":
            report.warn("mirror_probe: {} is on the target side and the rule is not a plain text: nothing mirrored".format(probe))
            return report
        plan = _Plan(rule, side, report)
        own, mirror = plan.plan(node.name)
        if mirror == own:
            report.warn("mirror_probe: {} has no mirror name (side rule {}): nothing mirrored".format(node.name, rule.source.pattern))
            return report
        if cmds.objExists(mirror) and not sets_nodes.node_exists(mirror, "tDampingProbe"):
            report.skip("mirror_probe {}".format(probe), "{} exists and is not a probe".format(mirror))
            return report
        name = node.name
        if own != name:
            name = rename_cited(name, own, ("dampingRule",))
            report.remap("probe " + node.name, "renamed {} (both sides get a side name)".format(name))
            node, solver = _read_probe(name, report)
        mirrored = _mirror_probe_node(node, plan, axis)
        builder = Builder()
        builder.meta = {"start_frame": cmds.getAttr(solver + ".startFrame") if solver else None}
        builder.nodes = [mirrored]
        builder.build(solver=solver, report=report)
        report.result = {"probe": own, "mirror": mirror}
        report.note("mirror_probe: {} -> {}".format(own, mirror))
    return report


# -----------------------------------------------------------------------
# Set
# -----------------------------------------------------------------------

def center_bodies(set_node, rule=None):
    """Member meshes of a set matched by the center regex of the rule (the bodies a mirror does not duplicate)."""
    rule = rule or SideRule()
    found = fem_reader.set_found(set_node)
    if found is None:
        return []
    return [m for m in found.refs["members"] if rule.side(m) == "center"]


def _cited_nodes(set_node, attr, node_type):
    """[(token as written, scene node)] cited by one rule of a set that exist in the scene as node_type."""
    cited = []
    for atom in rule_names(cmds.getAttr("{}.{}".format(set_node, attr)), attr):
        name = qualify(atom, set_node)
        if sets_nodes.node_exists(name, node_type):
            cited.append((atom, name))
    return cited


def mirror_set(set_node, rule=None, axis="x", share_overrides=False, report=None):
    """See commands.mirror_set."""
    report = report or Report()
    rule = rule or SideRule()
    if not cmds.objExists(set_node) or cmds.nodeType(set_node) != "tSet":
        report.warn("mirror_set: {} is not a tSet".format(set_node))
        return report
    if cmds.getAttr(set_node + ".master"):
        report.warn("mirror_set: {} is the master set of its solver (not mirrored)".format(set_node))
        return report
    found = fem_reader.set_found(set_node)
    if found is None:
        report.warn("mirror_set: {} is wired to no solver".format(set_node))
        return report
    side = members_side(rule, found.refs["members"], scene.short(set_node))
    if side is None:
        report.warn("mirror_set: {} holds bodies of both sides, nothing mirrored".format(set_node))
        return report
    if side == "center":
        report.warn("mirror_set: {} holds only middle bodies and has no side name, nothing mirrored".format(set_node))
        return report
    if rule.source_text() is None and side == "target":
        report.warn("mirror_set: {} is on the target side and the rule is not a plain text: nothing mirrored".format(set_node))
        return report
    solver = solver_of_set(set_node)
    with undo_chunk():
        plan = _Plan(rule, side, report)
        overrides = _cited_nodes(set_node, "overrideRule", "tAttributeOverride")
        probes = _cited_nodes(set_node, "dampingRule", "tDampingProbe")
        # the names first (a node renamed on the source side rewrites every rule that cites it)
        renames = []
        for _, name in overrides:
            if rule.side(name) in ("source", "target") and rule.side(name) != side:
                continue
            renames.append((name, "tAttributeOverride", plan.plan(name, share=share_overrides)))
        for _, name in probes:
            renames.append((name, "tDampingProbe", plan.plan(name)))
        set_name = scene.short(set_node)
        own_set, mirror_set_name = plan.plan(set_name)
        if mirror_set_name == own_set:
            report.warn("mirror_set: {} has no mirror name (side rule {})".format(set_name, rule.source.pattern))
            return report
        # overrides shared across the middle are not planned: keep their name on the mirror
        for _, name in overrides:
            if name.lstrip(":") not in plan.own:
                plan.own[name.lstrip(":")] = name
                plan.mirror[name.lstrip(":")] = name
        # source side renames
        for name, node_type, (own, mirror) in renames:
            if own != name.lstrip(":"):
                kinds = ("overrideRule",) if node_type == "tAttributeOverride" else ("dampingRule",)
                renamed = rename_cited(name, own, kinds)
                report.remap("{} {}".format(node_type, name), "renamed {} (both sides get a side name)".format(renamed))
        if own_set != set_name:
            renamed = rename_cited(set_name, own_set, ("collisionRule",))
            report.remap("tSet " + set_name, "renamed {} (both sides get a side name)".format(renamed))
            set_node = renamed
        # read the source nodes with their final names
        rctx = ReadContext(report)
        source_set = SetNode.read(fem_reader.set_found(set_node), rctx)
        mapper = plan.mapper()
        nodes = []
        for _, name in overrides:
            own = plan.own[name.lstrip(":")]
            if plan.mirror[own.lstrip(":")] == own:
                continue          # shared
            ov = OverrideNode.read(fem_reader.Found("tAttributeOverride", own, None), rctx)
            copy = ov.copy()
            copy.rename(mapper)
            copy.data["replace_entries"] = True
            nodes.append(copy)
        for _, name in probes:
            own = plan.own[name.lstrip(":")]
            probe, _ = _read_probe(own, report)
            if plan.mirror[own.lstrip(":")] == own:
                report.warn("mirror_set: probe {} has no mirror name, not duplicated".format(own))
                continue
            nodes.append(_mirror_probe_node(probe, plan, axis))
        mirrored = source_set.copy()
        mirrored.rename(mapper)
        mirrored.data["replace_members"] = True
        # the middle bodies are not duplicated, and a body is in one set only (the plugin refuses a second membership): they
        # stay in the source set, the mirrored set does not take them
        centers = [m for m in source_set.refs["members"] if mapper(m) == m]
        if centers:
            keep = [i for i, m in enumerate(source_set.refs["members"]) if m not in centers]
            types = source_set.data.get("member_types") or []
            mirrored.refs["members"] = [mirrored.refs["members"][i] for i in keep]
            mirrored.data["member_types"] = [types[i] for i in keep if i < len(types)]
            report.note("mirror_set: middle bodies {} are not duplicated and stay in {} (a body is in one set only)".format(centers, set_node))
        # the parent: the mirrored parent set when it exists, else the same parent
        parent = source_set.data.get("parent")
        if parent:
            mapped_parent = mirrored.data.get("parent")
            if mapped_parent == parent or not sets_nodes.node_exists(mapped_parent, "tSet"):
                mirrored.data["parent"] = parent
        nodes.append(mirrored)
        # a cited name that does not exist after the mirror is reported
        for atom in sets_nodes.rule_names(mirrored.attrs.get("collisionRule"), "collisionRule"):
            if "*" in atom or "?" in atom:
                continue
            if not cmds.objExists(qualify(atom, mirrored.name)):
                report.warn("mirror_set: {} cites {} in its collisionRule, which is not in the scene".format(mirrored.name, atom))
        builder = Builder()
        builder.meta = {"start_frame": cmds.getAttr(solver + ".startFrame") if solver else None}
        builder.nodes = nodes
        builder.build(solver=solver, report=report)
        report.result = {"set": own_set, "mirror": mirrored.name,
                         "overrides": [(plan.own[n.lstrip(":")], plan.mirror[plan.own[n.lstrip(":")].lstrip(":")]) for _, n in overrides],
                         "probes": [(plan.own[n.lstrip(":")], plan.mirror[plan.own[n.lstrip(":")].lstrip(":")]) for _, n in probes],
                         "center_bodies": [m for m in source_set.refs["members"] if rule.side(m) == "center"]}
        report.note("mirror_set: {} -> {}".format(own_set, mirrored.name))
    return report
