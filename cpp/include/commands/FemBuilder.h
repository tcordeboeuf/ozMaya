#pragma once

#include <maya/MStatus.h>
#include <maya/MString.h>
#include <maya/MStringArray.h>
#include <maya/MDGModifier.h>
#include <maya/MSelectionList.h>
#include <maya/MIntArray.h>
#include <maya/MPointArray.h>
#include <maya/MPoint.h>
#include <maya/MDagPath.h>
#include <maya/MDoubleArray.h>
#include <maya/MPlug.h>

#include <utility>
#include <vector>

// FemBuilder — helpers to build / destroy the FEM rig.
// Helpers run MEL commands. Inside a MelModifierScope they go through its MDGModifier (commandToExecute + doIt, undoable
// by the modifier); outside one they run with MGlobal::executeCommand. Most helpers also append the MEL that reverts them
// to undoCmds, which the caller replays on undo.
namespace fem_builder
{
    // Resolves the meshShape and meshTransform from a name (shape or transform).
    // Returns kFailure if the node is not a mesh.
    MStatus resolveMesh(const MString& name, MString& outShape, MString& outTransform);

    // Sim mesh (transform) of the multi-mesh body (fem -tissue -parts, fat) a source mesh belongs to; the mesh itself
    // when it is not a source of a tPart.
    MString simMeshOf(const MString& meshXform);

    // resolveSolver without objects: the default solver, else the only solver of the scene, else a new solver.
    // solverXformOut = name of the tSolverTransform. solverShapeOut = name of the child sofaSolverShape.
    MStatus getOrCreateSolver(MDGModifier& mod, MStringArray& undoCmds,
                               MString& solverXformOut, MString& solverShapeOut,
                               MStringArray& createdNodes);

    // Solver of a command (several solvers in a scene, docs/theory/solver_links.rst), in this order:
    //   1. useSolver (fem -useSolver: a solver transform, its shape, its tCache, draw or runup);
    //   2. the solver nodes among the objects (the same kinds), one at most;
    //   3. the solver shared by the FEM objects (body meshes / nodes, through their connections; a bone may be in several:
    //      the solvers common to every object, the default solver when it is one of them);
    //   4. the default solver; 5. the only solver of the scene; 6. a new solver (createIfNone).
    // Ambiguous (several solvers selected, objects of different solvers, several solvers and no default): error listing
    // the candidates with their namespace, kFailure. Nothing found and !createIfNone: kNotFound, nothing printed.
    // Solvers are compared by full DAG path (one asset referenced twice), never by short name.
    MStatus resolveSolver(MDGModifier& mod, MStringArray& undoCmds, const MStringArray& objects, const MString& useSolver,
                          bool createIfNone, MString& solverXformOut, MString& solverShapeOut, MStringArray& createdNodes);

    // Solver transforms (full paths) an object belongs to: as a simulated body (tissue, cloth, fat; the mesh, its body node
    // or a FEM node of its chain) and as a bone (a mesh can be a bone of several solvers)
    void solversOfBody(const MString& object, MStringArray& simXforms, MStringArray& boneXforms);

    // tCache of a solver: transform <xf>Cache + tCache <xf>CacheShape under the solver transform,
    // tCache.oCache -> sofaSolverShape.iCache. A solver that already has one keeps it (cacheOut = the existing tCache).
    MStatus addCache(MStringArray& undoCmds, const MString& solverXform, MString& cacheOut, MStringArray& createdNodes);

    // Creates tSolverTransform + sofaSolverShape + connections. Set as defaultSolver.
    MStatus createSolver(MDGModifier& mod, MStringArray& undoCmds,
                          MString& solverXformOut, MString& solverShapeOut,
                          MStringArray& createdNodes);

    // The tSolverDraw of a solver (child of the solver transform xf, sh.oDraw -> iDraw, hidden from the channel box).
    // Created only when no tSolverDraw is connected to sh.oDraw; a tSolverDraw of the solver left unconnected is connected
    // again instead. Returns true when it repaired something; a created node is appended to createdNodes, a reconnected
    // one is not. Shared by createSolver and repairSolverRigs: there is one copy of the wiring.
    bool ensureSolverDraw(const MString& xf, const MString& sh, MStringArray& createdNodes);

