"""
fem_menu.py - "FEM", "FEM Tools" and "FEM Transfer" main menus, installed on plugin load and removed on unload.
"""
import maya.cmds as cmds
import maya.mel as mel

from ..tools import editor_host
from ..tools import fem_actions
from ..tools import override_tools
from ..tools import paint_mask
from . import cut_manager
from . import fem_hud
from . import override_editor
from . import oz_editor
from . import proximity_options
from . import solver_manager
from . import transfer_options

MENU_NAME = "femSolverMainMenu"
MENU_LABEL = "FEM"
TOOLS_MENU_NAME = "femSolverToolsMenu"
TOOLS_MENU_LABEL = "FEM Tools"
TRANSFER_MENU_NAME = "femSolverTransferMenu"
TRANSFER_MENU_LABEL = "FEM Transfer"


def _item(label, func, annotation, parent, image=""):
    # image: file name resolved through XBMLANGPATH (package icons/ folder)
    cmds.menuItem(label=label, command=lambda *_: func(), annotation=annotation, parent=parent, image=image)


def _section(label, parent):
    cmds.menuItem(divider=True, dividerLabel=label, parent=parent)


def _option_box(func, parent):
    """Option box (square) of the menu item created just before."""
    cmds.menuItem(optionBox=True, command=lambda *_: func(), parent=parent)


def _submenu(label, parent, image=""):
    return cmds.menuItem(label=label, subMenu=True, tearOff=True, parent=parent, image=image)


# Node types of the Select Connected / Select in Hierarchy submenus (reference tools order)
_CONNECTED_TYPES = ("tTissue", "tFat", "tFatProject", "tCloth", "tBone", "tRestShape", "tCollisionMap", "tTets", "tAttachment", "tMaterial", "tFiber")
_FIELD_TYPES = (("Air", "air"), ("Drag", "drag"), ("Gravity", "gravity"), ("Newton", "newton"), ("Radial", "radial"),
                ("Turbulence", "turbulence"), ("Uniform", "uniform"), ("Vortex", "vortex"))
_HIERARCHY_TYPES = (("Tissues", "tTissue"), ("Cloth", "tCloth"), ("Bones", "tBone"))
# FEM Tools > Draw toggles: tSolverDraw attribute -> menu item (check state refreshed when the menu opens)
_DRAW_TOGGLES = {}
# Sections that other packages add at the end of the FEM Transfer menu: key -> builder(menu), kept across rebuilds
_TRANSFER_SECTIONS = {}


def add_transfer_section(key, builder):
    """Add (or replace) a section of the FEM Transfer menu built by builder(menu); shown now if the menu exists."""
    _TRANSFER_SECTIONS[key] = builder
    _rebuild_transfer_menu()


def remove_transfer_section(key):
    if _TRANSFER_SECTIONS.pop(key, None):
        _rebuild_transfer_menu()


def _rebuild_transfer_menu():
    if cmds.menu(TRANSFER_MENU_NAME, exists=True):
        cmds.menu(TRANSFER_MENU_NAME, edit=True, deleteAllItems=True)
        _build_transfer_menu(TRANSFER_MENU_NAME)


def _close_windows():
    """Close the windows and the callbacks of the plug-in (it is unloading): the Oz Editor with its dock, the managers."""
    from oz_editor import window as editor_window
    editor = editor_window.current()
    if editor is not None:
        editor.cleanup()
    if cmds.workspaceControl(oz_editor.CONTROL, exists=True):
        cmds.deleteUI(oz_editor.CONTROL, control=True)
    editor_host.remove_callbacks()
    for module in (solver_manager, cut_manager, override_editor):
        widget = module._WINDOW
        if widget is not None and module._is_valid(widget):
            widget.close()
            widget.deleteLater()
        module._WINDOW = None


def _remove_menus():
    fem_hud.remove()
    for name in (MENU_NAME, TOOLS_MENU_NAME, TRANSFER_MENU_NAME):
        if cmds.menu(name, exists=True):
            cmds.deleteUI(name, menu=True)


def delete_menu():
    """Plug-in unload: remove the FEM main menus and the solver HUD, close the editor and manager windows, mask off."""
    _remove_menus()
    _close_windows()
    paint_mask.disable()


