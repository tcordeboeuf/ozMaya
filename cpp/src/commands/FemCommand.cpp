#include "FemCommand.h"
#include "FemBuilder.h"
#include "MeshToolCommands.h"
#include "MeshingCommands.h"
#include "FemGlobals.h"
#include "FEMLog.h"
#include "GeoData.h"
#include "TFatProjectNode.h"
#include "TRetopoNode.h"
#include "TFatNode.h"
#include "TTetsNode.h"
#include "PartMapping.h"
#include "TSetNode.h"
#include "OzBodyId.h"
#include "OzBoneStack.h"
#include "OzMeshSurface.h"
#include "OzCutRules.h"
#include <maya/MItMeshEdge.h>
#include <maya/MPxGeometryFilter.h>
#include <maya/MFnMatrixData.h>
#include <maya/MBoundingBox.h>
#include <maya/MAnimControl.h>
#include <maya/MTime.h>
#include <maya/MDoubleArray.h>
#include <maya/MPointArray.h>
#include <maya/MMatrix.h>
#include <cmath>
#include <cstdio>
#include <memory>
#include "dll_loader/FEMGeomLoader.h"
#include "dll_loader/OzGeomLoader.h"
#include <maya/MFnPluginData.h>

#include <maya/MArgDatabase.h>
#include <maya/MArgList.h>
#include <maya/MSelectionList.h>
#include <maya/MGlobal.h>
#include <maya/MDagPath.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MFnMesh.h>
#include <maya/MFnMeshData.h>
#include <maya/MString.h>
#include <maya/MFnSingleIndexedComponent.h>
#include <maya/MFnNurbsCurve.h>
#include <maya/MFnDagNode.h>
#include <maya/MIntArray.h>
#include <algorithm>
#include <map>
#include <set>
#include <vector>
#include <maya/MStringArray.h>

// -----------------------------------------------------------------------
// Flags
// -----------------------------------------------------------------------

#define kFlagTissue          "-t"
#define kFlagTissueLong      "-tissue"
#define kFlagParts           "-pt"
#define kFlagPartsLong       "-parts"
// "-fat" is 3 characters: it can only be the short name (long names need at least 4)
#define kFlagFat             "-fat"
#define kFlagFatLong         "-fatTissue"
// "-cut" is 3 characters: it can only be the short name (long names need at least 4)
#define kFlagCut             "-cut"
#define kFlagCutLong         "-cutEdges"
#define kFlagCutRegions      "-crg"
#define kFlagCutRegionsLong  "-cutRegions"
#define kFlagCutSeam         "-csm"
#define kFlagCutSeamLong     "-cutSeam"
#define kFlagFatProject      "-fpj"
#define kFlagFatProjectLong  "-fatProject"
#define kFlagFatTarget       "-fta"
#define kFlagFatTargetLong   "-fatTarget"
#define kFlagFatTargetRemove "-ftr"
#define kFlagFatTargetRemoveLong "-fatTargetRemove"
#define kFlagFatInner        "-fin"
#define kFlagFatInnerLong    "-fatInner"
#define kFlagFatOuter        "-fou"
#define kFlagFatOuterLong    "-fatOuter"
#define kFlagFatExtract      "-fex"
#define kFlagFatExtractLong  "-fatExtract"
#define kFlagFatSculpt       "-fsc"
#define kFlagFatSculptLong   "-fatSculpt"
#define kFlagFatSculptRemove "-fsr"
#define kFlagFatSculptRemoveLong "-fatSculptRemove"
#define kFlagFatBake         "-fbk"
#define kFlagFatTargetPrune  "-ftp"
#define kFlagFatTargetPruneLong "-fatTargetPrune"
#define kFlagMinHits         "-mhi"
#define kFlagMinHitsLong     "-minHits"
#define kFlagFatBakeLong     "-fatBake"
#define kFlagFatRetopo       "-frt"
#define kFlagFatRetopoLong   "-fatRetopo"
#define kFlagFatRetopoRemove "-frr"
#define kFlagFatRetopoRemoveLong "-fatRetopoRemove"
#define kFlagFatRetopoMirror "-frm"
#define kFlagFatLock "-fkl"
#define kFlagFatLockLong "-fatLock"
#define kFlagFatUnlock "-fku"
#define kFlagFatUnlockLong "-fatUnlock"
#define kFlagFatProjectInner "-fpi"
#define kFlagFatProjectInnerLong "-fatProjectInner"
#define kFlagFatProjectInnerRemove "-fpr"
#define kFlagFatProjectInnerRemoveLong "-fatProjectInnerRemove"
#define kFlagFatRetopoMirrorLong "-fatRetopoMirror"
#define kFlagFatRetopoNode   "-frn"
#define kFlagFatRetopoNodeLong "-fatRetopoNode"
#define kFlagRetopo          "-rto"
#define kFlagRetopoLong      "-retopo"
#define kFlagRetopoRemove    "-rtx"
#define kFlagRetopoRemoveLong "-retopoRemove"
#define kFlagRetopoMirror    "-rtq"
#define kFlagRetopoMirrorLong "-retopoMirror"
#define kFlagRetopoNode      "-rtn"
#define kFlagRetopoNodeLong  "-retopoNode"
#define kFlagPlainMesh       "-rpm"
#define kFlagPlainMeshLong   "-plainMesh"
#define kFlagFatInnerModel   "-fmd"
#define kFlagFatInnerModelLong "-fatInnerModel"
#define kFlagFatCreateInner  "-fci"
#define kFlagFatCreateInnerLong "-fatCreateInner"
#define kFlagHistory         "-ch"
#define kFlagHistoryLong     "-constructionHistory"
#define kFlagCutPlane        "-cpl"
#define kFlagCutPlaneLong    "-cutPlane"
#define kFlagCutPlaneUpdate  "-cpu"
#define kFlagCutPlaneUpdateLong "-cutPlaneUpdate"
#define kFlagCutPlaneRemove  "-cpx"
#define kFlagCutPlaneRemoveLong "-cutPlaneRemove"
#define kFlagAutoAttach      "-aat"
#define kFlagAutoAttachLong  "-autoAttach"
#define kFlagFatAutoAttach   "-faa"
#define kFlagFatAutoAttachLong "-fatAutoAttach"
#define kFlagComputeBackend  "-cbk"
#define kFlagComputeBackendLong "-computeBackend"
#define kFlagCutDepth        "-cd"
#define kFlagCutDepthLong    "-cutDepth"
#define kFlagCutIndex        "-cix"
#define kFlagCutIndexLong    "-cutIndex"
#define kFlagCloth           "-cl"
#define kFlagClothLong       "-cloth"
#define kFlagBone            "-b"
#define kFlagBoneLong        "-bone"
#define kFlagMaterial        "-m"
#define kFlagMaterialLong    "-material"
#define kFlagGlue            "-glu"
#define kFlagGlueLong        "-glue"
#define kFlagCollisionMap    "-cm"
#define kFlagCollisionMapLong "-collisionMap"
#define kFlagFiber           "-fb"
#define kFlagFiberLong       "-fiber"
#define kFlagRestShape       "-rs"
#define kFlagRestShapeLong   "-restShape"
#define kFlagRemoveTargets   "-rmt"
#define kFlagRemoveTargetsLong "-removeTargets"
#define kFlagRemoveDisc      "-rmd"
#define kFlagRemoveDiscLong  "-removeDisconnected"
#define kFlagPullBack        "-pg"
#define kFlagPullBackLong    "-pullBackGeo"
#define kFlagUserTet         "-ut"
#define kFlagUserTetLong     "-userTetMesh"
#define kFlagRemoveUserTet   "-rut"
#define kFlagRemoveUserTetLong "-removeUserTetMesh"
#define kFlagSmoothing       "-sm"
#define kFlagSmoothingLong   "-smoothing"
#define kFlagLineOfAction    "-loa"
#define kFlagLineOfActionLong "-lineOfAction"
// "-loac" is 4 chars: too long for an MSyntax short name
#define kFlagLoaCurve        "-lac"
#define kFlagLoaCurveLong    "-lineOfActionCurve"
#define kFlagRivetToBone     "-rtb"
#define kFlagRivetToBoneLong "-rivetToBone"
#define kFlagSingleRivet     "-srv"
#define kFlagSingleRivetLong "-singleRivet"
#define kFlagRivetLocator    "-rl"
#define kFlagRivetLocatorLong "-rivetLocator"
#define kFlagRivetEnds       "-rce"
#define kFlagRivetEndsLong   "-rivetCurveEnds"
#define kFlagRivetLink       "-rlk"
#define kFlagRivetLinkLong   "-rivetLink"
#define kFlagRivetUpdate     "-rup"
#define kFlagRivetUpdateLong "-rivetUpdate"
#define kFlagSnapVertex      "-svx"
#define kFlagSnapVertexLong  "-snapVertex"
#define kFlagSnapPoint       "-scp"
#define kFlagSnapPointLong   "-snapOnClosestPoint"
#define kFlagAttachment      "-a"
#define kFlagAttachmentLong  "-attachment"
#define kFlagEmbedder        "-e"
#define kFlagEmbedderLong    "-embedder"
#define kFlagSolver          "-s"
#define kFlagSolverLong      "-solver"
#define kFlagCache           "-ca"
#define kFlagCacheLong       "-cache"
#define kFlagUseSolver       "-us"
#define kFlagUseSolverLong   "-useSolver"
#define kFlagSelectSolver    "-sls"
#define kFlagSelectSolverLong "-selectSolver"
#define kFlagDefaultSolver   "-ds"
#define kFlagDefaultSolverLong "-defaultSolver"
#define kFlagBackend         "-bk"
#define kFlagBackendLong     "-backend"
#define kFlagConnectField    "-cf"
#define kFlagConnectFieldLong "-connectField"
#define kFlagAddSubtissue    "-ast"
#define kFlagAddSubtissueLong "-addSubtissue"
#define kFlagRemoveSubtissue "-rst"
#define kFlagRemoveSubtissueLong "-removeSubtissue"
#define kFlagRemove          "-r"
#define kFlagRemoveLong      "-remove"
// MSyntax: short names are 1-3 chars, long names at least 4 — "-all" can only be the short name
// (as a long name addFlag failed silently and `fem -remove -all` was rejected).
#define kFlagAll             "-all"
#define kFlagAllLong         "-allMeshes"
#define kFlagDebugLevel      "-dl"
#define kFlagDebugLevelLong  "-debugLevel"
#define kFlagHelp            "-h"
#define kFlagHelpLong        "-help"
#define kFlagName            "-n"
#define kFlagNameLong        "-name"
// Collision sets. "-set" is 3 characters: it can only be the short name (long names need at least 4)
#define kFlagSet             "-set"
#define kFlagSetLong         "-setCreate"
#define kFlagSetParent       "-sp"
#define kFlagSetParentLong   "-setParent"
#define kFlagSetRepair       "-srp"
#define kFlagSetRepairLong   "-setRepair"
#define kFlagSetFromCollision     "-sfc"
#define kFlagSetFromCollisionLong "-setFromCollisionSets"
// Attribute overrides (tAttributeOverride, docs/theory/overrides_and_probes.rst)
#define kFlagAttrOverride          "-ao"
#define kFlagAttrOverrideLong      "-attributeOverride"
#define kFlagOverrideAttr          "-oat"
#define kFlagOverrideAttrLong      "-overrideAttr"
#define kFlagOverrideAttrRemove    "-oar"
#define kFlagOverrideAttrRemoveLong "-overrideAttrRemove"
// Override controller (tOverrideController, docs/theory/overrides_and_probes.rst)
#define kFlagOverrideController     "-ocr"
#define kFlagOverrideControllerLong "-overrideController"
#define kFlagOverrideConnect       "-ocn"
#define kFlagOverrideConnectLong   "-overrideConnect"
#define kFlagOverrideDisconnect    "-odc"
#define kFlagOverrideDisconnectLong "-overrideDisconnect"
#define kFlagAttr                  "-at"
#define kFlagAttrLong              "-attr"
#define kFlagValue                 "-val"
#define kFlagValueLong             "-value"
// Damping probes (tDampingProbe, docs/theory/overrides_and_probes.rst)
#define kFlagDampingProbe          "-dpr"
#define kFlagDampingProbeLong      "-dampingProbe"
#define kFlagProbeBind             "-pbn"
#define kFlagProbeBindLong         "-probeBind"
#define kFlagProbeCalibrate        "-pcl"
#define kFlagProbeCalibrateLong    "-probeCalibrate"
#define kFlagPosition              "-pos"
#define kFlagPositionLong          "-position"
#define kFlagRange                 "-rng"
#define kFlagRangeLong             "-range"
// Solver links (tSolverLink, docs/theory/solver_links.rst)
#define kFlagLink                  "-lk"
#define kFlagLinkLong              "-link"
#define kFlagUnlink                "-ulk"
#define kFlagUnlinkLong            "-unlink"
#define kFlagSyncSubsteps          "-sss"
#define kFlagSyncSubstepsLong      "-syncSubsteps"
#define kFlagSyncRunup             "-sru"
#define kFlagSyncRunupLong         "-syncRunup"
#define kFlagLinkQuery             "-qry"
#define kFlagLinkQueryLong         "-query"
// Oz id of the bodies (tGeo.ozId, docs/theory/ozsim.rst)
#define kFlagOzIdCheck             "-oic"
#define kFlagOzIdCheckLong         "-ozIdCheck"
#define kFlagOzIdRepair            "-oir"
#define kFlagOzIdRepairLong        "-ozIdRepair"
#define kFlagOzIdPending           "-oip"
#define kFlagOzIdPendingLong       "-ozIdPending"
// Oz deformers at the tail of the bone stacks (OzBoneStack.h)
#define kFlagBoneStackOrder        "-bso"
#define kFlagBoneStackOrderLong    "-boneStackOrder"

// -----------------------------------------------------------------------

const MString FemCommand::kCommandName = "fem";

void* FemCommand::creator() { return new FemCommand(); }

MSyntax FemCommand::newSyntax()
{
    MSyntax syntax;

    // Flags d'action (bool)
    syntax.addFlag(kFlagTissue,        kFlagTissueLong);
    syntax.addFlag(kFlagParts,         kFlagPartsLong);
    syntax.addFlag(kFlagFat,           kFlagFatLong);
    syntax.addFlag(kFlagCut,           kFlagCutLong);
    syntax.addFlag(kFlagCutPlane,      kFlagCutPlaneLong);
    syntax.addFlag(kFlagCutPlaneUpdate, kFlagCutPlaneUpdateLong);
    syntax.addFlag(kFlagCutPlaneRemove, kFlagCutPlaneRemoveLong);
    syntax.addFlag(kFlagCutRegions,    kFlagCutRegionsLong);
    syntax.addFlag(kFlagCutSeam,       kFlagCutSeamLong, MSyntax::kString);
    syntax.addFlag(kFlagFatProject,    kFlagFatProjectLong);
    syntax.addFlag(kFlagFatTarget,     kFlagFatTargetLong);
    syntax.addFlag(kFlagFatTargetRemove, kFlagFatTargetRemoveLong);
    syntax.addFlag(kFlagFatInner,      kFlagFatInnerLong);
    syntax.addFlag(kFlagFatOuter,      kFlagFatOuterLong);
    syntax.addFlag(kFlagFatExtract,    kFlagFatExtractLong);
    syntax.addFlag(kFlagFatSculpt,     kFlagFatSculptLong);
    syntax.addFlag(kFlagFatSculptRemove, kFlagFatSculptRemoveLong);
    syntax.addFlag(kFlagFatBake,       kFlagFatBakeLong);
    syntax.addFlag(kFlagFatRetopo,     kFlagFatRetopoLong);
    syntax.addFlag(kFlagFatRetopoRemove, kFlagFatRetopoRemoveLong);
    syntax.addFlag(kFlagFatRetopoMirror, kFlagFatRetopoMirrorLong);
    syntax.addFlag(kFlagFatRetopoNode, kFlagFatRetopoNodeLong);
    syntax.addFlag(kFlagRetopo, kFlagRetopoLong);
    syntax.addFlag(kFlagRetopoRemove, kFlagRetopoRemoveLong);
    syntax.addFlag(kFlagRetopoMirror, kFlagRetopoMirrorLong);
    syntax.addFlag(kFlagRetopoNode, kFlagRetopoNodeLong);
    syntax.addFlag(kFlagPlainMesh, kFlagPlainMeshLong);
    syntax.addFlag(kFlagFatLock, kFlagFatLockLong);
    syntax.addFlag(kFlagFatUnlock, kFlagFatUnlockLong);
    syntax.addFlag(kFlagFatProjectInner, kFlagFatProjectInnerLong);
    syntax.addFlag(kFlagFatProjectInnerRemove, kFlagFatProjectInnerRemoveLong);
    syntax.addFlag(kFlagFatInnerModel, kFlagFatInnerModelLong);
    syntax.addFlag(kFlagFatCreateInner, kFlagFatCreateInnerLong);
    syntax.addFlag(kFlagHistory,       kFlagHistoryLong,       MSyntax::kBoolean);
    syntax.addFlag(kFlagFatTargetPrune, kFlagFatTargetPruneLong);
    syntax.addFlag(kFlagMinHits,       kFlagMinHitsLong,       MSyntax::kLong);
    syntax.addFlag(kFlagAutoAttach,    kFlagAutoAttachLong,    MSyntax::kBoolean);
    syntax.addFlag(kFlagFatAutoAttach, kFlagFatAutoAttachLong);
    syntax.addFlag(kFlagComputeBackend, kFlagComputeBackendLong, MSyntax::kString);
    syntax.addFlag(kFlagCutDepth,      kFlagCutDepthLong,      MSyntax::kDouble);
    syntax.addFlag(kFlagCutIndex,      kFlagCutIndexLong,      MSyntax::kLong);
    syntax.addFlag(kFlagCloth,         kFlagClothLong);
    syntax.addFlag(kFlagBone,          kFlagBoneLong);
    syntax.addFlag(kFlagMaterial,      kFlagMaterialLong);
    syntax.addFlag(kFlagCollisionMap,  kFlagCollisionMapLong);
    syntax.addFlag(kFlagGlue,          kFlagGlueLong);
    syntax.addFlag(kFlagFiber,         kFlagFiberLong);
    syntax.addFlag(kFlagRestShape,     kFlagRestShapeLong);
    syntax.addFlag(kFlagRemoveTargets, kFlagRemoveTargetsLong);
    syntax.addFlag(kFlagRemoveDisc,    kFlagRemoveDiscLong);
    syntax.addFlag(kFlagPullBack,      kFlagPullBackLong);
    syntax.addFlag(kFlagSmoothing,     kFlagSmoothingLong,     MSyntax::kLong);
    syntax.addFlag(kFlagUserTet,       kFlagUserTetLong);
    syntax.addFlag(kFlagRemoveUserTet, kFlagRemoveUserTetLong);
    syntax.addFlag(kFlagLineOfAction,  kFlagLineOfActionLong);
    syntax.addFlag(kFlagLoaCurve,      kFlagLoaCurveLong);
    syntax.addFlag(kFlagRivetToBone,   kFlagRivetToBoneLong);
    syntax.addFlag(kFlagSingleRivet,   kFlagSingleRivetLong);
    syntax.addFlag(kFlagRivetLocator,  kFlagRivetLocatorLong);
    syntax.addFlag(kFlagRivetEnds,     kFlagRivetEndsLong);
    syntax.addFlag(kFlagRivetLink,     kFlagRivetLinkLong);
    syntax.addFlag(kFlagRivetUpdate,   kFlagRivetUpdateLong);
    syntax.addFlag(kFlagSnapVertex,    kFlagSnapVertexLong);
    syntax.addFlag(kFlagSnapPoint,     kFlagSnapPointLong);
    syntax.addFlag(kFlagAttachment,    kFlagAttachmentLong);
    syntax.addFlag(kFlagEmbedder,      kFlagEmbedderLong);
    syntax.addFlag(kFlagSolver,        kFlagSolverLong);
    syntax.addFlag(kFlagSelectSolver,  kFlagSelectSolverLong);
    syntax.addFlag(kFlagCache,         kFlagCacheLong);
    syntax.addFlag(kFlagSet,           kFlagSetLong);
    syntax.addFlag(kFlagSetRepair,     kFlagSetRepairLong);
    syntax.addFlag(kFlagSetFromCollision, kFlagSetFromCollisionLong);
    syntax.addFlag(kFlagAttrOverride,  kFlagAttrOverrideLong);
    syntax.addFlag(kFlagOverrideAttr,  kFlagOverrideAttrLong,  MSyntax::kString);   // the tAttributeOverride is the argument
    syntax.addFlag(kFlagOverrideAttrRemove, kFlagOverrideAttrRemoveLong, MSyntax::kString);
    syntax.addFlag(kFlagOverrideController, kFlagOverrideControllerLong);
    syntax.addFlag(kFlagOverrideConnect, kFlagOverrideConnectLong, MSyntax::kString);   // the tAttributeOverride is the argument
    syntax.addFlag(kFlagOverrideDisconnect, kFlagOverrideDisconnectLong, MSyntax::kString);
    syntax.addFlag(kFlagDampingProbe,  kFlagDampingProbeLong);
    syntax.addFlag(kFlagProbeBind,     kFlagProbeBindLong,     MSyntax::kString);   // the tDampingProbe is the argument
    syntax.addFlag(kFlagProbeCalibrate, kFlagProbeCalibrateLong, MSyntax::kString);
    syntax.addFlag(kFlagPosition,      kFlagPositionLong,      MSyntax::kDouble, MSyntax::kDouble, MSyntax::kDouble);
    syntax.addFlag(kFlagRange,         kFlagRangeLong,         MSyntax::kLong, MSyntax::kLong);
    syntax.addFlag(kFlagLink,          kFlagLinkLong);
    syntax.addFlag(kFlagUnlink,        kFlagUnlinkLong);
    syntax.addFlag(kFlagSyncSubsteps,  kFlagSyncSubstepsLong);
    syntax.addFlag(kFlagSyncRunup,     kFlagSyncRunupLong);
    syntax.addFlag(kFlagLinkQuery,     kFlagLinkQueryLong);
    syntax.addFlag(kFlagOzIdCheck,     kFlagOzIdCheckLong);
    syntax.addFlag(kFlagOzIdRepair,    kFlagOzIdRepairLong);
    syntax.addFlag(kFlagOzIdPending,   kFlagOzIdPendingLong);
    syntax.addFlag(kFlagBoneStackOrder, kFlagBoneStackOrderLong);
    syntax.addFlag(kFlagConnectField,  kFlagConnectFieldLong);
    syntax.addFlag(kFlagAddSubtissue,  kFlagAddSubtissueLong);
    syntax.addFlag(kFlagRemoveSubtissue, kFlagRemoveSubtissueLong);
    syntax.addFlag(kFlagRemove,        kFlagRemoveLong);
    syntax.addFlag(kFlagAll,           kFlagAllLong);
    syntax.addFlag(kFlagHelp,          kFlagHelpLong);

    // Flags with a string value
    syntax.addFlag(kFlagDefaultSolver, kFlagDefaultSolverLong, MSyntax::kString);
    syntax.addFlag(kFlagUseSolver,     kFlagUseSolverLong,     MSyntax::kString);
    syntax.addFlag(kFlagBackend,       kFlagBackendLong,       MSyntax::kString);
    syntax.addFlag(kFlagDebugLevel,    kFlagDebugLevelLong,    MSyntax::kString);
    syntax.addFlag(kFlagName,          kFlagNameLong,          MSyntax::kString);
    syntax.addFlag(kFlagSetParent,     kFlagSetParentLong,     MSyntax::kString);
    syntax.addFlag(kFlagAttr,          kFlagAttrLong,          MSyntax::kString);
    syntax.addFlag(kFlagValue,         kFlagValueLong,         MSyntax::kDouble);

    // Target objects (meshes) passed as positional arguments
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);

    return syntax;
}