    // The tSolverRunup of a solver (<xf>Runup / <xf>RunupShape under xf, oRunup -> sh.iRunup). Created only when
    // sh.iRunup has no source; an unconnected tSolverRunup of the solver is connected again, an empty <xf>Runup transform
    // left by a deleted tSolverRunup is reused. Returns true when it repaired something (createdNodes as for the draw).
    // A solver without a runup keeps the neutral runup (iRunup defaults), so this never changes a result.
    bool ensureSolverRunup(const MString& xf, const MString& sh, MStringArray& createdNodes);

    // ---- Collision sets (docs/theory/overrides_and_probes.rst) ----
    // The master set of a solver (tSet <xf>_ozMaster, master = 1, rule "@all" = the reference default {0}), wired to
    // sofaSolverShape.iSets. "": the solver has none connected (a scene from before the sets keeps the legacy collisionSets).
    MString findMaster(const MString& solverShape);

    enum MasterRepair { kMasterPresent = 0, kMasterReconnected, kMasterCreated, kMasterMissing };
    // Present: nothing done. A master of the solver that lost its connection (named <xf>_ozMaster, or the parent of a
    // wired set) is connected again, never doubled. None and createIfMissing: a new one is created in the namespace of
    // the solver (undoCmds, when given, gets its deletion) and appended to createdNodes. No master and !createIfMissing:
    // kMasterMissing. Shared by createSolver and repairSolverRigs; a rule that exists is never rewritten.
    MasterRepair ensureSolverMaster(const MString& xf, const MString& sh, MStringArray& createdNodes,
                                    MStringArray* undoCmds = nullptr, bool createIfMissing = true);

    // The solver a set command acts on: resolveSolver without creating one (kNotFound, nothing printed, when there is none;
    // kFailure with an error when it is ambiguous). Used by -set, -setRepair, -setFromCollisionSets, -remove and femSetQuery.
    MStatus resolveSetSolver(const MStringArray& objects, MString& xf, MString& sh, const MString& useSolver = MString());

    // A solver without master gets one with its bodies in it (-setFromCollisionSets on a scene from before the sets);
    // a master that only lost its connection is connected again. Returns what was done. undoCmds may be null.
    MasterRepair createMasterWithBodies(const MString& xf, const MString& sh, MStringArray& createdNodes,
                                        MStringArray* undoCmds);

    // fem -set: a tSet named `name` (default collisionSet), nested in `parent` (default: the master), holding the objects
    // (transforms or shapes; Maya expands a set given as an object to its members), wired to iSets. setOut = its name.
    MStatus createSet(MStringArray& undoCmds, const MString& solverShape, const MString& name, const MString& parent,
                      const MStringArray& objects, MString& setOut, MStringArray& createdNodes);

    // fem -attributeOverride: a tAttributeOverride named `name` (default attributeOverride, the namespace of the solver is
    // added), wired to the next free iOverrides[k] of the solver. nodeOut = its name.
    MStatus createAttributeOverride(MStringArray& undoCmds, const MString& solverShape, const MString& name,
                                    MString& nodeOut, MStringArray& createdNodes);
    // fem -overrideAttr: adds the dynamic attribute "<nodeType>_<longName>" of `spec` ("tFiber.excitation") to the override
    // node when missing (default = the table default) and sets it when hasValue. finalValue = the value after the call.
    MStatus setOverrideAttr(MStringArray& undoCmds, const MString& node, const MString& spec, bool hasValue, double value,
                            double& finalValue);
    // fem -overrideAttrRemove: deletes that dynamic attribute
    MStatus removeOverrideAttr(MStringArray& undoCmds, const MString& node, const MString& spec);

    // fem -overrideController: the tOverrideController of the solver (full path of the shape in ctrlOut), created under the
    // transform of the tSolverRunup when the solver has none (docs/theory/overrides_and_probes.rst).
    MStatus ensureOverrideController(MStringArray& undoCmds, const MString& solverXform, const MString& solverShape,
                                     MString& ctrlOut, MStringArray& createdNodes);
    // fem -overrideConnect: element of the controller for the override (created with the current weight, alias = name of the
    // override), the animation of the weight moved onto it, element -> weight. A kept element is connected again. aliasOut = alias.
    MStatus connectOverride(MStringArray& undoCmds, const MString& node, MString& aliasOut, MStringArray& createdNodes);
    // fem -overrideDisconnect: element -> weight broken, element (value, alias, keys) kept, the weight keeps its current value.
    MStatus disconnectOverride(MStringArray& undoCmds, const MString& node);