def create_menu():
    """Create the FEM, FEM Tools and FEM Transfer main menus (idempotent: deletes any previous ones; open windows stay)."""
    _remove_menus()
    main_window = mel.eval("$tmp = $gMainWindow")
    menu = cmds.menu(MENU_NAME, label=MENU_LABEL, parent=main_window, tearOff=True)
    _build_main_menu(menu)
    tools = cmds.menu(TOOLS_MENU_NAME, label=TOOLS_MENU_LABEL, parent=main_window, tearOff=True,
                      postMenuCommand=lambda *_: _refresh_draw_toggles())
    _build_tools_menu(tools)
    transfer = cmds.menu(TRANSFER_MENU_NAME, label=TRANSFER_MENU_LABEL, parent=main_window, tearOff=True)
    _build_transfer_menu(transfer)
    fem_hud.install()
    # sections of the other Oz packages (OZ_MAYA_EXTENSIONS): they call add_transfer_section, which rebuilds the menu
    from .. import extensions
    extensions.load()
    return menu


def _build_main_menu(menu):
    """FEM menu: solver, node creation, paint and removal."""
    _section("Solver", menu)
    _item("Create Solver", fem_actions.create_solver, "Create a solver rig (SOFA backend)", menu, "tSolverTransform.png")
    _item("Select Solver", fem_actions.select_solver, "Select the solver transform", menu)
    _item("Oz Editor...", oz_editor.show,
          "The graph of a muscle in one window: its nodes grouped (body, mesh, material, fibers, attachments, collisions, control), "
          "their attributes, maps and actions; the sets and the solver properties", menu, "out_tTissue.png")
    _item("Solver Manager...", solver_manager.show,
          "Every solver of the scene: current, enable, cache, order, solo, merge, and the chains between solvers", menu)

    _section("Setup Simulation Objects", menu)
    _item("Bone", fem_actions.add_bones, "Add selected meshes as bone colliders", menu, "tBone.png")
    _item("Tissue", fem_actions.add_tissues, "Add selected meshes as soft tissues", menu, "tTissue.png")

    _item("Fat", fem_actions.add_fat,
          "Select the inner then the outer (both required): fat between the two meshes. An inner model (*_model or "
          "Create Inner) feeds a simulated copy of it. Projection tools: FEM Tools > Fat, cuts: FEM Tools > Cut", menu,
          "tFat.png")
    _item("Create Cloth", fem_actions.add_cloths, "Add selected meshes as cloth (no tets)", menu, "tCloth.png")
    _item("Subtissue", fem_actions.add_subtissue,
              "Sets the remaining selected tissues to be subtissues of the first.", menu, "subTissue.png")
    
    _section("Add Properties", menu)
    _item("Material Layer", fem_actions.add_material_layer,
          "Add a paintable material layer on selected tissues: its map starts at 1 (the layer covers the whole body); "
          "paint 0 where the layer must not apply", menu, "tMaterial.png")
    _item("Glue Layer", fem_actions.add_glue_layer, "Add a paintable glue layer on selected tissues or cloths: the painted part sticks to what it touches (paint 1 = sticky)", menu, "tMaterial.png")
    _item("Collision Map", fem_actions.add_collision_map, "Add a paintable collision map on selected tissues (paint 1 = the vertex takes no part in any contact)", menu, "tMaterial.png")
    _item("Attachment", fem_actions.add_attachment, "Attach 2 selected objects (source then target)", menu, "tAttachment.png")
    _item("Muscle Fiber", fem_actions.add_muscle_fiber, "Add a muscle fiber (tFiber) on selected tissues", menu, "tFiber.png")
    _item("Add Rest Shape", fem_actions.add_rest_shape, "Select the tissue then the target meshes: add rest shape targets (tRestShape)", menu, "tRestShape.png")
    _item("Line of Action", fem_actions.add_line_of_action, "Select a fiber (or its mesh) then curves: drive the fiber excitation from the curve length", menu, "tLineOfAction.png")
    _item("Line of Action Curve", fem_actions.add_line_of_action_curve, "Create a 2-CV curve between the in / out end points of the selected fiber", menu, "tLineOfActionUtils.png")
    _item("Rivet to Bone", fem_actions.add_rivet_to_bone,
          "One rivet per CV: select curves (every CV) or CVs, optionally with bones; each rivet is linked to its "
          "closest selected bone (no bone: unlinked). CVs rivetted already are skipped", menu, "tRivetToBone.png")

    field = _submenu("Field", menu, "tFieldAdaptor.png")
    for label, field_type in _FIELD_TYPES:
        _item(label, lambda t=field_type: fem_actions.add_field(t),
              "Create a {} field and connect it to the selected tissues / cloths".format(label.lower()), field)
    _item("Connect Selected Fields", fem_actions.connect_selected_fields,
          "Select fields then tissues / cloths: connect the fields to the bodies (fem -connectField)", field)

    _section("Cache", menu)
    _item("Create Cache", fem_actions.create_cache,
          "Add a simulation cache (tCache) to the selected solver, every solver when none is selected (fem -cache)", menu)
    _item("Clear Cache", fem_actions.clear_cache,
          "Clear the cached frames of the selected solver, every solver when none is selected (femCache -clear)", menu)
    _item("Save Cache...", fem_actions.save_cache,
          "Save the cache of the selected solver (every solver when none is selected) to an .ozcache file (femCache -save)",
          menu)
    _item("Load Cache...", fem_actions.load_cache,
          "Replace the cache of the selected solver (every solver when none is selected) with an .ozcache file "
          "(femCache -load)", menu)
    _item("Delete Cache...", fem_actions.delete_cache,
          "Delete the tCache of the selected solver, every solver when none is selected (asks for confirmation)", menu)


    _section("Paint", menu)
    _item("Material Weights", fem_actions.paint_material_weights, "Paint the last material layer of the selected mesh (unpainted = 1, the whole body; "
          "0 = the layer does not apply)", menu)
    _item("Collision Map Weights", fem_actions.paint_collision_map_weights, "Paint the collision map of the selected mesh (1 = no contact)", menu)
    _item("Fiber Weights", fem_actions.paint_fiber_weights, "Paint the weights of the last fiber of the selected mesh", menu)
    _item("Fiber End Points", fem_actions.paint_fiber_end_points, "Paint the end points (0 in, 1 out) of the last fiber of the selected mesh", menu)
    _item("Rest Shape Weights", fem_actions.paint_rest_shape_weights, "Paint the rest shape multiplier (1 = full effect) of the selected mesh", menu)
    _item("Attachment Weights", fem_actions.paint_attachment_weights, "Paint the attachment weights of the selected mesh", menu)
    _item("Tet Refinement Weights", fem_actions.paint_tet_refinement_weights, "Paint the tetrahedra refinement of the selected mesh", menu)
    _item("Show Source Alone", fem_actions.solo_source,
          "Combined body (fat, -tissue -parts): show only the selected source (inner, outer, part) on the sim mesh and paint it only; "
          "again to see the whole sim mesh", menu)

    _section("Remove", menu)
    _item("Remove Selected", fem_actions.remove_selected, "Remove the FEM nodes of the selected meshes", menu)
    _item("Remove Rest Shape Target", fem_actions.remove_rest_shape_target, "Select the tissue then the target meshes to remove from its rest shape", menu)
    _item("Remove Disconnected Targets", fem_actions.remove_disconnected_rest_shape_targets, "Remove the rest shape targets whose mesh connection is gone", menu)
    _item("Subtissue", fem_actions.remove_subtissue,
          "Removes subtissue connections, making the selected tissues full tissues again.", menu)
    _item("Delete Cloth",fem_actions.remove_cloths, "Remove the FEM nodes of the selected cloth meshes", menu)
    _item("Remove All...", fem_actions.remove_all, "Remove the entire FEM rig (asks for confirmation)", menu)

    _section("Misc", menu)
    cmds.menuItem(label="Solver HUD", checkBox=fem_hud.is_visible(), command=lambda on: fem_hud.set_visible(on),
                  annotation="Show the runup weight and the cache status of the solvers in the viewport HUD",
                  parent=menu)
    _item("Clear Log", fem_actions.clear_fem_log, "Empty the FEM crash log file", menu)
    _item("Command Help", fem_actions.show_help, "Print the fem command help", menu)

    _section("Help", menu)
    _item("Help...", fem_actions.open_user_guide, "Open the Oz user guide in the web browser", menu)