// -----------------------------------------------------------------------
// doIt / redoIt / undoIt
// -----------------------------------------------------------------------

// Value types of the flags that take values ('s' string, 'b' bool, 'i' int, 'd' double), null for the others
static const char* flagValueTypes(const MString& flag)
{
    static const struct { const char* shortName; const char* longName; const char* types; } kValued[] = {
        {kFlagCutSeam, kFlagCutSeamLong, "s"}, {kFlagHistory, kFlagHistoryLong, "b"},
        {kFlagMinHits, kFlagMinHitsLong, "i"}, {kFlagAutoAttach, kFlagAutoAttachLong, "b"},
        {kFlagComputeBackend, kFlagComputeBackendLong, "s"}, {kFlagCutDepth, kFlagCutDepthLong, "d"},
        {kFlagCutIndex, kFlagCutIndexLong, "i"},
        {kFlagSmoothing, kFlagSmoothingLong, "i"}, {kFlagOverrideAttr, kFlagOverrideAttrLong, "s"},
        {kFlagOverrideAttrRemove, kFlagOverrideAttrRemoveLong, "s"}, {kFlagOverrideConnect, kFlagOverrideConnectLong, "s"},
        {kFlagOverrideDisconnect, kFlagOverrideDisconnectLong, "s"}, {kFlagProbeBind, kFlagProbeBindLong, "s"},
        {kFlagProbeCalibrate, kFlagProbeCalibrateLong, "s"}, {kFlagPosition, kFlagPositionLong, "ddd"},
        {kFlagRange, kFlagRangeLong, "ii"}, {kFlagDefaultSolver, kFlagDefaultSolverLong, "s"},
        {kFlagUseSolver, kFlagUseSolverLong, "s"},
        {kFlagBackend, kFlagBackendLong, "s"}, {kFlagDebugLevel, kFlagDebugLevelLong, "s"},
        {kFlagName, kFlagNameLong, "s"}, {kFlagSetParent, kFlagSetParentLong, "s"},
        {kFlagAttr, kFlagAttrLong, "s"}, {kFlagValue, kFlagValueLong, "d"}};
    for (const auto& f : kValued)
        if (flag == f.shortName || flag == f.longName) return f.types;
    return nullptr;
}

MStatus FemCommand::doIt(const MArgList& args)
{
    // Kept for the redo (an MArgList kept after the doIt does not parse anymore, and one built by hand does not parse its
    // objects): the flags and their values with their type, and the objects (given, else the selection) as selection
    // strings, made the active selection again by the redo (the syntax uses the selection as default objects).
    m_args.clear();
    for (unsigned int i = 0; i < args.length(); ++i)
    {
        MStatus st;
        const MString a = args.asString(i, &st);
        if (!st || a.length() < 2 || a.asChar()[0] != '-') continue;   // an object
        m_args.push_back({'s', a, 0.0});
        const char* types = flagValueTypes(a);
        for (int k = 0; types && types[k] && i + 1 < args.length(); ++k)
        {
            ++i;
            Arg v{types[k], MString(), 0.0};
            if (types[k] == 's') v.s = args.asString(i);
            else if (types[k] == 'b') v.d = args.asBool(i) ? 1.0 : 0.0;
            else if (types[k] == 'i') v.d = args.asInt(i);
            else v.d = args.asDouble(i);
            m_args.push_back(v);
        }
    }
    MSelectionList objects;
    const MSyntax objectSyntax = newSyntax();   // outlives the parser, which keeps a reference to it
    MArgDatabase(objectSyntax, args).getObjects(objects);
    m_selection.clear();
    objects.getSelectionStrings(m_selection);
    return run(args);
}

// Redo = the command again: the undo put the scene back as it was before the doIt, so the same arguments on the same
// objects build the same nodes under the same names
MStatus FemCommand::redoIt()
{
    MSelectionList objects;
    for (unsigned int i = 0; i < m_selection.length(); ++i) objects.add(m_selection[i]);
    MGlobal::setActiveSelectionList(objects);
    MArgList args;
    for (const Arg& a : m_args)
    {
        if (a.type == 's') args.addArg(a.s);
        else if (a.type == 'b') args.addArg(a.d != 0.0);
        else if (a.type == 'i') args.addArg((int)a.d);
        else args.addArg(a.d);
    }
    return run(args);
}

void FemCommand::resetState()
{
    m_undoCmds.clear();
    m_isUndoable = true;
    m_dgMod.reset(new MDGModifier);
    m_dgDeleteMod.reset(new MDGModifier);
    m_dagDeleteMod.reset(new MDagModifier);
    m_hasDgMod = false;
    m_bakeOrig = MObject();
    m_bakeMesh = MObject();
}

MStatus FemCommand::run(const MArgList& args)
{
    resetState();
    MStatus s;
    // newSyntax(), not syntax(): outside the doIt (redo) syntax() lost the object type and the objects did not parse. Kept
    // in a variable for the whole run: the parser keeps a reference to it (a temporary was freed before isFlagSet read it)
    const MSyntax runSyntax = newSyntax();
    MArgDatabase adb(runSyntax, args, &s);
    if (s != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] ") + s.errorString());
        return s;
    }
    s = dispatch(adb);
    // a tGeo built or wired into a solver by this command gets a unique id in it now (-ozIdCheck reports the scene as it is)
    if (s == MS::kSuccess && !adb.isFlagSet(kFlagOzIdCheck) && !adb.isFlagSet(kFlagOzIdPending)
        && !adb.isFlagSet(kFlagBoneStackOrder))
        oz_body_id::repairNow();
    if (s != MS::kSuccess && m_isUndoable)
    {
        // A failed command is not in the undo queue: what it built before the failure is removed now
        FEM_LOG(std::string("[fem] failed, rolling back ") + std::to_string(m_undoCmds.length()) + " undo command(s)");
        undoIt();
        m_undoCmds.clear();
        m_hasDgMod = false;
    }
    return s;
}

