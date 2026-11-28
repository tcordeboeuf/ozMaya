"""
proximity_options.py - Option boxes of the FEM > Proximity menu items (reference tools style).

Values are stored as optionVars by tools/fem_actions.py, the buttons follow the Maya
option box convention: <Action> (store, run and close), Apply (store and run), Close.
"""
import maya.cmds as cmds

from ..tools import fem_actions

_SELECT_WINDOW = "femSelectByProximityOptions"
_PAINT_WINDOW = "femPaintByProximityOptions"
_MATERIAL_WINDOW = "femPaintMaterialByProximityOptions"
_WIDTH = 420


def _new_window(name, title):
    """Resizable window sized on its content (the stored window size of an older layout is dropped)."""
    if cmds.window(name, exists=True):
        cmds.deleteUI(name)
    if cmds.windowPref(name, exists=True):
        cmds.windowPref(name, remove=True)
    window = cmds.window(name, title=title, sizeable=True, resizeToFitChildren=True)
    cmds.columnLayout(adjustableColumn=True, rowSpacing=6, columnAttach=("both", 8), width=_WIDTH)
    cmds.separator(style="none", height=4)
    return window


def _buttons(window, action_label, apply_func):
    """Bottom row: <Action> (apply + close), Apply, Close, each a third of the width."""
    cmds.separator(style="in", height=10)
    form = cmds.formLayout(height=30)
    buttons = [cmds.button(label=action_label, command=lambda *_: (apply_func(), cmds.deleteUI(window))),
               cmds.button(label="Apply", command=lambda *_: apply_func()),
               cmds.button(label="Close", command=lambda *_: cmds.deleteUI(window))]
    for index, button in enumerate(buttons):
        cmds.formLayout(form, edit=True,
                        attachForm=[(button, "top", 0), (button, "bottom", 4)],
                        attachPosition=[(button, "left", 2, index * 100 // 3),
                                        (button, "right", 2, (index + 1) * 100 // 3)])
    cmds.setParent("..")
    cmds.showWindow(window)


def show_select_vertices_options():
    """Option box of FEM > Select Vertices By Proximity (radius)."""
    window = _new_window(_SELECT_WINDOW, "Select Vertices By Proximity Options")
    radius = cmds.floatFieldGrp(label="Radius", numberOfFields=1, precision=3, columnWidth2=(80, 120),
                                adjustableColumn=2,
                                value1=fem_actions.get_option(fem_actions.PROXIMITY_RADIUS),
                                annotation="Distance (cm) to the surface of the second selected mesh")

    def apply():
        value = cmds.floatFieldGrp(radius, query=True, value1=True)
        fem_actions.set_option(fem_actions.PROXIMITY_RADIUS, value)
        fem_actions.select_vertices_by_proximity(value)

    _buttons(window, "Select", apply)


def show_paint_attachments_options():
    """Option box of FEM > Paint Attachments By Proximity (min / max distances)."""
    window = _new_window(_PAINT_WINDOW, "Paint Attachments By Proximity Options")
    distances = cmds.floatFieldGrp(label="Min / Max", numberOfFields=2, precision=3,
                                   columnWidth3=(80, 120, 120),
                                   value1=fem_actions.get_option(fem_actions.PAINT_PROXIMITY_MIN),
                                   value2=fem_actions.get_option(fem_actions.PAINT_PROXIMITY_MAX),
                                   annotation="Weight 1 up to Min, 0 from Max (cm, distance to the target)")

    def apply():
        min_distance = cmds.floatFieldGrp(distances, query=True, value1=True)
        max_distance = cmds.floatFieldGrp(distances, query=True, value2=True)
        fem_actions.set_option(fem_actions.PAINT_PROXIMITY_MIN, min_distance)
        fem_actions.set_option(fem_actions.PAINT_PROXIMITY_MAX, max_distance)
        fem_actions.paint_attachments_by_proximity(min_distance, max_distance)

    _buttons(window, "Paint", apply)


def show_paint_material_options():
    """Option box of FEM > Paint Material By Proximity (distances, targets, reverse)."""
    window = _new_window(_MATERIAL_WINDOW, "Paint Material By Proximity Options")
    distances = cmds.floatFieldGrp(label="Min / Max", numberOfFields=2, precision=3,
                                   columnWidth3=(80, 120, 120),
                                   value1=fem_actions.get_option(fem_actions.MATERIAL_PROXIMITY_MIN),
                                   value2=fem_actions.get_option(fem_actions.MATERIAL_PROXIMITY_MAX),
                                   annotation="Weight 1 up to Min, 0 from Max (cm, distance to the targets)")
    targets = cmds.radioButtonGrp(label="Targets", numberOfRadioButtons=3, columnWidth4=(80, 100, 80, 80),
                                  labelArray3=("Both", "Muscles", "Bones"),
                                  select=int(fem_actions.get_option(fem_actions.MATERIAL_PROXIMITY_TARGETS)) + 1,
                                  annotation="Muscles = tissues other than fats and cloths. Other selected meshes "
                                             "replace them.")
    reverse = cmds.checkBoxGrp(label="Reverse", numberOfCheckBoxes=1, columnWidth2=(80, 120),
                               value1=bool(fem_actions.get_option(fem_actions.MATERIAL_PROXIMITY_REVERSE)),
                               annotation="1 far from the targets, 0 on them")

    def apply():
        min_distance = cmds.floatFieldGrp(distances, query=True, value1=True)
        max_distance = cmds.floatFieldGrp(distances, query=True, value2=True)
        target_mode = cmds.radioButtonGrp(targets, query=True, select=True) - 1
        rev = cmds.checkBoxGrp(reverse, query=True, value1=True)
        fem_actions.set_option(fem_actions.MATERIAL_PROXIMITY_MIN, min_distance)
        fem_actions.set_option(fem_actions.MATERIAL_PROXIMITY_MAX, max_distance)
        fem_actions.set_option(fem_actions.MATERIAL_PROXIMITY_TARGETS, target_mode)
        fem_actions.set_option(fem_actions.MATERIAL_PROXIMITY_REVERSE, 1 if rev else 0)
        fem_actions.paint_material_by_proximity(min_distance, max_distance, target_mode, rev)

    _buttons(window, "Paint", apply)