def _build_tools_menu(menu):
    """FEM Tools menu: meshing, mesh inspection, selection and proximity tools (reference tools clones)."""
    _section("Meshing", menu)
    _item("Create Isosurface Triangle Mesh", fem_actions.create_iso_mesh, "Remesh the selected meshes into quality triangles (femIsoMesh)", menu)
    _item("Create Delaunay Tet Mesh", fem_actions.create_delaunay_tet_mesh, "Delaunay tet mesh of the selected closed meshes, 4 triangles per tet (femDelaunayTetMesh)", menu)
    _item("Poly Combine", fem_actions.poly_combine, "Combine the selected meshes into one live mesh (femPolyCombine)", menu)
    _item("Use User Tet Mesh", fem_actions.set_user_tet_mesh, "Select the tissue then a tet mesh: the tissue uses it instead of its generated tets", menu)
    _item("Remove User Tet Mesh", fem_actions.remove_user_tet_mesh, "The selected tissues go back to their generated tets", menu)
    _item("Extract Rest Shape", fem_actions.extract_rest_shape, "Select the neutral, simulated and sculpted meshes: create a rest shape corrective (pull back)", menu)

    _section("Cut", menu)
    _item("Cut Manager...", cut_manager.show,
          "Cuts and seams of a tissue or a fat: cut along edges or planes, rebuild a cut from edges, seams, and the tet "
          "settings of every piece (region)", menu, "fatCut.png")

    _section("Fat", menu)
    _item("Create Inner", fem_actions.create_fat_inner,
          "Modelling step before Fat: select the outer (skin side) then the targets (muscles, bones; none = every tissue "
          "and bone). Creates <outer>_fatInner_model, fed live by a tFatProject (settings, Retopo Inner, maps): model "
          "it, mirror it, Delete History on it when done", menu, "fatProjectMenu.png")
    project = _submenu("Projection", menu, "fatProjectMenu.png")
    _item("Add Targets", fem_actions.add_fat_targets,
          "Select a projected fat (outer, inner or tFatProject) then meshes: add them as projection targets", project,
          "fatTargetAdd.png")
    _item("Remove Targets", lambda: fem_actions.add_fat_targets(remove=True),
          "Select a projected fat (outer, inner or tFatProject) then targets: remove them", project, "fatTargetRemove.png")
    _item("Remove Targets Under Selection", fem_actions.remove_fat_targets_under_selection,
          "Select vertices of a projected fat (outer or inner): remove the targets they are projected on (a wrong muscle)",
          project, "fatTargetUnder.png")
    _item("Auto Attach", fem_actions.fat_auto_attach,
          "One sliding attachment inner -> target per simulated target of the selected projected fat reached by 10 "
          "projected vertices; weights = hits x (1 - depthMap) (fem -fatAutoAttach)", project)
    _item("Prune Unused Targets", fem_actions.prune_fat_targets,
          "Remove the targets of the selected projected fat that no vertex is projected on (fem -fatTargetPrune)",
          project, "fatTargetPrune.png")
    _item("Extract Inner", fem_actions.extract_fat_sculpt,
          "Copy the light mesh (tRetopo output) of the selected fat to <outer>_fatInnerSculpt, to sculpt it", project, "fatExtract.png")
    _item("Connect Sculpt", fem_actions.connect_fat_sculpt,
          "Select a projected fat then the sculpted inner: connect it live (tRetopo.sculptMode replace / offset)",
          project, "fatSculpt.png")
    _item("Remove Sculpt", fem_actions.remove_fat_sculpt,
          "Disconnect the sculpt of the selected projected fat (the sculpt mesh stays)", project, "fatSculptRemove.png")
    _item("Bake Inner", fem_actions.bake_fat_project,
          "Keep the current inner of the selected projected fat (sculpt included) and delete its tFatProject", project,
          "fatBake.png")
    _item("Extract Inner Model", fem_actions.extract_fat_inner_model,
          "Take the inner of the selected projected fat out of the simulation: <inner>_model keeps the tFatProject as "
          "history and feeds the simulated inner. Model / mirror / Delete History on the _model only, never on the "
          "simulated inner (its FEM deformers would go)", project, "fatExtract.png")
    _item("Retopo Inner", fem_actions.retopo_fat_project,
          "Lighter inner of the selected projected fat, border kept (tRetopo.retopoRatio / retopoMethod / "
          "retopoSymmetry; fem -fatRetopo)", project)
    _item("Remove Retopo", lambda: fem_actions.retopo_fat_project(remove=True),
          "Inner of the selected projected fat back to the outer topology (fem -fatRetopoRemove)", project)
    _item("Retopo Outer", fem_actions.retopo_fat_outer,
          "Simulate the selected fat on a light copy of its outer (border and cuts kept, maps and attachments "
          "transferred); the outer is wrapped on it (proximityWrap). Again on it: rebuild", project)
    _item("Cut On Original Outer", fem_actions.cut_fat_on_source,
          "Cut the fat along edges selected on its original outer: the light outer is rebuilt to keep the cut", project)
    _item("Remove Outer Retopo", fem_actions.remove_fat_outer_retopo,
          "Simulate the fat on its original outer again (light outer and wrap deleted)", project)
    _item("Mirror Retopo", fem_actions.mirror_fat_retopo,
          "Select the source projected fat then the mirrored one: carry the retopo across (fem -fatRetopoMirror)", project)
    _item("Paint Depth Map", fem_actions.paint_fat_depth_map,
          "Paint where the Depth envelope pulls the projected fat inner towards the outer, like a blend shape; painted on "
          "the inner (or its Retopo Inner light mesh); unpainted = 1, 0 = stays on the projection", project,
          "fatPaintDepth.png")
    _item("Paint Tension Map", fem_actions.paint_fat_tension_map,
          "Paint where the Tension envelope makes the projected fat inner span the valleys; painted on the inner (or its "
          "Retopo Inner light mesh); unpainted = 1, 0 = follows the valleys", project,
          "fatPaintTension.png")
    _item("Paint Offset Map", fem_actions.paint_fat_offset_map,
          "Paint where the Offset envelope lifts the projected fat inner above the targets; painted on the inner (or its "
          "Retopo Inner light mesh); unpainted = 1, 0 = no offset", project, "fatPaintOffset.png")
    _item("Paint Relax Map", fem_actions.paint_fat_relax_map,
          "Paint where the Relax envelope smooths the projected fat inner; painted on the inner (or its Retopo Inner "
          "light mesh); unpainted = 1, 0 = the raw projection", project)

    _section("Collision Sets", menu)
    _item("Create Set...", fem_actions.create_collision_set,
          "Collision set (tSet) holding the bodies (tTissue / tFat / tCloth / tBone) of the selected meshes, nested in the "
          "selected set, else in the master (fem -set)", menu)
    _item("Add to Set", fem_actions.add_to_collision_set,
          "Select simulated meshes or body nodes then a collision set: their body nodes move into it (a body is in one "
          "set only)", menu)
    _item("Remove from Set", fem_actions.remove_from_collision_set,
          "Select simulated meshes or body nodes (then optionally a set): their body nodes go back to the master", menu)
    _item("Delete Set", fem_actions.delete_collision_sets,
          "Delete the selected collision sets (never the master); their bodies go back to the master, their child sets "
          "move to the parent set", menu)
    _item("Mirror Collision Set", override_tools.mirror_selected_sets,
          "Mirror the selected collision sets (members, rules, overrides and probes they cite); middle bodies stay in the source set only (a body is in one set), "
          "a confirmation lists them", menu)
    cmds.menuItem(label="Share Overrides Between Sides", checkBox=bool(fem_actions.get_option(override_tools.SHARE_OVERRIDES_OPTION)),
                  command=lambda on: override_tools.set_share_overrides(on), parent=menu,
                  annotation="Mirror Collision Set: both sides keep the same overrides and probes (one weight for both) "
                             "instead of mirrored copies")

    overrides = _submenu("Attribute Overrides", menu)
    _item("Create Attribute Override", override_tools.create_attribute_override,
          "Create a tAttributeOverride on the selected solver (the only one of the scene): cite it with \"@name\" in the "
          "overrideRule of a collision set (fem -attributeOverride)", overrides)
    _item("Override Editor...", _show_override_editor,
          "Edit the attributes, values and weight of an attribute override, the sets that cite it and the bodies it reaches",
          overrides)
    _item("Select Attribute Overrides", override_tools.select_attribute_overrides,
          "Select every attribute override of the scene", overrides)
    _section("Controller", overrides)
    _item("Select Override Controller", override_tools.select_override_controller,
          "Select the tOverrideController of the solver (shape): its channel box lists one keyable weight per override driven "
          "from the controller (fem -overrideConnect)", overrides)
    _item("Delete Override Controller", override_tools.delete_controller,
          "Release the overrides driven by the controller (each keeps its current weight) then delete the controller; a plain "
          "delete would delete the driven overrides too", overrides)

    probes = _submenu("Damping Probes", menu)
    _item("Create Damping Probe", override_tools.create_damping_probe,
          "Select a vertex of a bone mesh (or the bone mesh): pin a tDampingProbe to it; cite it with \"@name\" in the "
          "dampingRule of a collision set (fem -dampingProbe)", probes)
    _item("Calibrate Damping Probe", override_tools.calibrate_selected_probes,
          "Measure the selected damping probes over the playback range: thresholdMax = max, thresholdMin = median; "
          "shows the result (fem -probeCalibrate)", probes)
    _item("Select Damping Probes", override_tools.select_damping_probes,
          "Select the damping probes of the selected solvers (every probe of the scene when no solver is selected)", probes)
    _item("Mirror Damping Probe", override_tools.mirror_selected_probes,
          "Mirror the selected damping probes onto the opposite bone (side rule and axis: Mirror Rig option box)", probes)

    _section("Mesh Inspection", menu)
    _item("Run Mesh Analysis", fem_actions.run_mesh_analysis, "Quality-check the selected meshes (femMeshCheck) and select the problems", menu)
    _item("Find Intersections", fem_actions.find_intersections, "Select the faces of the selected meshes intersecting each other", menu)
    _item("Find Self Intersections", fem_actions.find_self_intersections, "Select the faces of each selected mesh intersecting itself", menu)

    _section("Rivets", menu)
    _item("Link Rivet to Mesh", fem_actions.link_rivets_to_mesh,
          "Select rivet locators (or curves) then the mesh (last): link the rivets to the mesh, CVs kept in place", menu)
    _item("Update Rivets", lambda: fem_actions.update_rivets(),
          "The selected rivets (all when nothing is selected) stay in place and are linked to the closest vertex of "
          "their bone", menu)
    _item("Snap Rivets on Closest Point", lambda: fem_actions.update_rivets("point"),
          "Snap the selected rivets (all when nothing is selected) on the closest surface point of their bone", menu)
    _item("Snap Rivets on Vertex", lambda: fem_actions.update_rivets("vertex"),
          "Snap the selected rivets (all when nothing is selected) on the closest vertex of their bone", menu)

    _section("Select", menu)
    _item("Select Solver Draw", fem_actions.select_solver_draw,
          "Select the tSolverDraw of the selected solver (all when none is selected) and edit it in the Attribute Editor",
          menu)
    _item("Select Solver Runup", fem_actions.select_solver_runup,
          "Select the tSolverRunup of the selected solver (all when none is selected) and edit it in the Attribute Editor",
          menu)
    _item("Select Solver Cache", fem_actions.select_solver_cache,
          "Select the tCache of the selected solver (all when none is selected) and edit it in the Attribute Editor",
          menu)
    connected = _submenu("Select Connected", menu)
    for node_type in _CONNECTED_TYPES:
        _item(node_type, lambda t=node_type: fem_actions.select_connected(t),
              "Select the {} nodes connected to the selected meshes (femQuery -type)".format(node_type), connected)
    hierarchy = _submenu("Select in Hierarchy", menu)
    for label, node_type in _HIERARCHY_TYPES:
        _item(label, lambda t=node_type: fem_actions.select_in_hierarchy(t),
              "Select the {} meshes under the selected hierarchy".format(label.lower()), hierarchy)

    _section("Draw", menu)
    _DRAW_TOGGLES.clear()
    for label, attr, annotation in (
            ("Attachments Always Visible", "attachmentsAlwaysVisible",
             "Show every attachment whatever the selection (selected solver draws, all when no solver is selected)"),
            ("Attachments By Proximity", "attachmentsByProximity",
             "Show the attachments near the cursor (selected solver draws, all when no solver is selected)")):
        _DRAW_TOGGLES[attr] = cmds.menuItem(label=label, checkBox=False, annotation=annotation, parent=menu,
                                            command=lambda _on, a=attr: fem_actions.toggle_solver_draw_flag(a))

    _section("Proximity", menu)
    _item("Select Vertices By Proximity", fem_actions.select_vertices_by_proximity, "Select the vertices of the first selected mesh close to the second one", menu)
    _option_box(proximity_options.show_select_vertices_options, menu)
    _item("Paint Attachments By Proximity", fem_actions.paint_attachments_by_proximity, "Repaint the source weights of the selected attachment from the distance to its target", menu)
    _option_box(proximity_options.show_paint_attachments_options, menu)
    paint_attachment = _submenu("Paint Attachment", menu)
    _item("Source", fem_actions.paint_attachment_source,
          "Paint the source weights of the selected attachment on its source mesh", paint_attachment)
    _item("Target", fem_actions.paint_attachment_target,
          "Paint the target weights of the selected attachment on its target mesh", paint_attachment)
    _item("Swap Source / Target", fem_actions.swap_attachment,
          "Swap the source and the target of the selected attachment, settings kept, paint projected on the new "
          "source", paint_attachment)
    _item("Paint Material By Proximity", fem_actions.paint_material_by_proximity,
          "Repaint the last material layer of the selected mesh from the distance to the muscles / bones (or the other "
          "selected meshes); reverse option", menu)
    _option_box(proximity_options.show_paint_material_options, menu)


