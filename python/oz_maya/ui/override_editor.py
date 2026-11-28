"""
override_editor.py - Override Editor window: pick / create a tAttributeOverride, add or remove the attributes it overrides,
edit their values and its weight, see which sets cite it and which bodies it reaches.

The logic is in tools/override_tools.py (fem -overrideAttr / -overrideAttrRemove, femSetQuery); this file is the display.
"""
import maya.cmds as cmds

from ..tools import override_tools
from ..tools import rule_tools
from .qt_compat import QtWidgets, QtCore, maya_main_window, node_icon

WINDOW_TITLE = "FEM - Override Editor"
_WEIGHT_STEPS = 1000

_WINDOW = None


class OverrideEditor(QtWidgets.QWidget):
    """Editor of one tAttributeOverride at a time."""

    def __init__(self, parent=None):
        super(OverrideEditor, self).__init__(parent)
        self.setWindowTitle(WINDOW_TITLE)
        self.setWindowFlags(self.windowFlags() | QtCore.Qt.Window)
        self.resize(720, 520)
        self.node = None
        self.rows = override_tools.attribute_table()
        self._refreshing = False
        self._alive = True
        self._drag_chunk = False   # an undo chunk is open for the slider drag
        self._jobs = []
        self._value_boxes = {}
        self.destroyed.connect(lambda *_: self._on_destroyed())

        root = QtWidgets.QVBoxLayout(self)
        top = QtWidgets.QHBoxLayout()
        top.addWidget(QtWidgets.QLabel("Override"))
        self.combo = QtWidgets.QComboBox()
        self.combo.currentIndexChanged.connect(self._combo_changed)
        top.addWidget(self.combo, 1)
        self.new_button = QtWidgets.QPushButton("New")
        self.new_button.clicked.connect(self._create)
        top.addWidget(self.new_button)
        self.select_button = QtWidgets.QPushButton("Select")
        self.select_button.clicked.connect(self._select_node)
        top.addWidget(self.select_button)
        root.addLayout(top)

        weight = QtWidgets.QHBoxLayout()
        weight.addWidget(QtWidgets.QLabel("Weight"))
        self.slider = QtWidgets.QSlider(QtCore.Qt.Horizontal)
        self.slider.setRange(0, _WEIGHT_STEPS)
        self.slider.valueChanged.connect(self._slider_changed)
        self.slider.sliderPressed.connect(self._slider_pressed)
        self.slider.sliderReleased.connect(self._slider_released)
        weight.addWidget(self.slider, 1)
        self.weight_box = QtWidgets.QDoubleSpinBox()
        self.weight_box.setRange(0.0, 1.0)
        self.weight_box.setDecimals(3)
        self.weight_box.setSingleStep(0.05)
        self.weight_box.setKeyboardTracking(False)
        self.weight_box.valueChanged.connect(self._weight_box_changed)
        weight.addWidget(self.weight_box)
        self.key_button = QtWidgets.QPushButton("Key")
        self.key_button.setToolTip("Set a key on the weight at the current time")
        self.key_button.clicked.connect(self._key_weight)
        weight.addWidget(self.key_button)
        root.addLayout(weight)

        drive = QtWidgets.QHBoxLayout()
        self.drive_box = QtWidgets.QCheckBox("Drive from controller")
        self.drive_box.setToolTip("Animate the weight on the override controller (fem -overrideConnect): keys move onto its "
                                  "element; unchecked keeps the element, its alias and keys (fem -overrideDisconnect)")
        self.drive_box.toggled.connect(self._drive_toggled)
        drive.addWidget(self.drive_box)
        self.alias_label = QtWidgets.QLabel("")
        drive.addWidget(self.alias_label, 1)
        self.controller_button = QtWidgets.QPushButton("Select controller")
        self.controller_button.setToolTip("Select the override controller of the solver (FEM Tools > Select Override Controller)")
        self.controller_button.clicked.connect(self._select_controller)
        drive.addWidget(self.controller_button)
        root.addLayout(drive)

        split = QtWidgets.QSplitter(QtCore.Qt.Horizontal)
        left = QtWidgets.QWidget()
        left_l = QtWidgets.QVBoxLayout(left)
        left_l.setContentsMargins(0, 0, 0, 0)
        left_l.addWidget(QtWidgets.QLabel("Overridable attributes (double-click to add)"))
        self.tree = QtWidgets.QTreeWidget()
        self.tree.setHeaderLabels(["Attribute", "Default"])
        self.tree.itemDoubleClicked.connect(self._tree_double_clicked)
        left_l.addWidget(self.tree, 1)
        split.addWidget(left)

        right = QtWidgets.QWidget()
        right_l = QtWidgets.QVBoxLayout(right)
        right_l.setContentsMargins(0, 0, 0, 0)
        right_l.addWidget(QtWidgets.QLabel("Entries"))
        self.table = QtWidgets.QTableWidget(0, 3)
        self.table.setHorizontalHeaderLabels(["Attribute", "Value", ""])
        self.table.horizontalHeader().setStretchLastSection(False)
        self.table.horizontalHeader().setSectionResizeMode(0, QtWidgets.QHeaderView.Stretch)
        self.table.verticalHeader().setVisible(False)
        right_l.addWidget(self.table, 1)
        right_l.addWidget(QtWidgets.QLabel("Cited by the sets"))
        self.sets_list = QtWidgets.QListWidget()
        self.sets_list.setMaximumHeight(80)
        right_l.addWidget(self.sets_list)
        right_l.addWidget(QtWidgets.QLabel("Reaches the bodies"))
        self.bodies_list = QtWidgets.QListWidget()
        self.bodies_list.setMaximumHeight(110)
        right_l.addWidget(self.bodies_list)
        split.addWidget(right)
        split.setStretchFactor(1, 1)
        root.addWidget(split, 1)

        self._fill_tree()
        self.reload_nodes()
        self._watch()

    # -- node list
    def reload_nodes(self, select=None):
        self._refreshing = True
        try:
            nodes = override_tools.all_overrides()
            current = select or self.node
            self.combo.clear()
            self.combo.addItems(nodes)
            if current in nodes:
                self.combo.setCurrentIndex(nodes.index(current))
        finally:
            self._refreshing = False
        self.set_node(self.combo.currentText() or None)

    def set_node(self, node):
        """Edit another override (None: none in the scene)."""
        self.node = node if node and cmds.objExists(node) else None
        if self.node and self.combo.currentText() != self.node:
            self._refreshing = True
            idx = self.combo.findText(self.node)
            if idx < 0:
                self.combo.addItem(self.node)
                idx = self.combo.findText(self.node)
            self.combo.setCurrentIndex(idx)
            self._refreshing = False
        self._watch()
        self.refresh()

    def _combo_changed(self, _index):
        if not self._refreshing:
            self.set_node(self.combo.currentText() or None)

    # -- display
    def _fill_tree(self):
        self.tree.clear()
        for node_type, rows in override_tools.group_table(self.rows).items():
            top = QtWidgets.QTreeWidgetItem([node_type, ""])
            top.setIcon(0, node_icon(node_type))
            self.tree.addTopLevelItem(top)
            for row in rows:
                child = QtWidgets.QTreeWidgetItem([row["attr"], "{:g}".format(row["default"])])
                child.setData(0, QtCore.Qt.UserRole, override_tools.spec_of(row))
                top.addChild(child)
            top.setExpanded(True)

    def refresh(self):
        """Redraw weight, entries, tree marks and the lists from the node."""
        self._refreshing = True
        try:
            enabled = self.node is not None
            for w in (self.key_button, self.tree, self.table, self.select_button, self.drive_box):
                w.setEnabled(enabled)
            driver = override_tools.controller_element(self.node) if enabled else None
            driven = bool(driver and driver["connected"])
            # a driven weight is set on the controller: the slider would only raise an error
            for w in (self.slider, self.weight_box):
                w.setEnabled(enabled and not driven)
            self.drive_box.setChecked(driven)
            self.alias_label.setText(override_tools.controller_label(self.node) if enabled else "")
            self.table.setRowCount(0)
            self._value_boxes = {}
            self.sets_list.clear()
            self.bodies_list.clear()
            present = []
            if enabled:
                weight = cmds.getAttr(self.node + ".weight")
                self.weight_box.setValue(weight)
                self.slider.setValue(int(round(weight * _WEIGHT_STEPS)))
                for row, value in override_tools.entries_of(self.node, self.rows):
                    self._add_entry_row(row, value)
                    present.append(override_tools.spec_of(row))
                query = override_tools.query_of(self.node)
                for name in override_tools.citing_sets(self.node, query):
                    self.sets_list.addItem(QtWidgets.QListWidgetItem(node_icon("tSet"), name))
                for name in override_tools.reached_bodies(self.node, query):
                    self.bodies_list.addItem(QtWidgets.QListWidgetItem(node_icon(rule_tools.body_node_type(query, name)), name))
            self._mark_tree(present)
        finally:
            self._refreshing = False

    def _mark_tree(self, present):
        for i in range(self.tree.topLevelItemCount()):
            top = self.tree.topLevelItem(i)
            for j in range(top.childCount()):
                child = top.child(j)
                spec = child.data(0, QtCore.Qt.UserRole)
                font = child.font(0)
                font.setBold(spec in present)
                child.setFont(0, font)
                child.setDisabled(spec in present)

    def _add_entry_row(self, row, value):
        r = self.table.rowCount()
        self.table.insertRow(r)
        spec = override_tools.spec_of(row)
        self.table.setItem(r, 0, QtWidgets.QTableWidgetItem(node_icon(row["nodeType"]), spec))
        box = QtWidgets.QDoubleSpinBox()
        lo = row["min"] if row["min"] >= 0 else -1.0e6
        hi = row["max"] if row["hard"] else 1.0e6
        box.setRange(lo, hi)
        box.setDecimals(4)
        box.setSingleStep(0.05)
        box.setKeyboardTracking(False)
        box.setValue(value)
        box.valueChanged.connect(lambda v, rw=row: self._value_changed(rw, v))
        self.table.setCellWidget(r, 1, box)
        self._value_boxes[spec] = box
        remove = QtWidgets.QPushButton("Remove")
        remove.clicked.connect(lambda _=False, s=spec: self.remove_entry(s))
        self.table.setCellWidget(r, 2, remove)

    # -- edits
    def _create(self):
        solvers = cmds.ls(selection=True, type="tSolverTransform") or cmds.ls(type="tSolverTransform") or []
        node = override_tools.create_override(solvers[0] if len(solvers) == 1 else None)
        if node:
            self.reload_nodes(select=node)

    def _drive_toggled(self, on):
        if self._refreshing or not self.node:
            return
        if on:
            override_tools.connect_controller(self.node)
        else:
            override_tools.disconnect_controller(self.node)
        self.refresh()

    def _select_controller(self):
        override_tools.select_controller(self.node)

    def _select_node(self):
        if self.node:
            cmds.select(self.node, replace=True)

    def add_entry(self, spec):
        """Add an entry (default value of the attribute)."""
        if self.node and override_tools.add_entry(self.node, spec):
            self.refresh()

    def remove_entry(self, spec):
        if self.node and override_tools.remove_entry(self.node, spec):
            self.refresh()

    def _tree_double_clicked(self, item, _column):
        spec = item.data(0, QtCore.Qt.UserRole)
        if spec and not item.isDisabled():
            self.add_entry(spec)

    def _value_changed(self, row, value):
        if self._refreshing or not self.node:
            return
        cmds.undoInfo(openChunk=True, chunkName="femOverrideValue")
        try:
            override_tools.set_entry_value(self.node, row, value)
        finally:
            cmds.undoInfo(closeChunk=True)

    def set_weight(self, weight):
        if not self.node:
            return
        cmds.setAttr(self.node + ".weight", weight)

    def _slider_pressed(self):
        """One undo step for the whole drag: the chunk is open from the press to the release."""
        self._close_drag_chunk()
        cmds.undoInfo(openChunk=True, chunkName="femOverrideWeight")
        self._drag_chunk = True

    def _slider_released(self):
        self._close_drag_chunk()

    def _close_drag_chunk(self):
        if self._drag_chunk:
            self._drag_chunk = False
            cmds.undoInfo(closeChunk=True)

    def _slider_changed(self, value):
        if self._refreshing:
            return
        if self._drag_chunk and not self.slider.isSliderDown():
            self._close_drag_chunk()   # the release was lost (focus change): the drag is over
        self.set_weight(value / float(_WEIGHT_STEPS))
        self._refreshing = True
        self.weight_box.setValue(value / float(_WEIGHT_STEPS))
        self._refreshing = False

    def _weight_box_changed(self, value):
        if self._refreshing:
            return
        self.set_weight(value)
        self._refreshing = True
        self.slider.setValue(int(round(value * _WEIGHT_STEPS)))
        self._refreshing = False

    def _key_weight(self):
        if self.node:
            override_tools.key_weight(self.node)

    # -- scriptJobs (killed with the window)
    def _watch(self):
        self._kill_jobs()
        if not self._alive or cmds.about(batch=True):
            return
        if self.node:
            self._jobs.append(cmds.scriptJob(attributeChange=[self.node + ".weight", self._job_refresh]))
        for event in ("Undo", "Redo", "SceneOpened", "NewSceneOpened"):
            self._jobs.append(cmds.scriptJob(event=[event, self._job_reload]))

    def _job_refresh(self):
        """The weight changed (drag, keys, channel box): update the weight widgets only, no query and no table rebuild."""
        if self._alive and not self._refreshing and self.node and cmds.objExists(self.node):
            weight = cmds.getAttr(self.node + ".weight")
            self._refreshing = True
            try:
                self.weight_box.setValue(weight)
                self.slider.setValue(int(round(weight * _WEIGHT_STEPS)))
            finally:
                self._refreshing = False

    def _job_reload(self):
        if self._alive:
            self.reload_nodes()

    def _kill_jobs(self):
        for job in self._jobs:
            if cmds.scriptJob(exists=job):
                cmds.scriptJob(kill=job, force=True)
        self._jobs = []

    def closeEvent(self, ev):
        self._close_drag_chunk()
        self._kill_jobs()
        super(OverrideEditor, self).closeEvent(ev)

    def _on_destroyed(self):
        self._alive = False
        if self._drag_chunk:
            self._drag_chunk = False
            cmds.undoInfo(closeChunk=True)
        self._kill_jobs()


def show(node=None):
    """Open the Override Editor (one window), on the given override or the selected one."""
    global _WINDOW
    if node is None:
        selected = cmds.ls(selection=True, type="tAttributeOverride") or []
        node = selected[0] if selected else None
    if _WINDOW is None or not _is_valid(_WINDOW):
        _WINDOW = OverrideEditor(maya_main_window())
    _WINDOW.reload_nodes(select=node)
    _WINDOW.show()
    _WINDOW.raise_()
    return _WINDOW


def _is_valid(widget):
    try:
        widget.objectName()
    except RuntimeError:
        return False
    return True