    // fem -dampingProbe: a tDampingProbe (transform at the world root + shape) bound to the closest point of the bone mesh
    // to worldPoint, wired to time, startFrame, the solver matrix and world scale, and to the next free iProbes[k] of the
    // solver. nodeOut = the transform (the name the dampingRule cites).
    MStatus createDampingProbe(MStringArray& undoCmds, const MString& solverXform, const MString& solverShape, const MString& name,
                               const MDagPath& boneMesh, const MPoint& worldPoint, MString& nodeOut, MStringArray& createdNodes);
    // fem -probeBind: (re)binds to the closest point of boneMesh (null = the wired one) to worldPoint (null = where the probe is)
    MStatus bindDampingProbe(MStringArray& undoCmds, const MString& probe, const MDagPath* boneMesh, const MPoint* worldPoint);
    // fem -probeCalibrate: measures [first, last] without moving the time, sets thresholdMax = max and thresholdMin = median.
    // result = [min, median, max] of the measure.
    MStatus calibrateDampingProbe(MStringArray& undoCmds, const MString& probe, int first, int last, MDoubleArray& result);

    // ---- Solver links (tSolverLink, docs/theory/solver_links.rst) ----
    // fem -link A B: objA / objB = a solver transform, its sofaSolverShape, or a body of the solver. Creates a tSolverLink
    // (name: `name`, else <A>_<B>_link, in the current namespace), shape.message -> solverA / solverB, oLink -> iLinks[k] of
    // both shapes. Refused (error, kFailure): same solver, A and B in a same chain (directly or through other solvers),
    // locked iLinks / refused connection. A link already joining the two shapes is returned (existing = true, warning).
    // syncSubsteps: A.substeps -> B.substeps; syncRunup: the source of A.iRunup also feeds B.iRunup (B's own connections to
    // iRunup are replaced); both are recorded in link.syncConnections for -unlink. linkOut = the link (unique name).
    MStatus createSolverLink(MStringArray& undoCmds, const MString& objA, const MString& objB, const MString& name,
                             bool syncSubsteps, bool syncRunup, MString& linkOut, bool& existing, MStringArray& createdNodes);
    // fem -unlink: objects = [link] (or [solver] holding exactly one link), or [A, B]. Deletes the link and undoes its syncs,
    // everything through `mod` (the caller's modifier: the undo gives it all back).
    MStatus removeSolverLink(MDGModifier& mod, const MStringArray& objects, MString& removedOut);
    // fem -link -query: the links (unique names) of the solvers named by the objects, every link of the scene when none
    // of the objects is a solver or a body.
    MStatus querySolverLinks(const MStringArray& objects, MStringArray& out);

    // fem -setRepair: the master and every set reached through the wired ones join iSets; reconnected = number of sets
    // connected again. diagnostics (when given) receives the messages of the compiled sets, "info: ", "warning: " or "error: " first.
    MStatus repairSets(MStringArray& undoCmds, const MString& solverXform, const MString& solverShape,
                       MStringArray* diagnostics, int& reconnected);

    // fem -setFromCollisionSets: the integers of collisionSets become one set <xf>_collisionSet_<k> per integer (child of
    // the master, rule "+<itself>", members = the bodies carrying k), the master rule becomes "", every collisionSets goes
    // back to "0" and out of the channel box. All bodies at {0}: nothing is done. The compiled pair matrix is compared
    // with share() of the old integers on every pair of bodies; a difference undoes everything and fails.
    // nSetsOut = sets created. Undo commands are appended to undoCmds.
    MStatus migrateCollisionSets(MStringArray& undoCmds, const MString& solverXform, const MString& solverShape,
                                 int& nSetsOut, MStringArray& createdNodes);

    // Scene open, import and reference (plugin_main callbacks): gives every sofaSolverShape of the scene, referenced ones
    // included, the parts it lacks (tSolverDraw, tSolverRunup, master collision set, migrated from collisionSets). The recreated nodes go into the namespace of the solver.
    // One displayInfo per recreated element. Not undoable (file callback).
    void repairSolverRigs();

    // Creates the full tissue chain: tGeo -> tTissue -> tTets(deformer) -> tMaterial(deformer)
    // and connects tMaterial.oGeo -> solverShape.iGeo[]. Detects duplicates (warning + skip).
    MStatus buildTissueChain(MDGModifier& mod, MStringArray& undoCmds,
                              const MString& meshShape, const MString& meshTransform,
                              const MString& solverXform, const MString& solverShape,
                              MStringArray& createdNodes);