def _show_override_editor():
    from . import override_editor
    override_editor.show()


def _refresh_draw_toggles():
    """Check state of the FEM Tools > Draw toggles from the solver draws."""
    for attr, item in _DRAW_TOGGLES.items():
        if cmds.menuItem(item, exists=True):
            cmds.menuItem(item, edit=True, checkBox=bool(fem_actions.solver_draw_flag(attr)))


def _build_transfer_menu(menu):
    """FEM Transfer menu: scene / rig export, import, mirror, copy / paste, and the sections of the transfer packages."""
    _section("Export", menu)
    _item("Export Scene...", fem_actions.export_scene, "Export the solver scene to JSON (femExport): simulates up to the end of the playback range", menu)
    _item("Export Rig...", fem_actions.export_rig, "Save the rig of the open scene to a .ozrig (or JSON) file", menu)
    _item("Export Selected Rig...", fem_actions.export_selected_rig, "Save the rig of the selected meshes only", menu)

    _section("Import", menu)
    _item("Import Rig...", fem_actions.import_rig, "Build a rig file (.ozrig or JSON): missing nodes created, existing ones updated (the meshes must be in the scene)", menu)
    _item("Update Rig...", fem_actions.update_rig, "Write the values of a rig file on the existing nodes only", menu)

    _section("Edit", menu)
    _item("Mirror Rig", fem_actions.mirror_rig, "Mirror the rig of the selected meshes (never the whole rig) onto the meshes named by "
          "search / replace (option box, default *_L -> *_R), maps mirrored across the axis, central maps mirrored "
          "in space", menu)
    _option_box(transfer_options.show_mirror_rig_options, menu)
    _item("Copy Rig", fem_actions.copy_rig, "Copy the rig of the selected meshes", menu)
    _item("Paste Rig", fem_actions.paste_rig, "Build the copied rig in the scene, names renamed by the search / replace "
          "of the option box (e.g. ^l_ -> r_, empty = same names)", menu)
    _option_box(transfer_options.show_paste_rig_options, menu)
    _item("Paste Rig onto Selected", fem_actions.paste_rig_onto, "Paste the copied rig of one or several tissues onto "
          "the selected tissues / fats: layers / attachments of equal properties merged, maps reprojected", menu)
    _option_box(transfer_options.show_paste_onto_options, menu)
    _item("Rename FEM Nodes", fem_actions.rename_rig_nodes, "Name the FEM nodes after their meshes", menu)
    _item("Clean Scene", fem_actions.clean_rig_scene, "Delete the FEM nodes connected to no solver", menu)


    for key in sorted(_TRANSFER_SECTIONS):
        _TRANSFER_SECTIONS[key](menu)