MStatus FemCommand::undoIt()
{
    // Replay the undos in reverse order. The undo restores a former state, where a body of an old scene may have been
    // in several collision sets: the one-set-per-body rule is lifted while it runs.
    TSetNode::s_allowSharedBodies = true;
    for (int i = (int)m_undoCmds.length() - 1; i >= 0; --i)
    {
        FEM_LOG(std::string("[fem] undo: ") + m_undoCmds[i].asChar());
        MGlobal::executeCommand(m_undoCmds[i]);
    }
    TSetNode::s_allowSharedBodies = false;
    if (m_hasDgMod)
    {
        FEM_LOG("[fem] undo: modifiers");
        const MStatus s1 = m_dagDeleteMod->undoIt();
        const MStatus s2 = m_dgDeleteMod->undoIt();
        const MStatus s3 = m_dgMod->undoIt();
        if (!s1 || !s2 || !s3)
            MGlobal::displayWarning(MString("[fem] undo incomplete: ") + s1.errorString() + " / " + s2.errorString() + " / "
                                    + s3.errorString());
        fem_builder::setFatProjectLocks(true);   // a restored tFatProject is back in its inner stack
    }
    // a tSet reads the transform of its members through connections it does not depend on (tFat.iInnerMatrix, tGeo):
    // once the connections are restored, every set is recomputed
    MGlobal::executeCommand("{ string $s[] = `ls -type tSet`; if (size($s)) dgdirty $s; }", false, false);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------

MStatus FemCommand::getObjects(const MArgDatabase& adb, MStringArray& outNames)
{
    MSelectionList sel;
    adb.getObjects(sel);

    if (sel.length() == 0)
        MGlobal::getActiveSelectionList(sel);

    for (unsigned int i = 0; i < sel.length(); ++i)
    {
        MDagPath path;
        if (sel.getDagPath(i, path) == MS::kSuccess)
        {
            outNames.append(path.partialPathName());
            continue;
        }
        // DG node (tFiber, tLineOfAction...): no DAG path, use the node name
        MObject node;
        if (sel.getDependNode(i, node) == MS::kSuccess)
            outNames.append(MFnDependencyNode(node).name());
    }
    return MS::kSuccess;
}

MStatus FemCommand::solverFor(const MStringArray& objects, MDGModifier& mod, MString& xf, MString& sh, MStringArray& created)
{
    return fem_builder::resolveSolver(mod, m_undoCmds, objects, m_useSolver, true, xf, sh, created);
}

// -----------------------------------------------------------------------
// dispatch
// -----------------------------------------------------------------------

MStatus FemCommand::dispatch(const MArgDatabase& adb)
{
    m_useSolver = MString();
    if (adb.isFlagSet(kFlagUseSolver)) adb.getFlagArgument(kFlagUseSolver, 0, m_useSolver);
    if (adb.isFlagSet(kFlagSelectSolver)) return doSelectSolver(adb);
    if (adb.isFlagSet(kFlagHelp))         return doHelp();
    if (adb.isFlagSet(kFlagOzIdCheck) || adb.isFlagSet(kFlagOzIdRepair) || adb.isFlagSet(kFlagOzIdPending))
        return doOzId(adb);
    if (adb.isFlagSet(kFlagBoneStackOrder)) return doBoneStackOrder();
    if (adb.isFlagSet(kFlagBackend))      return doBackend(adb);
    if (adb.isFlagSet(kFlagSolver))       return doSolver(adb);
    if (adb.isFlagSet(kFlagCache))        return doCache(adb);
    if (adb.isFlagSet(kFlagSet))          return doSet(adb);
    if (adb.isFlagSet(kFlagSetRepair))    return doSetRepair(adb);
    if (adb.isFlagSet(kFlagSetFromCollision)) return doSetFromCollisionSets(adb);
    if (adb.isFlagSet(kFlagAttrOverride)) return doAttributeOverride(adb);
    if (adb.isFlagSet(kFlagOverrideAttr)) return doOverrideAttr(adb, false);
    if (adb.isFlagSet(kFlagOverrideAttrRemove)) return doOverrideAttr(adb, true);
    if (adb.isFlagSet(kFlagOverrideController)) return doOverrideController(adb);
    if (adb.isFlagSet(kFlagOverrideConnect)) return doOverrideConnect(adb, false);
    if (adb.isFlagSet(kFlagOverrideDisconnect)) return doOverrideConnect(adb, true);
    if (adb.isFlagSet(kFlagLink))         return doLink(adb);
    if (adb.isFlagSet(kFlagUnlink))       return doUnlink(adb);
    if (adb.isFlagSet(kFlagDampingProbe)) return doDampingProbe(adb);
    if (adb.isFlagSet(kFlagProbeBind))    return doProbeBind(adb);
    if (adb.isFlagSet(kFlagProbeCalibrate)) return doProbeCalibrate(adb);
    if (adb.isFlagSet(kFlagCutPlane))     return doCutPlane(adb, 0);
    if (adb.isFlagSet(kFlagCutPlaneUpdate)) return doCutPlane(adb, 1);
    if (adb.isFlagSet(kFlagCutPlaneRemove)) return doCutPlane(adb, 2);
    if (adb.isFlagSet(kFlagCutSeam))      return doCutSeam(adb);
    if (adb.isFlagSet(kFlagCut))          return doCut(adb);
    if (adb.isFlagSet(kFlagCutRegions))   return doCutRegions(adb);
    if (adb.isFlagSet(kFlagFatTarget))    return doFatTarget(adb, false);
    if (adb.isFlagSet(kFlagFatTargetRemove)) return doFatTarget(adb, true);
    if (adb.isFlagSet(kFlagFatTargetPrune)) return doFatTargetPrune(adb);
    if (adb.isFlagSet(kFlagFatAutoAttach)) return doFatAutoAttach(adb);
    if (adb.isFlagSet(kFlagFatInner))     return doFatRelink(adb, 0);
    if (adb.isFlagSet(kFlagFatOuter))     return doFatRelink(adb, 1);
    if (adb.isFlagSet(kFlagFatExtract))   return doFatSculpt(adb, 0);
    if (adb.isFlagSet(kFlagFatSculpt))    return doFatSculpt(adb, 1);
    if (adb.isFlagSet(kFlagFatSculptRemove)) return doFatSculpt(adb, 2);
    if (adb.isFlagSet(kFlagFatBake))      return doFatSculpt(adb, 3);
    if (adb.isFlagSet(kFlagRetopo))       return doRetopo(adb, 0, false);
    if (adb.isFlagSet(kFlagRetopoRemove)) return doRetopo(adb, 1, false);
    if (adb.isFlagSet(kFlagRetopoMirror)) return doRetopo(adb, 2, false);
    if (adb.isFlagSet(kFlagRetopoNode))   return doRetopo(adb, 3, false);
    // aliases of the retopo of a fat (scripts and menus of the time the retopo was a setting of tFatProject)
    if (adb.isFlagSet(kFlagFatRetopo))    return doRetopo(adb, 0, true);
    if (adb.isFlagSet(kFlagFatRetopoRemove)) return doRetopo(adb, 1, true);
    if (adb.isFlagSet(kFlagFatRetopoMirror)) return doRetopo(adb, 2, true);
    if (adb.isFlagSet(kFlagFatRetopoNode)) return doRetopo(adb, 3, true);
    if (adb.isFlagSet(kFlagFatLock) || adb.isFlagSet(kFlagFatUnlock))
    {
        // Lock / unlock of a tFatProject by the API, not undoable: the undo cmds of other fem commands use it, because the
        // lockNode MEL command (undoable) run from an undoIt / redoIt corrupts Maya (crash in file -rename)
        m_isUndoable = false;
        MStringArray nodes;
        getObjects(adb, nodes);
        for (unsigned int i = 0; i < nodes.length(); ++i) fem_builder::setFatProjectLock(nodes[i], adb.isFlagSet(kFlagFatLock));
        return MS::kSuccess;
    }
    if (adb.isFlagSet(kFlagFatProjectInner)) return doFatProjectInner(adb, false);
    if (adb.isFlagSet(kFlagFatProjectInnerRemove)) return doFatProjectInner(adb, true);
    if (adb.isFlagSet(kFlagFatInnerModel)) return doFatInnerModel(adb);
    if (adb.isFlagSet(kFlagFatCreateInner)) return doFatCreateInner(adb);
    if (adb.isFlagSet(kFlagFat))          return doFat(adb);
    if (adb.isFlagSet(kFlagTissue))       return doTissue(adb);
    if (adb.isFlagSet(kFlagCloth))        return doCloth(adb);
    if (adb.isFlagSet(kFlagBone))         return doBone(adb);
    if (adb.isFlagSet(kFlagMaterial))     return doMaterial(adb);
    if (adb.isFlagSet(kFlagCollisionMap)) return doCollisionMap(adb);
    if (adb.isFlagSet(kFlagFiber))        return doFiber(adb);
    if (adb.isFlagSet(kFlagRestShape))    return doRestShape(adb);
    if (adb.isFlagSet(kFlagUserTet) || adb.isFlagSet(kFlagRemoveUserTet)) return doUserTetMesh(adb);
    if (adb.isFlagSet(kFlagLineOfAction)) return doLineOfAction(adb);
    if (adb.isFlagSet(kFlagLoaCurve))     return doLineOfActionCurve(adb);
    if (adb.isFlagSet(kFlagRivetToBone))  return doRivetToBone(adb);
    if (adb.isFlagSet(kFlagRivetLocator)) return doRivetLocator(adb);
    if (adb.isFlagSet(kFlagRivetEnds))    return doRivetCurveEnds(adb);
    if (adb.isFlagSet(kFlagRivetLink))    return doRivetLink(adb);
    if (adb.isFlagSet(kFlagRivetUpdate))  return doRivetUpdate(adb);
    if (adb.isFlagSet(kFlagAttachment))   return doAttachment(adb);
    if (adb.isFlagSet(kFlagEmbedder))     return doEmbedder(adb);
    if (adb.isFlagSet(kFlagConnectField)) return doConnectField(adb);
    if (adb.isFlagSet(kFlagAddSubtissue)) return doSubtissue(adb, true);
    if (adb.isFlagSet(kFlagRemoveSubtissue)) return doSubtissue(adb, false);
    if (adb.isFlagSet(kFlagRemove))       return doRemove(adb);
    if (adb.isFlagSet(kFlagDefaultSolver))return doDefaultSolver(adb);
    if (adb.isFlagSet(kFlagDebugLevel))   return doDebugLevel(adb);

    MGlobal::displayWarning("[fem] No action flag specified. Use 'fem -help' for usage.");
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -solver
// -----------------------------------------------------------------------

MStatus FemCommand::doSolver(const MArgDatabase& adb)
{
    MDGModifier mod;
    MStringArray created;
    MString xf, sh;
    MStatus s = fem_builder::createSolver(mod, m_undoCmds, xf, sh, created);
    if (s != MS::kSuccess) return s;


    setResult(created);
    MGlobal::displayInfo(MString("[fem] Solver created: ") + xf + " / " + sh);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Collision sets: -set, -setRepair, -setFromCollisionSets (docs/theory/overrides_and_probes.rst)
// -----------------------------------------------------------------------

// Solver of a set command: see fem_builder::resolveSetSolver (a solver, a body of a solver, else the default solver)
static MStatus solverOfObjects(const MStringArray& objects, MString& xf, MString& sh, const MString& useSolver)
{
    const MStatus s = fem_builder::resolveSetSolver(objects, xf, sh, useSolver);
    if (s != MS::kSuccess)
    {
        if (s == MS::kNotFound)
            MGlobal::displayError("[fem] no solver selected, no body of a solver selected and no default solver (fem -solver)");
        return MS::kFailure;
    }
    return MS::kSuccess;
}

// fem -set [-name n] [-setParent p] objects : a new tSet in the master (or in p), holding the objects. Returns its name.
MStatus FemCommand::doSet(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    MString name, parent;
    if (adb.isFlagSet(kFlagName)) adb.getFlagArgument(kFlagName, 0, name);
    if (adb.isFlagSet(kFlagSetParent)) adb.getFlagArgument(kFlagSetParent, 0, parent);

    MDGModifier mod;
    MString xf, sh, set;
    MStringArray created;
    // The solver of the objects (bodies of B: B), else the default solver, else a new one
    MStatus s = solverFor(objects, mod, xf, sh, created);
    if (s != MS::kSuccess) return s;
    s = fem_builder::createSet(m_undoCmds, sh, name, parent, objects, set, created);
    if (s != MS::kSuccess) return s;
    setResult(set);
    return MS::kSuccess;
}

// fem -attributeOverride [-name n] [solver|body] : a tAttributeOverride wired to iOverrides of the solver. Returns its name.
// Redo = the command again (the undo deleted the node, its name is free).
MStatus FemCommand::doAttributeOverride(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    MString name;
    if (adb.isFlagSet(kFlagName)) adb.getFlagArgument(kFlagName, 0, name);

    MDGModifier mod;
    MString xf, sh, node;
    MStringArray created;
    MStatus s = solverFor(objects, mod, xf, sh, created);
    if (s != MS::kSuccess) return s;
    s = fem_builder::createAttributeOverride(m_undoCmds, sh, name, node, created);
    if (s != MS::kSuccess) return s;
    setResult(node);
    return MS::kSuccess;
}

// fem -overrideAttr node -attr "tFiber.excitation" [-value v] / fem -overrideAttrRemove node -attr "tFiber.excitation"
MStatus FemCommand::doOverrideAttr(const MArgDatabase& adb, bool remove)
{
    MString node;
    adb.getFlagArgument(remove ? kFlagOverrideAttrRemove : kFlagOverrideAttr, 0, node);
    if (!adb.isFlagSet(kFlagAttr))
    {
        MGlobal::displayError("[fem] -overrideAttr: -attr \"nodeType.attribute\" is required (tFiber.excitation, tTissue.inertialDamping...)");
        return MS::kInvalidParameter;
    }
    MString spec;
    adb.getFlagArgument(kFlagAttr, 0, spec);
    if (remove)
    {
        MStatus s = fem_builder::removeOverrideAttr(m_undoCmds, node, spec);
        return s;
    }
    const bool hasValue = adb.isFlagSet(kFlagValue);
    double value = 0.0, finalValue = 0.0;
    if (hasValue) adb.getFlagArgument(kFlagValue, 0, value);
    MStatus s = fem_builder::setOverrideAttr(m_undoCmds, node, spec, hasValue, value, finalValue);
    if (s != MS::kSuccess) return s;
    setResult(finalValue);
    return MS::kSuccess;
}

// fem -overrideController [solver] : the tOverrideController of the solver (created under the tSolverRunup transform when missing).
// Returns the shape. Undoable (the undo deletes a controller this call created).
MStatus FemCommand::doOverrideController(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    MDGModifier mod;
    MString xf, sh, ctrl;
    MStringArray created;
    MStatus s = solverFor(objects, mod, xf, sh, created);
    if (s != MS::kSuccess) return s;
    s = fem_builder::ensureOverrideController(m_undoCmds, xf, sh, ctrl, created);
    if (s != MS::kSuccess) return s;
    MSelectionList sel;
    MDagPath path;
    if (sel.add(ctrl) == MS::kSuccess && sel.getDagPath(0, path) == MS::kSuccess) setResult(path.partialPathName());
    else setResult(ctrl);
    return MS::kSuccess;
}

// fem -overrideConnect override / fem -overrideDisconnect override : the weight of the override driven by an element of the
// controller (created with the controller when missing) / released (element, alias and animation kept). connect returns the alias.
MStatus FemCommand::doOverrideConnect(const MArgDatabase& adb, bool disconnect)
{
    MString node;
    adb.getFlagArgument(disconnect ? kFlagOverrideDisconnect : kFlagOverrideConnect, 0, node);
    MString alias;
    MStringArray created;
    MStatus s = disconnect ? fem_builder::disconnectOverride(m_undoCmds, node)
                           : fem_builder::connectOverride(m_undoCmds, node, alias, created);
    if (s != MS::kSuccess) return s;
    if (!disconnect) setResult(alias);
    return MS::kSuccess;
}

// First polygon mesh among the objects (selection by default): its shape path, the clicked vertex (first of a vertex component)
// or else the closest point to the center of its bounding box. target = a string that selects the same thing again.
static bool probeTargetOf(const MArgDatabase& adb, MDagPath& shape, MPoint& point, MString& target)
{
    MSelectionList sel;
    adb.getObjects(sel);
    if (sel.length() == 0) MGlobal::getActiveSelectionList(sel);
    for (unsigned int i = 0; i < sel.length(); ++i)
    {
        MDagPath p;
        MObject comp;
        if (sel.getDagPath(i, p, comp) != MS::kSuccess) continue;
        if (!p.node().hasFn(MFn::kMesh)) p.extendToShape();
        if (!p.node().hasFn(MFn::kMesh)) continue;
        shape = p;
        if (!comp.isNull() && comp.hasFn(MFn::kMeshVertComponent))
        {
            MFnSingleIndexedComponent fc(comp);
            if (fc.elementCount() > 0)
            {
                MFnMesh fnMesh(p);
                fnMesh.getPoint(fc.element(0), point, MSpace::kWorld);
                target = p.partialPathName() + ".vtx[" + fc.element(0) + "]";
                return true;
            }
        }
        const MBoundingBox bb = MFnDagNode(p).boundingBox();
        point = bb.center() * p.inclusiveMatrix();
        target = p.partialPathName();
        return true;
    }
    return false;
}

// fem -link A B [-name n] [-syncSubsteps] [-syncRunup] : a tSolverLink between two solvers (transform, shape, or a body of
// the solver), wired to iLinks of both. Returns its name. fem -link -query [solver] : the links of the scene (or of the
// solver), a string array, not undoable. Redo = the command again (the undo deleted the node, its name is free).
MStatus FemCommand::doLink(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (adb.isFlagSet(kFlagLinkQuery))
    {
        m_isUndoable = false;
        MStringArray links;
        fem_builder::querySolverLinks(objects, links);
        setResult(links);
        return MS::kSuccess;
    }
    if (objects.length() != 2)
    {
        MGlobal::displayError("[fem] -link: give two solvers (transform, shape, or a body of each): fem -link A B");
        return MS::kInvalidParameter;
    }
    MString name;
    if (adb.isFlagSet(kFlagName)) adb.getFlagArgument(kFlagName, 0, name);
    MString link;
    bool existing = false;
    MStringArray created;
    const MStatus s = fem_builder::createSolverLink(m_undoCmds, objects[0], objects[1], name, adb.isFlagSet(kFlagSyncSubsteps),
                                                    adb.isFlagSet(kFlagSyncRunup), link, existing, created);
    if (s != MS::kSuccess) return s;
    if (!existing) MGlobal::displayInfo(MString("[fem] Link created: ") + link);
    setResult(link);
    return MS::kSuccess;
}

// fem -unlink link | fem -unlink A B : deletes the link and the syncs it made. Everything goes through m_dgMod: the undo
// gives the node and its connections back.
MStatus FemCommand::doUnlink(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    m_hasDgMod = true;
    MString removed;
    const MStatus s = fem_builder::removeSolverLink(*m_dgMod, objects, removed);
    if (s != MS::kSuccess) return s;
    MGlobal::displayInfo(MString("[fem] Link removed: ") + removed);
    setResult(removed);
    return MS::kSuccess;
}

// fem -boneStackOrder : the Oz deformers of every bone stack back below its rig deformers (OzBoneStack.h), undoable; returns
// the shapes changed. Nothing in the undo queue when every stack is in order (run on idle after any deformer is added).
MStatus FemCommand::doBoneStackOrder()
{
    m_hasDgMod = true;
    const std::vector<std::string> changed = oz_bone_stack::reorder(*m_dgMod);
    m_isUndoable = !changed.empty();
    if (changed.empty())
    {
        m_hasDgMod = false;
        return MS::kSuccess;
    }
    MStatus s = m_dgMod->doIt();
    if (s != MS::kSuccess) return s;
    MStringArray result;
    for (const std::string& n : changed) result.append(n.c_str());
    setResult(result);
    return MS::kSuccess;
}

// fem -ozIdCheck : JSON report of the Oz ids of every tGeo (stored, solvers, missing / invalid / duplicate), writes nothing.
// fem -ozIdRepair : gives an id to the tGeo without one and a new id to the duplicates (rule of OzBodyId.h) and connects the
// tEmbedder slots to the id of their tGeo, undoable; returns the changed nodes and connected slots. fem -ozIdPending : the same pass, not undoable, for the tGeo added since the last one (run on
// idle after a duplicate / createNode).
MStatus FemCommand::doOzId(const MArgDatabase& adb)
{
    if (adb.isFlagSet(kFlagOzIdCheck))
    {
        m_isUndoable = false;
        const std::vector<oz_body_id::Entry> entries = oz_body_id::plan();
        int toRepair = 0;
        for (const auto& e : entries) toRepair += e.changes() ? 1 : 0;
        MGlobal::displayInfo(MString("[fem] -ozIdCheck: ") + (int)entries.size() + " tGeo, " + toRepair
                             + " to repair (fem -ozIdRepair)");
        const int links = (int)fem_builder::embedderIdLinksToMake().size();
        if (links > 0)
            MGlobal::displayInfo(MString("[fem] -ozIdCheck: ") + links + " tEmbedder slot(s) not linked to their tGeo id");
        setResult(MString(oz_body_id::report(entries, links).c_str()));
        return MS::kSuccess;
    }
    if (adb.isFlagSet(kFlagOzIdPending))
    {
        m_isUndoable = false;
        oz_body_id::repairPending();
        return MS::kSuccess;
    }
    m_hasDgMod = true;
    const std::vector<std::string> changed = oz_body_id::repair(*m_dgMod);
    MStatus s = m_dgMod->doIt();
    if (s != MS::kSuccess) return s;
    MStringArray result;
    for (const std::string& n : changed) result.append(n.c_str());
    MGlobal::displayInfo(MString("[fem] -ozIdRepair: ") + result.length() + " change(s)");
    setResult(result);
    return MS::kSuccess;
}

// fem -dampingProbe [-name n] <bone vertex | bone mesh> : a tDampingProbe pinned to the closest bone point, wired to the
// solver of the bone (iProbes). Returns its name (the transform, the name a dampingRule cites "@n"). Undoable.
MStatus FemCommand::doDampingProbe(const MArgDatabase& adb)
{
    MDagPath bone;
    MPoint point;
    MString target;
    if (!probeTargetOf(adb, bone, point, target))
    {
        MGlobal::displayError("[fem] -dampingProbe: select a vertex of the bone mesh (or the bone mesh)");
        return MS::kInvalidParameter;
    }
    MString name;
    if (adb.isFlagSet(kFlagName)) adb.getFlagArgument(kFlagName, 0, name);

    MStringArray objects;
    objects.append(bone.partialPathName());
    MDGModifier mod;
    MString xf, sh, node;
    MStringArray created;
    MStatus s = solverFor(objects, mod, xf, sh, created);
    if (s != MS::kSuccess) return s;
    s = fem_builder::createDampingProbe(m_undoCmds, xf, sh, name, bone, point, node, created);
    if (s != MS::kSuccess) return s;
    setResult(node);
    return MS::kSuccess;
}

// fem -probeBind probe [-position x y z] [-bone mesh] : (re)binds the probe to the closest point of the bone mesh (the wired
// one unless -bone and a mesh are given) to a world position (where the probe is unless -position). Undoable.
MStatus FemCommand::doProbeBind(const MArgDatabase& adb)
{
    MString probe;
    adb.getFlagArgument(kFlagProbeBind, 0, probe);
    MDagPath bone;
    const MDagPath* pBone = nullptr;
    if (adb.isFlagSet(kFlagBone))
    {
        MPoint unused;
        MString target;
        if (!probeTargetOf(adb, bone, unused, target))
        {
            MGlobal::displayError("[fem] -probeBind -bone: no polygon mesh given");
            return MS::kInvalidParameter;
        }
        pBone = &bone;
    }
    MPoint pos;
    const MPoint* pPos = nullptr;
    if (adb.isFlagSet(kFlagPosition))
    {
        double v[3] = {0, 0, 0};
        for (unsigned int i = 0; i < 3; ++i) adb.getFlagArgument(kFlagPosition, i, v[i]);
        pos = MPoint(v[0], v[1], v[2]);
        pPos = &pos;
    }
    MStatus s = fem_builder::bindDampingProbe(m_undoCmds, probe, pBone, pPos);
    if (s != MS::kSuccess) return s;
    setResult(probe);
    return MS::kSuccess;
}

// fem -probeCalibrate probe [-range start end] : measures the frames (default the playback range) without moving the time,
// thresholdMax = max, thresholdMin = median. Returns [min, median, max]. Undoable.
MStatus FemCommand::doProbeCalibrate(const MArgDatabase& adb)
{
    MString probe;
    adb.getFlagArgument(kFlagProbeCalibrate, 0, probe);
    int first = (int)MAnimControl::minTime().as(MTime::uiUnit());
    int last  = (int)MAnimControl::maxTime().as(MTime::uiUnit());
    if (adb.isFlagSet(kFlagRange))
    {
        adb.getFlagArgument(kFlagRange, 0, first);
        adb.getFlagArgument(kFlagRange, 1, last);
    }
    MDoubleArray result;
    MStatus s = fem_builder::calibrateDampingProbe(m_undoCmds, probe, first, last, result);
    if (s != MS::kSuccess) return s;
    setResult(result);
    return MS::kSuccess;
}

// fem -setRepair [solver] : connects the sets reached from the master and not connected to the solver; returns the
// diagnostics of the compiled sets
MStatus FemCommand::doSetRepair(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    MString xf, sh;
    if (solverOfObjects(objects, xf, sh, m_useSolver) != MS::kSuccess) return MS::kFailure;
    MStringArray diagnostics;
    int reconnected = 0;
    MStatus s = fem_builder::repairSets(m_undoCmds, xf, sh, &diagnostics, reconnected);
    if (s != MS::kSuccess) return s;
    MGlobal::displayInfo(MString("[fem] ") + xf + ": " + reconnected + " set(s) connected to iSets");
    setResult(diagnostics);
    return MS::kSuccess;
}

// fem -setFromCollisionSets [solver] : the integers of collisionSets become sets (checked, undoable). Returns the new sets.
MStatus FemCommand::doSetFromCollisionSets(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    MString xf, sh;
    if (solverOfObjects(objects, xf, sh, m_useSolver) != MS::kSuccess) return MS::kFailure;
    MStringArray created;
    // A solver from before the sets has no master yet: it gets one, with its bodies
    if (fem_builder::findMaster(sh).length() == 0)
        fem_builder::createMasterWithBodies(xf, sh, created, &m_undoCmds);
    int nSets = 0;
    MStatus s = fem_builder::migrateCollisionSets(m_undoCmds, xf, sh, nSets, created);
    if (s != MS::kSuccess) return s;
    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -cache: adds a tCache to the given / selected solver, else to the default solver
// -----------------------------------------------------------------------

MStatus FemCommand::doCache(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    // The solver of the objects (solver, body of a solver), -useSolver, else the default solver
    MString xf, sh;
    if (fem_builder::resolveSetSolver(objects, xf, sh, m_useSolver) != MS::kSuccess)
    {
        MGlobal::displayError("[fem] -cache: no solver selected and no default solver (fem -solver)");
        return MS::kFailure;
    }
    MStringArray created;
    MString cache;
    MStatus s = fem_builder::addCache(m_undoCmds, xf, cache, created);
    if (s != MS::kSuccess) return s;
    setResult(cache);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -tissue
// -----------------------------------------------------------------------

MStatus FemCommand::doTissue(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() == 0)
    {
        MGlobal::displayWarning("[fem] -tissue: no mesh provided or selected");
        return MS::kSuccess;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    // -parts: every mesh is a part of one single tissue body (one tGeo), else one tissue per mesh
    if (adb.isFlagSet(kFlagParts))
    {
        MStringArray shapes, xforms;
        for (unsigned int i = 0; i < objects.length(); ++i)
        {
            MString meshShape, meshTransform;
            if (fem_builder::resolveMesh(objects[i], meshShape, meshTransform) != MS::kSuccess)
                continue;
            shapes.append(meshShape);
            xforms.append(meshTransform);
        }
        s = fem_builder::buildTissueChainParts(mod, m_undoCmds, shapes, xforms, solverXform, solverShape, created);
        if (s != MS::kSuccess) return s;
        setResult(created);
        return MS::kSuccess;
    }

    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MString meshShape, meshTransform;
        if (fem_builder::resolveMesh(objects[i], meshShape, meshTransform) != MS::kSuccess)
            continue;

        s = fem_builder::buildTissueChain(mod, m_undoCmds, meshShape, meshTransform,
                                           solverXform, solverShape, created);
        if (s != MS::kSuccess) return s;
    }

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -fat inner outer
// -----------------------------------------------------------------------

MStatus FemCommand::doFat(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (adb.isFlagSet(kFlagFatProject))
    {
        bool autoAttach = false;
        if (adb.isFlagSet(kFlagAutoAttach)) adb.getFlagArgument(kFlagAutoAttach, 0, autoAttach);
        int minHits = 10;
        if (adb.isFlagSet(kFlagMinHits)) adb.getFlagArgument(kFlagMinHits, 0, minHits);
        // compute backend of the Oz geometry DLLs (tFatProject.computeBackend): -computeBackend, else OZ_GEOM_BACKEND, else cpu
        MString backendName;
        if (adb.isFlagSet(kFlagComputeBackend)) adb.getFlagArgument(kFlagComputeBackend, 0, backendName);
        bool backendOk = true;
        const OzBackend backend = oz_geom_loader::backend_from_string(backendName.asChar(), &backendOk);
        if (!backendOk)
        {
            MGlobal::displayError("[fem] -computeBackend: cpu, gpu or auto");
            return MS::kInvalidParameter;
        }
        return doFatProject(objects, autoAttach, std::max(1, minHits), (int)backend);
    }
    if (objects.length() != 2)
    {
        MGlobal::displayError("[fem] -fat: give exactly two meshes, inner (fascia side) then outer (skin side)");
        return MS::kInvalidParameter;
    }
    MString innerShape, innerTransform, outerShape, outerTransform;
    if (fem_builder::resolveMesh(objects[0], innerShape, innerTransform) != MS::kSuccess
        || fem_builder::resolveMesh(objects[1], outerShape, outerTransform) != MS::kSuccess)
        return MS::kInvalidParameter;
    if (innerTransform == outerTransform)
    {
        MGlobal::displayError("[fem] -fat: inner and outer must be two different meshes");
        return MS::kInvalidParameter;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    // An inner model (*_model, or with its Create Inner history): never simulated itself, it feeds a FEM inner copy
    // (docs/theory/fat.rst)
    MString modelXform;
    if (fem_builder::isFatInnerModel(innerTransform))
    {
        modelXform = innerTransform;
        s = fem_builder::createFatInnerFromModel(m_undoCmds, modelXform, innerShape, innerTransform);
        if (s != MS::kSuccess) return s;
        created.append(innerTransform);
    }
    s = fem_builder::buildFatChain(mod, m_undoCmds, innerShape, innerTransform, outerShape, outerTransform,
                                   solverXform, solverShape, created);
    if (s == MS::kSuccess && modelXform.length() > 0)
    {
        s = fem_builder::linkFatInnerModel(modelXform, innerTransform);
        if (s == MS::kSuccess)
            MGlobal::displayInfo(MString("[fem] -fat: inner ") + innerTransform + " fed by the model " + modelXform
                                 + " (model it there; never Delete History on " + innerTransform + ")");
    }
    setResult(created);
    return s;
}

// -----------------------------------------------------------------------
// -fat -fatProject [-autoAttach on] outer t1 t2 ...: fat without a modelled inner, projected onto the targets
// (docs/theory/fat.rst), optionally attached to them
// -----------------------------------------------------------------------

MStatus FemCommand::doFatProject(const MStringArray& objects, bool autoAttach, int minHits, int backend)
{
    if (objects.length() < 1)
    {
        MGlobal::displayError("[fem] -fat -fatProject: give the outer (skin side), then the target meshes (muscles, "
                              "bones; none = every tissue and bone of the scene)");
        return MS::kInvalidParameter;
    }
    MString outerShape, outerTransform;
    if (fem_builder::resolveMesh(objects[0], outerShape, outerTransform) != MS::kSuccess)
        return MS::kInvalidParameter;
    MStringArray targets;
    for (unsigned int i = 1; i < objects.length(); ++i) targets.append(objects[i]);

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    s = fem_builder::buildProjectedFatChain(mod, m_undoCmds, outerShape, outerTransform, targets,
                                            solverXform, solverShape, created);
    if (s == MS::kSuccess && backend != OZ_BACKEND_CPU)
    {
        // the node is new (deleted by the undo): no undo command for its backend
        const MString fp = fem_builder::findFatProject(outerTransform);
        if (fp.length() > 0)
            MGlobal::executeCommand(MString("setAttr \"") + fp + ".computeBackend\" " + backend + ";");
    }
    if (s == MS::kSuccess && autoAttach)
    {
        const MString fp = fem_builder::findFatProject(outerTransform);
        int attached = 0;
        if (fp.length() > 0)
            s = fem_builder::autoAttachFat(m_undoCmds, fp, solverShape, minHits, created, attached);
    }
    setResult(created);
    return s;
}

// -----------------------------------------------------------------------
// -fatAutoAttach fat [-minHits 10]: one sliding attachment inner -> target per target reached by at least minHits
// projected vertices; existing ones are repainted (docs/theory/fat.rst)
// -----------------------------------------------------------------------

MStatus FemCommand::doFatAutoAttach(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    const MString fp = objects.length() > 0 ? fem_builder::findFatProject(objects[0]) : MString();
    if (fp.length() == 0)
    {
        MGlobal::displayError("[fem] -fatAutoAttach: give a projected fat (tFatProject, outer or inner)");
        return MS::kInvalidParameter;
    }
    int minHits = 10;
    if (adb.isFlagSet(kFlagMinHits)) adb.getFlagArgument(kFlagMinHits, 0, minHits);

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;
    int attached = 0;
    s = fem_builder::autoAttachFat(m_undoCmds, fp, solverShape, std::max(1, minHits), created, attached);
    setResult(created);
    return s;
}

// -----------------------------------------------------------------------
// -fatTarget / -fatTargetRemove fat t1 t2 ...: targets of a tFatProject (fat = the node, its outer or its inner)
// -----------------------------------------------------------------------

MStatus FemCommand::doFatTarget(const MArgDatabase& adb, bool remove)
{
    const char* flag = remove ? "-fatTargetRemove" : "-fatTarget";
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() < 2)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": give the fat (tFatProject, outer or inner) then the target meshes");
        return MS::kInvalidParameter;
    }
    const MString fp = fem_builder::findFatProject(objects[0]);
    if (fp.length() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": " + objects[0] + " is not a projected fat (no tFatProject)");
        return MS::kInvalidParameter;
    }
    MStringArray targets;
    for (unsigned int i = 1; i < objects.length(); ++i) targets.append(objects[i]);
    const MStatus s = remove ? fem_builder::removeFatTargets(m_undoCmds, fp, targets)
                             : fem_builder::addFatTargets(m_undoCmds, fp, targets);
    setResult(fp);
    return s;
}

// -----------------------------------------------------------------------
// -fatTargetPrune fat [-minHits 1]: remove the targets reached by fewer than minHits projected vertices
// (docs/theory/fat.rst)
// -----------------------------------------------------------------------

MStatus FemCommand::doFatTargetPrune(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    const MString fp = objects.length() > 0 ? fem_builder::findFatProject(objects[0]) : MString();
    if (fp.length() == 0)
    {
        MGlobal::displayError("[fem] -fatTargetPrune: give a projected fat (tFatProject, outer or inner)");
        return MS::kInvalidParameter;
    }
    int minHits = 1;
    if (adb.isFlagSet(kFlagMinHits)) adb.getFlagArgument(kFlagMinHits, 0, minHits);
    int removed = 0, kept = 0;
    const MStatus s = fem_builder::pruneFatTargets(m_undoCmds, fp, std::max(1, minHits), removed, kept);
    setResult(removed);
    return s;
}

// -----------------------------------------------------------------------
// -fatInner / -fatOuter <fat> [mesh]: relink the inner / outer of a fat that lost it (fat = tFat, tFatProject or the
// remaining mesh). The inner of a projected fat is regenerated from its tFatProject (no mesh).
// -----------------------------------------------------------------------

MStatus FemCommand::doFatRelink(const MArgDatabase& adb, int side)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() < 1 || objects.length() > 2)
    {
        MGlobal::displayError(MString("[fem] ") + (side == 0 ? "-fatInner" : "-fatOuter")
                              + ": give the fat (tFat, tFatProject or its remaining mesh) then the new mesh");
        return MS::kInvalidParameter;
    }
    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;
    s = fem_builder::relinkFatMesh(m_undoCmds, objects[0], side, objects.length() > 1 ? objects[1] : MString(),
                                   solverShape, created);
    setResult(created);
    return s;
}

// -----------------------------------------------------------------------
// Sculpt of a projected fat (docs/theory/fat.rst), fat = tFatProject, tFat, outer, inner or the
// sculpt mesh. action 0 -fatExtract fat, 1 -fatSculpt fat mesh, 2 -fatSculptRemove fat, 3 -fatBake fat
// -----------------------------------------------------------------------

MStatus FemCommand::doFatSculpt(const MArgDatabase& adb, int action)
{
    static const char* kFlags[4] = {"-fatExtract", "-fatSculpt", "-fatSculptRemove", "-fatBake"};
    const char* flag = kFlags[action];
    MStringArray objects;
    getObjects(adb, objects);
    const unsigned int expected = action == 1 ? 2u : 1u;
    if (objects.length() != expected)
    {
        MGlobal::displayError(MString("[fem] ") + flag + (action == 1
            ? ": give the fat (tFatProject, outer or inner) then the sculpted mesh"
            : ": give the fat (tFatProject, outer or inner)"));
        return MS::kInvalidParameter;
    }
    const MString fp = fem_builder::findFatProject(objects[0]);
    if (fp.length() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": " + objects[0] + " is not a projected fat (no tFatProject)");
        return MS::kInvalidParameter;
    }

    // The sculpt acts on the light mesh of the tRetopo of the fat: a fat without one gets a tRetopo in passthrough (the sculpt then
    // acts on the full projection)
    if (action == 0 || action == 1)
    {
        MSelectionList fs;
        MObject fpNode;
        if (fs.add(fp) == MS::kSuccess && fs.getDependNode(0, fpNode) == MS::kSuccess
            && MFnDependencyNode(fpNode).findPlug("iSource", false).isConnected())
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + fp + " is projected from a modelled inner (no tRetopo to sculpt): "
                                  "edit the model instead");
            return MS::kInvalidParameter;
        }
        if (fem_builder::findRetopo(fp).length() == 0)
        {
            MString rt;
            MStatus si = fem_builder::insertFatRetopo(*m_dgMod, fp, rt);
            m_hasDgMod = true;
            if (si != MS::kSuccess) return si;
            MGlobal::displayInfo(MString("[fem] ") + flag + ": " + rt + " created in passthrough (the sculpt acts on the full projection)");
        }
    }

    MStatus s;
    if (action == 0)
    {
        MString mesh;
        s = fem_builder::extractFatSculpt(m_undoCmds, fp, mesh);
        setResult(mesh);
    }
    else if (action == 1)
    {
        s = fem_builder::connectFatSculpt(m_undoCmds, fp, objects[1]);
        setResult(fp);
    }
    else if (action == 2)
    {
        s = fem_builder::removeFatSculpt(m_undoCmds, fp);
        setResult(fp);
    }
    else
    {
        s = fem_builder::bakeFatProject(*m_dgMod, *m_dgDeleteMod, fp, m_bakeOrig, m_bakeMesh);
        m_hasDgMod = (s == MS::kSuccess);
        setResult(fp);
    }
    return s;
}

// -----------------------------------------------------------------------
// -fatProjectInner fat targets... / -fatProjectInnerRemove fat: the modelled inner of a fat fitted on its
// targets by a tFatProject reading a hidden copy of it (topology and paints kept); off = its modelled geometry back
// -----------------------------------------------------------------------

