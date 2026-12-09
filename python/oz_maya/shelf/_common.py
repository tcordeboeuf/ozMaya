"""
_common.py - Helpers shared by the Oz Home shelf scripts (messages, femQuery, attribute batch edits).
"""
import contextlib

import maya.cmds as cmds
import maya.api.OpenMaya as om
import maya.mel as mel

LOG_PREFIX = "[OzShelf]"


def info(msg):
    om.MGlobal.displayInfo("{} {}".format(LOG_PREFIX, msg))


def warn(msg):
    cmds.warning("{} {}".format(LOG_PREFIX, msg))


def error(msg):
    om.MGlobal.displayError("{} {}".format(LOG_PREFIX, msg))


@contextlib.contextmanager
def undo_chunk():
    """One undo step for everything the block does."""
    cmds.undoInfo(openChunk=True)
    try:
        yield
    finally:
        cmds.undoInfo(closeChunk=True)


def in_view(msg):
    """Short fading message at the top right of the viewport."""
    cmds.inViewMessage(statusMessage=msg, position="topRight", backColor=0x00000000, fade=True)


def quote(names):
    return " ".join('"{}"'.format(n) for n in names)


def eval_mel(command):
    """
    Evaluate a MEL command (plugin commands with short flags) and report a failure.
    :param command: MEL command string.
    :return: The command result, None on failure.
    """
    try:
        return mel.eval(command)
    except RuntimeError as exc:
        error("'{}' failed: {}".format(command, exc))
        return None


def selection():
    return cmds.ls(selection=True) or []


def query(node_type, objects=None):
    """
    FEM nodes of a type connected to objects (femQuery -type). With no objects: the selection,
    and the whole scene when nothing is selected.
    :param node_type: tTissue, tBone, tCloth, tMaterial, tTets, tFiber, tAttachment, tRestShape...
    :param objects: Meshes or FEM nodes.
    :return: List of node names (empty when nothing is found).
    """
    command = "femQuery -type {}".format(node_type)
    if objects:
        command += " " + quote(objects)
    return list(eval_mel(command) or [])


def body_type(obj):
    """Body type of a mesh (femQuery -bodyType), empty when it is not a FEM body."""
    return list(eval_mel("femQuery -bodyType {}".format(quote([obj]))) or [])


def selected_or_query(node_type):
    """The selected nodes of node_type, else the nodes of that type connected to the selection."""
    nodes = cmds.ls(selection=True, type=node_type) or []
    return nodes or query(node_type)


def set_attr_all(nodes, attr, value):
    """Set node.attr on every node, skip (and report) the nodes without the attribute."""
    done = []
    for node in nodes:
        if not cmds.attributeQuery(attr, node=node, exists=True):
            warn("{} has no attribute {}".format(node, attr))
            continue
        cmds.setAttr("{}.{}".format(node, attr), value)
        done.append(node)
    if done:
        info("{}.{} = {} on {} node(s)".format(cmds.nodeType(done[0]), attr, value, len(done)))
    return done


def select_or_warn(nodes, empty_msg):
    if nodes:
        cmds.select(nodes, replace=True)
    else:
        warn(empty_msg)


def solvers():
    return cmds.ls(type="tSolverTransform") or []

def cache_nodes():
    """tSolverCache locators of every solver."""
    return cmds.ls(type="tSolverCache") or []


def draw_nodes():
    """tSolverDraw locators of every solver."""
    return cmds.ls(type="tSolverDraw") or []