    // One tissue body made of several meshes (fem -tissue -parts, docs/theory/fat.rst): the source
    // meshes keep a tSplit each, a tPart combines their rest shapes into the sim mesh <first>_partsSim, which carries an
    // ordinary tissue chain (one tGeo / tTets / base tMaterial, one embedder slot).
    MStatus buildTissueChainParts(MDGModifier& mod, MStringArray& undoCmds,
                                   const MStringArray& meshShapes, const MStringArray& meshTransforms,
                                   const MString& solverXform, const MString& solverShape,
                                   MStringArray& createdNodes);

    // Fat layer (docs/theory/fat.rst): a two-part body (part 0 = inner, part 1 = outer: sim mesh <outer>_fatSim
    // made by a tPart) plus a tFat node reading both rest shapes, wired to tGeo.iFatData. Tet size defaults to 2 x the median thickness:
    // coarse tets embedding both surfaces, as the reference fats (no caps to model).
    MStatus buildFatChain(MDGModifier& mod, MStringArray& undoCmds,
                          const MString& innerShape, const MString& innerTransform,
                          const MString& outerShape, const MString& outerTransform,
                          const MString& solverXform, const MString& solverShape,
                          MStringArray& createdNodes);

    // Fat layer without a modelled inner (docs/theory/fat.rst): the inner <outer>_fatInner is
    // projected from the outer onto the target meshes (muscles, bones; at least one) by a tFatProject deformer at the
    // head of the inner's stack (input[0] <- outer rest, outputGeometry[0] -> inner deformers, oMesh -> inner
    // Orig.inMesh), after buildFatChain(inner, outer) unchanged.
    // No target given: every tissue (not a fat) and bone declared in the scene (femQuery).
    MStatus buildProjectedFatChain(MDGModifier& mod, MStringArray& undoCmds,
                                   const MString& outerShape, const MString& outerTransform,
                                   const MStringArray& targetTransforms,
                                   const MString& solverXform, const MString& solverShape,
                                   MStringArray& createdNodes);

    // tFatProject of a fat given by the node itself or its inner / outer mesh, "" when none
    MString findFatProject(const MString& name);

    // Outer and inner transforms of a tFatProject ("" when not wired)
    void fatProjectMeshesPublic(const MString& fatProject, MString& outerXform, MString& innerXform);

    // tFat of a name: the node itself, a tFatProject, or a mesh of the fat ("" when not found)
    MString findFat(const MString& name);

    // tRetopo of a name (docs/theory/fat.rst "Retopo"): the node itself, the one downstream of a tFatProject, of a tFat or of a mesh of
    // the fat, or the one a plain mesh feeds / is fed by ("" when none). retopoFatProject: the tFatProject feeding a tRetopo.
    MString findRetopo(const MString& name);
    MString retopoFatProject(const MString& retopo);
    // The tRetopo of a projected fat (created when absent: oProjected -> inMesh, lift limit, projection kind, rest = the outer, the
    // closest point map back to the projection, the consumers of oMesh / outputGeometry[0] moved to its light mesh; empty topology =
    // the projection as it is). Refused in source mode. Everything goes through `mod` (one undo).
    MStatus insertFatRetopo(MDGModifier& mod, const MString& fatProject, MString& retopoOut);
    // The tRetopo of a plain mesh: inMesh <- its shape, inMatrix <- its world matrix, rest = its Orig, the light mesh as a new mesh <mesh>_retopo at the root
    MStatus createMeshRetopo(MStringArray& undoCmds, const MString& mesh, MString& retopoOut, MString& outXformOut);

    // tTets of a name: the node, or the tTets of a mesh stack (a source of a combined body -> its sim mesh); "" if none
    MString findTets(const MString& name);

    // Range of a source mesh in the sim mesh of its combined body (tPart): sim mesh transform and vertex offset. False
    // (simXform = the mesh, offset 0) when the mesh is not a source of a tPart.
    bool sourceRangeInSim(const MString& meshXform, MString& simXform, int& offset);

    // State of one part of a multi-mesh body (tPart) before the topology of its source mesh changes (fem -fatRetopo,
    // relink): range in the sim mesh and world points of that range. tpart "" = the mesh is not a part of a body.
    struct PartSnapshot
    {
        MString     tpart;
        int         part   = -1;
        int         offset = 0, count = 0, total = 0;
        MIntArray   counts;   // partCounts when taken
        MPointArray pts;      // world points of the part (empty: the combined mesh was not available)
    };
    PartSnapshot snapshotPart(const MString& tpart, int part);
    PartSnapshot snapshotPartOfSource(const MString& sourceXform);
    // After the part went from snap.count to newCount vertices: partCounts of the tPart updated, and every map of the sim
    // mesh stack (weightList of tTets / tMaterial / tFiber / tRestShape / tCollisionMap / tAttachment, tFiber.endPoints)
    // rewritten: the range of the part by closest vertex of its old shape, the other ranges as they are. The commands
    // that restore the old state are added to undoCmds (appended in run order for a reverse replay).
    MStatus remapPartMaps(const PartSnapshot& snap, int newCount, MStringArray& undoCmds);