MStatus FemCommand::doFatProjectInner(const MArgDatabase& adb, bool remove)
{
    const char* flag = remove ? "-fatProjectInnerRemove" : "-fatProjectInner";
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() < (remove ? 1u : 2u))
    {
        MGlobal::displayError(MString("[fem] ") + flag + (remove ? ": give the fat (tFat, inner or outer)"
                                                                 : ": give the fat (tFat, inner or outer) then the targets"));
        return MS::kInvalidParameter;
    }
    if (!remove)
    {
        MDGModifier mod;
        MString solverXform, solverShape;
        MStringArray created;
        MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
        if (s != MS::kSuccess) return s;
        MStringArray targets;
        for (unsigned int i = 1; i < objects.length(); ++i) targets.append(objects[i]);
        s = fem_builder::projectModelledFatInner(m_undoCmds, objects[0], targets, solverXform, created);
        if (s == MS::kSuccess)
            m_undoCmds.append(MString("fem -fatProjectInnerRemove \"") + objects[0] + "\";");
        setResult(created);
        return s;
    }

    const MString fp = fem_builder::findFatProject(objects[0]);
    MSelectionList sel;
    MObject fpObj;
    if (fp.length() == 0 || sel.add(fp) != MS::kSuccess || sel.getDependNode(0, fpObj) != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": " + objects[0] + " has no tFatProject");
        return MS::kInvalidParameter;
    }
    MFnDependencyNode fn(fpObj);
    MPlugArray src;
    fn.findPlug(TFatProjectNode::aSource, false).connectedTo(src, true, false);
    if (src.length() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": " + fp + " projects an outer, not a modelled inner "
                              "(fem -fatBake keeps the projected inner)");
        return MS::kInvalidParameter;
    }
    // the modelled geometry, kept before the bake deletes the node
    MObject sourceShape = src[0].node();
    MFnMeshData fnData;
    MObject sourceData = fnData.create();
    MFnMesh().copy(src[0].asMObject(), sourceData);
    // nothing selected while nodes are deleted (a deleted selected node kept by a modifier crashes a later createNode)
    MGlobal::clearSelectionList();
    MStatus s = fem_builder::bakeFatProject(*m_dgMod, *m_dgDeleteMod, fp, m_bakeOrig, m_bakeMesh);
    if (s != MS::kSuccess) return s;
    m_hasDgMod = true;
    m_bakeMesh = sourceData;
    fem_builder::setFatInnerGeometry(m_bakeOrig, m_bakeMesh);
    // the hidden source goes too (undone with the node)
    MFnDagNode fnShape(sourceShape);
    if (fnShape.parentCount() > 0)
    {
        // Its own modifier: m_dgDeleteMod already ran (it deleted the tFatProject), a second doIt() would replay that
        // delete on a dead node. m_dagDeleteMod is undone before m_dgDeleteMod.
        m_dagDeleteMod->deleteNode(fnShape.parent(0));
        m_dagDeleteMod->doIt();
    }
    MGlobal::displayInfo(MString("[fem] ") + flag + ": " + MFnDependencyNode(m_bakeOrig).name()
                         + " has its modelled geometry back");
    setResult(fp);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -fatInnerModel fat (docs/theory/fat.rst): the projected inner leaves the simulation asset, extracted
// to <inner>_model (tFatProject as its history) which feeds the inner Orig
// -----------------------------------------------------------------------

MStatus FemCommand::doFatInnerModel(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    const MString fp = objects.length() == 1 ? fem_builder::findFatProject(objects[0]) : MString();
    if (fp.length() == 0)
    {
        MGlobal::displayError("[fem] -fatInnerModel: give one projected fat (tFatProject, outer or inner)");
        return MS::kInvalidParameter;
    }
    MString model;
    const MStatus s = fem_builder::extractFatInnerModel(m_undoCmds, fp, model);
    if (s != MS::kSuccess) return s;
    setResult(model);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -fatCreateInner [-constructionHistory on] [-computeBackend cpu] outer t1 t2 ...: Create Inner, a modelling tool (no
// solver): the projection of the outer onto the targets as a mesh, live through its tFatProject with history
// -----------------------------------------------------------------------

MStatus FemCommand::doFatCreateInner(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() < 1)
    {
        MGlobal::displayError("[fem] -fatCreateInner: give the outer (skin side), then the target meshes (muscles, "
                              "bones; none = every tissue and bone of the scene)");
        return MS::kInvalidParameter;
    }
    MString outerShape, outerTransform;
    if (fem_builder::resolveMesh(objects[0], outerShape, outerTransform) != MS::kSuccess) return MS::kInvalidParameter;
    MStringArray targets;
    for (unsigned int i = 1; i < objects.length(); ++i) targets.append(objects[i]);
    bool history = true;
    if (adb.isFlagSet(kFlagHistory)) adb.getFlagArgument(kFlagHistory, 0, history);
    MString backendName;
    if (adb.isFlagSet(kFlagComputeBackend)) adb.getFlagArgument(kFlagComputeBackend, 0, backendName);
    bool backendOk = true;
    const OzBackend backend = oz_geom_loader::backend_from_string(backendName.asChar(), &backendOk);
    if (!backendOk)
    {
        MGlobal::displayError("[fem] -computeBackend: cpu, gpu or auto");
        return MS::kInvalidParameter;
    }
    MString mesh, fp;
    const MStatus s = fem_builder::createFatInner(m_undoCmds, outerShape, outerTransform, targets, history,
                                                  (int)backend, mesh, fp);
    if (s != MS::kSuccess) return s;
    MStringArray result;
    result.append(mesh);
    if (fp.length() > 0) result.append(fp);
    setResult(result);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -retopo / -retopoRemove / -retopoMirror / -retopoNode (docs/theory/fat.rst "Retopo"): lighter inner of a projected fat, or lighter
// copy of any mesh, the border kept. The light topology, anchors and lifts are stored on the tRetopo (modifier: undoable).
// -----------------------------------------------------------------------

// Painted maps of a tFatProject rewritten for the inner topology (the tRetopo of the fat) (docs/theory/fat.rst): the maps
// of the last compute at the projection resolution, through the light anchors (retopo) or as they are. Unpainted maps
// are left. Returns the number of maps written.
// resetSize > 0: a painted map that cannot be carried (of another size, from an older topology) is reset to its neutral
// value on resetSize vertices, so that it can be painted again (Artisan keeps the length of the array it paints)
static int carryFatMapsToInner(MDGModifier& mod, const MFnDependencyNode& fn, const TFatProjectNode* node,
                               const MIntArray& anchors, const MDoubleArray& weights, const oz_geom_loader::RetopoApi* rt,
                               int resetSize = 0)
{
    static const char* kMaps[4] = {"depthMap", "tensionMap", "offsetMap", "relaxMap"};
    static const double kNeutral[4] = {0.0, 0.0, 1.0, 1.0};
    const bool retopo = anchors.length() > 0;
    if (retopo && (!rt || weights.length() != anchors.length())) return 0;
    const unsigned int nOut = anchors.length() / 3;
    std::vector<int> a(anchors.length());
    for (unsigned int i = 0; i < anchors.length(); ++i) a[i] = anchors[i];
    std::vector<double> w(weights.length());
    for (unsigned int i = 0; i < weights.length(); ++i) w[i] = weights[i];
    int written = 0;
    for (int k = 0; k < 4; ++k)
    {
        const std::vector<float>& proj = node->projectionMap(k);
        if (proj.empty())
        {
            MPlug plug = fn.findPlug(kMaps[k], false);
            MObject cur = plug.asMObject();
            const unsigned int len = cur.isNull() ? 0 : MFnDoubleArrayData(cur).length();
            if (resetSize <= 0 || len == 0 || len == (unsigned int)resetSize) continue;
            MFnDoubleArrayData fd;
            MObject data = fd.create(MDoubleArray((unsigned int)resetSize, kNeutral[k]));
            mod.newPlugValue(plug, data);
            MGlobal::displayWarning(MString("[fem] ") + fn.name() + "." + kMaps[k] + " had " + (int)len
                                    + " values for " + resetSize + " inner vertices: reset to " + kNeutral[k]
                                    + ", paint it again");
            ++written;
            continue;
        }
        bool valid = true;
        for (size_t i = 0; retopo && valid && i < a.size(); ++i) valid = a[i] >= 0 && a[i] < (int)proj.size();
        if (!valid) continue;
        MDoubleArray values;
        if (retopo)
        {
            const std::vector<double> src(proj.begin(), proj.end());
            std::vector<double> out(nOut);
            rt->anchor_interpolate(a.data(), w.data(), (int)nOut, src.data(), 1, out.data());
            values = MDoubleArray(out.data(), nOut);
        }
        else
            for (float v : proj) values.append(v);
        MFnDoubleArrayData fd;
        MObject data = fd.create(values);
        mod.newPlugValue(fn.findPlug(kMaps[k], false), data);
        ++written;
    }
    return written;
}

namespace
{
    // setAttr of an int / double array by MEL (a tRetopo created in this command: its undo deletes the node)
    MString arraySetCmd(const MString& plug, const MIntArray& v)
    {
        std::string out = std::string("setAttr \"") + plug.asChar() + "\" -type \"Int32Array\" " + std::to_string(v.length());
        for (unsigned int i = 0; i < v.length(); ++i) out += " " + std::to_string(v[i]);
        return MString((out + ";").c_str());
    }
    MString arraySetCmd(const MString& plug, const MDoubleArray& v)
    {
        std::string out = std::string("setAttr \"") + plug.asChar() + "\" -type \"doubleArray\" " + std::to_string(v.length());
        char buf[40];
        for (unsigned int i = 0; i < v.length(); ++i)
        {
            std::snprintf(buf, sizeof(buf), " %.17g", v[i]);
            out += buf;
        }
        return MString((out + ";").c_str());
    }
}

// mode 0 -retopo, 1 -retopoRemove, 2 -retopoMirror source destination, 3 -retopoNode. The object: a tRetopo, a projected fat
// (tFatProject, tFat, outer or inner mesh: its tRetopo is created when it has none) or a plain mesh (a tRetopo and the light mesh
// <mesh>_retopo are created). fatAlias: the -fatRetopo* flags, the object is always a fat. The topology is frozen: only this command
// computes it, the tRetopo replays it (docs/theory/fat.rst "Retopo"). Mirror: the retopo of the source carried onto the mirrored
// destination (vertex map of the two inputs at rest across the source's symmetry plane, x = 0 when its symmetry is off), faces
// reversed. On a fat, the painted maps follow the inner to its new topology.
MStatus FemCommand::doRetopo(const MArgDatabase& adb, int mode, bool fatAlias)
{
    static const char* kFlags[2][4] = {{"-retopo", "-retopoRemove", "-retopoMirror", "-retopoNode"},
                                       {"-fatRetopo", "-fatRetopoRemove", "-fatRetopoMirror", "-fatRetopoNode"}};
    const char* flag = kFlags[fatAlias ? 1 : 0][mode];
    const bool remove = mode == 1;
    const bool plain = !fatAlias && adb.isFlagSet(kFlagPlainMesh);
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() != (mode == 2 ? 2u : 1u))
    {
        MGlobal::displayError(MString("[fem] ") + flag + (mode == 2
            ? ": give the source then the mirrored destination (tRetopo, fat or mesh)"
            : ": give the tRetopo, the projected fat (tFatProject, outer or inner mesh) or the mesh"));
        return MS::kInvalidParameter;
    }

    // One object -> its tRetopo (created when `create`), and the tFatProject it serves ("" for a plain mesh)
    struct Target { MString rt, fp, newMesh; bool melCreated = false; };
    auto resolve = [&](const MString& name, bool create, Target& t) -> MStatus {
        t = Target();
        t.rt = fem_builder::findRetopo(name);
        if (t.rt.length() > 0 && plain && fem_builder::retopoFatProject(t.rt).length() > 0) t.rt = MString();
        if (t.rt.length() > 0)
        {
            t.fp = fem_builder::retopoFatProject(t.rt);
            return MS::kSuccess;
        }
        if (!create)
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + name + " has no tRetopo (fem -retopo first)");
            return MS::kInvalidParameter;
        }
        t.fp = plain ? MString() : fem_builder::findFatProject(name);
        if (fatAlias && t.fp.length() == 0)
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + name + " is not a projected fat (no tFatProject)");
            return MS::kInvalidParameter;
        }
        if (t.fp.length() > 0) return fem_builder::insertFatRetopo(*m_dgMod, t.fp, t.rt);
        MStatus st = fem_builder::createMeshRetopo(m_undoCmds, name, t.rt, t.newMesh);
        if (st == MS::kSuccess) t.melCreated = true;
        return st;
    };
    Target dst, src;
    if (resolve(objects[mode == 2 ? 1 : 0], !remove, dst) != MS::kSuccess) return MS::kInvalidParameter;
    if (mode == 2 && resolve(objects[0], false, src) != MS::kSuccess) return MS::kInvalidParameter;
    m_hasDgMod = true;
    if (mode == 3)
    {
        MGlobal::displayInfo(MString("[fem] ") + flag + ": " + dst.rt);
        setResult(dst.rt);
        return MS::kSuccess;
    }

    // an inner model feeding a simulated inner (fem -fatInnerModel): a new topology would break its paints
    if (dst.fp.length() > 0)
    {
        const MString femOrig = fem_builder::fatProjectFemInner(dst.fp);
        if (femOrig.length() > 0)
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + dst.fp + " feeds an inner model that feeds the simulated "
                                  "inner (" + femOrig + "): its vertex count and order must stay. Retopo before the fat "
                                  "is created (Create Inner), or remove the fat first");
            return MS::kInvalidParameter;
        }
    }
    auto nodeOf = [](const MString& name, MObject& obj) {
        MSelectionList sl;
        return sl.add(name) == MS::kSuccess && sl.getDependNode(0, obj) == MS::kSuccess;
    };
    MObject rtObj, fpObj;
    if (!nodeOf(dst.rt, rtObj)) return MS::kFailure;
    MFnDependencyNode fnRt(rtObj);
    auto* node = dynamic_cast<TRetopoNode*>(fnRt.userNode());
    if (!node) return MS::kFailure;
    std::unique_ptr<MFnDependencyNode> fnFp;
    TFatProjectNode* fatNode = nullptr;
    if (dst.fp.length() > 0 && nodeOf(dst.fp, fpObj))
    {
        fnFp.reset(new MFnDependencyNode(fpObj));
        fatNode = dynamic_cast<TFatProjectNode*>(fnFp->userNode());
    }
    auto lightCount = [&]() {
        MObject mesh = fnRt.findPlug("outMesh", false).asMObject();
        return mesh.isNull() || !mesh.hasFn(MFn::kMesh) ? 0 : MFnMesh(mesh).numVertices();
    };
    // also brings the maps of the last compute of the fat up to date
    if (fnFp) fnFp->findPlug("oMesh", false).asMObject();
    const int before = lightCount();
    const auto* rtApi = oz_geom_loader::retopo((OzBackend)fnRt.findPlug("computeBackend", false).asShort());

    // The inner is a part of the sim mesh of its fat: its old state is kept to carry the maps of the sim mesh stack
    MString outerXformUnused, innerXform;
    if (fnFp) fem_builder::fatProjectMeshesPublic(dst.fp, outerXformUnused, innerXform);
    const fem_builder::PartSnapshot partSnap = innerXform.length() > 0 ? fem_builder::snapshotPartOfSource(innerXform)
                                                                       : fem_builder::PartSnapshot();

    MObject faces, anchors, weights, lifts;
    std::string report;
    if (mode == 2)
    {
        MObject srcObj;
        if (!nodeOf(src.rt, srcObj)) return MS::kFailure;
        MFnDependencyNode fnSrc(srcObj);
        auto* srcNode = dynamic_cast<TRetopoNode*>(fnSrc.userNode());
        std::vector<float> srcPos, dstPos;
        const auto* rt = oz_geom_loader::retopo((OzBackend)fnRt.findPlug("computeBackend", false).asShort());
        if (!srcNode || !rt || !srcNode->restPositions(srcPos) || !node->restPositions(dstPos))
        {
            MGlobal::displayError(MString("[fem] -retopoMirror: no input at rest (or OzRetopo.dll missing)"));
            return MS::kFailure;
        }
        auto ints = [&](const MObject& attr) {
            MObject o = fnSrc.findPlug(attr, false).asMObject();
            return o.isNull() ? MIntArray() : MFnIntArrayData(o).array();
        };
        auto doubles = [&](const MObject& attr) {
            MObject o = fnSrc.findPlug(attr, false).asMObject();
            return o.isNull() ? MDoubleArray() : MFnDoubleArrayData(o).array();
        };
        MIntArray f = ints(TRetopoNode::aFaces), a = ints(TRetopoNode::aAnchors);
        MDoubleArray w = doubles(TRetopoNode::aWeights), l = doubles(TRetopoNode::aLifts);
        if (f.length() == 0 || a.length() == 0)
        {
            MGlobal::displayError(MString("[fem] -retopoMirror: ") + src.rt + " has no retopo (fem -retopo first)");
            return MS::kFailure;
        }
        // mirror plane: the source's explicit symmetry axis (x / y / z) and center, else x = 0 (off / auto)
        const int axisAttr = fnSrc.findPlug(TRetopoNode::aSymmetry, false).asShort();
        const bool explicitAxis = axisAttr >= 1 && axisAttr <= 3;
        const int axis = explicitAxis ? axisAttr - 1 : 0;
        const float center = explicitAxis ? (float)fnSrc.findPlug(TRetopoNode::aSymmetryCenter, false).asDouble() : 0.f;
        std::vector<int> map(srcPos.size() / 3, -1);
        rt->mirror_vertex_map(srcPos.data(), (int)map.size(), dstPos.data(), (int)dstPos.size() / 3, axis, center,
                              (float)fnSrc.findPlug(TRetopoNode::aSymmetryTolerance, false).asDouble(), map.data());
        int missing = 0;
        for (unsigned int i = 0; i < a.length(); ++i)
        {
            const int v = a[i];
            if (v < 0 || v >= (int)map.size() || map[v] < 0) { ++missing; continue; }
            a[i] = map[v];
        }
        if (missing > 0)
        {
            MGlobal::displayError(MString("[fem] -retopoMirror: ") + missing + " anchors of " + src.rt
                                  + " have no mirror vertex on the input of " + dst.rt + " across "
                                  + MString(std::string(1, "xyz"[axis]).c_str()) + " = " + center
                                  + " (raise retopoSymmetryTolerance, or the inputs are not mirrors)");
            return MS::kFailure;
        }
        for (unsigned int t = 0; t + 2 < f.length(); t += 3) std::swap(f[t + 1], f[t + 2]);   // mirror: orientation
        MFnIntArrayData fi;
        MFnDoubleArrayData fd;
        faces = fi.create(f);
        anchors = fi.create(a);
        weights = fd.create(w);
        lifts = fd.create(l);
        report = std::string("mirrored from ") + src.rt.asChar() + " (" + std::to_string(a.length() / 3) + " vertices)";
    }
    else if (remove)
    {
        MFnIntArrayData fi;
        MFnDoubleArrayData fd;
        faces = fi.create(MIntArray());
        anchors = fi.create(MIntArray());
        weights = fd.create(MDoubleArray());
        lifts = fd.create(MDoubleArray());
    }
    else if (node->buildRetopo(faces, anchors, weights, lifts, report) != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": " + dst.rt + ": " + report.c_str());
        return MS::kFailure;
    }

    // A mesh shape fed by the light mesh keeps its old faces when only the incoming topology changes (561 points on 1680 old
    // faces, then a crash downstream): every consumer is reconnected around the change. The undo runs the steps backwards, so
    // the values are restored before the reconnection as well.
    MPlug outMesh = fnRt.findPlug("outMesh", false);
    MPlugArray dests;
    outMesh.connectedTo(dests, false, true);
    int carried = 0;
    if (dst.melCreated)
    {
        // a tRetopo created by this command: its undo deletes it, nothing to restore
        for (unsigned int i = 0; i < dests.length(); ++i) MGlobal::executeCommand(MString("disconnectAttr \"") + outMesh.name() + "\" \"" + dests[i].name() + "\";");
        MGlobal::executeCommand(arraySetCmd(fnRt.name() + ".retopoFaces", MFnIntArrayData(faces).array()));
        MGlobal::executeCommand(arraySetCmd(fnRt.name() + ".retopoAnchors", MFnIntArrayData(anchors).array()));
        MGlobal::executeCommand(arraySetCmd(fnRt.name() + ".retopoWeights", MFnDoubleArrayData(weights).array()));
        MGlobal::executeCommand(arraySetCmd(fnRt.name() + ".retopoLifts", MFnDoubleArrayData(lifts).array()));
        for (unsigned int i = 0; i < dests.length(); ++i) MGlobal::executeCommand(MString("connectAttr \"") + outMesh.name() + "\" \"" + dests[i].name() + "\";");
        m_hasDgMod = false;
    }
    else
    {
        for (unsigned int i = 0; i < dests.length(); ++i) m_dgMod->disconnect(outMesh, dests[i]);
        m_dgMod->newPlugValue(fnRt.findPlug(TRetopoNode::aFaces, false), faces);
        m_dgMod->newPlugValue(fnRt.findPlug(TRetopoNode::aAnchors, false), anchors);
        m_dgMod->newPlugValue(fnRt.findPlug(TRetopoNode::aWeights, false), weights);
        m_dgMod->newPlugValue(fnRt.findPlug(TRetopoNode::aLifts, false), lifts);
        // the painted maps of the fat follow the inner to its new topology
        if (fnFp && fatNode)
            carried = carryFatMapsToInner(*m_dgMod, *fnFp, fatNode, MFnIntArrayData(anchors).array(),
                                          MFnDoubleArrayData(weights).array(), rtApi);
        for (unsigned int i = 0; i < dests.length(); ++i) m_dgMod->connect(outMesh, dests[i]);
        MStatus s = m_dgMod->doIt();
        if (s != MS::kSuccess) return s;
        m_hasDgMod = true;
    }

    const int after = lightCount();
    // The tPart of the fat takes the new inner and the maps of the sim mesh follow (undone before the modifier, redone after)
    if (partSnap.tpart.length() > 0 && after != partSnap.count)
        fem_builder::remapPartMaps(partSnap, after, m_undoCmds);
    if (!remove) MGlobal::displayInfo(MString("[fem] ") + flag + " " + dst.rt + ": " + report.c_str());
    if (dst.newMesh.length() > 0) MGlobal::displayInfo(MString("[fem] light mesh: ") + dst.newMesh);
    if (carried > 0)
        MGlobal::displayInfo(MString("[fem] ") + flag + " " + dst.rt + ": " + carried + " painted map(s) carried to the "
                             + after + " inner vertices");
    FEM_LOG(std::string("[fem] ") + flag + " " + dst.rt.asChar() + ": " + (remove ? std::string("cleared") : report));
    if (before != after && fnFp)
    {
        // the maps of the sim mesh follow by closest vertex when the inner is simulated; the rest is on the user
        MString msg = MString("[fem] ") + flag + ": the inner went from " + before + " to " + after
                    + (partSnap.tpart.length() > 0 ? " vertices: the maps of the sim mesh were carried by closest vertex"
                                                   : " vertices: repaint (or transfer) the inner maps (attachments, materials)");
        if (fnRt.findPlug("iSculpt", false).isConnected()) msg += ", the sculpt no longer matches the light mesh and is ignored: extract the light mesh and sculpt again";
        MGlobal::displayWarning(msg + ". Cuts given with inner edges must be selected again on the new inner.");
    }
    if (dst.newMesh.length() > 0) setResult(dst.newMesh);
    else setResult(after);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Cuts (docs/theory/cuts.rst): fem -cut / -cutRegions / -cutSeam / -cutPlane / -cutPlaneUpdate /
