"""
set_rule_editor.py - Rule editor of the tSet Attribute Editor: collisionRule, overrideRule and dampingRule as single-line
fields with a completion popup ('@', '+', '-', Ctrl+Space), token colouring from femSetQuery and "+ Override" / "+ Probe" buttons.

Embedded by scripts/AEtSetTemplate.mel (editorTemplate -callCustom -> ae_new / ae_replace). The logic (candidates, tokens,
writing) is in tools/rule_tools.py; this file is the display only.
"""
import maya.cmds as cmds

from ..tools import fem_actions
from ..tools import override_tools
from ..tools import rule_tools
from .qt_compat import QtWidgets, QtCore, QtGui, Signal, find_maya_widget, node_icon

_COLORS = {
    rule_tools.VALID: "#7fd18b",
    rule_tools.UNRESOLVED: "#f0b040",
    rule_tools.INVALID: "#ff6b6b",
}
_TRIGGERS = {
    "collisionRule": ("@", "+", "-"),
    "overrideRule": ("@",),
    "dampingRule": ("@",),
}
_LABELS = {"collisionRule": "Collision", "overrideRule": "Overrides", "dampingRule": "Damping"}
_RECOLOR_DELAY_MS = 250
_EDITOR_OBJECT_NAME = "ozSetRuleEditor"   # found again by the Replace proc under its Attribute Editor layout


class TokenHighlighter(QtGui.QSyntaxHighlighter):
    """Colours the spans (begin, end, status) of a one-line document."""

    def __init__(self, document):
        super(TokenHighlighter, self).__init__(document)
        self._spans = []

    def set_spans(self, spans):
        self._spans = list(spans)
        self.rehighlight()

    def highlightBlock(self, text):
        for span in self._spans:
            fmt = QtGui.QTextCharFormat()
            fmt.setForeground(QtGui.QColor(_COLORS.get(span["status"], "#cccccc")))
            if span["status"] == rule_tools.INVALID:
                fmt.setFontUnderline(True)
                fmt.setUnderlineStyle(QtGui.QTextCharFormat.WaveUnderline)
                fmt.setUnderlineColor(QtGui.QColor(_COLORS[rule_tools.INVALID]))
            begin, end = span["begin"], min(span["end"], len(text))
            if end > begin:
                self.setFormat(begin, end - begin, fmt)


class CompletionPopup(QtWidgets.QListWidget):
    """List of proposals under the field; never takes the focus (the field keeps the keyboard)."""

    accepted = Signal(str)

    def __init__(self, parent=None):
        super(CompletionPopup, self).__init__(parent)
        self.setWindowFlags(QtCore.Qt.ToolTip | QtCore.Qt.FramelessWindowHint)
        self.setAttribute(QtCore.Qt.WA_ShowWithoutActivating, True)
        self.setFocusPolicy(QtCore.Qt.NoFocus)
        self.setSelectionMode(QtWidgets.QAbstractItemView.SingleSelection)
        self.itemClicked.connect(lambda item: self.accepted.emit(item.text()))

    def set_items(self, items, icon_for=None):
        self.clear()
        for text in items:
            item = QtWidgets.QListWidgetItem(text)
            if icon_for is not None:
                item.setIcon(icon_for(text))
            self.addItem(item)
        if items:
            self.setCurrentRow(0)
            row_h = self.sizeHintForRow(0) or 18
            self.setFixedHeight(min(len(items), 8) * row_h + 4)
            self.setFixedWidth(max(160, self.sizeHintForColumn(0) + 24))

    def items(self):
        return [self.item(i).text() for i in range(self.count())]

    def step_current(self, step):
        if self.count():
            self.setCurrentRow((self.currentRow() + step) % self.count())

    def current(self):
        item = self.currentItem()
        return item.text() if item else None