    // fem -fatInner / -fatOuter <fat> [mesh]: give a fat that lost its inner (side 0) or outer (side 1) a new mesh,
    // keeping the body (tets, materials, tFat settings). The inner of a projected fat is regenerated (no mesh).
    MStatus relinkFatMesh(MStringArray& undoCmds, const MString& fat, int side, const MString& mesh,
                          const MString& solverShape, MStringArray& createdNodes);

    // Locks (true: the tFatProject of every inner stack) or unlocks (false: all) the tFatProject nodes: a command that
    // deletes or restores one through a modifier (bake, undo / redo) unlocks first and locks again after.
    void setFatProjectLock(const MString& fatProject, bool lock);   // one node, by the API
    void setFatProjectLocks(bool lock);

    // Add / remove targets of a tFatProject (rest mesh + captured world matrix)
    MStatus addFatTargets(MStringArray& undoCmds, const MString& fatProject, const MStringArray& targetTransforms);
    MStatus removeFatTargets(MStringArray& undoCmds, const MString& fatProject, const MStringArray& targetTransforms);
    // Removes the enabled targets reached by fewer than minHits projected vertices (tFatProject.oTargetHits), undoable;
    // `removed` / `kept`: counts (docs/theory/fat.rst)
    MStatus pruneFatTargets(MStringArray& undoCmds, const MString& fatProject, int minHits, int& removed, int& kept);
    // Automatic attachments (docs/theory/fat.rst): one sliding tAttachment (stiffness 5e6) inner -> target per simulated target
    // reached by at least minHits projected vertices (ray / closest). Source weights written on the inner directly:
    // hit x (1 - depthMap) x valley ramp (0 beyond offset x offsetMap + 0.1 cm from the target, linear over 0.5 cm). An
    // existing attachment between the inner and a target is repainted. `attached`: attachments created or repainted.
    MStatus autoAttachFat(MStringArray& undoCmds, const MString& fatProject, const MString& solverShape, int minHits,
                          MStringArray& createdNodes, int& attached);

    // Sculpt of a projected fat (it acts on the light mesh of its tRetopo, after the retopo). Extract: copy of the current light mesh
    // (sculpt included) as <outer>_fatInnerSculpt, no history. Sculpt: connects mesh.outMesh / worldMatrix -> tRetopo.iSculpt /
    // iSculptMatrix (live) after capturing the light mesh in sculptCapture (offset mode); a vertex count other than the light
    // mesh's is an error. SculptRemove: disconnects it (the mesh stays). The fat must have a tRetopo (the command inserts one in
    // passthrough).
    MStatus extractFatSculpt(MStringArray& undoCmds, const MString& fatProject, MString& meshOut);
    MStatus connectFatSculpt(MStringArray& undoCmds, const MString& fatProject, const MString& mesh);
    MStatus removeFatSculpt(MStringArray& undoCmds, const MString& fatProject);

    // Bake: the inner Orig keeps the current geometry, tFatProject leaves the outer stack and is deleted (the targets
    // and the sculpt mesh stay). Done through wireMod (connections) then deleteMod (the node; a modifier cannot mix
    // both), undone by deleteMod.undoIt() then wireMod.undoIt(); innerOrig / meshData let the caller set the geometry
    // again on redo (setFatInnerGeometry).
    MStatus bakeFatProject(MDGModifier& wireMod, MDGModifier& deleteMod, const MString& fatProject,
                           MObject& innerOrig, MObject& meshData);
    MStatus setFatInnerGeometry(const MObject& innerOrig, const MObject& meshData);

    // fem -fatProjectInner ): a fat with a modelled inner projected from a hidden copy of that inner
    // (<inner>_fatSource -> tFatProject.iSource, at the head of the outer stack, oMesh -> inner Orig): topology and
    // paints kept. Off: fem -fatProjectInnerRemove (bake + the modelled geometry back).
    MStatus projectModelledFatInner(MStringArray& undoCmds, const MString& fatOrMesh, const MStringArray& targetTransforms,
                                    const MString& solverXform, MStringArray& createdNodes);

