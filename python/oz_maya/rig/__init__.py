"""
oz_maya.rig - Class based save / load / transfer of FEM rigs.

    from oz_maya.rig import commands
    commands.save("rig.json")                      # rig of the scene -> file
    commands.load("rig.json", namespace="lion")   # file -> rig (created or updated)

    from oz_maya import rig as fem
    builder = fem.retrieve_from_file("rig.json")   # file -> Builder, nothing built
    fem.build(builder, bones=False)                # attachments to the bones go on the scene bodies of their meshes

Builder (builder.py) holds one rig node per FEM node (nodes/) and per Maya deformer of the rig meshes, with their
maps (parameters.Map) and the rest geometry of the meshes.

The package imports without Maya: the Maya modules are reached through the lazy modules of _maya.py, loaded on
first use. Outside Maya, the Maya-free parts work (serialize: the rig file format, Builder.read / write / diff) for
tools that read or write rig files without a DCC; building or retrieving a rig needs Maya.
"""
from . import nodes
from .builder import Builder
from .commands import build, retrieve_from_file, retrieve_from_scene
from oz.rig.naming import NameMapper, SideRule
from oz.rig.report import Report