class RuleTextEdit(QtWidgets.QPlainTextEdit):
    """One-line rule field. Enter or focus-out commits; the popup follows the token under the cursor."""

    committed = Signal()

    def __init__(self, kind, names_provider, icon_provider=None, parent=None):
        super(RuleTextEdit, self).__init__(parent)
        self.kind = kind
        self._names_provider = names_provider
        self._icon_provider = icon_provider
        self._spans = []
        self.setLineWrapMode(QtWidgets.QPlainTextEdit.NoWrap)
        self.setHorizontalScrollBarPolicy(QtCore.Qt.ScrollBarAlwaysOff)
        self.setVerticalScrollBarPolicy(QtCore.Qt.ScrollBarAlwaysOff)
        self.setTabChangesFocus(True)
        self.setFixedHeight(self.fontMetrics().lineSpacing() + 12)
        self.highlighter = TokenHighlighter(self.document())
        self.popup = CompletionPopup(self)
        self.popup.accepted.connect(self.accept_completion)
        self._popup_range = (0, 0)

    # -- text
    def text(self):
        return self.toPlainText()

    def set_text(self, text):
        if self.toPlainText() != text:
            self.setPlainText(text)

    # -- spans / tooltip
    def set_spans(self, spans):
        self._spans = list(spans)
        self.highlighter.set_spans(self._spans)

    def span_at(self, index):
        for span in self._spans:
            if span["begin"] <= index < span["end"]:
                return span
        return None

    def event(self, ev):
        if ev.type() == QtCore.QEvent.ToolTip:
            cursor = self.cursorForPosition(ev.pos())
            span = self.span_at(cursor.position())
            if span and span["message"]:
                QtWidgets.QToolTip.showText(ev.globalPos(), span["message"], self)
            else:
                QtWidgets.QToolTip.hideText()
            return True
        if ev.type() == QtCore.QEvent.KeyPress and ev.key() == QtCore.Qt.Key_Tab and self.popup.isVisible():
            # setTabChangesFocus moves the focus before keyPressEvent sees Tab: take it here to accept the proposal
            self.accept_completion()
            return True
        return super(RuleTextEdit, self).event(ev)

    # -- completion
    def update_completion(self):
        """Fill (and show) the popup for the token at the cursor; hidden when there is no proposal."""
        names = self._names_provider(self.kind)
        text = self.text()
        start, end, proposals = rule_tools.completions(text, self.textCursor().position(), self.kind, names)
        self._popup_range = (start, end)
        if not proposals or (len(proposals) == 1 and text[start:end] == proposals[0]):
            self.popup.clear()
            self.popup.hide()
            return proposals
        self.popup.set_items(proposals, self._icon_provider)
        below = self.mapToGlobal(self.cursorRect().bottomLeft())
        self.popup.move(below)
        self.popup.show()
        return proposals

    def accept_completion(self, proposal=None):
        proposal = proposal or self.popup.current()
        if not proposal:
            return
        start, end = self._popup_range
        text, pos = rule_tools.apply_completion(self.text(), start, end, proposal)
        self.setPlainText(text)
        cursor = self.textCursor()
        cursor.setPosition(pos)
        self.setTextCursor(cursor)
        self.popup.clear()
        self.popup.hide()

    def keyPressEvent(self, ev):
        key = ev.key()
        if self.popup.isVisible():
            if key in (QtCore.Qt.Key_Down, QtCore.Qt.Key_Up):
                self.popup.step_current(1 if key == QtCore.Qt.Key_Down else -1)
                return
            if key in (QtCore.Qt.Key_Return, QtCore.Qt.Key_Enter, QtCore.Qt.Key_Tab):
                self.accept_completion()
                return
            if key == QtCore.Qt.Key_Escape:
                self.popup.hide()
                return
        if key in (QtCore.Qt.Key_Return, QtCore.Qt.Key_Enter):
            self.committed.emit()
            return
        if key == QtCore.Qt.Key_Space and ev.modifiers() & QtCore.Qt.ControlModifier:
            self.update_completion()
            return
        super(RuleTextEdit, self).keyPressEvent(ev)
        typed = ev.text()
        if typed and typed in _TRIGGERS[self.kind]:
            self.update_completion()
        elif self.popup.isVisible() and (typed or key == QtCore.Qt.Key_Backspace):
            self.update_completion()

    def focusOutEvent(self, ev):
        self.popup.hide()
        super(RuleTextEdit, self).focusOutEvent(ev)
        self.committed.emit()


