"""
solver_manager.py - Logic of the Solver Manager (ui/solver_manager.py): the solvers of the scene with their settings, cache and
dependencies (chains of solvers, links between solvers), and the actions on them (current, solo, order, merge, create, delete,
clear downstream, create / delete / select a link).

Solvers are identified by their full DAG path (two references of one asset have the same short names); the namespace is
shown and used to group them.
"""
import maya.cmds as cmds
import maya.mel as mel

from . import solver_status

SOLVER_TYPE = "tSolverTransform"
LINK_TYPE = "tSolverLink"
_SOLO_OPTION = "femSolverManagerSolo"   # optionVar: the enable states before Solo, "path=0|1;..."


class SolverInfo(object):
    """What the Solver Manager shows of one solver."""

    def __init__(self, path):
        self.path = path                                    # full DAG path of the tSolverTransform
        self.name = path.split("|")[-1]                     # with namespace
        self.namespace = self.name.rpartition(":")[0]       # "" = root
        self.shape = _shape_of(path)
        self.current = False
        self.enable = bool(cmds.getAttr(path + ".enable"))
        self.start_frame = int(cmds.getAttr(path + ".startFrame"))
        self.sim_order = int(cmds.getAttr(path + ".simOrder")) if cmds.attributeQuery("simOrder", node=path, exists=True) else 0
        self.substeps = int(cmds.getAttr(self.shape + ".substeps")) if self.shape else 1
        self.tissues = _count(path, "tTissue")
        self.cloths = _count(path, "tCloth")
        self.bones = _count(path, "tBone")
        self.cache = ""                                     # "2-36 (3.0 MB)", "" = no tCache, "empty" = nothing cached
        self.cache_stale = []                               # frames played back with other bone poses than at their record
        self.upstream = _query_solvers(path, "-solverDeps")
        self.downstream = _query_solvers(path, "-solverDependents")
        self.links = [l.node for l in links_of(path)]       # tSolverLink nodes (full names) joining it to another solver
        self._read_cache()

    def _read_cache(self):
        if not self.shape or not cmds.listConnections(self.shape + ".iCache", source=True, destination=False):
            return
        frames = mel.eval('femCache -query "{}"'.format(self.path)) or []
        mb = mel.eval('femCache -memory "{}"'.format(self.path)) or 0.0
        self.cache = "{} ({:.1f} MB)".format(solver_status.frame_ranges(frames), mb) if frames else "empty"
        self.cache_stale = list(mel.eval('femCache -query -upstreamStale "{}"'.format(self.path)) or [])

    @property
    def bodies_text(self):
        parts = ["{} t".format(self.tissues), "{} b".format(self.bones)]
        if self.cloths:
            parts.insert(1, "{} c".format(self.cloths))
        return " / ".join(parts)

    @property
    def state(self):
        """'off', 'stale cache' (the cache was recorded on other upstream poses), 'waits <solver>' (an upstream solver is off or
        starts later: its bodies stay at rest), else 'on'."""
        if not self.enable:
            return "off"
        if self.cache_stale:
            return "stale cache"
        for up in self.upstream:
            if not cmds.getAttr(up + ".enable") or cmds.getAttr(up + ".startFrame") > self.start_frame:
                return "waits " + up.split("|")[-1]
        return "on"


def _shape_of(path):
    shapes = cmds.listRelatives(path, shapes=True, type="sofaSolverShape", fullPath=True) or []
    return shapes[0] if shapes else ""


def _count(path, node_type):
    return len(cmds.femQuery(path, type=node_type) or [])


def _query_solvers(path, flag):
    return mel.eval('femQuery {} -longNames "{}"'.format(flag, path)) or []


def solvers():
    """SolverInfo of every solver of the scene, all namespaces, sorted by (namespace, simOrder, name)."""
    current = default_solver()
    out = []
    for path in cmds.ls(type=SOLVER_TYPE, long=True) or []:
        info = SolverInfo(path)
        info.current = path == current
        out.append(info)
    out.sort(key=lambda s: (s.namespace, s.sim_order, s.name))
    return out


def default_solver():
    """Full path of the default solver ('' when none)."""
    name = mel.eval("femQuery -defaultSolver") if cmds.ls(type=SOLVER_TYPE) else ""
    if isinstance(name, list):
        name = name[0] if name else ""
    return (cmds.ls(name, long=True) or [""])[0] if name else ""


def set_current(path):
    mel.eval('fem -defaultSolver "{}"'.format(path))


def select(paths):
    cmds.select(paths, replace=True)


def is_solo():
    return cmds.optionVar(exists=_SOLO_OPTION) and bool(cmds.optionVar(query=_SOLO_OPTION))


