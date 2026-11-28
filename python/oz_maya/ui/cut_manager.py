"""
cut_manager.py - Cut Manager window: the cuts of a tissue or a fat (create, rebuild from edges, seam, delete, cut planes)
and the tet settings of the regions they split it into.

The logic is in tools/cut_tools.py (fem -cut / -cutIndex / -cutRegions / -cutPlane*); this file is the display.
"""
import maya.cmds as cmds

from ..tools import cut_tools
from ..tools import fem_actions
from ..tools import paint_mask
from .qt_compat import QtWidgets, QtCore, maya_main_window, maya_icon, node_icon

WINDOW_TITLE = "FEM - Cut Manager"
_ICON_SIZE = 20
# seamMode -> icon of the seam combo (Off, Fixed, Sliding)
_SEAM_ICONS = ("fatSeamOff.png", "fatSeamFixed.png", "fatSeamSliding.png")

_WINDOW = None


def _button(label, tip, slot, layout, icon=""):
    button = QtWidgets.QPushButton(label)
    button.setToolTip(tip)
    if icon:
        # package icons (XBMLANGPATH) or Maya resources; an unknown name gives no icon
        button.setIcon(maya_icon(icon))
        button.setIconSize(QtCore.QSize(_ICON_SIZE, _ICON_SIZE))
    button.clicked.connect(lambda *_: slot())
    layout.addWidget(button)
    return button


def _spin(value, decimals=3, maximum=1e6, integer=False):
    box = QtWidgets.QSpinBox() if integer else QtWidgets.QDoubleSpinBox()
    if integer:
        box.setRange(0, int(maximum))
        box.setValue(int(value))
    else:
        box.setDecimals(decimals)
        box.setRange(0.0, maximum)
        box.setValue(float(value))
    box.setKeyboardTracking(False)
    return box


