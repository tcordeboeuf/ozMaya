"""
solver_status.py - One-line status texts of the solvers (cache, runup) shown by the Maya HUD (ui/fem_hud.py).

Every function returns "" when there is nothing to show, so that the HUD row stays empty.
"""

import maya.cmds as cmds
import maya.mel as mel

# tSolverRunup affect flag / multiplier per runup channel, with its short label (same order as the C++ node)
_RUNUP_CHANNELS = (
    ("affectInertialDamping", "inertialDampingMultiplier", "inertia"),
    ("affectSolverGravity", "solverGravityMultiplier", "gravity"),
    ("affectRestShapeEnvelope", "restShapeEnvelopeMultiplier", "restShape"),
    ("affectRestScaleEnvelope", "restScaleEnvelopeMultiplier", "restScale"),
    ("affectPressureEnvelope", "pressureEnvelopeMultiplier", "pressure"),
    ("affectSurfaceTensionEnvelope", "surfaceTensionEnvelopeMultiplier", "tension"),
    ("affectFiberExcitation", "fiberExcitationMultiplier", "fibers"),
    ("affectIntegratorHistory", "integratorHistoryMultiplier", "history"),
    ("affectGlueEnvelope", "glueEnvelopeMultiplier", "glue"),
    ("affectNumericalDamping", "numericalDampingMultiplier", "numerical"),
    ("affectFieldEnvelope", "fieldEnvelopeMultiplier", "fields"),
)
_SEPARATOR = "     "


def _solver_of(node):
    """Short name of the tSolverTransform above a solver locator (locator -> its transform -> the solver)."""
    for parent in cmds.listRelatives(node, allParents=True, fullPath=True) or []:
        for ancestor in [parent] + (cmds.listRelatives(parent, allParents=True, fullPath=True) or []):
            if cmds.nodeType(ancestor) == "tSolverTransform":
                return ancestor.split("|")[-1]
    return node


def _label(node):
    """Solver name prefix of a status item, only when the scene has several solvers."""
    if len(cmds.ls(type="tSolverTransform") or []) < 2:
        return ""
    return _solver_of(node) + "  "


def frame_ranges(frames):
    """[2, 3, 4, 6] -> '2-4, 6'."""
    ranges = []
    for f in sorted(frames):
        if ranges and f == ranges[-1][1] + 1:
            ranges[-1][1] = f
        else:
            ranges.append([f, f])
    return ", ".join(str(a) if a == b else "{}-{}".format(a, b) for a, b in ranges)


def ozsim_loaded():
    """True when the plug-in loaded OzSim.dll (femCache -available). femCache prints an error before failing without it,
    so the HUD (refreshed at every viewport refresh) asks first instead of catching the failure."""
    return bool(mel.eval("femCache -available"))


def cache_status():
    """'cache 2-36 (35 f, 3.0 MB)  frame 12: cached' for every tCache (solver name first when there are several)."""
    caches = cmds.ls(type="tCache", long=True) or []
    if not caches:
        return ""
    if not ozsim_loaded():
        return "cache unavailable (OzSim.dll not loaded)"
    frame = int(round(cmds.currentTime(query=True)))
    items = []
    for cache in caches:
        text = _label(cache) + "cache "
        try:
            frames = mel.eval('femCache -query "{}"'.format(cache)) or []
            mem = mel.eval('femCache -memory "{}"'.format(cache)) if frames else 0.0
        except RuntimeError:   # an OzSim.dll in the process that the plug-in refused (other version)
            return "cache unavailable"
        if frames:
            text += "{} ({} f, {:.1f} MB)".format(frame_ranges(frames), len(frames), mem)
        else:
            text += "empty"
        if not cmds.getAttr(cache + ".cache"):
            text += "  disabled"
        else:
            text += "  frame {}: {}".format(frame, "cached" if frame in frames else "simulated")
        items.append(text)
    return _SEPARATOR.join(items)


def runup_status():
    """'runup 0.50 (gravity inertia)' for every tSolverRunup (solver name first when there are several)."""
    runups = cmds.ls(type="tSolverRunup", long=True) or []
    items = []
    for runup in runups:
        flags = []
        for affect, multiplier, label in _RUNUP_CHANNELS:
            if cmds.getAttr(runup + "." + affect):
                flags.append(label)
            else:
                value = min(1.0, max(0.0, cmds.getAttr(runup + "." + multiplier)))
                if value != 1.0:
                    flags.append("{} x{:.2f}".format(label, value))
        low = cmds.getAttr(runup + ".inertialDampingRemapMin")
        high = cmds.getAttr(runup + ".inertialDampingRemapMax")
        if low != 0.0 or high != 1.0:
            flags.append("damping [{:.2f}, {:.2f}]".format(low, max(low, high)))
        if cmds.attributeQuery("enableDampingProbes", node=runup, exists=True) and not cmds.getAttr(runup + ".enableDampingProbes"):
            flags.append("probes off")
        weight = min(1.0, max(0.0, cmds.getAttr(runup + ".runupWeight")))
        items.append("{}runup {:.2f} ({})".format(_label(runup), weight, " ".join(flags) or "no effect"))
    return _SEPARATOR.join(items)
