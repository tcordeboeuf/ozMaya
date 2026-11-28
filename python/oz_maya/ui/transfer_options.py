"""
transfer_options.py - Option boxes of the FEM Transfer menu items (search / replace).

Values are stored as optionVars by tools/fem_actions.py, same buttons as proximity_options.py (resizable windows:
the fields and the buttons follow the width).
The search / center fields take a regex or the simple forms "*_l", "l_*", "l_^"; Scan fills them from the side
naming convention of the scene meshes.
"""
import maya.cmds as cmds

from ..tools import fem_actions

_MIRROR_WINDOW = "femMirrorRigOptions"
_PASTE_WINDOW = "femPasteRigOptions"
_ONTO_WINDOW = "femPasteRigOntoOptions"
# (part of rig.commands.paste_onto, check box label)
_ONTO_PARTS = (("tissue", "Tissue attributes"), ("base_material", "Base material"), ("layers", "Material layers"),
               ("fibers", "Fibers"), ("tets", "Tets settings"), ("attachments", "Attachments"))
_PLACEMENTS = ("world", "aligned")
_AXES = ("x", "y", "z")
_PASTE_AXES = ("off", "x", "y", "z")
_WIDTH = 440
_LABEL = 90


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


def _text_field(label, option, annotation):
    """Text field of an option, stored on every change: the menu item (no option box) uses what the box shows."""
    field = cmds.textFieldGrp(label=label, columnWidth2=(_LABEL, _WIDTH - _LABEL - 16), adjustableColumn=2,
                              text=fem_actions.get_option(option), annotation=annotation)
    cmds.textFieldGrp(field, edit=True, changeCommand=lambda text: fem_actions.set_option(option, text))
    return field


def _set_field(field, option, text):
    cmds.textFieldGrp(field, edit=True, text=text)
    fem_actions.set_option(option, text)


def _scan_row(search, replace, center, options):
    """
    Scan Naming button: fill search / replace / center with the best convention, the others listed below.
    :param options: optionVars (search, replace, center) the filled fields are stored in.
    """
    cmds.rowLayout(numberOfColumns=2, columnWidth2=(_LABEL, _WIDTH - _LABEL - 16), adjustableColumn=2,
                   columnAttach2=("both", "both"))
    cmds.text(label="")
    button = cmds.button(label="Scan Naming",
                         annotation="Find the side naming convention of the scene meshes (l_ / r_, _L / _R, Left / "
                                    "Right...) and fill the fields")
    cmds.setParent("..")
    # fixed height: the window keeps its size when the scan writes its candidates
    found = cmds.scrollField(editable=False, wordWrap=True, height=72,
                             text="Scan Naming fills the fields from the scene mesh names.")

    def scan(*_):
        sides, centers = fem_actions.scan_side_naming()
        if not sides:
            cmds.scrollField(found, edit=True, text="No left / right pair of mesh names found")
            return
        _set_field(search, options[0], sides[0][0])
        _set_field(replace, options[1], sides[0][1])
        _set_field(center, options[2], centers[0][0] if centers else "")
        lines = ["{} -> {}: {} pair(s)".format(s, r, n) for s, r, n in sides[:4]]
        if centers:
            lines.append("center {}: {} mesh(es)".format(*centers[0]))
        cmds.scrollField(found, edit=True, text="\n".join(lines))

    cmds.button(button, edit=True, command=scan)


def show_mirror_rig_options():
    """Option box of FEM Transfer > Mirror Rig (search / replace of the side names, mirror axis)."""
    window = _new_window(_MIRROR_WINDOW, "Mirror Rig Options")
    search = _text_field("Search", fem_actions.MIRROR_SEARCH,
                         "Source side names: *_L, l_*, l_^ or a regex (_L$, ^l_); *_R to mirror right -> left. "
                         "Only the rig of the selected meshes is mirrored")
    replace = _text_field("Replace", fem_actions.MIRROR_REPLACE,
                          "Replacement giving the target side names (e.g. _R, r_)")
    center = _text_field("Center", fem_actions.MIRROR_CENTER,
                         "Central meshes (c_*, ^c_...), their maps are mirrored in space on the same mesh. "
                         "Empty: every mesh matched by neither side")
    _scan_row(search, replace, center, (fem_actions.MIRROR_SEARCH, fem_actions.MIRROR_REPLACE,
                                        fem_actions.MIRROR_CENTER))
    axis = cmds.radioButtonGrp(label="Axis", numberOfRadioButtons=3, columnWidth4=(80, 60, 60, 60),
                               labelArray3=("X", "Y", "Z"),
                               select=_AXES.index(fem_actions.get_option(fem_actions.MIRROR_AXIS).lower()) + 1,
                               annotation="Mirror plane through the world origin")
    cmds.radioButtonGrp(axis, edit=True, changeCommand=lambda *_: fem_actions.set_option(
        fem_actions.MIRROR_AXIS, _AXES[cmds.radioButtonGrp(axis, query=True, select=True) - 1]))

    def apply():
        values = (cmds.textFieldGrp(search, query=True, text=True),
                  cmds.textFieldGrp(replace, query=True, text=True),
                  _AXES[cmds.radioButtonGrp(axis, query=True, select=True) - 1],
                  cmds.textFieldGrp(center, query=True, text=True))
        for option, value in zip((fem_actions.MIRROR_SEARCH, fem_actions.MIRROR_REPLACE, fem_actions.MIRROR_AXIS,
                                  fem_actions.MIRROR_CENTER), values):
            fem_actions.set_option(option, value)
        fem_actions.mirror_rig(*values)

    _buttons(window, "Mirror", apply)