def toggle_solo(path):
    """Solo: only this solver stays enabled (the others are switched off). Again (solo active): every solver gets back the
    state it had before."""
    if is_solo():
        for entry in cmds.optionVar(query=_SOLO_OPTION).split(";"):
            node, _, on = entry.rpartition("=")
            if node and cmds.objExists(node):
                cmds.setAttr(node + ".enable", on == "1")
        cmds.optionVar(remove=_SOLO_OPTION)
        return False
    states = []
    for other in cmds.ls(type=SOLVER_TYPE, long=True) or []:
        states.append("{}={}".format(other, 1 if cmds.getAttr(other + ".enable") else 0))
        cmds.setAttr(other + ".enable", other == path)
    cmds.optionVar(stringValue=(_SOLO_OPTION, ";".join(states)))
    return True


def move(path, step):
    """Swap the simOrder of a solver with its neighbour (step -1 up, +1 down) among the solvers of its namespace."""
    same = [s for s in solvers() if s.namespace == SolverInfo(path).namespace]
    index = next(i for i, s in enumerate(same) if s.path == path)
    other = index + step
    if other < 0 or other >= len(same):
        return
    a, b = same[index], same[other]
    order_a, order_b = a.sim_order, b.sim_order
    if order_a == order_b:
        order_b = order_a + step
    cmds.setAttr(a.path + ".simOrder", order_b)
    cmds.setAttr(b.path + ".simOrder", order_a)


def create():
    return mel.eval("fem -solver")


def delete(path):
    from ..rig import commands
    return commands.remove_solver(path)


def merge(paths):
    """Rigs of the given solvers moved into the first one (rig.commands.merge_solvers)."""
    from ..rig import commands
    return commands.merge_solvers(paths, into=paths[0])


def clear_downstream(path):
    """Clears the cache of the solver and of the solvers that read it (femCache -clear -downstream)."""
    return mel.eval('femCache -clear -downstream "{}"'.format(path))


def graph():
    """(solver, [solvers it reads]) of every solver: the edges of the dependency graph (chains)."""
    return [(s, s.upstream) for s in solvers()]


# -- links between solvers (tSolverLink)

class LinkInfo(object):
    """What the Solver Manager shows of one tSolverLink."""

    def __init__(self, node):
        self.node = node                                    # full DAG-less name of the tSolverLink
        self.name = node.split("|")[-1]                     # with namespace
        self.solver_a, self.solver_b = _link_ends(node)     # full paths of the tSolverTransform, "" = empty side
        self.enable = bool(cmds.getAttr(node + ".enable"))
        self.weight = float(cmds.getAttr(node + ".contactWeight"))
        self.animated = any(bool(cmds.keyframe(node + "." + a, query=True, keyframeCount=True))
                            for a in ("enable", "contactWeight"))
        sync = cmds.getAttr(node + ".syncConnections") or ""
        self.sync_substeps = "substeps" in sync
        self.sync_runup = "runup" in sync

    @property
    def syncs_text(self):
        return ", ".join(t for t, on in (("substeps", self.sync_substeps), ("runup", self.sync_runup)) if on)

    def other(self, path):
        """Full path of the solver at the other end of the link seen from `path` ('' when it has none)."""
        if path == self.solver_a:
            return self.solver_b
        return self.solver_a if path == self.solver_b else ""


def _link_ends(node):
    ends = []
    for side in ("solverA", "solverB"):
        shapes = cmds.listConnections(node + "." + side, source=True, destination=False, shapes=True,
                                      type="sofaSolverShape") or []
        parent = cmds.listRelatives(shapes[0], parent=True, fullPath=True) if shapes else None
        ends.append(parent[0] if parent else "")
    return ends


def links():
    """LinkInfo of every tSolverLink of the scene, sorted by name."""
    return sorted((LinkInfo(n) for n in cmds.ls(type=LINK_TYPE, long=True) or []), key=lambda l: l.name)


def links_of(path):
    """LinkInfo of the links joining a solver (full path) to another one."""
    return [l for l in links() if path in (l.solver_a, l.solver_b)]


def create_link(path_a, path_b, name=None, sync_substeps=False, sync_runup=False):
    """
    Link two solvers (fem -link A B): contacts between their bodies. A refusal (same solver, a chain, locked node) is a Maya
    error with the reason.
    :return: Name of the tSolverLink (the existing one when the two solvers are already linked).
    """
    flags = ""
    if name:
        flags += ' -name "{}"'.format(name)
    if sync_substeps:
        flags += " -syncSubsteps"
    if sync_runup:
        flags += " -syncRunup"
    return mel.eval('fem -link{} "{}" "{}"'.format(flags, path_a, path_b))


def delete_link(node):
    """Delete a link and the shares it made (fem -unlink)."""
    return mel.eval('fem -unlink "{}"'.format(node))


def select_links(nodes):
    cmds.select(nodes, replace=True)


def set_link_enable(node, state):
    cmds.setAttr(node + ".enable", bool(state))