// -cutPlaneRemove, on a fat (tFat.cut[]: edges of its outer, optionally of its inner) or any other tissue (tTets.cut[]:
// closed edge loops of the mesh the tTets deforms, filled by membranes)
// -----------------------------------------------------------------------

namespace {

// The body a cut acts on: a tFat (fat) or the tTets of a tissue
struct CutBody
{
    MObject node;
    bool    fat = false;
    bool valid() const { return !node.isNull(); }
};

CutBody cutBodyOf(const MString& name)
{
    CutBody b;
    MSelectionList sel;
    const MString fat = fem_builder::findFat(name);
    const MString tets = fat.length() ? MString() : fem_builder::findTets(name);
    const MString node = fat.length() ? fat : tets;
    if (node.length() == 0 || sel.add(node) != MS::kSuccess || sel.getDependNode(0, b.node) != MS::kSuccess)
        return CutBody();
    b.fat = fat.length() > 0;
    return b;
}

// Vertex pair (sorted) -> edge id of a mesh
std::map<std::pair<int, int>, int> edgeIdsByVertices(const MObject& mesh)
{
    std::map<std::pair<int, int>, int> out;
    MFnMesh fn(mesh);
    for (int e = 0; e < fn.numEdges(); ++e)
    {
        int2 v;
        if (fn.getEdgeVertices(e, v) != MS::kSuccess) continue;
        out[{std::min(v[0], v[1]), std::max(v[0], v[1])}] = e;
    }
    return out;
}

// Rest mesh of a mesh attribute of a node and the world matrix of the transform whose shape feeds it (iInner / iOuter of
// a tFat), with that transform's name
bool fatSideMesh(const MFnDependencyNode& fnFat, const char* meshAttr, const char* matrixAttr, MObject& mesh,
                 MMatrix& world, MString& xform)
{
    MPlug meshPlug = fnFat.findPlug(meshAttr, false);
    MPlugArray src;
    meshPlug.connectedTo(src, true, false);
    if (src.length() == 0 || !src[0].node().hasFn(MFn::kMesh)) return false;
    mesh = meshPlug.asMObject();
    if (mesh.isNull()) return false;
    MObject m = fnFat.findPlug(matrixAttr, false).asMObject();
    world = m.isNull() ? MMatrix::identity : MFnMatrixData(m).matrix();
    MDagPath p;
    MDagPath::getAPathTo(src[0].node(), p);
    p.pop();
    xform = p.partialPathName();
    return true;
}

// Mesh a tTets cuts (its deformer input, the rest surface of the body) with the world matrix of the deformed mesh, and
// that mesh's transform (the sim mesh of a combined body)
bool tetsMesh(const MObject& tets, MObject& mesh, MMatrix& world, MString& xform)
{
    MFnDependencyNode fn(tets);
    MPlug in = fn.findPlug("input", false).elementByLogicalIndex(0).child(MPxGeometryFilter::inputGeom);
    mesh = in.asMObject();
    if (mesh.isNull() || !mesh.hasFn(MFn::kMeshData)) return false;
    xform = MString(part_mapping::deformed_transform(tets, 0).c_str());
    world = MMatrix::identity;
    MSelectionList sel;
    MDagPath path;
    if (xform.length() > 0 && sel.add(xform) == MS::kSuccess && sel.getDagPath(0, path) == MS::kSuccess)
        world = path.inclusiveMatrix();
    return true;
}

// The loops of a tissue cut checked like the tTets meshes them (fem_cut_loop_sheet): "" when valid, else the reason.
// nRegions (may be null): regions of the surface.
MString tissueCutError(const MObject& mesh, const MMatrix& world, const std::vector<int>& edgeIds, int* nRegions)
{
    if (!femgeom_loader::cut_loop_sheet || !femgeom_loader::free_cut_sheet)
        return "FEMGeom.dll too old for tissue cuts (fem_cut_loop_sheet)";
    MFnMesh fn(mesh);
    MPointArray pts;
    fn.getPoints(pts, MSpace::kObject);
    std::vector<float> pos;
    pos.reserve(pts.length() * 3);
    for (unsigned int i = 0; i < pts.length(); ++i)
    {
        const MPoint w = pts[i] * world;
        pos.insert(pos.end(), {(float)w.x, (float)w.y, (float)w.z});
    }
    std::vector<int> tris;
    oz_mesh_surface::triangles(fn, pos.data(), pts.length(), nullptr, tris);
    std::vector<int> pairs;
    for (int e : edgeIds)
    {
        int2 v;
        if (e < 0 || e >= fn.numEdges() || fn.getEdgeVertices(e, v) != MS::kSuccess) continue;
        pairs.push_back(v[0]);
        pairs.push_back(v[1]);
    }
    if (pairs.empty()) return "no edge";
    FEMCutSheetResult cs{};
    char err[512] = {};
    if (femgeom_loader::cut_loop_sheet(pos.data(), (int)pos.size(), tris.data(), (int)tris.size(), pairs.data(),
                                       (int)pairs.size(), nullptr, 0.f, &cs, err, sizeof(err)) != FEM_OK)
        return MString(err);
    if (nRegions) *nRegions = cs.n_regions;
    femgeom_loader::free_cut_sheet(&cs);
    return MString();
}

// Edge ids of the enabled tTets.cut[] elements, the element `skip` excluded (null plug: none excluded)
std::vector<int> tetsCutEdges(const MObject& tets, const MPlug& skip = MPlug())
{
    std::vector<int> out;
    MPlug arr = MFnDependencyNode(tets).findPlug("cut", false);
    MIntArray used;
    arr.getExistingArrayAttributeIndices(used);
    for (unsigned int k = 0; k < used.length(); ++k)
    {
        MPlug elem = arr.elementByLogicalIndex((unsigned int)used[k]);
        // by logical index: MPlug == does not tell two elements of the same compound array apart
        if (!skip.isNull() && elem.logicalIndex() == skip.logicalIndex()) continue;
        if (!elem.child(TTetsNode::aCutEnable).asBool()) continue;
        MObject ids = elem.child(TTetsNode::aCutEdges).asMObject();
        if (ids.isNull()) continue;
        const MIntArray a = MFnIntArrayData(ids).array();
        for (unsigned int i = 0; i < a.length(); ++i) out.push_back(a[i]);
    }
    return out;
}

unsigned int nextCutIndex(MPlug cutArr)
{
    MIntArray used;
    cutArr.getExistingArrayAttributeIndices(used);
    int index = 0;
    for (unsigned int k = 0; k < used.length(); ++k) index = std::max(index, used[k] + 1);
    return (unsigned int)index;
}

// Selected edges of a body, as the ids its cut[] stores: fat -> outer / inner source edges (edges picked on its sim mesh
// are converted by their vertices), tissue -> edges of the mesh its tTets deforms (edges picked on a source of a
// combined body are converted). False with an error shown when an edge belongs to another body or has no match.
bool cutEdgesOfSelection(const MSelectionList& sel, const char* flag, CutBody& body, MIntArray& outer, MIntArray& inner)
{
    struct Item { MDagPath path; MIntArray ids; };
    std::vector<Item> items;
    for (unsigned int i = 0; i < sel.length(); ++i)
    {
        MDagPath path;
        MObject comp;
        if (sel.getDagPath(i, path, comp) != MS::kSuccess || comp.isNull() || comp.apiType() != MFn::kMeshEdgeComponent)
            continue;
        Item it;
        it.path = path;
        MFnSingleIndexedComponent(comp).getElements(it.ids);
        items.push_back(it);
    }
    for (const Item& it : items)
    {
        MDagPath xform = it.path;
        if (xform.node().hasFn(MFn::kShape)) xform.pop();
        const CutBody b = cutBodyOf(xform.fullPathName());
        if (!b.valid())
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + xform.partialPathName() + " is not a tissue or a fat");
            return false;
        }
        if (body.valid() && !(body.node == b.node))
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": the edges belong to several bodies, cut one at a time");
            return false;
        }
        body = b;
        MDagPath shape = it.path;
        shape.extendToShape();
        MFnMesh fnSel(shape);
        if (b.fat)
        {
            // the source mesh of each side; edges of another mesh (the sim mesh) are matched by their vertices
            MFnDependencyNode fnFat(b.node);
            MObject meshes[2];
            MMatrix world;
            MString names[2];
            fatSideMesh(fnFat, "iInner", "iInnerMatrix", meshes[0], world, names[0]);
            fatSideMesh(fnFat, "iOuter", "iOuterMatrix", meshes[1], world, names[1]);
            const int nInner = meshes[0].isNull() ? 0 : MFnMesh(meshes[0]).numVertices();
            int side = -1;
            for (int s = 0; s < 2; ++s)
            {
                MPlugArray src;
                fnFat.findPlug(s ? "iOuter" : "iInner", false).connectedTo(src, true, false);
                if (src.length() == 0) continue;
                MDagPath p;
                MDagPath::getAPathTo(src[0].node(), p);
                p.pop();
                if (p == xform) side = s;
            }
            if (side >= 0)
            {
                for (unsigned int k = 0; k < it.ids.length(); ++k) (side ? outer : inner).append(it.ids[k]);
                continue;
            }
            std::map<std::pair<int, int>, int> ids[2];
            for (int s = 0; s < 2; ++s) if (!meshes[s].isNull()) ids[s] = edgeIdsByVertices(meshes[s]);
            for (unsigned int k = 0; k < it.ids.length(); ++k)
            {
                int2 v;
                if (fnSel.getEdgeVertices(it.ids[k], v) != MS::kSuccess) continue;
                const int s = v[0] >= nInner && v[1] >= nInner ? 1 : (v[0] < nInner && v[1] < nInner ? 0 : -1);
                const int off = s == 1 ? nInner : 0;
                auto f = s >= 0 ? ids[s].find({std::min(v[0], v[1]) - off, std::max(v[0], v[1]) - off}) : ids[0].end();
                if (s < 0 || f == ids[s].end())
                {
                    MGlobal::displayError(MString("[fem] ") + flag + ": edge " + it.ids[k] + " of " + xform.partialPathName()
                                          + " is not an edge of the inner or of the outer of the fat");
                    return false;
                }
                (s ? outer : inner).append(f->second);
            }
            continue;
        }
        // tissue: edges of the mesh the tTets deforms
        MObject mesh;
        MMatrix world;
        MString tetsXform;
        if (!tetsMesh(b.node, mesh, world, tetsXform))
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + MFnDependencyNode(b.node).name() + " has no input mesh");
            return false;
        }
        MString sim;
        int offset = 0;
        const bool source = fem_builder::sourceRangeInSim(xform.fullPathName(), sim, offset);
        if (!source)
        {
            for (unsigned int k = 0; k < it.ids.length(); ++k) outer.append(it.ids[k]);
            continue;
        }
        const auto ids = edgeIdsByVertices(mesh);
        for (unsigned int k = 0; k < it.ids.length(); ++k)
        {
            int2 v;
            if (fnSel.getEdgeVertices(it.ids[k], v) != MS::kSuccess) continue;
            auto f = ids.find({std::min(v[0], v[1]) + offset, std::max(v[0], v[1]) + offset});
            if (f == ids.end())
            {
                MGlobal::displayError(MString("[fem] ") + flag + ": edge " + it.ids[k] + " of " + xform.partialPathName()
                                      + " has no match in the simulated mesh");
                return false;
            }
            outer.append(f->second);
        }
    }
    return body.valid();
}

// The cut[] element a plane drives on a body (null plug when none yet; any body when body is null)
MPlug cutElementOf(const MObject& plane, const MObject& body = MObject())
{
    MPlugArray dsts;
    MFnDependencyNode(plane).findPlug("message", false).connectedTo(dsts, false, true);
    for (unsigned int i = 0; i < dsts.length(); ++i)
    {
        const MString t = MFnDependencyNode(dsts[i].node()).typeName();
        if ((t == "tFat" || t == "tTets") && dsts[i].isChild() && (body.isNull() || dsts[i].node() == body))
            return dsts[i].parent();
    }
    return MPlug();
}

} // namespace

// -cut [-cutDepth d] [-cutIndex k]: the selected edges cut the body. Fat: outer edges (+ the inner edges facing them),
// tFat.cut[], a partial fold with -cutDepth < 1. Tissue: closed loops that split it in pieces (checked now), tTets.cut[].
// -cutIndex k: the edges replace those of the existing cut[k] (rebuild; its seam and settings are kept).
MStatus FemCommand::doCut(const MArgDatabase& adb)
{
    MSelectionList sel;
    adb.getObjects(sel);
    if (sel.length() == 0) MGlobal::getActiveSelectionList(sel);
    CutBody body;
    MIntArray outerEdges, innerEdges;
    if (!cutEdgesOfSelection(sel, "-cut", body, outerEdges, innerEdges))
    {
        if (!body.valid())
            MGlobal::displayError("[fem] -cut: select edges of a tissue (closed loops) or of a fat (outer edges, optionally "
                                  "the inner edges facing them)");
        return MS::kInvalidParameter;
    }
    MFnDependencyNode fnBody(body.node);
    const double depth = adb.isFlagSet(kFlagCutDepth) ? adb.flagArgumentDouble(kFlagCutDepth, 0) : 1.0;
    MPlug cutArr = fnBody.findPlug("cut", false);
    const bool replace = adb.isFlagSet(kFlagCutIndex);
    MPlug replaced;   // the cut[k] rebuilt (null: a new cut)
    if (replace)
    {
        const int k = adb.flagArgumentInt(kFlagCutIndex, 0);
        MIntArray used;
        cutArr.getExistingArrayAttributeIndices(used);
        for (unsigned int i = 0; i < used.length(); ++i)
            if (used[i] == k) replaced = cutArr.elementByLogicalIndex((unsigned int)k);
        if (replaced.isNull())
        {
            MGlobal::displayError(MString("[fem] -cut -cutIndex: ") + fnBody.name() + ".cut[" + k + "] does not exist");
            return MS::kInvalidParameter;
        }
    }

    if (body.fat)
    {
        if (outerEdges.length() == 0)
        {
            MGlobal::displayError("[fem] -cut: select edges of the outer mesh of the fat (bottom of the fold), and optionally "
                                  "the inner edges facing them");
            return MS::kInvalidParameter;
        }
        // A through cut splits the fat into one tet mesh per region only when its edges split the outer surface: the
        // path must close on itself or run from border to border. Otherwise it keeps the virtual nodes, which leak on the
        // coarse fat tets: say so now, with the open ends to complete.
        MObject outer;
        MMatrix world;
        MString outerXform;
        if (depth >= 1.0 && fatSideMesh(fnBody, "iOuter", "iOuterMatrix", outer, world, outerXform))
        {
            std::vector<int> edges(outerEdges.length()), openEnds;
            for (unsigned int k = 0; k < outerEdges.length(); ++k) edges[k] = outerEdges[k];
            if (mesh_tool_commands::cutRegions(outer, edges, nullptr, &openEnds) < 2)
            {
                MString ends;
                for (size_t k = 0; k < openEnds.size() && k < 8; ++k)
                    ends += MString(k ? " " : "") + outerXform + ".vtx[" + openEnds[k] + "]";
                MGlobal::displayWarning("[fem] -cut: the edges do not split the outer surface, the cut keeps virtual nodes "
                                        "(leaky on coarse tets). Complete the edge path so it closes on itself or runs from "
                                        "border to border"
                                        + (openEnds.empty() ? MString(" (it ends on a hole?)") : MString(": open ends ") + ends));
            }
        }
    }
    else
    {
        if (adb.isFlagSet(kFlagCutDepth))
            MGlobal::displayWarning("[fem] -cut: -cutDepth ignored on a tissue (through cuts only)");
        MObject mesh;
        MMatrix world;
        MString xform;
        tetsMesh(body.node, mesh, world, xform);
        std::vector<int> all = tetsCutEdges(body.node, replaced);
        const size_t before = all.size();
        for (unsigned int k = 0; k < outerEdges.length(); ++k) all.push_back(outerEdges[k]);
        std::vector<int> alone(all.begin() + (std::ptrdiff_t)before, all.end());
        MString err;
        // an edge of another cut: the two cuts would be one loop counted twice
        const std::set<int> others(all.begin(), all.begin() + (std::ptrdiff_t)before);
        for (int e : alone)
            if (others.count(e)) { err = MString("edge ") + e + " already belongs to another cut"; break; }
        if (err.length() == 0) err = tissueCutError(mesh, world, alone, nullptr);
        if (err.length() == 0 && before > 0)
        {
            err = tissueCutError(mesh, world, all, nullptr);
            if (err.length()) err = "with the other cuts of " + fnBody.name() + ": " + err;
        }
        if (err.length())
        {
            MGlobal::displayError(MString("[fem] -cut: ") + xform + ": " + err);
            return MS::kInvalidParameter;
        }
    }

    const unsigned int index = replace ? replaced.logicalIndex() : nextCutIndex(cutArr);
    MPlug elem = cutArr.elementByLogicalIndex(index);
    const MString elemName = fnBody.name() + ".cut[" + index + "]";
    auto setIds = [&](const char* name, const MIntArray& ids) {
        MObject attr = fnBody.attribute(MString(name));
        if (replace)
        {
            // undo: the previous edge list back
            MIntArray old;
            MObject oldData = elem.child(attr).asMObject();
            if (!oldData.isNull()) old = MFnIntArrayData(oldData).array();
            MString cmd = MString("setAttr \"") + elemName + "." + name + "\" -type Int32Array " + (int)old.length();
            for (unsigned int i = 0; i < old.length(); ++i) cmd += MString(" ") + old[i];
            m_undoCmds.append(cmd + ";");
        }
        MFnIntArrayData fnData;
        MObject data = fnData.create(ids);
        elem.child(attr).setValue(data);
    };
    if (body.fat)
    {
        setIds("cutOuterEdges", outerEdges);
        setIds("cutInnerEdges", innerEdges);
        if (adb.isFlagSet(kFlagCutDepth) && !replace)
            elem.child(TFatNode::aCutDepth).setDouble(std::min(1.0, std::max(0.0, depth)));
    }
    else
        setIds("cutEdges", outerEdges);
    // a new through cut is sewn by default (fixed seam): Seam Off opens it. Set on the element, not as the attribute
    // default, so that the cuts of the saved scenes (seam off by default then) keep their seam.
    if (!replace && depth >= 1.0)
        elem.child(body.fat ? TFatNode::aSeamMode : TTetsNode::aSeamMode).setShort(1);

    if (!replace) m_undoCmds.append(MString("removeMultiInstance -break true \"") + elemName + "\";");
    setResult(elemName);
    MGlobal::displayInfo(MString(replace ? "[fem] Cut rebuilt " : "[fem] Cut ") + elemName + ": " + (int)outerEdges.length()
                         + (body.fat ? MString(" outer edges") : MString(" edges"))
                         + (innerEdges.length() ? MString(", ") + (int)innerEdges.length() + " inner edges" : MString("")));
    return MS::kSuccess;
}

// -cutSeam off|fixed [body | edges]: seam of the lips of the cuts sharing a selected edge, else of every cut of the
// given bodies. "sliding" is accepted but hidden from the user
MStatus FemCommand::doCutSeam(const MArgDatabase& adb)
{
    const MString arg = adb.flagArgumentString(kFlagCutSeam, 0);
    int mode = -1;
    if (arg == "off" || arg == "0") mode = 0;
    if (arg == "fixed" || arg == "1") mode = 1;
    if (arg == "sliding" || arg == "2") mode = 2;
    if (mode < 0)
    {
        MGlobal::displayError("[fem] -cutSeam: off or fixed");
        return MS::kInvalidParameter;
    }
    MSelectionList sel;
    adb.getObjects(sel);
    if (sel.length() == 0) MGlobal::getActiveSelectionList(sel);
    // bodies and the edges designating their cuts (no edge: every cut)
    struct Target { CutBody body; std::set<int> outer, inner; bool all = false; };
    std::vector<Target> targets;
    auto targetOf = [&](const CutBody& b) -> Target& {
        for (Target& t : targets) if (t.body.node == b.node) return t;
        targets.push_back(Target{b});
        return targets.back();
    };
    for (unsigned int i = 0; i < sel.length(); ++i)
    {
        MDagPath path;
        MObject comp;
        if (sel.getDagPath(i, path, comp) == MS::kSuccess && !comp.isNull() && comp.apiType() == MFn::kMeshEdgeComponent)
        {
            MSelectionList one;
            one.add(path, comp);
            CutBody b;
            MIntArray outer, inner;
            if (!cutEdgesOfSelection(one, "-cutSeam", b, outer, inner)) return MS::kInvalidParameter;
            Target& t = targetOf(b);
            for (unsigned int k = 0; k < outer.length(); ++k) t.outer.insert(outer[k]);
            for (unsigned int k = 0; k < inner.length(); ++k) t.inner.insert(inner[k]);
            continue;
        }
        MString name;
        MObject node;
        if (sel.getDependNode(i, node) != MS::kSuccess) continue;
        name = node.hasFn(MFn::kDagNode) ? MFnDagNode(node).fullPathName() : MFnDependencyNode(node).name();
        const CutBody b = cutBodyOf(name);
        if (!b.valid())
        {
            MGlobal::displayError(MString("[fem] -cutSeam: ") + name + " is not a tissue or a fat");
            return MS::kInvalidParameter;
        }
        targetOf(b).all = true;
    }
    if (targets.empty())
    {
        MGlobal::displayError("[fem] -cutSeam: select a cut body (tissue, fat) or edges of its cuts");
        return MS::kInvalidParameter;
    }
    int changed = 0;
    for (const Target& t : targets)
    {
        MFnDependencyNode fn(t.body.node);
        MPlug arr = fn.findPlug("cut", false);
        MIntArray used;
        arr.getExistingArrayAttributeIndices(used);
        for (unsigned int k = 0; k < used.length(); ++k)
        {
            MPlug elem = arr.elementByLogicalIndex((unsigned int)used[k]);
            bool hit = t.all;
            const char* attrs[2] = {t.body.fat ? "cutOuterEdges" : "cutEdges", "cutInnerEdges"};
            for (int s = 0; s < (t.body.fat ? 2 : 1) && !hit; ++s)
            {
                MObject attr = fn.attribute(MString(attrs[s]));
                MObject ids = elem.child(attr).asMObject();
                if (ids.isNull()) continue;
                const MIntArray a = MFnIntArrayData(ids).array();
                const std::set<int>& want = s ? t.inner : t.outer;
                for (unsigned int i = 0; i < a.length() && !hit; ++i) hit = want.count(a[i]) > 0;
            }
            if (!hit) continue;
            MObject seamAttr = fn.attribute("seamMode");
            m_dgMod->newPlugValueShort(elem.child(seamAttr), (short)mode);
            ++changed;
        }
    }
    if (changed == 0)
    {
        MGlobal::displayError("[fem] -cutSeam: no cut uses the selected edges");
        return MS::kInvalidParameter;
    }
    MStatus s = m_dgMod->doIt();
    if (s != MS::kSuccess) return s;
    m_hasDgMod = true;
    MGlobal::displayInfo(MString("[fem] -cutSeam ") + arg + ": " + changed + " cut(s)");
    setResult(changed);
    return MS::kSuccess;
}