    // Inner model (docs/theory/fat.rst): the fat inner is a modelling step. A model mesh (no FEM node,
    // optionally a tFatProject as history: oMesh -> its inMesh) feeds the inner Orig (model outMesh -> Orig.inMesh, the
    // head of the FEM chain); Delete History on the model freezes it, the link stays.
    // A model: a mesh named *_model, or whose visible shape is fed by a tFatProject, and not simulated itself.
    bool isFatInnerModel(const MString& meshTransform);
    // fem -fatInnerModel fat: the projected inner leaves the simulation asset. <inner>_model (world rest, same topology
    // and vertex order) takes the tFatProject as history, the tFatProject leaves the inner stack, the model feeds the
    // inner Orig. Undo: the projected fat back, the model deleted.
    MStatus extractFatInnerModel(MStringArray& undoCmds, const MString& fatProject, MString& modelOut);
    // fem -fat model outer: the FEM inner, a plain copy of the model named after it (without _model, else + _fem),
    // created before buildFatChain; then linkFatInnerModel wires model outMesh -> its Orig.inMesh
    MStatus createFatInnerFromModel(MStringArray& undoCmds, const MString& modelXform, MString& innerShape,
                                    MString& innerXform);
    MStatus linkFatInnerModel(const MString& modelXform, const MString& innerXform);
    // fem -fatCreateInner outer targets (Create Inner, modelling, no solver): the projection + retopo of a tFatProject
    // as a plain mesh <outer>_fatInner, or, with history, <outer>_fatInner_model fed live by the tFatProject (settings,
    // retopo, maps on the node; fem -fat <model> outer then builds the fat).
    MStatus createFatInner(MStringArray& undoCmds, const MString& outerShape, const MString& outerTransform,
                           const MStringArray& targetTransforms, bool history, int backend, MString& meshOut,
                           MString& fatProjectOut);
    // The FEM inner Orig fed by the model mesh of a tFatProject ("" when its oMesh feeds no model, or the model no fat):
    // a retopo would change the topology of the simulated inner
    MString fatProjectFemInner(const MString& fatProject);

    // Creates the cloth chain: tGeo -> tCloth -> tMaterial(deformer) and connects tMaterial.oGeo -> solverShape.iGeo[].
    // No tTets: the cloth is simulated directly on the mesh vertices (tEmbedder in identity mode).
    MStatus buildClothChain(MDGModifier& mod, MStringArray& undoCmds,
                             const MString& meshShape, const MString& meshTransform,
                             const MString& solverXform, const MString& solverShape,
                             MStringArray& createdNodes);

    // Creates the bone chain: tGeo -> tBone and connects tBone.oGeo -> solverShape.iGeo[].
    MStatus buildBone(MDGModifier& mod, MStringArray& undoCmds,
                       const MString& meshShape, const MString& meshTransform,
                       const MString& solverXform, const MString& solverShape,
                       MStringArray& createdNodes);

    // Adds a tMaterial in the mesh chain, after the last existing tMaterial
    // but before any future fiber/attachment. Inserted in the deformer stack and the payload chain.
    // Order in the graph guaranteed: material[n] inserted before fiber/attachment.
    MStatus addMaterial(MDGModifier& mod, MStringArray& undoCmds,
                         const MString& meshShape, const MString& meshTransform,
                         const MString& solverShape,
                         MStringArray& createdNodes);

    // Glue layer (fem -material -glue, docs/theory/contacts.rst "Adhesive contacts"): the layer just made by addMaterial takes
    // the values of the tMaterial it follows (the layers mix every property: only the glue may differ), its weights are set to
    // 0 on every vertex (paint 1 where it sticks) and its glue to 1 x 10^3 Pa. Undone with the node (attribute values only).
    void initGlueLayer(const MString& layer, const MString& meshTransform);

    // Adds a tCollisionMap (painted map that cuts contacts: created at 0 = collides, painted 1 = no contact)
    // after the last payload node of the tissue. Refuses a cloth. Several maps per body are possible (max).
    MStatus addCollisionMap(MDGModifier& mod, MStringArray& undoCmds,
                             const MString& meshShape, const MString& meshTransform,
                             const MString& solverShape,
                             MStringArray& createdNodes);

