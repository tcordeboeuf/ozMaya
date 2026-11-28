"""
shelf_tools.py - Quick commands for the FEM Solver Maya shelf (kept for reference, the entry point is the fem command).

Connection layout v3:
  tSolverTransform (MPxTransform, DAG node)
  └── sofaSolverShape (MPxLocatorNode, direct DAG child)

  time1.outTime                       -> tSolverTransform.iTime
  tSolverTransform.oSolverParams   -> sofaSolverShape.iSolverParams
  tSolverTransform.oSolverParams   -> tGeo.iSolverParams
  meshTransform.worldMatrix[0]        -> tGeo.iNeutralMatrix
  meshShapeOrig.outMesh               -> tGeo.iInMesh  (orig = pre-deformation, avoids the cycle)

  GeoPayload chain:
  tGeo.oGeo     -> tTissue.iGeo
  tTissue.oGeo  -> tTets.iGeo
  tTets.oGeo    -> tMaterial.iGeo

  sofaSolverShape drives SOFA:
  tMaterial.oGeo                -> sofaSolverShape.iGeo[i]
  sofaSolverShape.oSolved       -> tEmbedder.iSolved   (SolverOutputData)

  Deformer stack (Maya mesh, for Artisan):
  meshShape.outMesh             -> tTets.input[0].inputGeometry
  tTets.outputGeometry[0]       -> tMaterial.input[0].inputGeometry
  tMaterial.outputGeometry[0]   -> tEmbedder.input[0].inputGeometry
  tEmbedder.outputGeometry[0]   -> deformed meshShape
"""
import maya.cmds as cmds
from ..utils.maya_utils import next_free_array_index, fem_log_path


def clear_fem_log():
    """Empty the FEM log file (fem_solver_crash.log)."""
    try:
        path = fem_log_path()
        with open(path, "w") as f:
            f.write("")
        cmds.inViewMessage(amg="[FEMSolver] Log cleared", pos="midCenter", fade=True)
        print(f"[FEMSolver] Log cleared: {path}")
    except Exception as e:
        cmds.warning(f"[FEMSolver] clear_fem_log failed: {e}")


def _get_orig_shape(mesh_shape):
    """Return the shapeOrig created by Maya when a deformer is added.
    Maya creates an intermediateObject (e.g. pSphereShape1Orig) holding the
    pre-deformation geometry: that is what tGeo must read to avoid the
    shape -> deformers -> shape cycle.
    """
    transform = (cmds.listRelatives(mesh_shape, parent=True) or [])[0]
    shapes = cmds.listRelatives(transform, shapes=True, type="mesh") or []
    for s in shapes:
        if s != mesh_shape and cmds.getAttr(f"{s}.intermediateObject"):
            return s
    return None


def create_tets_draw(solver_shape, tets_node, tissue_name,parent, safe):
    """Create a tSolverDraw connected to sofaSolverShape.oDraw (sim) and tTets.oGeo (rest pose).

    tSolverDraw is an MPxLocatorNode: it must be in the DAG (child of a transform) for the VP2.0
    renderer to call its MPxDrawOverride.

    Args:
        solver_shape: sofaSolverShape node name
        tets_node: tTets node name (iGeo / rest pose connection)
        tissue_name: name of the tissue to draw (payload.name in SolverOutput)
        safe: safe prefix for the node name

    Returns:
        name of the created tSolverDraw node
    """
    if not parent or not cmds.objExists(parent):
        draw_transform = cmds.createNode("transform", name=f"tDraw_{safe}_grp")
    else:
        draw_transform = parent
    draw_node = cmds.createNode("tSolverDraw", name=f"tDraw_{safe}", parent=draw_transform)
    cmds.connectAttr(f"{solver_shape}.oDraw", f"{draw_node}.iDraw")
    if tets_node:
        cmds.connectAttr(f"{tets_node}.oGeo", f"{draw_node}.iGeo")
    cmds.setAttr(f"{draw_node}.tissueName", tissue_name, type="string")
    cmds.setAttr(f"{draw_transform}.inheritsTransform", 0)
    return draw_node


