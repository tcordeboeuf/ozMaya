"""
muscle_builder.py - Oz Muscle Builder window (reference shelf auto rig, MEL UI port): Muscle Builder,
Muscle Helper and Create Controller tabs. Logic in shelf/oz/muscle_rig.py.
"""
import maya.cmds as cmds

from ...tools import fem_actions
from .. import _common
from ..oz import muscle_rig
from ..oz import rig_edit
from ..paint import paint

WINDOW_NAME = "ozMuscleBuilder"
WINDOW_TITLE = "Oz Muscle Builder"
_STRENGTH_EXP_COUNT = 13


def _pick(field):
    """Fill a textFieldGrp with the first selected object."""
    selection = cmds.ls(selection=True, allPaths=True) or [""]
    cmds.textFieldGrp(field, edit=True, text=selection[0])


def _object_field(label):
    """Read-only textFieldGrp + <<< button picking the selection."""
    cmds.rowLayout(numberOfColumns=2, adjustableColumn=1)
    field = cmds.textFieldGrp(label=label, editable=False, columnAlign2=("left", "left"), adjustableColumn2=2)
    cmds.button(label="<<<", command=lambda *_: _pick(field))
    cmds.setParent("..")
    return field


def _replace_row(source="_L", target="_R"):
    cmds.rowLayout(numberOfColumns=4)
    cmds.text(label="Replace String : ")
    field_in = cmds.textField(text=source, width=100)
    cmds.text(label="by : ")
    field_out = cmds.textField(text=target, width=100)
    cmds.setParent("..")
    return field_in, field_out


def _text(field):
    return cmds.textField(field, query=True, text=True)


def _frame(label, parent):
    cmds.frameLayout(label=label, collapsable=True, parent=parent)
    return cmds.columnLayout(adjustableColumn=True, rowSpacing=2)