    // Adds a tFiber after the last payload node of the tissue (tMaterial or tFiber).
    // Automatic endPoints: 0.5 everywhere, 0 and 1 on the farthest pair of vertices.
    MStatus addFiber(MDGModifier& mod, MStringArray& undoCmds,
                      const MString& meshShape, const MString& meshTransform,
                      const MString& solverShape,
                      MStringArray& createdNodes);

    // Resolves a tFiber from a tFiber node or a mesh carrying exactly one fiber.
    MStatus resolveFiber(const MString& name, MString& fiber);

    // True when name is a nurbsCurve shape or a transform carrying one (no error displayed).
    bool isCurve(const MString& name);

    // Creates (or reuses) a tLineOfAction, connects the curves to it (worldSpace[0]) and drives the fibers with it.
    // One line of action can drive several fibers; a fiber is driven by one line of action at most (connecting
    // another one replaces it). Reused: loa when given, else the line of action of the first fiber that has one.
    // Connections: curve.worldSpace[0] -> curves[i], solverXform.oSolverParams -> iSolverParams,
    // solverShape.integrator -> iIntegrator, oLineOfActionData -> fiber.iLineOfActionData.
    // Never writes to tFiber.excitation.
    MStatus addLineOfAction(MDGModifier& mod, MStringArray& undoCmds,
                             const MStringArray& fibers, const MStringArray& curves,
                             const MString& solverXform, const MString& solverShape,
                             MStringArray& createdNodes, const MString& weightPlug = MString(),
                             const MString& loa = MString());
    // non-empty weightPlug: the LOA (Ratio mode forced) drives this scalar plug (weight of a tRestShape)
    // via oExcitation, without a fiber.

    // Adds a tRestShape to the tissue: creates the tissue single node or adds targets.
    // targets: target meshes (weight 1, alias = transform name). resultNode = name of the tRestShape.
    MStatus addRestShape(MStringArray& undoCmds, const MString& tissue, const MStringArray& targets,
                          const MString& solverShape, MStringArray& createdNodes, MString& resultNode);

    // Removes targets (non-compacted indices, alias removed).
    MStatus removeRestShapeTargets(MStringArray& undoCmds, const MString& tissue, const MStringArray& targets,
                                    MString& resultNode);

    // Removes the targets whose target[i] has no incoming connection any more.
    MStatus removeRestShapeDisconnected(MStringArray& undoCmds, const MString& tissue, MString& resultNode);

    // Deletes a tRestShape and reconnects the payload chain (upstream.oGeo -> downstream).
    MStatus removeRestShapeNode(MStringArray& undoCmds, const MString& node);

    // Creates a degree 1 curve with 2 CVs (world centroids of the vertices with in <= 0.1 and out >= 0.9 of endPoints).
    MStatus createLineOfActionCurve(MStringArray& undoCmds, const MString& fiberOrMesh, MString& curveOut);

    // Creates a tRivetToBone on a curve (shape or transform), immediate bind of the CVs on the bone mesh.
    // empty boneMesh: unlinked rivet (free CV, to link afterwards with linkRivets). empty locatorName: <curve>_tRivet.
    MStatus addRivetToBone(MStringArray& undoCmds, const MString& curveShape, const MIntArray& cvs,
                            const MString& boneMesh, MStringArray& createdNodes,
                            const MString& locatorName = MString());

    // One rivet on the first and one on the last CV of each curve (locators <curve>_tRivetIn / _tRivetOut).
    // Each end is linked to the closest mesh of meshes; empty meshes: unlinked rivets.
    MStatus addRivetCurveEnds(MStringArray& undoCmds, const MStringArray& curves, const MStringArray& meshes,
                               MStringArray& createdNodes);

    // fem -rivetToBone: one rivet per CV (locator <curve>_tRivet<cv>), linked to the closest mesh of meshes (empty:
    // unlinked rivets). CVs held by a rivet already are skipped.
    MStatus addRivetsOnCvs(MStringArray& undoCmds, const MString& curveShape, const MIntArray& cvs,
                           const MStringArray& meshes, MStringArray& createdNodes);

    // Links (or re-links) rivets (tRivetToBone, tRivet locators or curves) to a mesh, the CVs stay where they are
    // (handle baked into the CVs). At the startFrame only. linked += linked rivets.
    MStatus linkRivets(MStringArray& undoCmds, const MStringArray& objects, const MString& mesh, MStringArray& linked);