def create_sofa_test_setup(tet_draw=True):
    """
    Select a mesh, run this command.
    Creates the full v3 FEM network.
    """
    sel = cmds.ls(selection=True, dag=True, type="mesh") or []
    if not sel:
        transforms = cmds.ls(selection=True, transforms=True) or []
        for t in transforms:
            shapes = cmds.listRelatives(t, shapes=True, type="mesh") or []
            sel.extend(shapes)
    if not sel:
        sphere = cmds.polySphere(name="testMesh", radius=1, subdivisionsX=20, subdivisionsY=20)
        cmds.delete(sphere, constructionHistory=True)
        for s in sphere:
            if cmds.objExists(s):
                shapes = cmds.listRelatives(s, shapes=True, type="mesh") or []
                sel.extend(shapes)
                break

    if not sel:
        cmds.warning("[FEMSolver] Select a mesh before running create_test_setup().")
        return

    mesh_shape = sel[0]
    mesh_transform = (cmds.listRelatives(mesh_shape, parent=True) or [mesh_shape])[0]
    safe = mesh_transform.replace(":", "_").replace("|", "_")

    # --- tSolverTransform (MPxTransform): DAG node placed in the viewport ---
    # The sofaSolverShape locator is created as a direct child of the transform.
    solver_transform = cmds.createNode("tSolverTransform", name="tSolverTransform1")
    # cmds.setAttr(f"{solver_transform}.scaleX", 100)
    # cmds.setAttr(f"{solver_transform}.scaleY", 100)
    # cmds.setAttr(f"{solver_transform}.scaleZ", 100)
    # cmds.setAttr(f"{solver_transform}.startFrame", 101)
    cmds.connectAttr("time1.outTime", f"{solver_transform}.iTime", force=True)

    # --- sofaSolverShape (MPxLocatorNode, DAG child of the tSolverTransform) ---
    # Drives the whole SOFA simulation, emits oSolved to tEmbedder.
    solver_shape = cmds.createNode("sofaSolverShape", name="sofaSolverShape1", parent=solver_transform)
    cmds.connectAttr(f"{solver_transform}.oSolverParams", f"{solver_shape}.iSolverParams")

    # --- tGeo (MPxNode, extracts the mesh positions + triangles) ---
    geo = cmds.createNode("tGeo", name=f"tGeo_{safe}")
    cmds.connectAttr(f"{solver_transform}.oSolverParams", f"{geo}.iSolverParams")
    cmds.connectAttr(f"{mesh_transform}.worldMatrix[0]",  f"{geo}.iNeutralMesh")
    cmds.connectAttr(f"{mesh_shape}.outMesh",             f"{geo}.iInMesh")

    # --- tTissue (MPxNode, adds damping + selfCollision to the payload) ---
    tissue = cmds.createNode("tTissue", name=f"tTissue_{safe}")
    cmds.connectAttr(f"{geo}.oGeo", f"{tissue}.iGeo")

    # --- tTets (MPxDeformerNode: iGeo payload + mesh for Artisan) ---
    tets = cmds.deformer(mesh_transform, type="tTets", name=f"tTets_{safe}")[0]
    cmds.connectAttr(f"{tissue}.oGeo", f"{tets}.iGeo")

    # --- tMaterial (MPxDeformerNode: iGeo payload + mesh for Artisan) ---
    material = cmds.deformer(mesh_transform, type="tMaterial", name=f"tMaterial_{safe}")[0]
    cmds.connectAttr(f"{tets}.oGeo", f"{material}.iGeo")

    # --- tGeo must read the shapeOrig (before the deformer chain) to avoid the cycle ---
    # cmds.deformer() creates a shapeOrig: find it and reconnect tGeo
    orig_shape = _get_orig_shape(mesh_shape)
    if orig_shape:
        cmds.disconnectAttr(f"{mesh_shape}.outMesh", f"{geo}.iInMesh")
        cmds.connectAttr(f"{orig_shape}.outMesh", f"{geo}.iInMesh", force=True)

    # --- sofaSolverShape receives the GeoPayloads and drives SOFA ---
    idx = next_free_array_index(solver_shape, "iGeo")
    cmds.connectAttr(f"{material}.oGeo", f"{solver_shape}.iGeo[{idx}]")

    # --- Collision cube (tBone passive collider) ---
    # Cube placed under the tissue mesh (Y = -3 so that its top is at Y = -1.5)
    cube_result = cmds.polyCube(
        name="collisionGround", width=10, height=3, depth=10,
        subdivisionsX=1, subdivisionsY=1, subdivisionsZ=1
    )
    cube_transform = cube_result[0]
    cmds.setAttr(f"{cube_transform}.translateY", -3.0)
    cube_shape = (cmds.listRelatives(cube_transform, shapes=True, type="mesh") or [])[0]

    bone_geo = cmds.createNode("tGeo", name=f"tGeo_bone_{safe}")
    cmds.connectAttr(f"{solver_transform}.oSolverParams", f"{bone_geo}.iSolverParams")
    cmds.connectAttr(f"{cube_transform}.worldMatrix[0]", f"{bone_geo}.iNeutralMesh")
    cmds.connectAttr(f"{cube_shape}.outMesh",            f"{bone_geo}.iInMesh")

    bone_node = cmds.createNode("tBone", name=f"tBone_{safe}")
    cmds.connectAttr(f"{bone_geo}.oGeo",            f"{bone_node}.iGeo")
    cmds.connectAttr(f"{cube_shape}.worldMesh[0]",  f"{bone_node}.animatedMesh")

    bone_idx = next_free_array_index(solver_shape, "iGeo")
    cmds.connectAttr(f"{bone_node}.oGeo", f"{solver_shape}.iGeo[{bone_idx}]")

    # Keep the cube visible but not renderable
    cmds.setAttr(f"{cube_transform}.castsShadows", 0)
    cmds.setAttr(f"{cube_transform}.receiveShadows", 0)

    # --- tEmbedder (MPxDeformerNode): reads iSolved, remaps the positions onto the mesh ---
    embedder = cmds.deformer(mesh_transform, type="tEmbedder", name=f"tEmbedder_{safe}")[0]
    cmds.connectAttr(f"{solver_shape}.oSolved", f"{embedder}.iSolved")

    # --- tSolverDraw: draws the deformed tetrahedra in real time from oDraw ---
    # tissueName must match the tGeo payload.name, which is the name of the source node
    # connected to iInMesh (orig_shape when available, else mesh_shape).
    draw_node = None
    if tet_draw:
        tissue_node_name = orig_shape if orig_shape else mesh_shape
        draw_node = create_tets_draw(solver_shape, tets, tissue_node_name, safe)

    cmds.select(solver_transform)
    cmds.inViewMessage(
        amg=f"[FEMSolver] Setup v3 created for <hl>{mesh_transform}</hl>",
        pos="midCenter", fade=True,
    )
    
    return {
        "solver_transform":  solver_transform,
        "solver_shape":      solver_shape,
        "geo":               geo,
        "tissue":            tissue,
        "tets":              tets,
        "material":          material,
        "embedder":          embedder,
        "draw_node":         draw_node,
        "bone_geo":          bone_geo,
        "bone_node":         bone_node,
        "cube_transform":    cube_transform,
        "cube_shape":        cube_shape,
    }