def show_paste_rig_options():
    """Option box of FEM Transfer > Paste Rig (search / replace of the names of the copied rig)."""
    window = _new_window(_PASTE_WINDOW, "Paste Rig Options")
    search = _text_field("Search", fem_actions.PASTE_SEARCH,
                         "Searched in the names of the copied rig: l_*, *_L, l_^ or a regex (^l_). Empty: paste on "
                         "the same names")
    replace = _text_field("Replace", fem_actions.PASTE_REPLACE, "Replacement (e.g. r_)")
    center = _text_field("Center", fem_actions.PASTE_CENTER,
                         "Central meshes (c_*, ^c_...). Empty: every mesh the search leaves unchanged")
    _scan_row(search, replace, center, (fem_actions.PASTE_SEARCH, fem_actions.PASTE_REPLACE,
                                        fem_actions.PASTE_CENTER))
    axis = cmds.radioButtonGrp(label="Mirror Center", numberOfRadioButtons=4, columnWidth5=(80, 50, 50, 50, 50),
                               labelArray4=("Off", "X", "Y", "Z"),
                               select=_PASTE_AXES.index(fem_actions.get_option(fem_actions.PASTE_AXIS).lower()) + 1,
                               annotation="Maps on the central meshes of the nodes linking them to a renamed mesh: "
                                          "mirrored in space across this axis, Off pastes them as is")
    cmds.radioButtonGrp(axis, edit=True, changeCommand=lambda *_: fem_actions.set_option(
        fem_actions.PASTE_AXIS, _PASTE_AXES[cmds.radioButtonGrp(axis, query=True, select=True) - 1]))

    def apply():
        values = (cmds.textFieldGrp(search, query=True, text=True),
                  cmds.textFieldGrp(replace, query=True, text=True),
                  cmds.textFieldGrp(center, query=True, text=True),
                  _PASTE_AXES[cmds.radioButtonGrp(axis, query=True, select=True) - 1])
        for option, value in zip((fem_actions.PASTE_SEARCH, fem_actions.PASTE_REPLACE, fem_actions.PASTE_CENTER,
                                  fem_actions.PASTE_AXIS), values):
            fem_actions.set_option(option, value)
        fem_actions.paste_rig(*values)

    _buttons(window, "Paste", apply)


def show_paste_onto_options():
    """Option box of FEM Transfer > Paste Rig onto Selected (parts pasted, placement of the maps)."""
    window = _new_window(_ONTO_WINDOW, "Paste Rig onto Selected Options")
    stored = fem_actions.get_option(fem_actions.PASTE_ONTO_PARTS).split(",")
    boxes = []
    for index, (part, label) in enumerate(_ONTO_PARTS):
        boxes.append(cmds.checkBoxGrp(label="Paste" if index == 0 else "", label1=label, numberOfCheckBoxes=1,
                                      columnWidth2=(_LABEL, _WIDTH - _LABEL - 16), value1=part in stored))
    placement = cmds.radioButtonGrp(label="Maps", numberOfRadioButtons=2, columnWidth3=(_LABEL, 160, 160),
                                    labelArray2=("World (closest point)", "Aligned (bounding box)"),
                                    select=_PLACEMENTS.index(fem_actions.get_option(
                                        fem_actions.PASTE_ONTO_PLACEMENT)) + 1,
                                    annotation="World: each target vertex takes the map at the closest point of "
                                               "the closest copied tissue. Aligned (one copied tissue): its bounding "
                                               "box is first fitted on the target one")

    def chosen_parts():
        return [part for (part, _), box in zip(_ONTO_PARTS, boxes) if cmds.checkBoxGrp(box, query=True, value1=True)]

    def chosen_placement():
        return _PLACEMENTS[cmds.radioButtonGrp(placement, query=True, select=True) - 1]

    def store(*_):
        fem_actions.set_option(fem_actions.PASTE_ONTO_PARTS, ",".join(chosen_parts()))
        fem_actions.set_option(fem_actions.PASTE_ONTO_PLACEMENT, chosen_placement())

    # stored at every change, like the other option fields (not only by Apply)
    for box in boxes:
        cmds.checkBoxGrp(box, edit=True, changeCommand=store)
    cmds.radioButtonGrp(placement, edit=True, changeCommand=store)

    def apply():
        store()
        fem_actions.paste_rig_onto(chosen_parts(), chosen_placement())

    _buttons(window, "Paste", apply)
