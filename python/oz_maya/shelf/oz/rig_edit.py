"""
rig_edit.py - Rename, mirror and cut / paste of the Oz rig (reference shelf: Rename zNode, mirror R->L / L->R, cut/paste).
Uses oz_maya.rig.commands.
"""
import re

from ...rig import commands
from oz.rig.naming import SideRule
from .. import _common

# Side rules of the mirror buttons (string_replace pairs of the reference shelf)
RIGHT_TO_LEFT = (("^r_", "l_"),)
LEFT_TO_RIGHT = (("^lf_", "rt_"), ("^lt_", "rt_"), ("^l_", "r_"), ("_L(?=_|$)", "_R"))


def rename_nodes():
    """Name the Oz nodes after their meshes."""
    report = commands.rename_nodes()
    _common.info("nodes renamed: {}".format(report.summary()))


def mirror(rules, meshes=None):
    """
    Mirror the rig of the selected meshes (or of meshes) once per side rule.
    :param rules: [(source regex, target replacement)].
    :param meshes: Meshes filter; the selection when None.
    """
    for source, target in rules:
        try:
            if meshes:
                report = commands.mirror(rule=SideRule(source, target), meshes=list(meshes))
            else:
                report = commands.mirror(rule=SideRule(source, target), selection=True)
        except RuntimeError as exc:
            _common.error("mirror {} -> {} failed: {}".format(source, target, exc))
            continue
        _common.info("mirror {} -> {}: {}".format(source, target, report.summary()))


def mirror_replace(source, target, meshes=None):
    """Mirror with a plain string replacement (Muscle Builder fields: '_L' -> '_R')."""
    mirror(((re.escape(source), target),), meshes)


def mirror_right_to_left():
    mirror(RIGHT_TO_LEFT)


def mirror_left_to_right():
    mirror(LEFT_TO_RIGHT)


def mirror_l_prefix_to_right():
    mirror((("^l_", "r_"),))


def cut():
    """Copy the rig of the selected meshes to the rig clipboard, then remove it from the meshes."""
    try:
        commands.cut()
    except RuntimeError as exc:
        _common.error("rig cut failed: {}".format(exc))
        return
    _common.info("rig cut to the clipboard")


def copy():
    try:
        commands.copy()
    except RuntimeError as exc:
        _common.error("rig copy failed: {}".format(exc))
        return
    _common.info("rig copied to the clipboard")


def paste():
    try:
        report = commands.paste()
    except RuntimeError as exc:
        _common.error("rig paste failed: {}".format(exc))
        return
    _common.info("rig pasted: {}".format(report.summary()))
