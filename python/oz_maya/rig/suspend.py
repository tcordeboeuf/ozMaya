"""
suspend.py - Keep the FEM solvers disabled while a rig is built or edited.

Every `fem` command wires a mesh to the embedder, which makes Maya evaluate the solver: each evaluation pulls every
payload (tGeo -> tTets -> tMaterial) and redraws the rest pose (hours on the 126-tissue lion cub). The enable value
and its incoming connection (keys) are saved, the solver is disabled, then both are given back, even on an error.
"""
from ._maya import cmds


class SolverSuspended(object):
    """
    Context manager disabling solver transforms.

    :param solvers: tSolverTransform names, every solver of the scene when None. Solvers created inside the block
                    can be added with add().
    """

    def __init__(self, solvers=None):
        self._solvers = solvers
        self._saved = []

    def add(self, solver):
        """Disable a solver created inside the block (restored at exit)."""
        plug = solver + ".enable"
        if not cmds.objExists(plug) or any(s[0] == plug for s in self._saved):
            return
        source = (cmds.listConnections(plug, source=True, destination=False, plugs=True) or [None])[0]
        if source:
            cmds.disconnectAttr(source, plug)
        self._saved.append((plug, cmds.getAttr(plug), source))
        cmds.setAttr(plug, False)

    def __enter__(self):
        solvers = self._solvers if self._solvers is not None else (cmds.ls(type="tSolverTransform") or [])
        for solver in solvers:
            self.add(solver)
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        for plug, value, source in reversed(self._saved):
            if not cmds.objExists(plug):
                continue
            cmds.setAttr(plug, value)
            if source and cmds.objExists(source):
                cmds.connectAttr(source, plug, force=True)
        self._saved = []
        return False
