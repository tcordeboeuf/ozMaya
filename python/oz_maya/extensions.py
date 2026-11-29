"""
extensions.py - The Maya extensions of other Oz packages (a transfer, a rig source...), found through the shared list
OZ_MAYA_EXTENSIONS.

Every package that extends the Maya side of Oz appends the name of one of its Python modules to OZ_MAYA_EXTENSIONS in its
package.py (env.OZ_MAYA_EXTENSIONS.append("my_package.maya.extension")); that module has an install() that adds what the
package brings (a section of the FEM Transfer menu, a rig source of oz_maya.rig.commands). The rez resolve decides what is
loaded. Nothing relies on userSetup.py: Maya runs only the first userSetup.py of sys.path, often the studio one.

load() is called when the plug-in builds its menus (fem_menu.create_menu) and before the rig commands pick a rig source (batch
included); each module is installed once per session.
"""
import importlib
import os

VAR = "OZ_MAYA_EXTENSIONS"
_INSTALLED = []


def names():
    """Module names of OZ_MAYA_EXTENSIONS, in order, without duplicates."""
    found = []
    for name in os.environ.get(VAR, "").replace(";", os.pathsep).split(os.pathsep):
        name = name.strip()
        if name and name not in found:
            found.append(name)
    return found


def load():
    """Import and install every extension not installed yet; returns the names installed by this call."""
    done = []
    for name in names():
        if name in _INSTALLED:
            continue
        _INSTALLED.append(name)
        # one broken extension must not take the FEM menus (or the other extensions) down with it
        try:
            importlib.import_module(name).install()
        except Exception as exc:
            import maya.cmds as cmds
            cmds.warning("[FEM] extension {} not loaded: {}".format(name, exc))
            continue
        done.append(name)
    return done


def installed():
    return list(_INSTALLED)