class RuleEditor(QtWidgets.QWidget):
    """The three rule fields of one tSet."""

    def __init__(self, parent=None):
        super(RuleEditor, self).__init__(parent)
        self.setObjectName(_EDITOR_OBJECT_NAME)
        self._uuid = None
        self._name_types = {}
        self.edits = {}
        self.buttons = {}
        self._jobs = []
        self._layout_name = None
        self._query = None   # femSetQuery of the solver of the set, read at the first recolor
        self._writing = False
        self._alive = True
        self._timer = QtCore.QTimer(self)
        self._timer.setSingleShot(True)
        self._timer.timeout.connect(self.recolor)
        self.destroyed.connect(lambda *_: self._on_destroyed())

        layout = QtWidgets.QGridLayout(self)
        layout.setContentsMargins(4, 2, 4, 2)
        for row, kind in enumerate(rule_tools.RULE_ATTRS):
            layout.addWidget(QtWidgets.QLabel(_LABELS[kind]), row, 0)
            edit = RuleTextEdit(kind, self._names_for, self._icon_for, self)
            edit.textChanged.connect(self.schedule_recolor)
            edit.committed.connect(lambda k=kind: self.commit(k))
            self.edits[kind] = edit
            layout.addWidget(edit, row, 1)
            if kind != "collisionRule":
                button = QtWidgets.QPushButton("+ Override" if kind == "overrideRule" else "+ Probe")
                button.setToolTip("Cite an existing node in the rule, or create one")
                button.clicked.connect(lambda _=False, k=kind: self.show_add_menu(k))
                self.buttons[kind] = button
                layout.addWidget(button, row, 2)
        layout.setColumnStretch(1, 1)

    # -- candidates
    def _names_for(self, kind):
        if not self.set_node:
            return []
        self._name_types = rule_tools.candidate_node_types(self.set_node, kind, self._query)
        return list(self._name_types)

    def _icon_for(self, proposal):
        """Icon of the node a completion / menu entry designates (sign and '@' stripped; keywords: none)."""
        name = proposal.lstrip("+-")
        if name in rule_tools.KEYWORDS:
            return QtGui.QIcon()
        return node_icon(self._name_types.get(name.lstrip("@"), ""))

    # -- node
    @property
    def set_node(self):
        """Current name of the edited tSet: kept by UUID, so a rename does not detach the editor."""
        if not self._uuid:
            return None
        names = cmds.ls(self._uuid, long=False) or []
        return names[0] if names else None

    def set_target(self, set_node):
        """Edit the rules of another tSet (Attribute Editor Replace)."""
        uuids = cmds.ls(set_node, uuid=True) if set_node and cmds.objExists(set_node) else []
        self._uuid = uuids[0] if uuids else None
        set_node = self.set_node
        master = bool(set_node and fem_actions._is_master_set(set_node))
        for kind, edit in self.edits.items():
            edit.setEnabled(not master)
            edit.setToolTip("The master set is a read-only container" if master else "")
        for button in self.buttons.values():
            button.setEnabled(not master)
        self.refresh()
        self._watch()

    def refresh(self):
        """Reload the texts from the node (an edit in progress is kept) and recolour."""
        if not self.set_node or not cmds.objExists(self.set_node):
            return
        self._writing = True
        try:
            for kind, edit in self.edits.items():
                if not edit.hasFocus():
                    edit.set_text(rule_tools.read_rule(self.set_node, kind))
        finally:
            self._writing = False
        self.recolor()

    def schedule_recolor(self):
        if not self._writing:
            self._timer.start(_RECOLOR_DELAY_MS)

    def recolor(self):
        """Colour the tokens from one femSetQuery (what the solver understood)."""
        if not self.set_node or not cmds.objExists(self.set_node):
            return
        solver = rule_tools.solver_of_set(self.set_node)
        self._query = rule_tools.query_json(solver) if solver else {}
        for kind, edit in self.edits.items():
            edit.set_spans(rule_tools.classify_tokens(self._query, self.set_node, kind, edit.text()))

    def commit(self, kind):
        if self._writing or not self.set_node or not cmds.objExists(self.set_node):
            return
        if not self.edits[kind].isEnabled():
            return
        if rule_tools.write_rule(self.set_node, kind, self.edits[kind].text()):
            self.recolor()

    # -- + Override / + Probe
    def menu_entries(self, kind):
        """Names of the existing nodes the menu lists."""
        return self._names_for(kind)

    def add_existing(self, kind, name, chunk=True):
        text = rule_tools.add_driver_to_rule(self.set_node, kind, name, chunk)
        self.edits[kind].set_text(text)
        self.recolor()

    def create_and_add(self, kind, name=None):
        """
        Create an override (or a probe from the selected bone vertex, on the solver of the set) and cite it, in one undo
        step. Returns the cited name, None when nothing was created.
        """
        cmds.undoInfo(openChunk=True, chunkName="femCreateAndCite")
        try:
            if kind == "overrideRule":
                cited = rule_tools.create_driver(self.set_node, kind, name)
            else:
                node = override_tools.create_damping_probe(rule_tools.solver_of_set(self.set_node))
                cited = rule_tools.token_name(node, self.set_node) if node else None
            if cited:
                self.add_existing(kind, cited, chunk=False)
        finally:
            cmds.undoInfo(closeChunk=True)
        return cited

    def show_add_menu(self, kind):
        menu = QtWidgets.QMenu(self)
        for name in self.menu_entries(kind):
            action = menu.addAction(self._icon_for(name), name)
            action.triggered.connect(lambda _=False, n=name: self.add_existing(kind, n))
        if not menu.isEmpty():
            menu.addSeparator()
        create = menu.addAction("Create new...")
        create.triggered.connect(lambda _=False: self._prompt_create(kind))
        menu.exec_(self.buttons[kind].mapToGlobal(QtCore.QPoint(0, self.buttons[kind].height())))

    def _prompt_create(self, kind):
        if kind == "overrideRule":
            name, ok = QtWidgets.QInputDialog.getText(self, "New attribute override", "Name:", text="attributeOverride")
            if ok:
                self.create_and_add(kind, name.strip() or None)
        else:
            self.create_and_add(kind)

    # -- scriptJobs (tied to the Attribute Editor layout)
    def attach_layout(self, layout_name):
        self._layout_name = layout_name

    def _watch(self):
        self._kill_jobs()
        if not self._layout_name or not self.set_node or not cmds.layout(self._layout_name, exists=True):
            return
        for kind in rule_tools.RULE_ATTRS:
            self._jobs.append(cmds.scriptJob(attributeChange=["{}.{}".format(self.set_node, kind), self._job_refresh],
                                             parent=self._layout_name))
        for event in ("Undo", "Redo"):
            self._jobs.append(cmds.scriptJob(event=[event, self._job_refresh], parent=self._layout_name))
        # the attributeChange jobs hold the old name of a renamed set: watch again (deferred, not from inside a job)
        self._jobs.append(cmds.scriptJob(event=["NameChanged", self._job_renamed], parent=self._layout_name))
        self._jobs.append(cmds.scriptJob(uiDeleted=[self._layout_name, self._job_cleanup], parent=self._layout_name))

    def _job_refresh(self):
        if self._alive:
            self.refresh()

    def _job_renamed(self):
        if self._alive:
            cmds.evalDeferred(self._rewatch)

    def _rewatch(self):
        if self._alive:
            self._watch()
            self.refresh()

    def _job_cleanup(self):
        self._kill_jobs()
        _AE_EDITORS.pop(self._layout_name, None)

    def _kill_jobs(self):
        for job in self._jobs:
            if cmds.scriptJob(exists=job):
                cmds.scriptJob(kill=job, force=True)
        self._jobs = []

    def _on_destroyed(self):
        self._alive = False
        self._kill_jobs()