    // Update of the rivets on their bone (handle baked, anchor recomputed):
    //  kKeepLinkVertex   : CV kept in place, linked to the closest vertex (bindVertices)
    //  kSnapClosestPoint : CV projected onto the closest surface point, linked to that point
    //  kSnapVertex       : CV placed on the closest vertex and linked to that vertex
    // empty objects: all linked rivets. At the startFrame only.
    enum RivetUpdateMode { kKeepLinkVertex = 0, kSnapClosestPoint = 1, kSnapVertex = 2 };
    MStatus updateRivets(MStringArray& undoCmds, const MStringArray& objects, RivetUpdateMode mode,
                          MStringArray& updated);

    // Creates the tRivetLocator locator (handle) of the given rivets (tRivetToBone nodes and / or curves) that have none.
    // Empty list or without rivet: all rivets without a locator. createdNodes += locator transforms.
    MStatus addRivetLocators(MStringArray& undoCmds, const MStringArray& objects, MStringArray& createdNodes);

    // Deletes the given rivets (and their locator) designated by a tRivetToBone node, a tRivet locator or a curve.
    // Returns the number deleted.
    int removeRivets(const MString& object);

    // Creates a tAttachment between source mesh and target mesh (or tMaterial/tBone node).
    // target_is_bone is detected automatically (tBone in the chain).
    MStatus addAttachment(MDGModifier& mod, MStringArray& undoCmds,
                           const MString& srcMeshTransform,
                           const MString& tgtNode,
                           const MString& solverShape,
                           MStringArray& createdNodes);

    // Creates a tEmbedder (deformer) on the mesh and connects solverShape.oSolved -> tEmbedder.iSolved.
    // Error if a tEmbedder is already connected to this (solver, mesh).
    MStatus addEmbedder(MDGModifier& mod, MStringArray& undoCmds,
                         const MString& meshTransform,
                         const MString& solverShape,
                         MStringArray& createdNodes);

    // Maya fields. tTissue / tCloth of a mesh (followed from its own tGeo, never listHistory), empty if none.
    MString findBodyNode(const MString& meshTransform);

    // One tFieldAdaptor per field shape: <field>.message -> adaptor.field, adaptor.outField -> <body>.fields[nextFree].
    // An existing adaptor of the field is reused; a body already fed by it is skipped. adaptorsOut = adaptor names.
    MStatus connectFields(MStringArray& undoCmds, const MStringArray& fieldShapes, const MStringArray& bodyNodes,
                           MStringArray& adaptorsOut);

    // Subtissues: parent tTissue.oChildTissue -> child tTissue.iParentTissue. Both meshes must have
    // a tissue of the same solver; a cycle is refused; an already parented child is re-parented. childNodesOut = child tTissue.
    MStatus addSubtissue(MStringArray& undoCmds, const MString& parentMesh, const MStringArray& childMeshes,
                          MStringArray& childNodesOut);
    MStatus removeSubtissue(MStringArray& undoCmds, const MStringArray& childMeshes, MStringArray& childNodesOut);

    // While alive, the MEL commands of fem_builder that change the scene run through mod (commandToExecute, then doIt):
    // mod.undoIt() reverts them all (fem -remove). Scopes nest.
    class MelModifierScope
    {
    public:
        explicit MelModifierScope(MDGModifier& mod);
        ~MelModifierScope();
    private:
        MDGModifier* m_previous;
    };

    // Deletes all FEM nodes associated with the mesh (tGeo, tTissue, tTets, tMaterial,
    // tBone, tAttachment, tEmbedder). Does not touch the solver. Every change goes through mod (mod.undoIt() restores).
    MStatus removeMesh(MDGModifier& mod, MStringArray& undoCmds,
                        const MString& meshShape, const MString& meshTransform,
                        const MString& solverShape);

    // Deletes the whole FEM rig of the solver: all connected nodes + the solver itself. Through mod, like removeMesh.
    MStatus removeAll(MDGModifier& mod, MStringArray& undoCmds,
                       const MString& solverXform, const MString& solverShape);

    // Utility: returns the name of the child sofaSolverShape of a tSolverTransform.
    MString getSolverShape(const MString& solverXform);

    // Utility: returns the name of the first tMaterial (last in the payload chain,
    // before fiber/attachment) connected to the solverShape from this mesh.
    MString getLastMaterial(const MString& meshTransform, const MString& solverShape);

    // Utility: safe node name (replaces special characters with _).
    MString safeName(const MString& meshName);

    // Oz id pass (OzBodyId): (tGeo.ozId, tEmbedder.tissueOzId[slot]) connections missing in the scene, referenced
    // embedders left out.
    std::vector<std::pair<MPlug, MPlug>> embedderIdLinksToMake();
}
