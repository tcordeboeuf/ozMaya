"""
links.py - Rig node of a link between two solvers: tSolverLink. ::

    tSolverLink   name, every attribute of the link (values and animation keys: enable, contactWeight...) and in data:
                  solverA / solverB = the rig ids of the two solvers ("solver:<name>", the ones of the tSolverTransform nodes
                  of the rig), solverNames (informative), syncSubsteps / syncRunup (the shares made by "fem -link").

A link is built last, once the solvers of the rig exist (Builder.build): `fem -link A B` between the two scene solvers the rig ids
resolve to. A link whose solver is not in the scene (nor in the rig) is not created: it is reported as skipped, with the
missing solver. The tSolverTransform / tSet names it holds follow the NameMapper, the solver ids do not.
"""
from .._maya import cmds

from .. import scene
from ..readers import fem as fem_reader
from .base import ASPECTS, BuildContext, RigNode, register
from .sets import ensure_namespace, map_rule, mapped_name_function, node_exists
from oz.rig.model import links as _model
from oz.rig.model.links import _RULE_ATTRS  # noqa: F401 (also read from this module)

LINK_ATTRS = ("enable", "contactWeight", "activationFrame", "rampFrames", "contactRunup", "yieldA", "yieldB",
              "stiffnessScale", "maxContactLength", "armDepth", "extrapolate", "colliderMode", "relaxation", "setsA", "setsB")
# Owned by the scene wiring: rebuilt by `fem -link -syncSubsteps -syncRunup` (start frames: connected by fem -link)
_SCENE_ATTRS = ("syncConnections", "startFrameA", "startFrameB")


def sync_of(link):
    """(substeps, runup) shares recorded by `fem -link -syncSubsteps / -syncRunup` on a link (syncConnections)."""
    tokens = (cmds.getAttr(link + ".syncConnections") or "").split(";")
    return any(t.startswith("substeps") for t in tokens), "runup" in tokens


def links_of(xform):
    """The tSolverLink nodes joining a solver to another one."""
    return fem_reader.solver_links(xform)


def other_end(link, xform):
    """The solver at the other end of a link, None when it has none."""
    mine = scene.long_name(xform)
    for end in fem_reader.link_solvers(link):
        if end and scene.long_name(end) != mine:
            return end
    return None


def unlink(link, report, why=""):
    """`fem -unlink` on a link (its shares are undone). The reason is noted."""
    scene.run_fem('-unlink "{}"'.format(link))
    report.note("link {} removed{}".format(link, ": " + why if why else ""))


def unlink_solver(xform, report, why=""):
    """Remove the links of a solver (a deleted solver would leave them with an empty side)."""
    for link in links_of(xform):
        unlink(link, report, why or "solver {} is removed".format(xform))


@register
class SolverLinkNode(_model.SolverLinkNode, RigNode):
    def scene_key(self, ctx):
        return (self.TYPE, self.name)

    @classmethod
    def read(cls, found, rctx):
        node = cls("link:" + scene.short(found.node), scene.short(found.node))
        rctx.read_attrs(node, found.node, listed=LINK_ATTRS, skip=_SCENE_ATTRS)
        substeps, runup = sync_of(found.node)
        node.data["syncSubsteps"] = substeps
        node.data["syncRunup"] = runup
        node.data["solverNames"] = [found.info.get("solverA"), found.info.get("solverB")]
        return node

    def find(self, ctx):
        return self.name if node_exists(self.name, "tSolverLink") else None

    def _solvers(self, ctx):
        """(solver A, solver B) of the scene, None when one of them is not there (reported, the link is not built)."""
        found = []
        for side in ("A", "B"):
            solver_id = self.data.get("solver" + side)
            xform = ctx.solver_for_id(solver_id, fallback=False)
            if not xform:
                ctx.report.skip(self.label(), "solver {} {} of the link is not in the scene nor in the rig: the link is not "
                                "built".format(side, solver_id))
                return None, None
            found.append(xform)
        return found[0], found[1]

    def create(self, ctx):
        solver_a, solver_b = self._solvers(ctx)
        if not solver_a:
            return None
        return self.create_between(solver_a, solver_b)

    def create_between(self, solver_a, solver_b):
        """`fem -link` between two scene solvers (name, -syncSubsteps and -syncRunup of the node). :return: link name."""
        ensure_namespace(self.name)
        flags = '-name "{}"'.format(self.name)
        if self.data.get("syncSubsteps"):
            flags += " -syncSubsteps"
        if self.data.get("syncRunup"):
            flags += " -syncRunup"
        return scene.run_fem('-link {} "{}" "{}"'.format(flags, solver_a, solver_b))

    def apply(self, node, ctx, created):
        if not created:
            solver_a, solver_b = self._solvers(ctx)
            if not solver_a:
                return
            wanted = (scene.long_name(solver_a), scene.long_name(solver_b))
            current = tuple(scene.long_name(s) if s else None for s in fem_reader.link_solvers(node))
            if wanted != current:
                ctx.report.skip(self.label(), "{} joins {} and {} in the scene: values not written".format(node, *current))
                return
        ctx.write_attrs(node, self.attrs, self.keys, self.ramps)


def restore(link_node, solver_a, solver_b, report, aspects=None):
    """
    Create a link read from the scene (SolverLinkNode.read) between two scene solvers and write its values and keys back
    (a link moved to another solver: merge_solvers).
    :return: The new link name, None when it was not created.
    """
    ctx = BuildContext(None, {}, {}, report, aspects=aspects or ASPECTS)
    name = link_node.create_between(solver_a, solver_b)
    if not name:
        report.skip(link_node.label(), "fem -link created no link")
        return None
    report.created_node(link_node.label(), name)
    ctx.write_attrs(name, link_node.attrs, link_node.keys, link_node.ramps)
    return name
