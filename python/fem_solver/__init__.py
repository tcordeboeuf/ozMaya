"""
fem_solver - Former name of the Oz Python packages, kept for one version: fem_solver.X is the module oz.X (the engine side, no
DCC) or oz_maya.X (the Maya side), the same module object. New code imports oz / oz_maya; this package goes away with the next
version.

    fem_solver.oz.*      -> oz.*                 fem_solver.geom.*   -> oz.geom.*
    fem_solver.oz.scene  -> oz_maya.scene_export (the export, and the readers of oz.scene)
    fem_solver.rig.{model, serialize, diff, parameters, naming, report, create, data} -> oz.rig.*
    fem_solver.rig.*     -> oz_maya.rig.*        fem_solver.{ui, tools, shelf, utils}.* -> oz_maya.*

A module is the module of its new name. A package is a small proxy: its attributes are found through the same table, so
`from fem_solver.rig import serialize` gives oz.rig.serialize and `from fem_solver.oz import scene` the Maya export, while the
classes and functions of the package (fem_solver.rig.Builder) are those of the new package.
"""
import importlib
import importlib.abc
import importlib.util
import sys
import types

_MAP = [
    ("fem_solver.oz.scene", "oz_maya.scene_export"),
    ("fem_solver.rig.model", "oz.rig.model"),
    ("fem_solver.rig.serialize", "oz.rig.serialize"),
    ("fem_solver.rig.diff", "oz.rig.diff"),
    ("fem_solver.rig.parameters", "oz.rig.parameters"),
    ("fem_solver.rig.naming", "oz.rig.naming"),
    ("fem_solver.rig.report", "oz.rig.report"),
    ("fem_solver.rig.create", "oz.rig.create"),
    ("fem_solver.rig.data", "oz.rig.data"),
    ("fem_solver.rig", "oz_maya.rig"),
    ("fem_solver.oz", "oz"),
    ("fem_solver.geom", "oz.geom"),
    ("fem_solver.ui", "oz_maya.ui"),
    ("fem_solver.tools", "oz_maya.tools"),
    ("fem_solver.shelf", "oz_maya.shelf"),
    ("fem_solver.utils", "oz_maya.utils"),
]
_MAP.sort(key=lambda kv: -len(kv[0]))


def _target(name):
    for old, new in _MAP:
        if name == old or name.startswith(old + "."):
            return new + name[len(old):]
    return None


def _is_module(target):
    try:
        return importlib.util.find_spec(target) is not None
    except (ImportError, ValueError):
        return False


class _Package(types.ModuleType):
    """fem_solver.<package>: its attributes through the table (a submodule), else those of the new package."""

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        full = self.__name__ + "." + name
        target = _target(full)
        if target and _is_module(target):
            return importlib.import_module(full)
        return getattr(self.__dict__["_oz_target"], name)


class _Alias(importlib.abc.Loader):

    def __init__(self, target):
        self.target = target
        self.spec = None

    def create_module(self, spec):
        module = importlib.import_module(self.target)
        if hasattr(module, "__path__"):
            proxy = _Package(spec.name, module.__doc__)
            proxy.__dict__["_oz_target"] = module
            proxy.__path__ = []
            return proxy
        self.spec = module.__spec__
        return module

    def exec_module(self, module):
        # the import machinery set __spec__ to the alias spec: a real module keeps its own (reload, pickling)
        if self.spec is not None:
            module.__spec__ = self.spec


class _Finder(importlib.abc.MetaPathFinder):

    def find_spec(self, name, path=None, target=None):
        new = _target(name)
        if new is None:
            return None
        return importlib.util.spec_from_loader(name, _Alias(new), is_package=_is_module(new) and hasattr(importlib.import_module(new), "__path__"))


def __getattr__(name):
    if name.startswith("__"):
        raise AttributeError(name)
    return importlib.import_module(__name__ + "." + name)


if not any(isinstance(f, _Finder) for f in sys.meta_path):
    sys.meta_path.insert(0, _Finder())