// Edges between two faces on either side of the rectangle (local XZ plane, normal +Y) whose centroids project inside it:
// the edge path closest to where the surface crosses the plane. The shared law (oz_cut::plane_edges, also
// oz_law_cut_plane_edges), given the edge list of the mesh: the result is edge ids, ascending.
static std::vector<int> planeCutEdges(const MObject& mesh, const MMatrix& meshWorld, const MMatrix& planeWorld,
                                      double width, double height)
{
    const MMatrix toPlane = meshWorld * planeWorld.inverse();
    MFnMesh fn(mesh);
    MPointArray pts;
    fn.getPoints(pts, MSpace::kObject);
    MIntArray counts, verts;
    fn.getVertices(counts, verts);
    std::vector<double> flat(3 * (size_t)pts.length());
    for (unsigned int i = 0; i < pts.length(); ++i)
    {
        flat[3 * i] = pts[i].x;
        flat[3 * i + 1] = pts[i].y;
        flat[3 * i + 2] = pts[i].z;
    }
    std::vector<int> cnt(counts.length()), con(verts.length()), edgeVerts(2 * (size_t)fn.numEdges());
    for (unsigned int f = 0; f < counts.length(); ++f) cnt[f] = counts[f];
    for (unsigned int i = 0; i < verts.length(); ++i) con[i] = verts[i];
    for (int e = 0; e < fn.numEdges(); ++e)
    {
        int2 v;
        fn.getEdgeVertices(e, v);
        edgeVerts[2 * (size_t)e] = v[0];
        edgeVerts[2 * (size_t)e + 1] = v[1];
    }
    double m[16];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) m[4 * r + c] = toPlane(r, c);
    std::vector<int> edges;
    oz_cut::plane_edges(flat.data(), cnt.data(), cnt.size(), con.data(), edgeVerts.data(), (size_t)fn.numEdges(), m, width,
                        height, edges);
    return edges;
}

// The tCutPlane shape of a name (the shape or its transform), null when it is not one
static MObject cutPlaneOf(const MString& name)
{
    MSelectionList sel;
    MDagPath path;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return MObject();
    if (MFnDependencyNode(path.node()).typeName() == "tCutPlane") return path.node();
    unsigned int n = 0;
    path.numberOfShapesDirectlyBelow(n);
    for (unsigned int s = 0; s < n; ++s)
    {
        MDagPath shape = path;
        if (shape.extendToShapeDirectlyBelow(s) == MS::kSuccess
            && MFnDependencyNode(shape.node()).typeName() == "tCutPlane") return shape.node();
    }
    return MObject();
}

// -cutPlane body / -cutPlaneUpdate [planes | bodies] / -cutPlaneRemove planes (docs/theory/cuts.rst): a
// tCutPlane rectangle writes a through cut of its body (cut[k], plane.message -> cut[k].cutPlane) only when updated;
// moving it evaluates nothing. The plane is a tool: removing it keeps its cut.
MStatus FemCommand::doCutPlane(const MArgDatabase& adb, int mode)
{
    static const char* kFlags[3] = {"-cutPlane", "-cutPlaneUpdate", "-cutPlaneRemove"};
    const char* flag = kFlags[mode];
    MStringArray objects;
    getObjects(adb, objects);
    auto bodyName = [](const CutBody& b) { return MFnDependencyNode(b.node).name(); };

    // 0b. -cutPlane plane body: an existing plane (re)linked to a body (iBody), its cut written on the next Update
    if (mode == 0 && objects.length() >= 2 && !cutPlaneOf(objects[0]).isNull())
    {
        const MObject plane = cutPlaneOf(objects[0]);
        const CutBody body = cutBodyOf(objects[1]);
        if (!body.valid())
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + objects[1] + " is not a tissue or a fat");
            return MS::kInvalidParameter;
        }
        const MString planeShape = MFnDependencyNode(plane).name(), target = bodyName(body);
        MString previous;
        MGlobal::executeCommand(MString("connectionInfo -sourceFromDestination \"") + planeShape + ".iBody\"", previous);
        MGlobal::executeCommand(MString("connectAttr -f \"") + target + ".message\" \"" + planeShape + ".iBody\";");
        m_undoCmds.append(previous.length() > 0
            ? MString("connectAttr -f \"") + previous + "\" \"" + planeShape + ".iBody\";"
            : MString("disconnectAttr \"") + target + ".message\" \"" + planeShape + ".iBody\";");
        MGlobal::displayInfo(MString("[fem] ") + flag + ": " + planeShape + " linked to " + target
                             + ", Update Cut Planes writes its cut");
        setResult(target);
        return MS::kSuccess;
    }

    // 0. A new plane on the body, centred on its rest surface (outer of a fat), not cutting yet
    if (mode == 0)
    {
        const CutBody body = objects.length() > 0 ? cutBodyOf(objects[0]) : CutBody();
        if (!body.valid())
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": give a tissue or a fat (mesh, tFat or tTets)");
            return MS::kInvalidParameter;
        }
        MFnDependencyNode fnBody(body.node);
        MObject mesh;
        MMatrix world;
        MString meshXform;
        MBoundingBox box;
        const bool ok = body.fat ? fatSideMesh(fnBody, "iOuter", "iOuterMatrix", mesh, world, meshXform)
                                 : tetsMesh(body.node, mesh, world, meshXform);
        if (ok)
        {
            MPointArray pts;
            MFnMesh(mesh).getPoints(pts, MSpace::kObject);
            for (unsigned int i = 0; i < pts.length(); ++i) box.expand(pts[i] * world);
        }
        const double size = box.width() + box.height() + box.depth() > 0.0
            ? 1.25 * std::max(box.width(), std::max(box.height(), box.depth())) : 10.0;   // wider than the body
        const MString base = fem_builder::safeName(meshXform.length() ? meshXform : fnBody.name());
        MString xform;
        MGlobal::executeCommand(MString("createNode -skipSelect transform -name \"") + base + "_cutPlane1\"", xform);
        MString shape;
        MGlobal::executeCommand(MString("createNode -skipSelect tCutPlane -parent \"") + xform + "\" -name \"" + xform
                                + "Shape\"", shape);
        const MPoint c = box.center();
        MGlobal::executeCommand(MString("setAttr \"") + xform + ".translate\" " + c.x + " " + c.y + " " + c.z + ";");
        MGlobal::executeCommand(MString("setAttr \"") + shape + ".width\" " + size + ";");
        MGlobal::executeCommand(MString("setAttr \"") + shape + ".height\" " + size + ";");
        MGlobal::executeCommand(MString("connectAttr \"") + fnBody.name() + ".message\" \"" + shape + ".iBody\";");
        MGlobal::executeCommand(MString("select -replace \"") + xform + "\";");
        m_undoCmds.append(MString("if (`objExists \"") + xform + "\"`) delete \"" + xform + "\";");
        MGlobal::displayInfo(MString("[fem] ") + flag + ": " + xform + " on " + fnBody.name()
                             + ": place it across the body, then Update Cut Planes (fem -cutPlaneUpdate)");
        setResult(xform);
        return MS::kSuccess;
    }

    // The planes: given (planes, or bodies = all their planes), else every plane of the scene
    std::vector<MObject> planes;
    auto addPlane = [&](const MObject& p) {
        for (const MObject& q : planes) if (q == p) return;
        planes.push_back(p);
    };
    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        const MObject plane = cutPlaneOf(objects[i]);
        if (!plane.isNull()) { addPlane(plane); continue; }
        const CutBody body = mode == 1 ? cutBodyOf(objects[i]) : CutBody();
        if (!body.valid())
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + objects[i] + " is not a cut plane"
                                  + (mode == 1 ? MString(" nor a cut body (tissue, fat)") : MString()));
            return MS::kInvalidParameter;
        }
        MPlugArray dsts;
        MFnDependencyNode(body.node).findPlug("message", false).connectedTo(dsts, false, true);
        for (unsigned int k = 0; k < dsts.length(); ++k)
            if (MFnDependencyNode(dsts[k].node()).typeName() == "tCutPlane") addPlane(dsts[k].node());
    }
    if (objects.length() == 0 && mode == 1)
        for (MItDependencyNodes it; !it.isDone(); it.next())
            if (MFnDependencyNode(it.thisNode()).typeName() == "tCutPlane") addPlane(it.thisNode());
    if (planes.empty())
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": no cut plane (select planes, or a body for all its planes)");
        return MS::kInvalidParameter;
    }

    // 2. Remove: the planes only, their cuts stay (Delete Cut removes a cut)
    if (mode == 2)
    {
        for (const MObject& plane : planes) m_dagDeleteMod->deleteNode(MFnDagNode(plane).parent(0));
        MGlobal::clearSelectionList();
        MStatus s = m_dagDeleteMod->doIt();
        if (s != MS::kSuccess) return s;
        m_hasDgMod = true;
        MGlobal::displayInfo(MString("[fem] ") + flag + ": " + (int)planes.size() + " plane(s) removed, their cuts kept");
        setResult((int)planes.size());
        return MS::kSuccess;
    }

    // 1. Update: every plane computed first, nothing is written when one of them fails
    struct PlaneCut { MObject plane; CutBody body; MPlug elem; MIntArray outer, inner; };
    std::vector<PlaneCut> cuts;
    for (const MObject& plane : planes)
    {
        MFnDagNode fnPlane(plane);
        const MString planeName = MFnDagNode(fnPlane.parent(0)).name();
        MPlugArray src;
        fnPlane.findPlug("iBody", false).connectedTo(src, true, false);
        const MString srcType = src.length() ? MFnDependencyNode(src[0].node()).typeName() : MString();
        if (srcType != "tFat" && srcType != "tTets")
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + planeName + " is not linked to a body (iBody)");
            return MS::kFailure;
        }
        PlaneCut pc;
        pc.plane = plane;
        pc.body.node = src[0].node();
        pc.body.fat = srcType == "tFat";
        pc.elem = cutElementOf(plane, pc.body.node);
        MFnDependencyNode fnBody(pc.body.node);
        MDagPath planePath;
        MDagPath::getAPathTo(plane, planePath);
        const MMatrix planeWorld = planePath.inclusiveMatrix();
        const double w = fnPlane.findPlug("width", false).asDouble(), h = fnPlane.findPlug("height", false).asDouble();

        if (!pc.body.fat)
        {
            MObject mesh;
            MMatrix world;
            MString xform;
            if (!tetsMesh(pc.body.node, mesh, world, xform))
            {
                MGlobal::displayError(MString("[fem] ") + flag + ": " + fnBody.name() + " has no input mesh");
                return MS::kFailure;
            }
            const std::vector<int> edges = planeCutEdges(mesh, world, planeWorld, w, h);
            if (edges.empty())
            {
                MGlobal::displayError(MString("[fem] ") + flag + ": " + planeName + " does not cross " + xform
                                      + ": move it across the tissue");
                return MS::kFailure;
            }
            MString err = tissueCutError(mesh, world, edges, nullptr);
            if (err.length() == 0)
            {
                std::vector<int> all = tetsCutEdges(pc.body.node, pc.elem);
                if (!all.empty())
                {
                    all.insert(all.end(), edges.begin(), edges.end());
                    err = tissueCutError(mesh, world, all, nullptr);
                    if (err.length()) err = "with the other cuts: " + err;
                }
            }
            if (err.length())
            {
                MGlobal::displayError(MString("[fem] ") + flag + ": " + planeName + " does not cut " + xform
                                      + " along complete loops (enlarge or move it): " + err);
                return MS::kFailure;
            }
            for (int e : edges) pc.outer.append(e);
            cuts.push_back(pc);
            continue;
        }

        const char* sides[2][3] = {{"iOuter", "iOuterMatrix", "outer"}, {"iInner", "iInnerMatrix", "inner"}};
        for (int s = 0; s < 2; ++s)
        {
            MObject mesh;
            MMatrix world;
            MString xform;
            if (!fatSideMesh(fnBody, sides[s][0], sides[s][1], mesh, world, xform))
            {
                if (s == 0)
                {
                    MGlobal::displayError(MString("[fem] ") + flag + ": " + fnBody.name() + " has no outer mesh");
                    return MS::kFailure;
                }
                continue;
            }
            const std::vector<int> edges = planeCutEdges(mesh, world, planeWorld, w, h);
            if (edges.empty())
            {
                if (s == 1) continue;   // the plane may stay on the outer side of the inner
                MGlobal::displayError(MString("[fem] ") + flag + ": " + planeName + " does not cross the outer "
                                      + xform + ": move it across the fat");
                return MS::kFailure;
            }
            std::vector<int> openEnds;
            if (mesh_tool_commands::cutRegions(mesh, edges, nullptr, &openEnds) < 2)
            {
                MString ends;
                for (size_t k = 0; k < openEnds.size() && k < 8; ++k)
                    ends += MString(k ? " " : "") + xform + ".vtx[" + openEnds[k] + "]";
                MGlobal::displayError(MString("[fem] ") + flag + ": " + planeName + " does not cut the " + sides[s][2]
                                      + " " + xform + " along a complete loop (closed or from border to border)"
                                      + (openEnds.empty() ? MString(": does it end on a hole?")
                                                          : MString(": enlarge or move it, open ends ") + ends));
                return MS::kFailure;
            }
            MIntArray& out = s == 0 ? pc.outer : pc.inner;
            for (int e : edges) out.append(e);
        }
        cuts.push_back(pc);
    }

    // Writes: an existing cut through the modifier (undo restores its edges), a new one as fem -cut does
    int created = 0, updated = 0;
    for (const PlaneCut& pc : cuts)
    {
        MFnDependencyNode fnBody(pc.body.node);
        MFnIntArrayData fnData;
        MObject outerAttr = pc.body.fat ? TFatNode::aCutOuterEdges : TTetsNode::aCutEdges;
        if (!pc.elem.isNull())
        {
            MObject o = fnData.create(pc.outer);
            m_dgMod->newPlugValue(pc.elem.child(outerAttr), o);
            if (pc.body.fat)
            {
                MObject in = fnData.create(pc.inner);
                m_dgMod->newPlugValue(pc.elem.child(TFatNode::aCutInnerEdges), in);
            }
            ++updated;
            continue;
        }
        MPlug cutArr = fnBody.findPlug("cut", false);
        const unsigned int index = nextCutIndex(cutArr);
        MPlug elem = cutArr.elementByLogicalIndex(index);
        MObject outerData = fnData.create(pc.outer);
        elem.child(outerAttr).setValue(outerData);
        if (pc.body.fat)
        {
            MObject innerData = fnData.create(pc.inner);
            elem.child(TFatNode::aCutInnerEdges).setValue(innerData);
        }
        elem.child(pc.body.fat ? TFatNode::aSeamMode : TTetsNode::aSeamMode).setShort(1);   // new cut: fixed seam
        const MString elemName = fnBody.name() + ".cut[" + index + "]";
        MGlobal::executeCommand(MString("connectAttr \"") + MFnDependencyNode(pc.plane).name() + ".message\" \"" + elemName
                                + ".cutPlane\";");
        m_undoCmds.append(MString("removeMultiInstance -break true \"") + elemName + "\";");
        ++created;
    }
    if (updated > 0)
    {
        MStatus s = m_dgMod->doIt();
        if (s != MS::kSuccess) return s;
        m_hasDgMod = true;
    }
    for (const PlaneCut& pc : cuts)
        FEM_LOG(std::string("[fem] -cutPlaneUpdate ") + MFnDagNode(MFnDagNode(pc.plane).parent(0)).name().asChar() + ": "
                + std::to_string(pc.outer.length()) + (pc.body.fat ? " outer / " + std::to_string(pc.inner.length())
                                                                   + " inner edges" : std::string(" edges")));
    MGlobal::displayInfo(MString("[fem] ") + flag + ": " + created + " cut(s) created, " + updated + " updated");
    setResult((int)cuts.size());
    return MS::kSuccess;
}

