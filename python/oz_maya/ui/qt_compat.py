"""
qt_compat.py - PySide2 (Maya 2024) / PySide6 (Maya 2025+) compatibility layer
"""
try:
    from PySide6 import QtWidgets, QtCore, QtGui
    from PySide6.QtCore import Signal, Slot
    PYSIDE_VERSION = 6
except ImportError:
    from PySide2 import QtWidgets, QtCore, QtGui
    from PySide2.QtCore import Signal, Slot
    PYSIDE_VERSION = 2

try:
    from shiboken6 import wrapInstance as wrap_instance
except ImportError:
    from shiboken2 import wrapInstance as wrap_instance


def maya_main_window():
    """Maya main window as a QWidget (None in batch)."""
    from maya import OpenMayaUI as omui
    ptr = omui.MQtUtil.mainWindow()
    return wrap_instance(int(ptr), QtWidgets.QWidget) if ptr else None


_ICONS = {}


def maya_icon(image):
    """QIcon of an icon file resolved like the Maya menus (XBMLANGPATH, then Maya resources); empty when not found."""
    if image not in _ICONS:
        from maya import OpenMayaUI as omui
        ptr = omui.MQtUtil.createPixmap(image)
        _ICONS[image] = QtGui.QIcon(wrap_instance(int(ptr), QtGui.QPixmap)) if ptr else QtGui.QIcon()
    return _ICONS[image]


def node_icon(node_type):
    """Outliner icon of a node type (out_<type>.png); empty icon for an unknown type."""
    return maya_icon("out_{}.png".format(node_type)) if node_type else QtGui.QIcon()


def find_maya_widget(name):
    """QWidget of a Maya UI layout / control name (None when it does not exist or in batch)."""
    from maya import OpenMayaUI as omui
    ptr = omui.MQtUtil.findLayout(name) or omui.MQtUtil.findControl(name)
    return wrap_instance(int(ptr), QtWidgets.QWidget) if ptr else None
