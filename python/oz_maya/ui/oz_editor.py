"""
oz_editor.py - Opens the Oz Editor (the window of oz_editor, neutral to the DCC) over the Maya host (tools.editor_host), in a dockable
Maya panel (workspaceControl): it floats when first opened, docks anywhere like the channel box, and Maya opens it again in its place
with the layout of the workspace (uiScript). Menu FEM and the shelf OzHome.
"""
import maya.cmds as cmds

from ..tools import editor_host

CONTROL = "OzEditorWorkspaceControl"
LABEL = "Oz Editor"
# Python: a uiScript runs in the language of the command that made the control (cmds here), and Maya keeps that language in the layout
UI_SCRIPT = "from oz_maya.ui import oz_editor; oz_editor.restore()"


def _parent_widget(name):
    """The QWidget of a Maya control (its layout receives the editor), made a layout when it has none."""
    from maya import OpenMayaUI as omui
    from .qt_compat import QtWidgets, wrap_instance
    ptr = omui.MQtUtil.findControl(name)
    widget = wrap_instance(int(ptr), QtWidgets.QWidget) if ptr else None
    if widget is not None and widget.layout() is None:
        layout = QtWidgets.QVBoxLayout(widget)
        layout.setContentsMargins(0, 0, 0, 0)
    return widget


def _closed():
    from oz_editor import window
    editor = window.current()
    if editor is not None:
        editor.cleanup()


def restore():
    """The uiScript of the panel: the editor made in the control Maya is building (a scene opened, a workspace restored)."""
    from oz_editor import window
    parent = _parent_widget(cmds.setParent(query=True)) or _parent_widget(CONTROL)
    return window.embed(editor_host.host(), parent)


def show(body=None, record=None):
    """The Oz Editor (made once, then shown again), on `body` / the attachment `record` when given. Without the interface of Maya (batch):
    a plain window."""
    from oz_editor import window
    if cmds.about(batch=True):
        return window.show(editor_host.host(), body, record)
    if cmds.workspaceControl(CONTROL, exists=True):
        cmds.workspaceControl(CONTROL, edit=True, visible=True, restore=True)
        editor = window.current()
        if editor is None or getattr(editor, "cleaned", False):
            editor = window.embed(editor_host.host(), _parent_widget(CONTROL))
    else:
        cmds.workspaceControl(CONTROL, label=LABEL, retain=False, floating=True, initialWidth=620, initialHeight=480,
                              uiScript=UI_SCRIPT, closeCommand=_closed)
        editor = window.current()
        if editor is None or getattr(editor, "cleaned", False):
            # the uiScript did not run (it only runs when Maya builds the control from a layout): the editor goes in now
            editor = window.embed(editor_host.host(), _parent_widget(CONTROL))
    if body or record:
        editor.focus(body, record)
    return editor