// -cutRegions body: one tTets.region[r] per region of a cut body, with the current tTets settings (every region is
// meshed separately: edit regionTetSize etc.)
MStatus FemCommand::doCutRegions(const MArgDatabase& adb)
{
    MStringArray objs;
    getObjects(adb, objs);
    const CutBody body = objs.length() ? cutBodyOf(objs[0]) : CutBody();
    if (!body.valid())
    {
        MGlobal::displayError("[fem] -cutRegions: select a cut tissue or fat (mesh, tFat or tTets)");
        return MS::kInvalidParameter;
    }
    MFnDependencyNode fnBody(body.node);
    int nRegions = 0;
    MObject tets;
    if (body.fat)
    {
        // region count: evaluate tFat.oFat
        MObject data = fnBody.findPlug("oFat", false).asMObject();
        if (!data.isNull())
        {
            MFnPluginData fnData(data);
            if (const GeoData* gd = static_cast<const GeoData*>(fnData.constData()))
                for (int r : gd->payload.fat_region) nRegions = std::max(nRegions, r + 1);
        }
        // its tTets: downstream of the tGeo fed by tFat.oFat (tGeo -> tTissue -> tTets)
        MPlugArray dst;
        fnBody.findPlug("oFat", false).connectedTo(dst, false, true);
        std::vector<MObject> front;
        for (unsigned int i = 0; i < dst.length(); ++i) front.push_back(dst[i].node());
        for (int hop = 0; hop < 4 && tets.isNull() && !front.empty(); ++hop)
        {
            std::vector<MObject> next;
            for (const MObject& n : front)
            {
                MFnDependencyNode fn(n);
                if (fn.typeName() == "tTets") { tets = n; break; }
                MPlugArray out;
                fn.findPlug("oGeo", false).connectedTo(out, false, true);
                for (unsigned int i = 0; i < out.length(); ++i) next.push_back(out[i].node());
            }
            front.swap(next);
        }
        if (tets.isNull())
        {
            MGlobal::displayError(MString("[fem] -cutRegions: no tTets found downstream of ") + fnBody.name());
            return MS::kFailure;
        }
    }
    else
    {
        tets = body.node;
        MObject mesh;
        MMatrix world;
        MString xform;
        const std::vector<int> edges = tetsCutEdges(tets);
        if (!edges.empty() && tetsMesh(tets, mesh, world, xform)) tissueCutError(mesh, world, edges, &nRegions);
    }
    if (nRegions < 2)
    {
        MGlobal::displayError(MString("[fem] -cutRegions: ") + fnBody.name() + " is not split into regions: it needs a "
                              "through cut whose edges close on themselves" + (body.fat ? " or run from border to border" : ""));
        return MS::kInvalidParameter;
    }

    MFnDependencyNode fnTets(tets);
    MPlug regionArr = fnTets.findPlug("region", false);
    MIntArray existing;
    regionArr.getExistingArrayAttributeIndices(existing);
    const float tetSize = fnTets.findPlug("tetSize", false).asFloat();
    const float surfRef = fnTets.findPlug("surfaceRefinement", false).asFloat();
    const float refProp = fnTets.findPlug("refinementPropagation", false).asFloat();
    const int   maxRes  = fnTets.findPlug("maxResolution", false).asInt();
    MString created;
    for (int r = 0; r < nRegions; ++r)
    {
        bool exists = false;
        for (unsigned int k = 0; k < existing.length(); ++k) exists = exists || existing[k] == r;
        if (exists) continue;
        MPlug elem = regionArr.elementByLogicalIndex((unsigned int)r);
        elem.child(TTetsNode::aRegionEnable).setBool(true);
        elem.child(TTetsNode::aRegionTetSize).setFloat(tetSize);
        elem.child(TTetsNode::aRegionSurfaceRefinement).setFloat(surfRef);
        elem.child(TTetsNode::aRegionRefinementPropagation).setFloat(refProp);
        elem.child(TTetsNode::aRegionMaxResolution).setInt(maxRes);
        const MString elemName = fnTets.name() + ".region[" + r + "]";
        m_undoCmds.append(MString("removeMultiInstance -break true \"") + elemName + "\";");
        created += MString(created.length() ? ", " : "") + r;
    }
    setResult(fnTets.name());
    MGlobal::displayInfo(MString("[fem] ") + fnBody.name() + ": " + nRegions + " regions, " + fnTets.name()
                         + ".region[" + (created.length() ? created : MString("none new")) + "] (regionTetSize / "
                         "regionSurfaceRefinement per region; the regions are meshed separately)");
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -cloth
// -----------------------------------------------------------------------

MStatus FemCommand::doCloth(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() == 0)
    {
        MGlobal::displayWarning("[fem] -cloth: no mesh provided or selected");
        return MS::kSuccess;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MString meshShape, meshTransform;
        if (fem_builder::resolveMesh(objects[i], meshShape, meshTransform) != MS::kSuccess)
            continue;

        s = fem_builder::buildClothChain(mod, m_undoCmds, meshShape, meshTransform,
                                          solverXform, solverShape, created);
        if (s != MS::kSuccess) return s;
    }

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -bone
// -----------------------------------------------------------------------

MStatus FemCommand::doBone(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() == 0)
    {
        MGlobal::displayWarning("[fem] -bone: no mesh provided or selected");
        return MS::kSuccess;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MString meshShape, meshTransform;
        if (fem_builder::resolveMesh(objects[i], meshShape, meshTransform) != MS::kSuccess)
            continue;

        s = fem_builder::buildBone(mod, m_undoCmds, meshShape, meshTransform,
                                    solverXform, solverShape, created);
        if (s != MS::kSuccess) return s;
    }

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -material
// -----------------------------------------------------------------------

MStatus FemCommand::doMaterial(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() == 0)
    {
        MGlobal::displayWarning("[fem] -material: no mesh provided or selected");
        return MS::kSuccess;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MString meshShape, meshTransform;
        if (fem_builder::resolveMesh(objects[i], meshShape, meshTransform) != MS::kSuccess)
            continue;

        s = fem_builder::addMaterial(mod, m_undoCmds, meshShape, meshTransform,
                                      solverShape, created);
        if (s != MS::kSuccess) return s;
        // -glue: a glue layer (docs/user/painting.rst): the values of the layer below, weights at 0, a starting glue
        if (adb.isFlagSet(kFlagGlue) && created.length() > 0)
            fem_builder::initGlueLayer(created[created.length() - 1], meshTransform);
    }

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -collisionMap
// -----------------------------------------------------------------------

MStatus FemCommand::doCollisionMap(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() == 0)
    {
        MGlobal::displayWarning("[fem] -collisionMap: no mesh provided or selected");
        return MS::kSuccess;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MString meshShape, meshTransform;
        if (fem_builder::resolveMesh(objects[i], meshShape, meshTransform) != MS::kSuccess)
            continue;

        s = fem_builder::addCollisionMap(mod, m_undoCmds, meshShape, meshTransform,
                                         solverShape, created);
        if (s != MS::kSuccess) return s;
    }

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -fiber
// -----------------------------------------------------------------------

MStatus FemCommand::doFiber(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() == 0)
    {
        MGlobal::displayWarning("[fem] -fiber: no mesh provided or selected");
        return MS::kSuccess;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MString meshShape, meshTransform;
        if (fem_builder::resolveMesh(objects[i], meshShape, meshTransform) != MS::kSuccess)
            continue;

        s = fem_builder::addFiber(mod, m_undoCmds, meshShape, meshTransform,
                                  solverShape, created);
        if (s != MS::kSuccess) return s;
    }

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -restShape tissue [target1 target2 ...]  
// -restShape -removeTargets tissue target1 ...
// -restShape -removeDisconnected tissue
// First object: the tissue, the others are the target meshes.
// -restShape -pullBackGeo [-smoothing 3] neutral simulated sculpted
// -----------------------------------------------------------------------

MStatus FemCommand::doRestShape(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);

    if (adb.isFlagSet(kFlagPullBack))
    {
        if (adb.isFlagSet(kFlagRemoveTargets) || adb.isFlagSet(kFlagRemoveDisc))
        {
            MGlobal::displayError("[fem] -restShape: bad combination of flags");
            return MS::kInvalidParameter;
        }
        if (objects.length() != 3)
        {
            MString found;
            found += (int)objects.length();
            MGlobal::displayError(MString("[fem] -pullBackGeo: expected 3 meshes, 'neutral_mesh, simulated_mesh, "
                                          "sculpted_mesh', but found ") + found + " objects");
            return MS::kInvalidParameter;
        }
        int smoothing = 3;
        if (adb.isFlagSet(kFlagSmoothing))
            adb.getFlagArgument(kFlagSmoothing, 0, smoothing);
        smoothing = std::max(0, smoothing);
        MString corrective;
        MStatus s = mesh_tool_commands::pullBackRestShape(objects[0], objects[1], objects[2],
                                                          smoothing, m_undoCmds, corrective);
        if (s != MS::kSuccess) return s;
        setResult(corrective);
        return MS::kSuccess;
    }
    if (objects.length() == 0)
    {
        MGlobal::displayError("[fem] -restShape: requires a tissue followed by the target meshes");
        return MS::kInvalidParameter;
    }
    const MString tissue = objects[0];
    MStringArray targets;
    for (unsigned int i = 1; i < objects.length(); ++i)
        targets.append(objects[i]);

    MString node;
    MStatus s;
    if (adb.isFlagSet(kFlagRemoveDisc))
        s = fem_builder::removeRestShapeDisconnected(m_undoCmds, tissue, node);
    else if (adb.isFlagSet(kFlagRemoveTargets))
    {
        if (targets.length() == 0)
        {
            MGlobal::displayError("[fem] -removeTargets: requires the tissue followed by the targets to remove");
            return MS::kInvalidParameter;
        }
        s = fem_builder::removeRestShapeTargets(m_undoCmds, tissue, targets, node);
    }
    else
    {
        MDGModifier mod;
        MString solverXform, solverShape;
        MStringArray created;
        s = solverFor(objects, mod, solverXform, solverShape, created);
        if (s != MS::kSuccess) return s;
        s = fem_builder::addRestShape(m_undoCmds, tissue, targets, solverShape, created, node);
    }
    if (s != MS::kSuccess) return s;
    setResult(node);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -userTetMesh tissue tetMesh       : the tissue uses a user tet mesh
// -removeUserTetMesh tissue [...]   : back to the generated tets
// -----------------------------------------------------------------------

MStatus FemCommand::doUserTetMesh(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (adb.isFlagSet(kFlagRemoveUserTet))
    {
        if (objects.length() == 0)
        {
            MGlobal::displayError("[fem] -removeUserTetMesh: select or specify the tissue(s)");
            return MS::kInvalidParameter;
        }
        for (unsigned int i = 0; i < objects.length(); ++i)
        {
            MStatus s = meshing_commands::removeUserTetMesh(objects[i], m_undoCmds);
            if (s != MS::kSuccess) return s;
        }
        return MS::kSuccess;
    }

    if (objects.length() != 2)
    {
        MGlobal::displayError("[fem] -userTetMesh: select the tissue, then the tet mesh (4 triangles per tet)");
        return MS::kInvalidParameter;
    }
    MString copy;
    MStatus s = meshing_commands::setUserTetMesh(objects[0], objects[1], m_undoCmds, copy);
    if (s != MS::kSuccess) return s;
    setResult(copy);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -lineOfAction fiber [fiber2 ...] curve1 [curve2 ...]
// -lineOfAction tLineOfAction fiber [fiber2 ...] [curve ...]
// Fibers: tFiber nodes or meshes carrying exactly one fiber. One line of action drives several fibers.
// -----------------------------------------------------------------------

MStatus FemCommand::doLineOfAction(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() < 2)
    {
        MGlobal::displayError("[fem] -lineOfAction: requires fibers (or their meshes) and curves, or a tLineOfAction and fibers");
        return MS::kInvalidParameter;
    }

    // First item may be a scalar plug of a tRestShape (alias or targetWeight[i], envelope): drive it in Ratio mode
    MString weightPlug;
    {
        MSelectionList sel;
        adb.getObjects(sel);
        if (sel.length() == 0) MGlobal::getActiveSelectionList(sel);
        MPlug plug;
        if (sel.length() > 0 && sel.getPlug(0, plug) == MS::kSuccess && !plug.isNull()
            && MFnDependencyNode(plug.node()).typeName() == "tRestShape")
        {
            if (plug.isArray() && !plug.isElement())
            {
                MGlobal::displayError("[fem] -lineOfAction: give a single weight (alias or targetWeight[i]), not the whole array");
                return MS::kInvalidParameter;
            }
            weightPlug = plug.name();
        }
    }

    // Other objects: curves, fibers (or their meshes) and at most one existing tLineOfAction, in any order
    MString loa;
    MStringArray fibers, curves;
    MStatus s = MS::kSuccess;
    for (unsigned int i = (weightPlug.length() > 0 ? 1u : 0u); i < objects.length(); ++i)
    {
        MSelectionList one;
        MObject obj;
        if (one.add(objects[i]) == MS::kSuccess && one.getDependNode(0, obj) == MS::kSuccess
            && MFnDependencyNode(obj).typeName() == "tLineOfAction")
        {
            const MString name = MFnDependencyNode(obj).name();
            if (loa.length() > 0 && loa != name)
            {
                MGlobal::displayError("[fem] -lineOfAction: give a single tLineOfAction");
                return MS::kInvalidParameter;
            }
            loa = name;
            continue;
        }
        if (fem_builder::isCurve(objects[i]))
        {
            curves.append(objects[i]);
            continue;
        }
        MString fiber;
        s = fem_builder::resolveFiber(objects[i], fiber);
        if (s != MS::kSuccess) return s;
        fibers.append(fiber);
    }
    if (weightPlug.length() == 0 && fibers.length() == 0)
    {
        MGlobal::displayError("[fem] -lineOfAction: no fiber to drive");
        return MS::kInvalidParameter;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    s = fem_builder::addLineOfAction(mod, m_undoCmds, fibers, curves, solverXform, solverShape, created, weightPlug, loa);
    if (s != MS::kSuccess) return s;

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -lineOfActionCurve fiberOrMesh
// -----------------------------------------------------------------------

MStatus FemCommand::doLineOfActionCurve(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() == 0)
    {
        MGlobal::displayError("[fem] -lineOfActionCurve: no fiber or mesh provided or selected");
        return MS::kInvalidParameter;
    }

    MString curve;
    MStatus s = fem_builder::createLineOfActionCurve(m_undoCmds, objects[0], curve);
    if (s != MS::kSuccess) return s;

    setResult(curve);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -rivetToBone curves | curve.cv[i] ... [boneMesh ...]
// Components are kept (getObjects drops them). One rivet per CV (a curve given without components: all its CVs), each
// linked to the closest of the given bone meshes; no bone: unlinked rivets. CVs rivetted already are skipped.
// -----------------------------------------------------------------------

static bool shapeOfType(MDagPath path, MFn::Type type, MDagPath& out);

MStatus FemCommand::doRivetToBone(const MArgDatabase& adb)
{
    MSelectionList sel;
    adb.getObjects(sel);
    if (sel.length() == 0)
        MGlobal::getActiveSelectionList(sel);
    if (sel.length() < 1)
    {
        MGlobal::displayError("[fem] -rivetToBone: select curves or curve CVs (curve.cv[i]), optionally with bone meshes");
        return MS::kInvalidParameter;
    }

    // Curves (whole = every CV, or CVs) and bone meshes, in any order: one rivet per CV, linked to the closest bone
    // (no bone: unlinked rivets, fem -rivetLink later)
    MStringArray bones;
    std::vector<MString>   curveNames;
    std::vector<MIntArray> curveCvs;
    for (unsigned int i = 0; i < sel.length(); ++i)
    {
        MDagPath path;
        MObject  comp;
        if (sel.getDagPath(i, path, comp) != MS::kSuccess) continue;
        MDagPath shape;
        if (shapeOfType(path, MFn::kMesh, shape))
        {
            bones.append(shape.fullPathName());
            continue;
        }
        if (!path.node().hasFn(MFn::kNurbsCurve))
            path.extendToShape();
        if (!path.node().hasFn(MFn::kNurbsCurve))
        {
            MGlobal::displayWarning(MString("[fem] -rivetToBone: ") + path.partialPathName() + " is neither a curve nor a mesh, skipped");
            continue;
        }

        MIntArray cvs;
        if (!comp.isNull() && comp.hasFn(MFn::kSingleIndexedComponent))
        {
            MFnSingleIndexedComponent fnComp(comp);
            fnComp.getElements(cvs);
        }
        else
        {
            const int n = MFnNurbsCurve(path).numCVs();
            for (int k = 0; k < n; ++k) cvs.append(k);
        }

        const MString full = path.fullPathName();
        size_t slot = curveNames.size();
        for (size_t c = 0; c < curveNames.size(); ++c)
            if (curveNames[c] == full) { slot = c; break; }
        if (slot == curveNames.size())
        {
            curveNames.push_back(full);
            curveCvs.push_back(MIntArray());
        }
        for (unsigned int k = 0; k < cvs.length(); ++k)
        {
            bool known = false;
            for (unsigned int e = 0; e < curveCvs[slot].length() && !known; ++e)
                known = (curveCvs[slot][e] == cvs[k]);
            if (!known) curveCvs[slot].append(cvs[k]);
        }
    }
    if (curveNames.empty())
    {
        MGlobal::displayError("[fem] -rivetToBone: no curve CV in the selection");
        return MS::kInvalidParameter;
    }

    MStringArray created;
    // -singleRivet (rig rebuild): the CVs of a curve in one rivet, linked to the first bone
    const bool single = adb.isFlagSet(kFlagSingleRivet);
    for (size_t c = 0; c < curveNames.size(); ++c)
    {
        MStatus s = single
            ? fem_builder::addRivetToBone(m_undoCmds, curveNames[c], curveCvs[c],
                                          bones.length() > 0 ? bones[0] : MString(), created)
            : fem_builder::addRivetsOnCvs(m_undoCmds, curveNames[c], curveCvs[c], bones, created);
        if (s != MS::kSuccess) return s;
    }

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -rivetLocator [rivetNodes or curves]
// Creates the missing tRivetLocator handles. No argument: every rivet without one.
// -----------------------------------------------------------------------

MStatus FemCommand::doRivetLocator(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);

    MStringArray created;
    MStatus s = fem_builder::addRivetLocators(m_undoCmds, objects, created);
    if (s != MS::kSuccess) return s;

    setResult(created);
    return MS::kSuccess;
}

// Non intermediate shape of the given type under (or at) a DAG path.
static bool shapeOfType(MDagPath path, MFn::Type type, MDagPath& out)
{
    if (path.node().hasFn(type)) { out = path; return true; }
    unsigned int n = 0;
    path.numberOfShapesDirectlyBelow(n);
    for (unsigned int i = 0; i < n; ++i)
    {
        MDagPath shape = path;
        if (shape.extendToShapeDirectlyBelow(i) != MS::kSuccess) continue;
        if (shape.node().hasFn(type) && !MFnDagNode(shape).isIntermediateObject()) { out = shape; return true; }
    }
    return false;
}

// -----------------------------------------------------------------------
// -rivetCurveEnds curve1 [curve2 ...] [mesh1 ...]
// One rivet on the first and one on the last CV of each curve, each linked to its closest mesh of the list
// (no mesh: unlinked rivets, see -rivetLink).
// -----------------------------------------------------------------------

MStatus FemCommand::doRivetCurveEnds(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);

    MStringArray curves, meshes;
    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MSelectionList sl;
        MDagPath path, shape;
        if (sl.add(objects[i]) != MS::kSuccess || sl.getDagPath(0, path) != MS::kSuccess) continue;
        if (shapeOfType(path, MFn::kNurbsCurve, shape))  curves.append(shape.fullPathName());
        else if (shapeOfType(path, MFn::kMesh, shape))   meshes.append(shape.fullPathName());
        else MGlobal::displayWarning(MString("[fem] -rivetCurveEnds: ") + objects[i] + " is neither a curve nor a mesh, skipped");
    }
    if (curves.length() == 0)
    {
        MGlobal::displayError("[fem] -rivetCurveEnds: requires curves (optionally followed by the bone meshes)");
        return MS::kInvalidParameter;
    }

    MStringArray created;
    MStatus s = fem_builder::addRivetCurveEnds(m_undoCmds, curves, meshes, created);
    if (s != MS::kSuccess) return s;

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -rivetLink rivetOrLocatorOrCurve ... mesh
// Links (or re-links) rivets to a mesh, mesh LAST. The CVs stay where they are.
// -----------------------------------------------------------------------

MStatus FemCommand::doRivetLink(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() < 2)
    {
        MGlobal::displayError("[fem] -rivetLink: requires rivets (locators, tRivetToBone or curves) followed by the mesh");
        return MS::kInvalidParameter;
    }
    const MString mesh = objects[objects.length() - 1];
    objects.remove(objects.length() - 1);

    MStringArray linked;
    MStatus s = fem_builder::linkRivets(m_undoCmds, objects, mesh, linked);
    if (s != MS::kSuccess) return s;

    setResult(linked);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -rivetUpdate [-snapOnClosestPoint | -snapVertex] [rivetOrLocatorOrCurve ...]
// Default: the rivets stay in place and are linked to their closest bone vertex. -snapOnClosestPoint: snapped on the
// closest surface point. -snapVertex: snapped on the closest vertex. Nothing given: every linked rivet.
// -----------------------------------------------------------------------

MStatus FemCommand::doRivetUpdate(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);

    fem_builder::RivetUpdateMode mode = fem_builder::kKeepLinkVertex;
    if (adb.isFlagSet(kFlagSnapPoint))       mode = fem_builder::kSnapClosestPoint;
    else if (adb.isFlagSet(kFlagSnapVertex)) mode = fem_builder::kSnapVertex;

    MStringArray updated;
    MStatus s = fem_builder::updateRivets(m_undoCmds, objects, mode, updated);
    if (s != MS::kSuccess) return s;

    setResult(updated);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -attachment
// Attend exactement 2 objets : source et target.
// -----------------------------------------------------------------------

MStatus FemCommand::doAttachment(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() < 2)
    {
        MGlobal::displayError("[fem] -attachment: requires exactly 2 objects (source target)");
        return MS::kInvalidParameter;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    MString srcShape, srcTransform;
    if (fem_builder::resolveMesh(objects[0], srcShape, srcTransform) != MS::kSuccess)
        return MS::kInvalidParameter;

    // The target can be a mesh or a tMaterial/tBone node directly
    MString tgtNode = objects[1];

    // Source and target in the solver of the attachment (resolveSolver already refuses objects of different solvers; this
    // covers -useSolver): a body that belongs to solvers, none of them this one, is refused
    {
        MStringArray p;
        MGlobal::executeCommand(MString("listRelatives -parent -fullPath \"") + solverShape + "\"", p);
        const MString xfFull = p.length() > 0 ? p[0] : MString();
        for (const MString& obj : {srcTransform, tgtNode})
        {
            MStringArray sim, bone;
            fem_builder::solversOfBody(obj, sim, bone);
            if (sim.length() + bone.length() == 0) continue;
            bool in = false;
            for (unsigned int k = 0; k < sim.length(); ++k) in = in || sim[k] == xfFull;
            for (unsigned int k = 0; k < bone.length(); ++k) in = in || bone[k] == xfFull;
            if (!in)
            {
                MGlobal::displayError(MString("[fem] -attachment: ") + obj + " is not in solver " + solverXform
                                      + ": source and target must be bodies of the same solver");
                return MS::kFailure;
            }
        }
    }

    s = fem_builder::addAttachment(mod, m_undoCmds, srcTransform, tgtNode, solverShape, created);
    if (s != MS::kSuccess) return s;

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -embedder
// -----------------------------------------------------------------------

MStatus FemCommand::doEmbedder(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);
    if (objects.length() == 0)
    {
        MGlobal::displayWarning("[fem] -embedder: no mesh provided or selected");
        return MS::kSuccess;
    }

    MDGModifier mod;
    MString solverXform, solverShape;
    MStringArray created;
    MStatus s = solverFor(objects, mod, solverXform, solverShape, created);
    if (s != MS::kSuccess) return s;

    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MString meshShape, meshTransform;
        if (fem_builder::resolveMesh(objects[i], meshShape, meshTransform) != MS::kSuccess)
            continue;

        s = fem_builder::addEmbedder(mod, m_undoCmds, meshTransform, solverShape, created);
        if (s != MS::kSuccess) return s;
    }

    setResult(created);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -connectField: fields and bodies (meshes with a tTissue / tCloth), or the selection.
// A field is a MFn::kField node (the transform of a field is accepted, its field shape is used).
// -----------------------------------------------------------------------

// Field shape (full path) of an object: the object itself when it is a field, else the first field child of a transform
static bool fieldShapeOf(const MString& name, MString& shapeOut)
{
    MSelectionList sel;
    MDagPath path;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return false;
    if (path.node().hasFn(MFn::kField)) { shapeOut = path.fullPathName(); return true; }
    if (!path.node().hasFn(MFn::kTransform)) return false;
    for (unsigned int c = 0; c < path.childCount(); ++c)
    {
        MDagPath child = path;
        if (child.push(path.child(c)) == MS::kSuccess && child.node().hasFn(MFn::kField))
        {
            shapeOut = child.fullPathName();
            return true;
        }
    }
    return false;
}

// True when the object is a mesh shape or a transform with a mesh shape (no error message, unlike resolveMesh)
static bool isMeshObject(const MString& name)
{
    MSelectionList sel;
    MDagPath path;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return false;
    if (path.node().hasFn(MFn::kMesh)) return true;
    path.extendToShape();
    return path.node().hasFn(MFn::kMesh);
}

MStatus FemCommand::doConnectField(const MArgDatabase& adb)
{
    MStringArray objects;
    getObjects(adb, objects);

    MStringArray fieldShapes, bodyNodes;
    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MString shape;
        if (fieldShapeOf(objects[i], shape))
        {
            bool known = false;
            for (unsigned int k = 0; k < fieldShapes.length() && !known; ++k) known = (fieldShapes[k] == shape);
            if (!known) fieldShapes.append(shape);
            continue;
        }
        if (!isMeshObject(objects[i])) continue;
        MString meshShape, meshTransform;
        if (fem_builder::resolveMesh(objects[i], meshShape, meshTransform) != MS::kSuccess) continue;
        const MString body = fem_builder::findBodyNode(meshTransform);
        if (body.length() == 0)
        {
            MGlobal::displayWarning(MString("[fem] -connectField: ") + objects[i] + " has no tissue or cloth, skipped");
            continue;
        }
        bool known = false;
        for (unsigned int k = 0; k < bodyNodes.length() && !known; ++k) known = (bodyNodes[k] == body);
        if (!known) bodyNodes.append(body);
    }

    if (fieldShapes.length() == 0)
    {
        MGlobal::displayError("[fem] -connectField: No field selected");
        return MS::kInvalidParameter;
    }
    if (bodyNodes.length() == 0)
    {
        MGlobal::displayError("[fem] -connectField: No tissue or cloth selected");
        return MS::kInvalidParameter;
    }

    MStringArray adaptors;
    MStatus s = fem_builder::connectFields(m_undoCmds, fieldShapes, bodyNodes, adaptors);
    if (s != MS::kSuccess) return s;

    setResult(adaptors);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -addSubtissue parentMesh childMesh [childMesh ...]  : parent first, then its subtissues
// -removeSubtissue childMesh [childMesh ...]          
// No argument: the selection (the first item is the parent for -addSubtissue).
// -----------------------------------------------------------------------

MStatus FemCommand::doSubtissue(const MArgDatabase& adb, bool add)
{
    MStringArray objects;
    getObjects(adb, objects);

    MStringArray children;
    MStatus s;
    if (add)
    {
        if (objects.length() < 2)
        {
            MGlobal::displayError("[fem] -addSubtissue: select or specify the parent tissue followed by one or more subtissues");
            return MS::kInvalidParameter;
        }
        MStringArray kids;
        for (unsigned int i = 1; i < objects.length(); ++i) kids.append(objects[i]);
        s = fem_builder::addSubtissue(m_undoCmds, objects[0], kids, children);
    }
    else
    {
        if (objects.length() == 0)
        {
            MGlobal::displayError("[fem] -removeSubtissue: select or specify the subtissue(s)");
            return MS::kInvalidParameter;
        }
        s = fem_builder::removeSubtissue(m_undoCmds, objects, children);
    }
    if (s != MS::kSuccess) return s;
    setResult(children);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -remove [-all]
// -----------------------------------------------------------------------

MStatus FemCommand::doRemove(const MArgDatabase& adb)
{
    // Every change goes through m_dgMod (fem_builder::MelModifierScope): the undo gives back the nodes, connections,
    // sets, overrides and probes. No solver is created: the solver of the objects, else the default one.
    const bool removeAll = adb.isFlagSet(kFlagAll);
    MStringArray objects;
    getObjects(adb, objects);
    m_hasDgMod = true;
    const fem_builder::MelModifierScope undoable(*m_dgMod);

    if (removeAll)
    {
        MString solverXform, solverShape;
        const MStatus rs = fem_builder::resolveSetSolver(objects, solverXform, solverShape, m_useSolver);
        if (rs != MS::kSuccess)
        {
            if (rs == MS::kNotFound) MGlobal::displayWarning("[fem] -remove -all: no solver in the scene");
            return rs == MS::kNotFound ? MStatus(MS::kSuccess) : rs;
        }
        MStringArray unused;
        fem_builder::removeAll(*m_dgMod, unused, solverXform, solverShape);
        MGlobal::displayInfo(MString("[fem] All FEM nodes of ") + solverXform + " removed");
        return MS::kSuccess;
    }

    // Par mesh
    if (objects.length() == 0)
    {
        MGlobal::displayWarning("[fem] -remove: no mesh provided or selected");
        return MS::kSuccess;
    }

    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        // A tRestShape node: removed alone, the payload chain is reconnected
        MSelectionList nodeSel;
        MObject nodeObj;
        MStringArray unused;
        if (nodeSel.add(objects[i]) == MS::kSuccess && nodeSel.getDependNode(0, nodeObj) == MS::kSuccess
            && MFnDependencyNode(nodeObj).typeName() == "tRestShape")
        {
            fem_builder::removeRestShapeNode(unused, MFnDependencyNode(nodeObj).name());
            continue;
        }

        // A tFat node: its fat body (inner + outer) is removed
        MString target = objects[i];
        if (nodeSel.length() > 0 && !nodeObj.isNull() && MFnDependencyNode(nodeObj).typeName() == "tFat")
        {
            MPlugArray src;
            MFnDependencyNode(nodeObj).findPlug("iInner", false).connectedTo(src, true, false);
            if (src.length() == 0 || !src[0].node().hasFn(MFn::kDagNode))
            {
                MGlobal::displayWarning(MString("[fem] -remove: ") + objects[i] + " has no inner mesh, deleted alone");
                m_dgMod->commandToExecute(MString("delete \"") + objects[i] + "\"");
                m_dgMod->doIt();
                continue;
            }
            target = MFnDagNode(MFnDagNode(src[0].node()).parent(0)).fullPathName();
        }

        // A tRivetToBone node, or a curve: its rivets are removed with their locator
        if (fem_builder::removeRivets(objects[i]) > 0)
            continue;

        MString meshShape, meshTransform;
        if (fem_builder::resolveMesh(target, meshShape, meshTransform) != MS::kSuccess)
            continue;

        // The solver of this body (a body of solver B leaves B), else the default solver
        MStringArray one;
        one.append(meshTransform);
        MString solverXform, solverShape;
        const MStatus rs = fem_builder::resolveSetSolver(one, solverXform, solverShape, m_useSolver);
        if (rs != MS::kSuccess)
        {
            if (rs == MS::kNotFound) MGlobal::displayWarning(MString("[fem] -remove: ") + meshTransform + " belongs to no solver");
            continue;
        }
        fem_builder::removeMesh(*m_dgMod, unused, meshShape, meshTransform, solverShape);
    }

    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -selectSolver: selects the solver of the objects (fem_builder::resolveSolver), returns its transform
// -----------------------------------------------------------------------

MStatus FemCommand::doSelectSolver(const MArgDatabase& adb)
{
    m_isUndoable = false;   // a selection change, like the select command run alone
    MStringArray objects;
    getObjects(adb, objects);
    MDGModifier mod;
    MString xf, sh;
    MStringArray created;
    const MStatus rs = fem_builder::resolveSolver(mod, m_undoCmds, objects, m_useSolver, false, xf, sh, created);
    if (rs != MS::kSuccess)
    {
        if (rs == MS::kNotFound) MGlobal::displayError("[fem] -selectSolver: no solver in the scene");
        return MS::kFailure;
    }
    MGlobal::executeCommand(MString("select -r \"") + xf + "\";");
    setResult(xf);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -defaultSolver
// -----------------------------------------------------------------------

MStatus FemCommand::doDefaultSolver(const MArgDatabase& adb)
{
    MString solverName;
    adb.getFlagArgument(kFlagDefaultSolver, 0, solverName);

    if (solverName.length() == 0)
    {
        // No value and a selection: the solver of the selection (fem_builder::resolveSolver) becomes the default
        MStringArray objects;
        getObjects(adb, objects);
        if (objects.length() > 0)
        {
            MDGModifier mod;
            MString xf, sh;
            MStringArray created;
            const MStatus rs = fem_builder::resolveSolver(mod, m_undoCmds, objects, m_useSolver, false, xf, sh, created);
            if (rs != MS::kSuccess)
            {
                if (rs == MS::kNotFound) MGlobal::displayError("[fem] -defaultSolver: no solver in the scene");
                return MS::kFailure;
            }
            solverName = xf;
        }
    }
    if (solverName.length() == 0)
    {
        // No value: show the current solver
        MString current = fem_globals::getDefaultSolver();
        MGlobal::displayInfo(MString("[fem] defaultSolver = \"") + current + "\"");
        setResult(current);
        m_isUndoable = false;
        return MS::kSuccess;
    }

    // A tSolverTransform, or its sofaSolverShape (stands for its transform)
    MSelectionList sel;
    MObject obj;
    if (sel.add(solverName) != MS::kSuccess || sel.getDependNode(0, obj) != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] Solver not found: ") + solverName);
        return MS::kInvalidParameter;
    }
    if (MFnDependencyNode(obj).typeName() == "sofaSolverShape" && MFnDagNode(obj).parentCount() > 0)
        obj = MFnDagNode(obj).parent(0);
    if (MFnDependencyNode(obj).typeName() != "tSolverTransform")
    {
        MGlobal::displayError(MString("[fem] -defaultSolver: ") + solverName + " is not a solver (tSolverTransform)");
        return MS::kInvalidParameter;
    }
    solverName = MFnDagNode(obj).partialPathName();

    const MString previous = fem_globals::getStoredDefaultSolver();
    fem_globals::setDefaultSolver(solverName);
    m_undoCmds.append(MString("setAttr -type \"string\" \"") + fem_globals::nodeName() + ".defaultSolver\" \"" + previous + "\";");

    MGlobal::displayInfo(MString("[fem] defaultSolver set to: ") + solverName);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -debugLevel
// -----------------------------------------------------------------------

MStatus FemCommand::doBackend(const MArgDatabase& adb)
{
    // Kept for older scripts: SOFA is the only backend, setting it is a no-op and the query returns "sofa"
    m_isUndoable = false;
    MString backend;
    if (adb.getFlagArgument(kFlagBackend, 0, backend) == MS::kSuccess && backend != "sofa")
    {
        MGlobal::displayError("[fem] -backend: the only backend is 'sofa'");
        return MS::kInvalidParameter;
    }
    setResult(MString("sofa"));
    return MS::kSuccess;
}

MStatus FemCommand::doDebugLevel(const MArgDatabase& adb)
{
    MString levelStr;
    adb.getFlagArgument(kFlagDebugLevel, 0, levelStr);

    FemLogLevel lvl = FemLogLevel::Full;
    int lvlInt = 0;
    if (levelStr == "silent") { lvl = FemLogLevel::Silent; lvlInt = 1; }
    else if (levelStr == "none") { lvl = FemLogLevel::None; lvlInt = 2; }
    else if (levelStr != "full")
    {
        MGlobal::displayError("[fem] -debugLevel: valid values are 'full', 'silent', 'none'");
        return MS::kInvalidParameter;
    }

    FEMLog::setLevel(lvl);

    fem_globals::setDebugLevel(lvlInt);

    m_isUndoable = false;
    MGlobal::displayInfo(MString("[fem] debugLevel set to: ") + levelStr);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// -help
// -----------------------------------------------------------------------

MStatus FemCommand::doHelp()
{
    m_isUndoable = false;
    const char* helpText =
        "// fem — FEMSolver Maya command\n"
        "//\n"
        "// CREATION\n"
        "//   fem -solver                       Create solver (tSolverTransform + sofaSolverShape + draw + runup + the master\n"
        "//                                     collision set <xf>_ozMaster, rule \"@all\" = everybody collides)\n"
        "//   fem -cache  [solver]              Add a simulation cache (tCache) to the solver; femCache -help\n"
        "//   fem -tissue  [mesh1 mesh2 ...]    Add tissue(s). Creates solver if none exists.\n"
        "//   fem -tissue -parts mesh1 mesh2   One tissue made of several meshes (one tGeo, shared tets).\n"
        "//   fem -fat inner outer             Fat layer between two meshes (tFat + two-part tissue).\n"
        "//   fem -fat -fatProject outer [t...] Fat without a modelled inner, projected onto the targets (tFatProject);\n"
        "//                                    no target = every tissue and bone of the scene.\n"
        "//                                    -autoAttach on: also -fatAutoAttach (-minHits 10).\n"
        "//                                    -computeBackend cpu|gpu|auto: tFatProject.computeBackend (def.\n"
        "//                                    OZ_GEOM_BACKEND, else cpu).\n"
        "//   fem -fatAutoAttach fat [-minHits 10]  One sliding attachment inner -> target per simulated target\n"
        "//                                    reached by minHits projected vertices (weights = hits x (1 - depthMap)).\n"
        "//   fem -fatTarget fat t...          Add targets to a projected fat (-fatTargetRemove to remove).\n"
        "//   fem -fatTargetPrune fat [-minHits 1]  Remove the targets reached by fewer projected vertices.\n"
        "//   fem -fatInner fat [mesh]         Relink the inner of a fat that lost it (-fatOuter: the outer).\n"
        "//   fem -fatExtract fat              Copy the light mesh (tRetopo output) to <outer>_fatInnerSculpt to sculpt it.\n"
        "//   fem -fatSculpt fat mesh          Connect a sculpted light mesh (live; tRetopo.sculptMode replace / offset).\n"
        "//   fem -fatSculptRemove fat         Disconnect the sculpt (the mesh stays).\n"
        "//   fem -fatBake fat                 Keep the current inner, delete tFatProject.\n"
        "//   fem -retopo obj                  Lighter mesh (tRetopo.retopoRatio / retopoMethod), border kept: obj = a tRetopo, a\n"
        "//                                    projected fat (its inner) or a mesh (<mesh>_retopo; -plainMesh for the outer of a fat).\n"
        "//   fem -retopoRemove obj            Back to the topology of the input (the tRetopo stays, empty).\n"
        "//   fem -retopoMirror src dst        Retopo of src carried onto the mirrored dst.\n"
        "//   fem -retopoNode obj              The tRetopo of obj without computing it.\n"
        "//   fem -fatRetopo / -fatRetopoRemove / -fatRetopoMirror / -fatRetopoNode   The same on the tRetopo of a fat.\n"
        "//   fem -fatProjectInner fat t1 ...  Modelled inner recaled on the targets (topology and paints kept).\n"
        "//   fem -fatProjectInnerRemove fat   Modelled inner geometry back, tFatProject deleted.\n"
        "//   fem -fatInnerModel fat           Inner out of the simulation: <inner>_model (tFatProject as history) feeds\n"
        "//                                     the inner rest. Model / mirror / Delete History on the _model only.\n"
        "//   fem -fatCreateInner [-ch on] outer t1 ...  Create Inner (modelling, no solver): <outer>_fatInner_model\n"
        "//                                     fed live by a tFatProject (-ch off: plain <outer>_fatInner).\n"
        "//   fem -fat model outer             A *_model inner (or with its Create Inner history) feeds a FEM inner copy.\n"
        "//   fem -cut edges                   Cut a tissue along closed edge loops (tTets.cut[]): one tet mesh per piece.\n"
        "//   fem -cut [-cutDepth d] edges     Cut a fat along outer edges (+ inner edges, tFat.cut[]); d < 1 partial fold.\n"
        "//   fem -cut -cutIndex k edges       Rebuild cut[k] of the body from the edges (seam and settings kept).\n"
        "//   fem -cutSeam off|fixed [body|edges]          Seam of the lips of the cuts (of the edges, else all).\n"
        "//   fem -cutRegions body             One tTets.region[r] per piece of a cut body (own tet settings).\n"
        "//   fem -cutPlane body               New cut plane (tCutPlane rectangle) on a tissue or a fat, no cut yet.\n"
        "//   fem -cutPlaneUpdate [planes|body]  Cut the body through where the planes cross it (complete loops only).\n"
        "//   fem -cutPlaneRemove planes       Delete the planes; their cuts stay (Delete Cut removes a cut).\n"
        "//   fem -cloth   [mesh1 mesh2 ...]    Add cloth(s): surface mesh simulated directly (no tets).\n"
        "//   fem -bone    [mesh1 mesh2 ...]    Add bone collider(s).\n"
        "//   fem -material [mesh1 ...]         Add material layer (inserted before fiber/attachment).\n"
        "//   fem -material -glue [mesh1 ...]   Glue layer: values of the layer below, weights 0, paint 1 where it sticks.\n"
        "//   fem -collisionMap [mesh1 ...]     Add a collision map (paint 1 = the vertex takes no part in any contact; tissue only).\n"
        "//   fem -fiber    [mesh1 ...]         Add muscle fiber (tFiber) after the last material.\n"
        "//   fem -lineOfAction fiber curve1 [curve2 ...]  Drive a fiber excitation from curve length (tLineOfAction).\n"
        "//   fem -lineOfAction tRestShape1.alias curve1 ...  Drive a rest shape weight (Ratio mode, oExcitation).\n"
        "//   fem -restShape tissue [target1 ...]  Add rest shape targets (tRestShape), weight 1.\n"
        "//   fem -restShape -removeTargets tissue target1 ...  Remove targets (indices not compacted).\n"
        "//   fem -restShape -removeDisconnected tissue  Remove targets whose mesh connection is gone.\n"
        "//   fem -restShape -pullBackGeo [-smoothing 3] neutral simulated sculpted  Extract a rest shape\n"
        "//     corrective: <sculpted>_rest_shape_corrective.\n"
        "//   fem -userTetMesh tissue tetMesh   Use a tet mesh (4 triangles per tet, e.g. femDelaunayTetMesh output)\n"
        "//                                     instead of the generated tets. Extract: tTets.oMesh.\n"
        "//   fem -removeUserTetMesh tissue     Back to the generated tets.\n"
        "//   fem -remove tRestShape1           Remove a rest shape node (chain reconnected).\n"
        "//   fem -lineOfActionCurve fiberOrMesh  Create a 2-CV curve between the fiber in / out centroids.\n"
        "//   fem -rivetToBone curves|curve.cv[i] ... [bone ...]  One rivet (tRivetToBone) per CV (a curve: all its CVs),\n"
        "//                                     linked to the closest bone; no bone: unlinked. Rivetted CVs skipped.\n"
        "//                                     -singleRivet: the CVs of a curve in one rivet on the first bone.\n"
        "//   fem -rivetLocator [rivet|curve ...]  Create the missing rivet handles (tRivetLocator, move them like a cluster\n"
        "//                                     handle). No argument: every rivet without one. -rivetToBone creates it already.\n"
        "//   fem -rivetCurveEnds curve1 [...] [mesh1 ...]  One rivet on the first and on the last CV of each curve\n"
        "//                                     (<curve>_tRivetIn / _tRivetOut), each linked to its closest mesh; no mesh:\n"
        "//                                     unlinked rivets (free CV), link them with -rivetLink.\n"
        "//   fem -rivetLink rivet|locator|curve ... mesh  Link (or re-link) rivets to a mesh, mesh LAST. The CVs stay\n"
        "//                                     where they are (handle baked). At the start frame.\n"
        "//   fem -rivetUpdate [-snapOnClosestPoint|-snapVertex] [rivet|locator|curve ...]  Update the rivets on their\n"
        "//                                     bone (handle baked): kept in place and linked to the closest vertex;\n"
        "//                                     -snapOnClosestPoint: snapped on the closest surface point; -snapVertex:\n"
        "//                                     snapped on the closest vertex. No argument: every linked rivet. At the\n"
        "//                                     start frame.\n"
        "//   fem -addSubtissue parent child1 [child2 ...]  Nest tissues in a parent tissue, or the selection.\n"
        "//   fem -removeSubtissue child1 [...]  Make subtissues standalone again.\n"
        "//   fem -set [-name n] [-setParent p] [objects]  Collision set (tSet) holding the bodies of the objects, nested in\n"
        "//                                     the master (or in p), wired to the solver. Returns its name. Undoable.\n"
        "//                                     A set holds body nodes (tTissue, tFat, tCloth, tBone) and tSets, never meshes:\n"
        "//                                     a mesh given here stands for its body node.\n"
        "//   fem -setRepair [solver]           Connect to the solver the sets reached from the master and not connected\n"
        "//                                     (a set made by hand); returns the diagnostics of the compiled sets.\n"
        "//   fem -setFromCollisionSets [solver]  Integers of the collisionSets attributes -> one set per integer under the\n"
        "//                                     master (rule \"\"), attributes back to 0 and hidden. Checked against the\n"
        "//                                     old integers (pair by pair), undone on a difference. All {0}: nothing.\n"
        "//                                     While a master rules the solver, collisionSets is ignored.\n"
        "//   fem -ozIdCheck                    JSON report of the Oz ids of the tGeo (ozId): stored, solvers, missing /\n"
        "//                                     invalid / duplicate (an id is unique per solver). Writes nothing.\n"
        "//   fem -ozIdRepair                   Ids for the tGeo without one (their Maya uuid), new ids for the duplicates\n"
        "//                                     in a solver (the first keeps its id; referenced nodes never written). Undoable.\n"
        "//   fem -boneStackOrder               Oz deformers (tAttachment) of every bone mesh back at the tail of its stack, below\n"
        "//                                     the rig deformers (skinCluster, blendShape...). Run on idle after a deformer is\n"
        "//                                     added. Returns the shapes changed. Undoable.\n"
        "//   fem -attributeOverride [-name n] [solver|body]  A tAttributeOverride (weight 0..1) wired to the solver: its entries move\n"
        "//                                     float attributes of the bodies of the tSets whose overrideRule cites it\n"
        "//                                     (\"@n\"), v = lerp(v, value, weight). Returns its name. Undoable.\n"
        "//   fem -overrideAttr node -attr \"tFiber.excitation\" [-value v]  Add (default = the node default) or set an entry of\n"
        "//                                     the override: a keyable dynamic attribute tFiber_excitation. Overridable:\n"
        "//                                     tTissue/tCloth inertialDamping restScaleEnvelope pressureEnvelope\n"
        "//                                     surfaceTensionEnvelope contactStiffness glueEnvelope; tBone contactStiffness\n"
        "//                                     glueEnvelope; tFiber\n"
        "//                                     excitation envelope strength muscleGrowthScale restExcitation; tAttachment\n"
        "//                                     stiffness damping slidingFriction; tRestShape envelope surfacePenalty.\n"
        "//                                     Returns the value. Undoable.\n"
        "//   fem -overrideAttrRemove node -attr \"tFiber.excitation\"  Remove that entry. Undoable.\n"
        "//   (tSet.overrideRule / dampingRule cite the nodes: \"@name ...\"; allowOverride off on a node keeps its values.)\n"
        "//   fem -overrideController [solver]  The tOverrideController of the solver (keyable overrideWeight[i], one alias per\n"
        "//                                     override), under the tSolverRunup transform. Created when missing. Returns it.\n"
        "//   fem -overrideConnect override     The weight of the override driven by an element of the controller (alias = name of\n"
        "//                                     the override without namespace). The keys of override.weight move onto the element.\n"
        "//                                     Returns the alias. Undoable.\n"
        "//   fem -overrideDisconnect override  Releases the weight (it keeps its current value); the element, alias and keys stay,\n"
        "//                                     -overrideConnect connects them again. Undoable.\n"
        "//   fem -dampingProbe [-name n] <bone vertex | bone mesh>  A tDampingProbe pinned to the bone (vertex, else the closest\n"
        "//                                     point to the mesh), wired to the solver of the bone. It measures the acceleration\n"
        "//                                     (or velocity) of the point in the solver frame; the tSets whose dampingRule cites it\n"
        "//                                     (\"@n\") get inertialDamping = max(value, w * inertialDampingMax) and attachment\n"
        "//                                     damping (source in the set) = max(value, w * attachmentDampingMax). Returns its name.\n"
        "//                                     tSolverRunup.enableDampingProbes off = every probe at 0. Undoable.\n"
        "//   fem -probeBind probe [-position x y z] [-bone mesh]  Rebind the probe to the closest point of the bone mesh (the wired\n"
        "//                                     one unless -bone and a mesh are given) to a world position (where the probe is by\n"
        "//                                     default). Undoable.\n"
        "//   fem -probeCalibrate probe [-range start end]  Measure the frames (default: playback range) without moving the time:\n"
        "//                                     thresholdMax = max, thresholdMin = median. Returns [min, median, max]. Undoable.\n"
        "//   (-tissue / -cloth / -bone / -fat add the mesh to the master; -remove takes it out of every set of the solver\n"
        "//    and -remove -all deletes the sets; -remove is not undoable.)\n"
        "//   fem -link A B [-name n] [-syncSubsteps] [-syncRunup]  A tSolverLink between two solvers (each a solver transform,\n"
        "//                                     its shape, or a body of it): contacts between their bodies, settings on the link.\n"
        "//                                     Wired to iLinks of both; solvers identified by connection (works across namespaces).\n"
        "//                                     Returns its name. Refused: same solver, solvers of a same chain, locked iLinks.\n"
        "//                                     Already linked: returns the existing link. -syncSubsteps: A.substeps -> B.substeps;\n"
        "//                                     -syncRunup: the tSolverRunup of A also drives B.iRunup (never done by default).\n"
        "//                                     Undoable.\n"
        "//   fem -unlink link | A B            Delete the link (and undo its syncs). Undoable.\n"
        "//   fem -link -query [solver ...]     The links of the scene, or of the solvers, as a string array. Not undoable.\n"
        "//   fem -attachment src tgt           Create attachment between source and target.\n"
        "//   fem -embedder [mesh1 ...]         Add output embedder.\n"
        "//   fem -connectField field1 [field2 ...] mesh1 [mesh2 ...]  Push the bodies with Maya fields (one tFieldAdaptor per\n"
        "//                                     field). Fields then bodies, or the selection. Returns the adaptors.\n"
        "//\n"
        "// REMOVAL\n"
        "//   fem -remove  [mesh1 ...]          Remove FEM nodes for mesh(es).\n"
        "//   fem -remove  rivetOrCurve         Remove the tRivetToBone node(s) and their locator.\n"
        "//   fem -remove  -all                 Remove entire FEM rig for current solver.\n"
        "//\n"
        "// TOOLS (separate commands, clones of reference tools, -help for details)\n"
        "//   femMeshCheck [-select] [meshes]   Mesh analysis: returns / selects problem vertices.\n"
        "//   femFindIntersections [-xs|-xo] [meshes]  Intersecting faces, -xo = self only.\n"
        "//   femFindVerticesByProximity -r 0.25 mesh1 mesh2  Vertices of mesh1 near mesh2's surface.\n"
        "//   femPaintAttachmentsByProximity -min 0.5 -max 2.0 tAttachment  Repaint source weights by distance.\n"
        "//   femPaintMaterialByProximity [-muscles|-bones] [-reverse] -min 0.5 -max 2.0 tMaterial [targets]\n"
        "//                                     Repaint material weights by distance to muscles / bones / both.\n"
        "//   femQuery -t tTissue [nodes]       Query the FEM rig, Select Connected.\n"
        "//   femSetQuery -json [solver]        Compiled collision sets as JSON (sets, bodies, pair matrix, values, diagnostics);\n"
        "//                                     -pair a b: why two bodies collide or not. Not undoable.\n"
        "//   femIsoMesh [-ims 2] mesh          Isosurface remesh (VegaFEM).\n"
        "//   femDelaunayTetMesh [-dtq 0.8] mesh  Delaunay tet mesh, 4 triangles per tet (VegaFEM).\n"
        "//   femPolyCombine mesh1 mesh2 ...    Live combined mesh.\n"
        "//\n"
        "// SETTINGS\n"
        "//   fem -defaultSolver \"name\"         Set active solver.\n"
        "//   fem -defaultSolver                Query current default solver.\n"
        "//   fem -debugLevel \"full|silent|none\" Control logging level.\n"
        "//     full   : file + Maya Script Editor\n"
        "//     silent : file only\n"
        "//     none   : errors + frame timing only\n"
        "//\n"
        "// CHAIN ORDER (per mesh)\n"
        "//   tGeo -> tTissue -> tTets -> tMaterial[1] -> tMaterial[2] -> [fiber] -> tAttachment -> solver\n"
        "//   tGeo -> tCloth -> tMaterial[1] -> tMaterial[2] -> tAttachment -> solver   (cloth)\n"
        "//   -material inserts after last tMaterial, before fiber/attachment.\n"
        "//   To reorder manually: use Maya Node Editor or reorderDeformers.\n"
        "//\n"
        "// EXAMPLES\n"
        "//   fem -solver;\n"
        "//   fem -tissue pSphere1 pCube1;\n"
        "//   fem -cloth pPlane1;\n"
        "//   fem -bone collisionGround;\n"
        "//   fem -attachment pSphere1 collisionGround;\n"
        "//   fem -embedder pSphere1;\n"
        "//   fem -remove pSphere1;\n"
        "//   fem -remove -all;\n"
        "//   fem -defaultSolver \"tSolverTransform1\";\n"
        "//   fem -debugLevel \"silent\";\n";

    MGlobal::displayInfo(helpText);
    return MS::kSuccess;
}