class MuscleBuilderWindow(object):
    """Oz Muscle Builder window: one instance per show()."""

    def __init__(self):
        self.controls = {}
        self.helper_list = None
        self.live_job = None

    def show(self):
        if cmds.window(WINDOW_NAME, exists=True):
            cmds.deleteUI(WINDOW_NAME)
        window = cmds.window(WINDOW_NAME, title=WINDOW_TITLE, dockStation=False)
        tabs = cmds.tabLayout()
        builder = self._builder_tab(tabs)
        helper = self._helper_tab(tabs)
        controller = self._controller_tab(tabs)
        cmds.tabLayout(tabs, edit=True, tabLabel=((builder, "Muscle Builder"), (helper, "Muscle Helper"),
                                                   (controller, "Create Controller")))
        cmds.window(window, edit=True, resizeToFitChildren=True, sizeable=True)
        for event in ("NewSceneOpened", "SceneOpened"):
            cmds.scriptJob(event=(event, self._reset_helper), parent=window)
        cmds.showWindow(window)

    # -------------------------------------------------------------------
    # Muscle Builder
    # -------------------------------------------------------------------

    def _builder_tab(self, parent):
        c = self.controls
        scroll = cmds.scrollLayout(childResizable=True, parent=parent)
        main = cmds.columnLayout(adjustableColumn=True, rowSpacing=5)

        _frame("SELECT", main)
        c["bone_in"] = _object_field("Bone 01")
        c["bone_out"] = _object_field("Bone 02")
        c["tissue"] = _object_field("Muscle")

        _frame("ATTACHMENT", main)
        c["attach"] = cmds.checkBox(label="create base attachment", value=True)
        c["vertex_count"] = cmds.intFieldGrp(label="number of vertices", value1=15, columnAlign2=("left", "left"))
        c["start_distance"] = cmds.floatFieldGrp(label="start distance", precision=3, value1=0.25,
                                                 columnAlign2=("left", "left"))
        c["max_distance"] = cmds.intFieldGrp(label="Max Distance", value1=10, columnAlign2=("left", "left"))

        _frame("FIBER", main)
        cmds.rowLayout(numberOfColumns=4)
        c["fiber"] = cmds.checkBox(label="add tFiber", value=True)
        c["loa"] = cmds.checkBox(label="create line of action", value=True)
        c["loa_attach"] = cmds.checkBox(label="auto attach line of action", value=True)
        c["loa_mirror"] = cmds.checkBox(label="Mirror", value=True)
        cmds.setParent("..")
        c["pos_sensitivity"] = cmds.floatFieldGrp(label="Pos sensitivity", value1=1.0, columnAlign2=("left", "left"))
        c["loa_manual"] = cmds.button(label="attach line of action (don't create tLineOfAction node)", enable=False,
                                      command=lambda *_: self._attach_line_of_action())
        cmds.checkBox(c["loa_attach"], edit=True, changeCommand=lambda value: cmds.button(
            c["loa_manual"], edit=True, enable=not value))
        cmds.rowLayout(numberOfColumns=2)
        c["strength"] = cmds.floatFieldGrp(label="strength", value1=12.0, columnAlign2=("left", "left"))
        c["strength_exp"] = cmds.optionMenu(label="strength exp")
        for exp in range(_STRENGTH_EXP_COUNT):
            cmds.menuItem(label="10^{}".format(exp))
        cmds.optionMenu(c["strength_exp"], edit=True, select=4)
        cmds.setParent("..")

        _frame("MIRROR", main)
        c["mirror"] = cmds.checkBox(label="Mirror", value=True)
        c["mirror_in"], c["mirror_out"] = _replace_row()

        cmds.button(label="BUILD MUSCLE AND RENAME", parent=main, command=lambda *_: self._build())
        return scroll

    def _build(self):
        with _common.undo_chunk():
            self._build_rig()

    def _build_rig(self):
        c = self.controls
        muscle_rig.build(
            bone_in=cmds.textFieldGrp(c["bone_in"], query=True, text=True),
            bone_out=cmds.textFieldGrp(c["bone_out"], query=True, text=True),
            tissue=cmds.textFieldGrp(c["tissue"], query=True, text=True),
            attach=cmds.checkBox(c["attach"], query=True, value=True),
            vertex_count=cmds.intFieldGrp(c["vertex_count"], query=True, value1=True),
            start_distance=cmds.floatFieldGrp(c["start_distance"], query=True, value1=True),
            max_distance=cmds.intFieldGrp(c["max_distance"], query=True, value1=True),
            add_fiber=cmds.checkBox(c["fiber"], query=True, value=True),
            line_of_action=cmds.checkBox(c["loa"], query=True, value=True),
            attach_line_of_action=cmds.checkBox(c["loa_attach"], query=True, value=True),
            pos_sensitivity=cmds.floatFieldGrp(c["pos_sensitivity"], query=True, value1=True),
            mirror_line_of_action=cmds.checkBox(c["loa_mirror"], query=True, value=True),
            strength=cmds.floatFieldGrp(c["strength"], query=True, value1=True),
            strength_exp=cmds.optionMenu(c["strength_exp"], query=True, select=True) - 1,
            mirror=cmds.checkBox(c["mirror"], query=True, value=True),
            source=_text(c["mirror_in"]),
            target=_text(c["mirror_out"]),
        )

    def _attach_line_of_action(self):
        c = self.controls
        muscle_rig.attach_selected_curve(
            cmds.textFieldGrp(c["bone_in"], query=True, text=True),
            cmds.textFieldGrp(c["bone_out"], query=True, text=True),
            mirror=cmds.checkBox(c["loa_mirror"], query=True, value=True),
            source=_text(c["mirror_in"]),
            target=_text(c["mirror_out"]),
        )

    # -------------------------------------------------------------------
    # Muscle Helper
    # -------------------------------------------------------------------

    def _helper_tab(self, parent):
        c = self.controls
        scroll = cmds.scrollLayout(childResizable=True, parent=parent)
        main = cmds.columnLayout(adjustableColumn=True, rowSpacing=5)
        _frame("SELECT", main)
        cmds.rowLayout(numberOfColumns=3, adjustableColumn=1)
        c["object"] = cmds.textFieldGrp(label="object", editable=False, columnAlign2=("left", "left"),
                                        adjustableColumn2=2)
        cmds.button(label="<<<", command=lambda *_: self._pick_object())
        c["live"] = cmds.checkBox(label="live", value=False, changeCommand=lambda value: self._set_live(value))
        cmds.setParent("..")
        cmds.button(label="rename all", command=lambda *_: rig_edit.rename_nodes())
        cmds.rowLayout(numberOfColumns=6)
        cmds.text(label="Replace String : ")
        c["helper_in"] = cmds.textField(text="_L", width=100)
        cmds.text(label="by : ")
        c["helper_out"] = cmds.textField(text="_R", width=100)
        c["helper_invert"] = cmds.checkBox(label="invert", value=False)
        cmds.button(label="mirror selected", command=lambda *_: self._mirror_selected())
        cmds.setParent("..")
        self.helper_list = cmds.columnLayout(adjustableColumn=True, rowSpacing=2, parent=main)
        return scroll

    def _pick_object(self):
        _pick(self.controls["object"])
        self._fill_helper()

    def _pick_live(self):
        """Live selection: only meshes (or their transforms) change the object, a selected node does not."""
        for obj in cmds.ls(selection=True, allPaths=True) or []:
            shapes = [obj] if cmds.nodeType(obj) == "mesh" else (
                cmds.listRelatives(obj, shapes=True, noIntermediate=True, type="mesh") or [])
            if shapes:
                self._pick_object()
                return

    def _reset_helper(self):
        """New / opened scene: live off, object and helper list emptied."""
        self._set_live(False)
        cmds.checkBox(self.controls["live"], edit=True, value=False)
        cmds.textFieldGrp(self.controls["object"], edit=True, text="")
        self._fill_helper()

    def _set_live(self, value):
        """Live mode: the object field follows the selection (scriptJob owned by the list layout)."""
        if self.live_job is not None and cmds.scriptJob(exists=self.live_job):
            cmds.scriptJob(kill=self.live_job, force=True)
        self.live_job = None
        if value:
            self.live_job = cmds.scriptJob(event=("SelectionChanged", self._pick_live), parent=self.helper_list,
                                           killWithScene=True)

    def _mirror_selected(self):
        c = self.controls
        source, target = _text(c["helper_in"]), _text(c["helper_out"])
        if cmds.checkBox(c["helper_invert"], query=True, value=True):
            source, target = target, source
        rig_edit.mirror_replace(source, target, cmds.ls(selection=True) or None)

    def _fill_helper(self):
        """One collapsed frame per Oz node of the object: select / paint buttons and its editable attributes."""
        for child in cmds.layout(self.helper_list, query=True, childArray=True) or []:
            cmds.deleteUI(child)
        obj = cmds.textFieldGrp(self.controls["object"], query=True, text=True)
        if not obj or not cmds.objExists(obj):
            return
        for node, paint_mode in muscle_rig.connected_nodes(obj):
            self._node_frame(node, paint_mode, obj)

    def _node_frame(self, node, paint_mode, mesh):
        node_type = cmds.nodeType(node)
        cmds.frameLayout(label=node, collapsable=True, collapse=True, parent=self.helper_list)
        cmds.columnLayout(adjustableColumn=True)
        cmds.rowLayout(numberOfColumns=3)
        cmds.iconTextButton(label="select", image1="greenSelect.png", command=lambda: cmds.select(node, replace=True))
        paint_attrs = {1: ("weights",), 2: ("weights", "endPoints")}.get(paint_mode, ())
        if node_type == "tMaterial" and fem_actions._is_base_material(node):
            paint_attrs = ()   # the base material is uniform: never paintable
        for attr in paint_attrs:
            # click: paint on the helper object; double click: paint on the current selection
            cmds.iconTextButton(
                label=attr, image1="paintSkinWeights.png" if attr == "weights" else "pencil.png",
                command=lambda a=attr: paint.open_deformer_paint(node_type, node, a, mesh=mesh),
                doubleClickCommand=lambda a=attr: paint.open_deformer_paint(node_type, node, a))
        cmds.setParent("..")
        for attr in muscle_rig.editable_attributes(node):
            plug = "{}.{}".format(node, attr)
            if not cmds.objExists(plug):
                continue
            if cmds.getAttr(plug, type=True) == "bool":
                box = cmds.checkBoxGrp(label=attr, value1=cmds.getAttr(plug))
                cmds.connectControl(box, plug, index=2)
            else:
                cmds.attrControlGrp(attribute=plug)
        cmds.setParent(self.helper_list)

    # -------------------------------------------------------------------
    # Create Controller
    # -------------------------------------------------------------------

    def _controller_tab(self, parent):
        c = self.controls
        scroll = cmds.scrollLayout(childResizable=True, parent=parent)
        cmds.columnLayout(adjustableColumn=True, rowSpacing=5)
        cmds.text(label="select one or more muscle geometry to create one controller to control the full selection.\n"
                        " This controller will add a ramp system to remove the inertial damping and excitation "
                        "attribute at the first frame.", align="left")
        cmds.separator(height=2)
        cmds.rowLayout(numberOfColumns=2)
        c["ramp_in"] = cmds.intFieldGrp(label="Frame In :", value1=991, columnAlign2=("left", "left"))
        c["ramp_out"] = cmds.intFieldGrp(label="Frame Out :", value1=1000, columnAlign2=("left", "left"))
        cmds.setParent("..")
        cmds.button(label="create controller", command=lambda *_: muscle_rig.create_controller(
            cmds.intFieldGrp(c["ramp_in"], query=True, value1=True),
            cmds.intFieldGrp(c["ramp_out"], query=True, value1=True)))
        cmds.separator(height=2)
        c["ctr_in"], c["ctr_out"] = _replace_row()
        cmds.button(label="mirror controller", command=lambda *_: muscle_rig.mirror_controllers(
            cmds.ls(selection=True) or [], _text(c["ctr_in"]), _text(c["ctr_out"])))
        cmds.button(label="swap controller", command=lambda *_: muscle_rig.swap_curve_shape())
        cmds.separator(height=2)
        cmds.rowLayout(numberOfColumns=2)
        c["edit_in"] = cmds.intFieldGrp(label="Frame In :", value1=-9, columnAlign2=("left", "left"))
        c["edit_out"] = cmds.intFieldGrp(label="Frame Out :", value1=0, columnAlign2=("left", "left"))
        cmds.setParent("..")
        cmds.button(label="edit time ramp", command=lambda *_: muscle_rig.edit_time_ramp(
            cmds.intFieldGrp(c["edit_in"], query=True, value1=True),
            cmds.intFieldGrp(c["edit_out"], query=True, value1=True)))
        return scroll


def show():
    """Open the Oz Muscle Builder window."""
    MuscleBuilderWindow().show()