def create_solver_network():
    """Create only the solver network, without a mesh."""
    solver_transform = cmds.createNode("tSolverTransform", name="tSolverTransform1")
    cmds.connectAttr("time1.outTime", f"{solver_transform}.iTime", force=True)
    solver_shape = cmds.createNode("sofaSolverShape", name="sofaSolverShape1", parent=solver_transform)
    cmds.connectAttr(f"{solver_transform}.oSolverParams", f"{solver_shape}.iSolverParams")
    cmds.select(solver_transform)
    return {"solver_transform": solver_transform, "solver_shape": solver_shape}


def create_attachment(source_material, target_material_or_bone, solver_shape=None):
    """Create a tAttachment (deformer) between two FEM nodes and connect it to the solver.

    tAttachment is an MPxDeformerNode applied on the source mesh.
    The Artisan weights (Paint Weights) select the active source vertices.

    Args:
        source_material: source tMaterial node name (must have outputGeometry + oGeo)
        target_material_or_bone: target tMaterial or tBone node name (must have oGeo)
        solver_shape: sofaSolverShape name (found automatically when None)

    Returns:
        name of the created tAttachment node
    """
    if solver_shape is None:
        shapes = cmds.ls(type="sofaSolverShape") or []
        if not shapes:
            cmds.error("[FEMSolver] No sofaSolverShape in the scene.")
            return None
        solver_shape = shapes[0]

    if not cmds.objExists(source_material):
        cmds.error(f"[FEMSolver] Source node not found: {source_material}")
        return None
    if not cmds.objExists(target_material_or_bone):
        cmds.error(f"[FEMSolver] Target node not found: {target_material_or_bone}")
        return None

    if not cmds.attributeQuery("oGeo", node=source_material, exists=True):
        cmds.error(f"[FEMSolver] {source_material} has no oGeo attribute.")
        return None
    if not cmds.attributeQuery("oGeo", node=target_material_or_bone, exists=True):
        cmds.error(f"[FEMSolver] {target_material_or_bone} has no oGeo attribute.")
        return None

    # Find the source mesh from the outputGeometry connections of the tMaterial
    src_mesh = None
    out_conns = cmds.listConnections(
        f"{source_material}.outputGeometry", source=False, destination=True, plugs=False
    ) or []
    for node in out_conns:
        if cmds.nodeType(node) in ("mesh", "transform"):
            src_mesh = node
            break
    if src_mesh is None:
        cmds.error(f"[FEMSolver] No mesh connected to {source_material}.outputGeometry")
        return None

    src_short = source_material.split("|")[-1].replace("tMaterial_", "").replace("tBone_", "")
    tgt_short = target_material_or_bone.split("|")[-1].replace("tMaterial_", "").replace("tBone_", "")
    att_name  = f"tAttachment_{src_short}_to_{tgt_short}"

    # Apply the deformer on the source mesh (like a standard Maya deformer)
    cmds.select(src_mesh)
    att_node = cmds.deformer(type="tAttachment", name=att_name)[0]

    # iGeo1Data: source GeoData from tMaterial.oGeo
    cmds.connectAttr(f"{source_material}.oGeo",             f"{att_node}.iGeo1Data", force=True)
    # iGeo2: target GeoData
    cmds.connectAttr(f"{target_material_or_bone}.oGeo",     f"{att_node}.iGeo2",     force=True)

    # Connect the output to sofaSolverShape.iAttachment[]
    idx = next_free_array_index(solver_shape, "iAttachment")
    cmds.connectAttr(f"{att_node}.oAttachment", f"{solver_shape}.iAttachment[{idx}]", force=True)

    cmds.select(att_node)
    print(f"[FEMSolver] tAttachment created: {att_node}")
    print(f"  deformer on mesh      : {src_mesh}")
    print(f"  {source_material}.oGeo           -> {att_node}.iGeo1Data")
    print(f"  {target_material_or_bone}.oGeo   -> {att_node}.iGeo2")
    print(f"  {att_node}.oAttachment           -> {solver_shape}.iAttachment[{idx}]")
    return att_node