class CutManager(QtWidgets.QWidget):
    """Cuts and regions of one cut body (tTets of a tissue, or tFat) at a time."""

    def __init__(self, parent=None):
        super(CutManager, self).__init__(parent)
        self.setWindowTitle(WINDOW_TITLE)
        self.setWindowFlags(self.windowFlags() | QtCore.Qt.Window)
        self.resize(820, 700)
        self.setWindowIcon(maya_icon("fatCutMenu.png"))
        self.body = None
        self._refreshing = False
        self._alive = True
        self._jobs = []
        self.destroyed.connect(lambda *_: self._on_destroyed())

        root = QtWidgets.QVBoxLayout(self)

        # body
        top = QtWidgets.QHBoxLayout()
        top.addWidget(QtWidgets.QLabel("Body"))
        self.combo = QtWidgets.QComboBox()
        self.combo.currentIndexChanged.connect(self._combo_changed)
        top.addWidget(self.combo, 1)
        _button("From Selection", "Body of the selected mesh, edges, tTets or tFat", self._from_selection, top, "aselect.png")
        _button("Select", "Select the body mesh", self._select_mesh, top, "out_mesh.png")
        _button("Refresh", "Read the scene again", self.reload_bodies, top, "refresh.png")
        root.addLayout(top)

        # tools
        tools_box = QtWidgets.QGroupBox("Tools")
        tools = QtWidgets.QHBoxLayout(tools_box)
        _button("Cut", "Cut the body of the selected edges (fem -cut). Tissue: closed edge loops, one tet mesh per piece. "
                "Fat: outer edges (+ the inner edges facing them)", lambda: self._run(cut_tools.new_cut), tools, "fatCut.png")
        self.partial_button = _button("Cut Partial", "Fat only: fold along the selected outer edges over half the "
                                      "thickness", lambda: self._run(lambda: cut_tools.new_cut(0.5)), tools, "fatCutPartial.png")
        _button("Add Plane", "Add a cut plane to the body: place it across, then Update Planes",
                lambda: self._run(lambda: cut_tools.add_cut_plane(self.body), need_body=True), tools, "tCutPlane.png")
        _button("Update Planes", "Cut the body where its planes cross it (the selected planes, else every plane of the "
                "body)", self._update_planes, tools, "out_tCutPlane.png")
        _button("Delete Plane", "Delete the selected cut planes (their cuts stay)",
                lambda: self._run(fem_actions.delete_cut_plane), tools, "fatCutDelete.png")
        root.addWidget(tools_box)

        splitter = QtWidgets.QSplitter(QtCore.Qt.Vertical)
        root.addWidget(splitter, 1)

        # cuts
        cuts_box = QtWidgets.QGroupBox("Cuts")
        cuts = QtWidgets.QVBoxLayout(cuts_box)
        self.cut_table = QtWidgets.QTableWidget(0, 6)
        self.cut_table.setHorizontalHeaderLabels(["Cut", "Edges", "Enable", "Seam", "Seam Weight", "Plane"])
        self.cut_table.setSelectionBehavior(QtWidgets.QAbstractItemView.SelectRows)
        self.cut_table.setEditTriggers(QtWidgets.QAbstractItemView.NoEditTriggers)
        self.cut_table.verticalHeader().setVisible(False)
        self.cut_table.horizontalHeader().setStretchLastSection(True)
        self.cut_table.cellDoubleClicked.connect(lambda *_: self._select_cut_edges())
        cuts.addWidget(self.cut_table, 1)
        row = QtWidgets.QHBoxLayout()
        _button("Select Edges", "Select the edges of the chosen cuts (double click a row too): edit the selection, then "
                "Rebuild From Selection", self._select_cut_edges, row, "fatCutSelect.png")
        _button("Rebuild From Selection", "The selected edges replace those of the chosen cut (fem -cut -cutIndex): its "
                "seam and settings stay", self._rebuild_cut, row, "fatCut.png")
        _button("Delete", "Delete the chosen cuts (their planes stay)", self._delete_cuts, row, "fatCutDelete.png")
        row.addStretch(1)
        cuts.addLayout(row)
        seam = QtWidgets.QHBoxLayout()
        seam.addWidget(QtWidgets.QLabel("Seam stiffness"))
        self.seam_stiffness = _spin(1.0, 3, 1e3)
        self.seam_stiffness.valueChanged.connect(lambda v: self._set_body_attr("seamStiffness", v))
        seam.addWidget(self.seam_stiffness)
        self.seam_exp = QtWidgets.QComboBox()
        self.seam_exp.addItems(["x 10^{}".format(i) for i in range(13)])
        self.seam_exp.currentIndexChanged.connect(lambda i: self._set_body_attr("seamStiffnessExp", i))
        seam.addWidget(self.seam_exp)
        seam.addWidget(QtWidgets.QLabel("Damping"))
        self.seam_damping = _spin(0.01, 4, 1e3)
        self.seam_damping.valueChanged.connect(lambda v: self._set_body_attr("seamDamping", v))
        seam.addWidget(self.seam_damping)
        self.cut_collisions = QtWidgets.QCheckBox("Lip collisions")
        self.cut_collisions.setToolTip("The lips of the cuts collide with each other (cutCollisions)")
        self.cut_collisions.toggled.connect(lambda on: self._set_body_attr("cutCollisions", on))
        seam.addWidget(self.cut_collisions)
        seam.addStretch(1)
        cuts.addLayout(seam)
        splitter.addWidget(cuts_box)

        # regions
        regions_box = QtWidgets.QGroupBox("Regions (tets of each piece)")
        regions = QtWidgets.QVBoxLayout(regions_box)
        self.tets_label = QtWidgets.QLabel("")
        regions.addWidget(self.tets_label)
        headers = ["Region", "Faces", "Own Settings"] + [label for _, _, label in cut_tools.REGION_ATTRS]
        self.region_table = QtWidgets.QTableWidget(0, len(headers))
        self.region_table.setHorizontalHeaderLabels(headers)
        self.region_table.setSelectionBehavior(QtWidgets.QAbstractItemView.SelectRows)
        self.region_table.setEditTriggers(QtWidgets.QAbstractItemView.NoEditTriggers)
        self.region_table.verticalHeader().setVisible(False)
        self.region_table.cellDoubleClicked.connect(lambda *_: self._select_regions())
        regions.addWidget(self.region_table, 1)
        row = QtWidgets.QHBoxLayout()
        _button("Select Faces", "Select the faces of the chosen regions (double click a row too)", self._select_regions, row,
                "fatRegions.png")
        _button("Region Of Selection", "Choose in the table the regions of the selected faces / vertices / edges",
                self._regions_of_selection, row, "aselect.png")
        _button("Own Settings For All", "Every region gets its own tet settings, copied from the tTets (fem -cutRegions)",
                self._create_region_settings, row, "out_tTets.png")
        _button("Remove Own Settings", "The chosen regions go back to the tTets settings", self._remove_region_settings,
                row, "smallTrash.png")
        _button("Paint Refinement", "Paint the tet refinement weights of the body (tTets)",
                lambda: self._run(lambda: cut_tools.paint_refinement(self.body), need_body=True, refresh=False), row,
                "tTets.png")
        row.addStretch(1)
        regions.addLayout(row)
        mask = QtWidgets.QHBoxLayout()
        self.mask_button = QtWidgets.QPushButton("Mask Paint To Chosen Regions")
        self.mask_button.setCheckable(True)
        self.mask_button.setIcon(maya_icon("fatPaintDepth.png"))
        self.mask_button.setIconSize(QtCore.QSize(_ICON_SIZE, _ICON_SIZE))
        self.mask_button.setToolTip("While on, every Oz paint (materials, fibers, end points, rest shapes, attachments, "
                                    "refinement...) and the shelf floods only change the vertices of the chosen regions")
        self.mask_button.toggled.connect(self._mask_toggled)
        mask.addWidget(self.mask_button)
        self.mask_label = QtWidgets.QLabel("")
        mask.addWidget(self.mask_label, 1)
        regions.addLayout(mask)
        splitter.addWidget(regions_box)

        self._watch()

    # -- body
    def reload_bodies(self, select=None):
        keep = select or self.body
        self._refreshing = True
        self.combo.clear()
        bodies = [b for b in cut_tools.cut_bodies() if cmds.objExists(b)]
        for body in bodies:
            self.combo.addItem(node_icon(cmds.nodeType(body)), cut_tools.body_label(body), body)
        self._refreshing = False
        index = bodies.index(keep) if keep in bodies else (0 if bodies else -1)
        self.combo.setCurrentIndex(index)
        self.set_body(bodies[index] if index >= 0 else None)

    def set_body(self, body):
        if body != self.body:
            self._set_mask(False)
        self.body = body
        self.refresh()

    def _combo_changed(self, index):
        if not self._refreshing:
            self.set_body(self.combo.itemData(index) if index >= 0 else None)

    def _from_selection(self):
        body = cut_tools.selected_body()
        if not body:
            fem_actions._warn("Select a tissue or a fat (mesh, edges, tTets or tFat).")
            return
        self.reload_bodies(select=body)

    def _select_mesh(self):
        mesh = cut_tools.body_mesh(self.body) if self.body else None
        if mesh:
            cmds.select(fem_actions._sim_mesh(mesh), replace=True)

    # -- display
    def refresh(self):
        self._refreshing = True
        try:
            self._fill_cuts()
            self._fill_seam()
            self._fill_regions()
        finally:
            self._refreshing = False

    def _fill_cuts(self):
        table = self.cut_table
        table.setRowCount(0)
        valid = bool(self.body and cmds.objExists(self.body))
        self.partial_button.setEnabled(valid and cut_tools.is_fat(self.body))
        if not valid:
            return
        for row, cut in enumerate(cut_tools.cuts(self.body)):
            table.insertRow(row)
            index = cut["index"]
            item = QtWidgets.QTableWidgetItem(maya_icon("tCutPlane.png" if cut["plane"] else "fatCut.png"), str(index))
            item.setData(QtCore.Qt.UserRole, index)
            table.setItem(row, 0, item)
            edges = str(cut["edges"])
            if cut["inner"]:
                edges += " + {} inner".format(cut["inner"])
            if cut["depth"] < 1.0:
                edges += " (depth {:g})".format(cut["depth"])
            table.setItem(row, 1, QtWidgets.QTableWidgetItem(edges))
            enable = QtWidgets.QCheckBox()
            enable.setChecked(cut["enable"])
            enable.toggled.connect(lambda on, i=index: self._set_cut_attr(i, "cutEnable", on))
            table.setCellWidget(row, 2, enable)
            seam = QtWidgets.QComboBox()
            for m, label in enumerate(cut_tools.SEAM_LABELS):
                seam.addItem(maya_icon(_SEAM_ICONS[m]), label)
            if cut["seam"] >= len(cut_tools.SEAM_LABELS):
                seam.addItem(maya_icon(_SEAM_ICONS[2]), "Sliding")   # hidden mode set by command: shown, not offered
            seam.setCurrentIndex(cut["seam"])
            seam.currentIndexChanged.connect(lambda m, i=index: self._set_cut_attr(i, "seamMode", m))
            table.setCellWidget(row, 3, seam)
            weight = _spin(cut["weight"], 3, 1e3)
            weight.valueChanged.connect(lambda v, i=index: self._set_cut_attr(i, "seamWeight", v))
            table.setCellWidget(row, 4, weight)
            table.setItem(row, 5, QtWidgets.QTableWidgetItem(cut["plane"]))
        table.resizeColumnsToContents()

    def _fill_seam(self):
        valid = bool(self.body and cmds.objExists(self.body))
        for widget in (self.seam_stiffness, self.seam_exp, self.seam_damping, self.cut_collisions):
            widget.setEnabled(valid)
        if not valid:
            return
        self.seam_stiffness.setValue(cmds.getAttr(self.body + ".seamStiffness"))
        self.seam_exp.setCurrentIndex(cmds.getAttr(self.body + ".seamStiffnessExp"))
        self.seam_damping.setValue(cmds.getAttr(self.body + ".seamDamping"))
        self.cut_collisions.setChecked(bool(cmds.getAttr(self.body + ".cutCollisions")))

    def _fill_regions(self):
        table = self.region_table
        table.setRowCount(0)
        self.tets_label.setText("")
        if not self.body or not cmds.objExists(self.body):
            return
        tets = cut_tools.region_tets(self.body)
        faces = cut_tools.region_faces(self.body)
        if not faces:
            self.tets_label.setText("Not split into regions: a through cut must close on itself"
                                    + (" or run from border to border." if cut_tools.is_fat(self.body) else "."))
            return
        settings = cut_tools.region_settings(tets)
        defaults = cut_tools.node_tet_settings(tets)
        self.tets_label.setText("{} regions, tets of {}: regions without their own settings use the tTets settings "
                                "(tet size {:g})".format(len(faces), tets, defaults.get("tetSize", 0.0)))
        for r, region in enumerate(faces):
            table.insertRow(r)
            item = QtWidgets.QTableWidgetItem(maya_icon("fatRegions.png"), str(r))
            item.setData(QtCore.Qt.UserRole, r)
            table.setItem(r, 0, item)
            table.setItem(r, 1, QtWidgets.QTableWidgetItem(str(len(region))))
            own = settings.get(r)
            enable = QtWidgets.QCheckBox()
            enable.setChecked(bool(own and own["enable"]))
            enable.toggled.connect(lambda on, rr=r: self._region_enable(rr, on))
            table.setCellWidget(r, 2, enable)
            for c, (attr, node_attr, _) in enumerate(cut_tools.REGION_ATTRS):
                value = own[attr] if own else defaults.get(node_attr, 0)
                box = _spin(value, 3, 1e6, integer=attr == "regionMaxResolution")
                box.setEnabled(bool(own and own["enable"]))
                box.valueChanged.connect(lambda v, rr=r, a=attr: self._set_region_attr(rr, a, v))
                table.setCellWidget(r, 3 + c, box)
        table.resizeColumnsToContents()

    # -- cuts
    def _chosen(self, table):
        rows = sorted(set(i.row() for i in table.selectedIndexes()))
        return [table.item(r, 0).data(QtCore.Qt.UserRole) for r in rows if table.item(r, 0)]

    def _set_cut_attr(self, index, attr, value):
        if not self._refreshing and self.body:
            cut_tools.set_cut_attr(self.body, index, attr, value)

    def _set_body_attr(self, attr, value):
        if not self._refreshing and self.body:
            cmds.setAttr("{}.{}".format(self.body, attr), value)

    def _select_cut_edges(self):
        chosen = self._chosen(self.cut_table)
        if not self.body or not chosen:
            fem_actions._warn("Choose one or more cuts in the table.")
            return
        cut_tools.select_cuts(self.body, chosen)

    def _rebuild_cut(self):
        chosen = self._chosen(self.cut_table)
        if not self.body or len(chosen) != 1:
            fem_actions._warn("Choose the one cut to rebuild in the table.")
            return
        cut_tools.rebuild_cut(self.body, chosen[0])
        self.refresh()

    def _delete_cuts(self):
        chosen = self._chosen(self.cut_table)
        if not self.body or not chosen:
            fem_actions._warn("Choose the cuts to delete in the table.")
            return
        cut_tools.delete_cuts(self.body, chosen)
        self.refresh()

    def _update_planes(self):
        planes = fem_actions._selected_cut_planes()
        if not planes and self.body:
            planes = cut_tools.body_planes(self.body)
        if not planes:
            fem_actions._warn("No cut plane: Add Plane first.")
            return
        self._run(lambda: fem_actions.update_cut_planes(planes))

    def _run(self, func, need_body=False, refresh=True):
        if need_body and not self.body:
            fem_actions._warn("Choose a body first.")
            return
        func()
        if refresh:
            # a new cut can make a new body appear in the list (first cut of a tissue)
            body = self.body or cut_tools.selected_body()
            self.reload_bodies(select=body)

    # -- regions
    def _region_tets(self):
        return cut_tools.region_tets(self.body) if self.body else None

    def _region_enable(self, r, on):
        if self._refreshing:
            return
        tets = self._region_tets()
        if not tets:
            return
        if on and r not in cut_tools.region_settings(tets):
            cut_tools.add_region_setting(tets, r)
        else:
            cut_tools.set_region_attr(tets, r, "regionEnable", on)
        self.refresh()

    def _set_region_attr(self, r, attr, value):
        if not self._refreshing and self._region_tets():
            cut_tools.set_region_attr(self._region_tets(), r, attr, value)

    def _select_regions(self):
        chosen = self._chosen(self.region_table)
        if self.body and chosen:
            cut_tools.select_regions(self.body, chosen)

    def _regions_of_selection(self):
        if not self.body:
            return
        regions = cut_tools.regions_of_selection(self.body)
        if not regions:
            fem_actions._warn("Select faces, vertices or edges of the body mesh.")
            return
        self.region_table.clearSelection()
        mode = self.region_table.selectionMode()
        self.region_table.setSelectionMode(QtWidgets.QAbstractItemView.MultiSelection)
        for r in regions:
            self.region_table.selectRow(r)
        self.region_table.setSelectionMode(mode)
        self.tets_label.setText("Selection in region(s) {}".format(", ".join(str(r) for r in regions)))

    # -- paint mask
    def _mask_toggled(self, on):
        if self._refreshing:
            return
        if not on:
            self._set_mask(False)
            return
        chosen = self._chosen(self.region_table)
        mesh, verts = cut_tools.region_paint_vertices(self.body, chosen) if self.body else (None, [])
        if not verts:
            fem_actions._warn("Choose the regions to paint in the table (Region Of Selection helps).")
            self._set_mask(False)
            return
        label = "{} region(s) {}".format(self.body, ", ".join(str(r) for r in chosen))
        paint_mask.enable(mesh, verts, label)
        self.mask_label.setText("Paint limited to {} ({} vertices): open any paint tool".format(label, len(verts)))

    def _set_mask(self, on):
        if not on:
            paint_mask.disable()
            self.mask_label.setText("")
        self._refreshing, was = True, self._refreshing
        self.mask_button.setChecked(on)
        self._refreshing = was

    def _create_region_settings(self):
        if self.body:
            cut_tools.create_region_settings(self.body)
            self.refresh()

    def _remove_region_settings(self):
        tets = self._region_tets()
        chosen = self._chosen(self.region_table)
        if tets and chosen:
            cut_tools.remove_region_settings(tets, [r for r in chosen if r in cut_tools.region_settings(tets)])
            self.refresh()

    # -- scriptJobs (killed with the window)
    def _watch(self):
        self._kill_jobs()
        if not self._alive or cmds.about(batch=True):
            return
        for event in ("Undo", "Redo"):
            self._jobs.append(cmds.scriptJob(event=[event, self._job_refresh]))
        for event in ("SceneOpened", "NewSceneOpened"):
            self._jobs.append(cmds.scriptJob(event=[event, self._job_reload]))

    def _job_refresh(self):
        if self._alive and not self._refreshing:
            if self.body and not cmds.objExists(self.body):
                self.reload_bodies()
            else:
                self.refresh()

    def _job_reload(self):
        if self._alive:
            self._set_mask(False)
            self.body = None
            self.reload_bodies()

    def _kill_jobs(self):
        for job in self._jobs:
            if cmds.scriptJob(exists=job):
                cmds.scriptJob(kill=job, force=True)
        self._jobs = []

    def closeEvent(self, ev):
        self._set_mask(False)
        self._kill_jobs()
        super(CutManager, self).closeEvent(ev)

    def _on_destroyed(self):
        self._alive = False
        paint_mask.disable()
        self._kill_jobs()


def show():
    """Open the Cut Manager (one window), on the body of the selection when there is one."""
    global _WINDOW
    body = cut_tools.selected_body()
    if _WINDOW is None or not _is_valid(_WINDOW):
        _WINDOW = CutManager(maya_main_window())
    else:
        _WINDOW._watch()        # closeEvent killed the scriptJobs of the window
    _WINDOW.reload_bodies(select=body)
    _WINDOW.show()
    _WINDOW.raise_()
    return _WINDOW


def _is_valid(widget):
    try:
        widget.objectName()
    except RuntimeError:
        return False
    return True
