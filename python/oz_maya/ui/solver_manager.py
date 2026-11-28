"""
solver_manager.py - Solver Manager window: every solver of the scene grouped by namespace (current, enable, start frame,
substeps, cache, bodies, state, solvers read / reading it, links), the actions on them, the dependencies between solvers
(chains A -> B) and their links (A <-> B).

The logic is in tools/solver_manager.py; this file is the display.
"""
import maya.cmds as cmds

from ..tools import solver_manager
from .qt_compat import QtWidgets, QtCore, QtGui, maya_main_window, node_icon

WINDOW_TITLE = "FEM - Solver Manager"
_COLUMNS = ("Solver", "Current", "Enable", "Start", "Substeps", "Cache", "Bodies", "State", "Reads", "Read by", "Links")
_GRAPH_COLUMNS = ("Solver", "Reads (its bones are driven by)", "Link", "Enable", "Weight", "Shared")
_PATH_ROLE = QtCore.Qt.UserRole
_LINK_ROLE = QtCore.Qt.UserRole + 1
_LINK_COLOR = QtGui.QColor(90, 170, 240)
_CHAIN_COLOR = QtGui.QColor(150, 150, 150)

_WINDOW = None


class SolverManager(QtWidgets.QWidget):
    """Table of the solvers and the actions on the selected ones."""

    def __init__(self, parent=None):
        super(SolverManager, self).__init__(parent)
        self.setWindowTitle(WINDOW_TITLE)
        self.setWindowFlags(self.windowFlags() | QtCore.Qt.Window)
        self.resize(980, 420)
        self._alive = True
        self._jobs = []
        self._filling = False
        self._links = []
        self.destroyed.connect(lambda *_: self._on_destroyed())

        root = QtWidgets.QVBoxLayout(self)
        self.tabs = QtWidgets.QTabWidget()
        root.addWidget(self.tabs, 1)

        self.tree = QtWidgets.QTreeWidget()
        self.tree.setHeaderLabels(list(_COLUMNS))
        self.tree.setSelectionMode(QtWidgets.QAbstractItemView.ExtendedSelection)
        self.tree.setRootIsDecorated(True)
        self.tree.itemChanged.connect(self._item_changed)
        self.tree.itemDoubleClicked.connect(lambda item, _c: self._select())
        self.tabs.addTab(self.tree, "Solvers")

        self.graph = QtWidgets.QTreeWidget()
        self.graph.setHeaderLabels(list(_GRAPH_COLUMNS))
        self.graph.setSelectionMode(QtWidgets.QAbstractItemView.ExtendedSelection)
        self.graph.itemChanged.connect(self._graph_item_changed)
        self.graph.itemDoubleClicked.connect(lambda item, _c: self._select_link())
        self.tabs.addTab(self.graph, "Graph")

        buttons = QtWidgets.QHBoxLayout()
        for label, slot, tip in (
                ("Set Current", self._set_current, "Default solver of the fem commands (fem -defaultSolver)"),
                ("Select", self._select, "Select the solver transforms"),
                ("Solo", self._solo, "Only this solver simulates; again: every solver gets its state back"),
                ("Up", lambda: self._move(-1), "Earlier in the order (simOrder)"),
                ("Down", lambda: self._move(1), "Later in the order (simOrder)"),
                ("Link", self._link, "Link the two selected solvers: contacts between their bodies (fem -link)"),
                ("Unlink", self._unlink, "Delete the selected links (Graph tab), or the link of the two selected solvers"),
                ("Select Link", self._select_link, "Select the link nodes (Graph tab selection, or the links of the selected solvers)"),
                ("Merge Selected", self._merge, "Move the rigs of the selected solvers into the first one"),
                ("Clear Downstream", self._clear_downstream, "Clear the cache of the solver and of the solvers that read it"),
                ("Create", self._create, "New solver (fem -solver)"),
                ("Delete", self._delete, "Remove the solver and its rig"),
                ("Refresh", self.refresh, "Read the scene again")):
            button = QtWidgets.QPushButton(label)
            button.setToolTip(tip)
            button.clicked.connect(slot)
            buttons.addWidget(button)
        root.addLayout(buttons)
        self.status = QtWidgets.QLabel()
        root.addWidget(self.status)
        self.refresh()
        self._watch()

    # -- display
    def refresh(self):
        selected = set(self._selected_paths())
        infos = solver_manager.solvers()
        self._filling = True
        self.tree.clear()
        groups = {}
        for info in infos:
            group = groups.get(info.namespace)
            if group is None:
                group = QtWidgets.QTreeWidgetItem([info.namespace or "(root)"])
                group.setFlags(QtCore.Qt.ItemIsEnabled)
                font = group.font(0)
                font.setBold(True)
                group.setFont(0, font)
                self.tree.addTopLevelItem(group)
                groups[info.namespace] = group
            short = lambda paths: ", ".join(p.split("|")[-1] for p in paths)
            item = QtWidgets.QTreeWidgetItem([info.name, "", "", str(info.start_frame), str(info.substeps),
                                              info.cache or "-", info.bodies_text, info.state,
                                              short(info.upstream), short(info.downstream),
                                              ", ".join(l.split("|")[-1] for l in info.links)])
            item.setData(0, _PATH_ROLE, info.path)
            item.setIcon(0, node_icon("tSolverTransform"))
            item.setFlags(item.flags() | QtCore.Qt.ItemIsUserCheckable)
            item.setCheckState(1, QtCore.Qt.Checked if info.current else QtCore.Qt.Unchecked)
            item.setCheckState(2, QtCore.Qt.Checked if info.enable else QtCore.Qt.Unchecked)
            if info.state != "on":
                item.setForeground(7, QtGui.QBrush(QtGui.QColor(230, 150, 60)))
            if info.cache_stale:
                item.setToolTip(5, "Frames played back with other bone poses than at their record: {}".format(
                    ", ".join(str(f) for f in info.cache_stale[:20])))
            group.addChild(item)
            if info.path in selected:
                item.setSelected(True)
        self.tree.expandAll()
        for c in range(len(_COLUMNS)):
            self.tree.resizeColumnToContents(c)
        self._filling = False

        self._fill_graph()
        self.status.setText("{} solver(s), {} link(s){}".format(len(infos), len(self._links),
                                                                 ", solo active" if solver_manager.is_solo() else ""))

    def _fill_graph(self):
        """One row per solver (the solvers it reads); under it one row per chain edge (A -> B, grey) and per link edge
        (A <-> B, blue italic: link name, enable, contact weight, shares)."""
        self._links = solver_manager.links()
        self._filling = True
        self.graph.clear()
        for info, ups in solver_manager.graph():
            node = QtWidgets.QTreeWidgetItem([info.name, ", ".join(u.split("|")[-1] for u in ups) or "-"])
            node.setIcon(0, node_icon("tSolverTransform"))
            node.setData(0, _PATH_ROLE, info.path)
            self.graph.addTopLevelItem(node)
            for up in ups:
                edge = QtWidgets.QTreeWidgetItem(["{} \u2192 {}".format(up.split("|")[-1], info.name), "chain"])
                edge.setForeground(0, QtGui.QBrush(_CHAIN_COLOR))
                edge.setForeground(1, QtGui.QBrush(_CHAIN_COLOR))
                node.addChild(edge)
            for link in self._links:
                other = link.other(info.path)
                if not other:
                    continue
                edge = QtWidgets.QTreeWidgetItem(["{} \u2194 {}".format(info.name, other.split("|")[-1]), "link", link.name, "",
                                                  "{:.2f}{}".format(link.weight, " (keyed)" if link.animated else ""),
                                                  link.syncs_text])
                edge.setData(0, _LINK_ROLE, link.node)
                edge.setFlags(edge.flags() | QtCore.Qt.ItemIsUserCheckable)
                edge.setCheckState(3, QtCore.Qt.Checked if link.enable else QtCore.Qt.Unchecked)
                font = edge.font(0)
                font.setItalic(True)
                for c in range(len(_GRAPH_COLUMNS)):
                    edge.setForeground(c, QtGui.QBrush(_LINK_COLOR))
                    edge.setFont(c, font)
                node.addChild(edge)
        self.graph.expandAll()
        for c in range(len(_GRAPH_COLUMNS)):
            self.graph.resizeColumnToContents(c)
        self._filling = False

    def _selected_links(self):
        """Link nodes of the selected rows of the Graph tab (a link shows under both its solvers), no duplicate."""
        found = []
        for item in self.graph.selectedItems():
            node = item.data(0, _LINK_ROLE)
            if node and node not in found:
                found.append(node)
        return found

    def _selected_paths(self):
        return [i.data(0, _PATH_ROLE) for i in self.tree.selectedItems() if i.data(0, _PATH_ROLE)]

    def _need_selection(self, at_least=1):
        paths = self._selected_paths()
        if len(paths) < at_least:
            cmds.warning("[Solver Manager] select {} solver(s) in the list".format(at_least))
            return None
        return paths

    def _graph_item_changed(self, item, column):
        node = item.data(0, _LINK_ROLE)
        if self._filling or not node or column != 3:
            return
        solver_manager.set_link_enable(node, item.checkState(3) == QtCore.Qt.Checked)
        self.refresh()

    # -- edits in the table
    def _item_changed(self, item, column):
        path = item.data(0, _PATH_ROLE)
        if self._filling or not path:
            return
        if column == 1 and item.checkState(1) == QtCore.Qt.Checked:
            solver_manager.set_current(path)
        elif column == 2:
            cmds.setAttr(path + ".enable", item.checkState(2) == QtCore.Qt.Checked)
        self.refresh()

    # -- actions
    def _set_current(self):
        paths = self._need_selection()
        if paths:
            solver_manager.set_current(paths[0])
            self.refresh()

    def _select(self):
        paths = self._need_selection()
        if paths:
            solver_manager.select(paths)

    def _solo(self):
        paths = self._selected_paths()
        if not paths and not solver_manager.is_solo():
            cmds.warning("[Solver Manager] select the solver to solo")
            return
        solver_manager.toggle_solo(paths[0] if paths else None)
        self.refresh()

    def _move(self, step):
        paths = self._need_selection()
        if paths:
            solver_manager.move(paths[0], step)
            self.refresh()

    def _merge(self):
        paths = self._need_selection(2)
        if not paths:
            return
        names = ", ".join(p.split("|")[-1] for p in paths[1:])
        answer = QtWidgets.QMessageBox.question(self, WINDOW_TITLE, "Move the rigs of {} into {}? Their solvers are removed "
                                                "(their settings are not kept).".format(names, paths[0].split("|")[-1]))
        if answer == QtWidgets.QMessageBox.Yes:
            solver_manager.merge(paths)
            self.refresh()

    def _link(self):
        paths = self._need_selection(2)
        if not paths:
            return
        if len(paths) > 2:
            cmds.warning("[Solver Manager] a link joins two solvers: select two")
            return
        try:
            solver_manager.create_link(paths[0], paths[1])
        except RuntimeError as exc:
            cmds.warning("[Solver Manager] link refused: {}".format(str(exc).strip()))
        self.refresh()

    def _unlink(self):
        nodes = self._selected_links()
        if not nodes:
            paths = self._selected_paths()
            nodes = [l.node for l in solver_manager.links() if len(paths) == 2 and set(paths) == set((l.solver_a, l.solver_b))]
        if not nodes:
            cmds.warning("[Solver Manager] select a link row in the Graph tab, or the two linked solvers in the list")
            return
        for node in nodes:
            solver_manager.delete_link(node)
        self.refresh()

    def _select_link(self):
        nodes = self._selected_links()
        if not nodes:
            nodes = [l for path in self._selected_paths() for l in solver_manager.SolverInfo(path).links]
        if not nodes:
            cmds.warning("[Solver Manager] select a link row in the Graph tab, or a linked solver")
            return
        solver_manager.select_links(nodes)

    def _clear_downstream(self):
        paths = self._need_selection()
        if paths:
            solver_manager.clear_downstream(paths[0])
            self.refresh()

    def _create(self):
        solver_manager.create()
        self.refresh()

    def _delete(self):
        paths = self._need_selection()
        if not paths:
            return
        answer = QtWidgets.QMessageBox.question(self, WINDOW_TITLE, "Remove {} and its rig?".format(
            ", ".join(p.split("|")[-1] for p in paths)))
        if answer == QtWidgets.QMessageBox.Yes:
            for path in paths:
                solver_manager.delete(path)
            self.refresh()

    # -- scriptJobs (killed with the window)
    def _watch(self):
        self._kill_jobs()
        if not self._alive or cmds.about(batch=True):
            return
        for event in ("Undo", "Redo", "SceneOpened", "NewSceneOpened"):
            self._jobs.append(cmds.scriptJob(event=[event, self._job_refresh]))

    def _job_refresh(self):
        if self._alive:
            self.refresh()

    def _kill_jobs(self):
        for job in self._jobs:
            if cmds.scriptJob(exists=job):
                cmds.scriptJob(kill=job, force=True)
        self._jobs = []

    def closeEvent(self, ev):
        self._kill_jobs()
        super(SolverManager, self).closeEvent(ev)

    def _on_destroyed(self):
        self._alive = False
        self._kill_jobs()


def show():
    """Open the Solver Manager (one window)."""
    global _WINDOW
    if _WINDOW is None or not _is_valid(_WINDOW):
        _WINDOW = SolverManager(maya_main_window())
    else:
        _WINDOW._watch()        # closeEvent killed the scriptJobs of the window
        _WINDOW.refresh()
    _WINDOW.show()
    _WINDOW.raise_()
    return _WINDOW


def _is_valid(widget):
    try:
        widget.objectName()
    except RuntimeError:
        return False
    return True