def print_fem_data(node=None):
    """
    Inspect and print the FEM MPxData held by a node (or the selection).

    Prints in the Script Editor:
      - SolverParamData (oSolverParams on tSolverTransform, iSolverParams on sofaSolverShape)
      - SolverOutputData (oSolved on sofaSolverShape, iSolved on tEmbedder)
      - GeoData (oGeo on tMaterial/tTets/tTissue/tGeo, iGeo[] on sofaSolverShape)

    Usage:
        from oz_maya.ui.shelf_tools import print_fem_data
        print_fem_data()                     # selected node
        print_fem_data("sofaSolverShape1")
        print_fem_data("tSolverTransform1")
        print_fem_data("tEmbedder_testMesh")
    """
    import maya.api.OpenMaya as om

    if node is None:
        sel = cmds.ls(selection=True)
        if not sel:
            cmds.warning("[FEMDebug] Select a node or pass node=.")
            return
        node = sel[0]

    if not cmds.objExists(node):
        cmds.warning(f"[FEMDebug] Node not found: {node}")
        return

    node_type = cmds.nodeType(node)
    print(f"\n{'='*60}")
    print(f"[FEMDebug] Node : {node}  (type={node_type})")
    print(f"{'='*60}")

    sel_list = om.MSelectionList()
    sel_list.add(node)
    dep_node = om.MFnDependencyNode(sel_list.getDependNode(0))

    # --- SolverParamData ---
    for attr in ("oSolverParams", "iSolverParams"):
        if not cmds.attributeQuery(attr, node=node, exists=True):
            continue
        plug = dep_node.findPlug(attr, False)
        raw = plug.asMObject()
        if raw.isNull():
            print(f"  [{attr}] : (empty)")
            continue
        fn = om.MFnPluginData(raw)
        data = fn.data()
        if data is None:
            print(f"  [{attr}] : MPxData not readable from Python")
            continue
        # The fields are readable when the Python type is exposed, otherwise read through cmds
        print(f"  [{attr}] SolverParamData :")
        for field in ("current_frame", "start_frame", "world_scale", "dt",
                      "substeps", "frames_per_second", "collision", "gravity",
                      "solver_type", "linear_solver"):
            val = getattr(data, field, "<N/A>")
            print(f"    {field} = {val}")

    # --- SolverOutputData ---
    for attr in ("oSolved", "iSolved"):
        if not cmds.attributeQuery(attr, node=node, exists=True):
            continue
        plug = dep_node.findPlug(attr, False)
        raw = plug.asMObject()
        if raw.isNull():
            print(f"  [{attr}] : (empty)")
            continue
        fn = om.MFnPluginData(raw)
        data = fn.data()
        if data is None:
            print(f"  [{attr}] : MPxData not readable from Python")
            continue
        print(f"  [{attr}] SolverOutputData :")
        valid = getattr(data, "valid", "<N/A>")
        world_scale = getattr(data, "world_scale", "<N/A>")
        tissues = getattr(data, "tissues", None)
        print(f"    valid={valid}  world_scale={world_scale}")
        if tissues is not None:
            print(f"    tissues={len(tissues)}")
            for i, t in enumerate(tissues):
                n_pos = len(getattr(t, "positions", [])) // 3
                n_surf = getattr(t, "n_surface_verts", 0)
                name = getattr(t, "name", "?")
                print(f"      [{i}] name={name}  verts={n_pos}  n_surface_verts={n_surf}")
                pos = getattr(t, "positions", [])
                if len(pos) >= 3:
                    print(f"      [{i}] pos[0] = ({pos[0]:.4f}, {pos[1]:.4f}, {pos[2]:.4f})  [SOFA metres]")

    # --- GeoData (oGeo / iGeo[]) ---
    for attr in ("oGeo",):
        if not cmds.attributeQuery(attr, node=node, exists=True):
            continue
        plug = dep_node.findPlug(attr, False)
        raw = plug.asMObject()
        if raw.isNull():
            print(f"  [{attr}] : (empty)")
            continue
        fn = om.MFnPluginData(raw)
        data = fn.data()
        if data is None:
            print(f"  [{attr}] : MPxData not readable from Python")
            continue
        payload = getattr(data, "payload", None)
        if payload is None:
            print(f"  [{attr}] GeoData : payload not accessible")
            continue
        print(f"  [{attr}] GeoData :")
        print(f"    name={getattr(payload, 'name', '?')}")
        print(f"    positions={len(getattr(payload, 'positions', [])) // 3} verts")
        print(f"    surface_tris={len(getattr(payload, 'surface_tris', [])) // 3} tris")
        print(f"    tet_vertices={len(getattr(payload, 'tet_vertices', [])) // 3} verts")
        print(f"    tetrahedra={len(getattr(payload, 'tetrahedra', [])) // 4} tets")
        print(f"    young={getattr(payload, 'young_modulus', '?')}  poisson={getattr(payload, 'poisson_ratio', '?')}")

    # iGeo[] (array)
    if cmds.attributeQuery("iGeo", node=node, exists=True):
        indices = cmds.getAttr(f"{node}.iGeo", multiIndices=True) or []
        print(f"  [iGeo[]] {len(indices)} connected element(s): indices={indices}")
        for idx in indices:
            src = cmds.listConnections(f"{node}.iGeo[{idx}]", source=True, plugs=True)
            print(f"    iGeo[{idx}] <- {src}")

    # --- Useful general connections ---
    print(f"\n  Incoming connections:")
    conns = cmds.listConnections(node, source=True, destination=False, plugs=True,
                                 connections=True) or []
    for i in range(0, len(conns), 2):
        print(f"    {conns[i+1]}  ->  {conns[i]}")

    print(f"\n  Outgoing connections:")
    conns = cmds.listConnections(node, source=False, destination=True, plugs=True,
                                 connections=True) or []
    for i in range(0, len(conns), 2):
        print(f"    {conns[i]}  ->  {conns[i+1]}")

    print(f"{'='*60}\n")
