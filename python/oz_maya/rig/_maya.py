"""
_maya.py - The Maya modules of the rig package, imported on first use.

A module of the rig package imports `cmds`, `om`, `oma` and `mel` from here instead of importing maya: the package
(serialize, diff, Builder.load / write / diff ...) then imports in a Python without Maya, and the Maya modules are
loaded when the first attribute is read.
"""
import importlib


class _LazyModule(object):

    def __init__(self, name):
        self.__dict__["_name"] = name
        self.__dict__["_module"] = None

    def __getattr__(self, attr):
        module = self.__dict__["_module"]
        if module is None:
            module = importlib.import_module(self.__dict__["_name"])
            self.__dict__["_module"] = module
        return getattr(module, attr)


cmds = _LazyModule("maya.cmds")
om = _LazyModule("maya.api.OpenMaya")
oma = _LazyModule("maya.api.OpenMayaAnim")
mel = _LazyModule("maya.mel")