# -----------------------------------------------------------------------
# Attribute Editor entry points (AEtSetTemplate.mel)
# -----------------------------------------------------------------------

_AE_EDITORS = {}


def _editors_under(layout_name):
    """Rule editors living under a Maya layout (several only after a module reload: older class instances)."""
    parent = find_maya_widget(layout_name)
    if parent is None:
        return []
    return parent.findChildren(QtWidgets.QWidget, _EDITOR_OBJECT_NAME)


def ae_new(layout_name, set_node):
    """New proc of the custom control: build the editor inside the Maya layout."""
    for stale in _editors_under(layout_name):
        stale.hide()
        stale.deleteLater()
    parent = find_maya_widget(layout_name)
    editor = RuleEditor()
    if parent is not None:
        lay = parent.layout()
        if lay is not None:
            lay.addWidget(editor)
        else:
            editor.setParent(parent)
            editor.show()
    editor.attach_layout(layout_name)
    editor.set_target(set_node)
    _AE_EDITORS[layout_name] = editor
    return editor


def ae_replace(layout_name, set_node):
    """
    Replace proc: the Attribute Editor now shows another tSet.
    :param layout_name: the rule layout created by ae_new, found from the current parent of the Replace proc (never a
        global: the Attribute Editor may hold several tSet layouts, a copied tab or a rebuilt template).
    """
    editors = [e for e in _editors_under(layout_name) if isinstance(e, RuleEditor)]
    if len(editors) != 1 or len(_editors_under(layout_name)) != 1:
        return ae_new(layout_name, set_node)
    editor = editors[0]
    if editor._layout_name != layout_name:
        editor.attach_layout(layout_name)
    editor.set_target(set_node)
    _AE_EDITORS[layout_name] = editor
    return editor
