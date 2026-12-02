#include "GeoData.h"
#include "FemBuilder.h"
#include "SolverParamData.h"
#include "SolverOutputData.h"
#include "DrawOutputData.h"
#include "LineOfActionData.h"
#include "SetData.h"
#include "DriverData.h"
#include "LinkData.h"
#include "TAttributeOverrideNode.h"
#include "TSolverLinkNode.h"
#include "TGeoNode.h"
#include "TTetsNode.h"
#include "TTissueNode.h"
#include "TFatNode.h"
#include "TClothNode.h"
#include "TBoneNode.h"
#include "TMaterialNode.h"
#include "TFiberNode.h"
#include "TFatProjectNode.h"
#include "TRestShapeNode.h"
#include "TRetopoNode.h"
#include "TCollisionMapNode.h"
#include "TPartNode.h"
#include "TSplitNode.h"
#include "TLineOfActionNode.h"
#include "TFieldAdaptorNode.h"
#include "TRivetToBoneNode.h"
#include "TRivetLocatorNode.h"
#include "TDampingProbeNode.h"
#include "TSolverTransformNode.h"
#include "SofaSolverShapeNode.h"
#include "SofaSolverShapeOverride.h"
#include "TAttachmentNode.h"
#include "TEmbedderNode.h"
#include "TSolverDrawNode.h"
#include "TSolverDrawOverride.h"
#include "TSolverRunupNode.h"
#include "TOverrideControllerNode.h"
#include "OzOverrideController.h"
#include "OzBodyId.h"
#include "OzBoneStack.h"
#include "TSetNode.h"
#include "TCutPlaneNode.h"
#include "TCacheNode.h"
#include "FemCacheCommand.h"
#include "FEMLog.h"
#include "FemCommand.h"
#include "FemExportCommand.h"
#include "MeshToolCommands.h"
#include "FemQueryCommand.h"
#include "FemSetQueryCommand.h"
#include "MeshingNodes.h"
#include "MeshingCommands.h"
#include "FemGlobals.h"
#include "FemGlobalsNode.h"
#include "dll_loader/FEMGeomLoader.h"
#include "dll_loader/OzGeomLoader.h"
#include "dll_loader/SOFASolverLoader.h"
#include "dll_loader/OzSimLoader.h"
#include "dll_loader/EmbedderLoader.h"

#include <maya/MFnPlugin.h>
#include <maya/MGlobal.h>
#include <maya/MStatus.h>
#include <maya/MString.h>
#include <maya/MPxTransform.h>
#include <maya/MPxTransformationMatrix.h>
#include <maya/MDrawRegistry.h>
#include <maya/MSceneMessage.h>
#include <maya/MFileIO.h>
#include <maya/MCallbackIdArray.h>
#include <maya/MMessage.h>
#include <maya/MEventMessage.h>
#include <maya/MTimerMessage.h>
#include <QtGui/QCursor>
#include <maya/MSelectionList.h>
#include <maya/MDagPath.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MPlug.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cwctype>
#endif
#include "OzDynLib.h"
#include "dll_loader/OzLicenseCheck.h"
#include <cstdlib>
#include <filesystem>

// kAfterOpen callback - applies the debugLevel stored in the scene
static MCallbackId g_afterOpenCbId = 0;

// The solver repair (tSolverDraw, tSolverRunup) of an opened scene is done by femAfterOpenRepairCallback (below), where
// Maya records the connections made on referenced nodes as reference edits. It runs here as well: it finds nothing to do,
// and repairs a scene the other one did not reach.
// File new / open: the link snapshots of the previous scene are dropped (a link node of the reopened file keeps its uuid)
static void femForgetLinksCallback(void*)
{
    if (sofasolver_loader::link_available()) sofasolver_loader::link_forget(nullptr);
}

// Before a scene save / export: a detached tCache (its rig no longer matches the file it was loaded from) whose cacheFile still
// names that file gets cacheFile emptied, so the saved scene does not reload a stale cache. Never touches a tCache that has not
// been evaluated yet (its cacheFile is still to be loaded). Not undoable (done at save time).
static void femClearDetachedCacheFilesCallback(void*)
{
    if (!oz_sim_loader::cache_origin) return;
    MItDependencyNodes it(MFn::kPluginLocatorNode);
    for (; !it.isDone(); it.next())
    {
        MFnDependencyNode fn(it.thisNode());
        if (fn.typeId() != TCacheNode::typeId) continue;
        TCacheNode* node = dynamic_cast<TCacheNode*>(fn.userNode());
        OzCacheHandle h = node ? node->existingCacheHandle() : nullptr;
        if (!h || !node->fileHandled()) continue;
        OzCacheOrigin org = {};
        org.struct_size = (int)sizeof(OzCacheOrigin);
        if (oz_sim_loader::cache_origin(h, &org) != OZ_SIM_OK || !org.detached) continue;
        MPlug plug = fn.findPlug(TCacheNode::aCacheFile, false);
        const MString cf = plug.asString();
        if (cf.length() == 0) continue;
        const std::string from(org.detached_from, org.detached_from_len);
        int same = 0;
        if (oz_sim_loader::cache_same_file(cf.asUTF8(), from.c_str(), &same) != OZ_SIM_OK || !same) continue;
        if (plug.setString("") != MS::kSuccess)
        {
            MGlobal::displayWarning(MString("[tCache] ") + fn.name() + ": could not empty cacheFile (locked?)");
            continue;
        }
        MGlobal::displayWarning(MString("[tCache] ") + fn.name() + ": cacheFile emptied before saving (the cache of " + cf
                                + " no longer matches the rig: detached)");
    }
}

static void femAfterOpenCallback(void*)
{
    fem_globals::applyDebugLevelFromScene();
    // before fillEmptyRamps: a recreated tSolverDraw gets its ramps below
    fem_builder::repairSolverRigs();
    TSolverDrawNode::fillEmptyRamps();
    oz_body_id::repairNow();   // old scenes: every tGeo gets its Oz id
    oz_bone_stack::warnOutOfOrder();
}

// Callbacks kAfterImport / kAfterLoadReference — solver parts the asset lacks
// (tSolverDraw, tSolverRunup) recreated, default entries of the tSolverDraw ramps the file left empty
static MCallbackIdArray g_afterReadCbIds;

static void femAfterReadCallback(void*)
{
    fem_builder::repairSolverRigs();
    TSolverDrawNode::fillEmptyRamps();
    oz_body_id::repairNow();   // an imported tGeo whose id is already in the scene gets a new one
}

// kAfterLoadReference: the nodes and the parenting made here are kept, the connections made on the nodes of the reference
// (oDraw -> iDraw, oRunup -> iRunup) are not recorded as reference edits and would be lost at the next save. The solver
// repair of a reference is done by the AndRecordEdits callbacks below.
static void femAfterLoadReferenceCallback(void*)
{
    TSolverDrawNode::fillEmptyRamps();
}

// Solver repair where Maya records the connections as reference edits: kAfterCreateReferenceAndRecordEdits (file -reference),
// kAfterLoadReferenceAndRecordEdits (reload) and, for a scene being opened, kAfterSceneReadAndRecordEdits (which also fires
// for every import and reference: only an open here). While a scene opens, its references load first and its own nodes and
// edits come after: the repair of an open waits for the end of the read.
static void femRepairSolverRigsRecorded()
{
    fem_builder::repairSolverRigs();
    TSolverDrawNode::fillEmptyRamps();
}

static void femAfterReferenceRepairCallback(void*)
{
    if (MFileIO::isOpeningFile()) return;
    femRepairSolverRigsRecorded();
    oz_body_id::repairNow();   // a scene tGeo with the id of a referenced one in the same solver gets a new id
}

static void femAfterOpenRepairCallback(void*)
{
    if (MFileIO::isOpeningFile()) femRepairSolverRigsRecorded();
}

// Selection of the locators that hold their attributes on the shape (tSolverRunup, tCache, tSolverDraw): a click on the
// draw selects the transform, swapped here for the shape so the channel box shows the shape attributes at the top.
// A click on an attachment drawn by a tSolverDraw selects its tAttachment instead. The solver transform stays selected
// (click on its axes) unless the cursor is on the P marker of its sofaSolverShape.
static MCallbackId g_selectionSwapCbId = 0;

static void femSelectionSwapCallback(void*)
{
    static bool busy = false;   // setActiveSelectionList fires SelectionChanged again
    if (busy) return;
    MSelectionList sel;
    MGlobal::getActiveSelectionList(sel, true);
    MSelectionList swapped(sel);
    bool changed = false;
    for (unsigned int i = 0; i < sel.length(); ++i)
    {
        MDagPath path;
        MObject comp;
        if (sel.getDagPath(i, path, comp) != MS::kSuccess || !comp.isNull() || !path.node().hasFn(MFn::kTransform))
            continue;
        unsigned int nShapes = 0;
        path.numberOfShapesDirectlyBelow(nShapes);
        MDagPath shape = path;
        if (nShapes != 1 || shape.extendToShapeDirectlyBelow(0) != MS::kSuccess) continue;
        const MTypeId id = MFnDependencyNode(shape.node()).typeId();
        // solver transform: stays selected (click on the axes), except a click on the P marker of its shape
        if (id == SofaSolverShapeNode::typeId)
        {
            if (!SofaSolverShapeOverride::cursorOnMarker(shape)) continue;
            swapped.replace(i, shape);
            changed = true;
            continue;
        }
        if (id != TSolverRunupNode::typeId && id != TOverrideControllerNode::typeId && id != TCacheNode::typeId && id != TSolverDrawNode::typeId) continue;
        if (id == TSolverDrawNode::typeId)
        {
            const std::string attachment = TSolverDrawOverride::pickAttachment(shape);
            MSelectionList one;
            MObject node;
            if (!attachment.empty() && one.add(attachment.c_str()) == MS::kSuccess && one.getDependNode(0, node) == MS::kSuccess)
            {
                swapped.replace(i, node);
                changed = true;
                continue;
            }
        }
        swapped.replace(i, shape);
        changed = true;
    }
    if (!changed) return;
    busy = true;
    MGlobal::setActiveSelectionList(swapped, MGlobal::kReplaceList);
    busy = false;
}

// Attachments shown by proximity (tSolverDraw.attachmentsByProximity): the cursor is polled every 50 ms (as the Beast
// guides) and the draws with the mode on are redrawn when it moved
static MCallbackId g_proximityTimerCbId = 0;

static void femProximityTimerCallback(float, float, void*)
{
    static QPoint last(-1, -1);
    const QPoint pt = QCursor::pos();
    if (pt == last) return;
    last = pt;
    TSolverDrawNode::refreshProximityDraws();
}

// Log callback for SOFASolver.dll - translated to MGlobal
static void maya_log_callback(int level, const char* msg)
{
    switch (level)
    {
    case 0:  MGlobal::displayInfo(msg);    break;
    case 1:  MGlobal::displayWarning(msg); break;
    default: MGlobal::displayError(msg);   break;
    }
}

// Log sink of OzSim.dll - translated to MGlobal (the key is deduplicated inside the DLL)
static void maya_oz_sim_log_callback(int level, const char* /*key*/, const char* text, void* /*user*/)
{
    switch (level)
    {
    case 0:  MGlobal::displayInfo(text);    break;
    case 1:  MGlobal::displayWarning(text); break;
    default: MGlobal::displayError(text);   break;
    }
}

MStatus initializePlugin(MObject plugin)
{
    // Inject the Maya callback into FEMLog (right at the start to capture all logs)
    FEMLog::setMayaCallback([](int level, const char* msg) {
        switch (level) {
            case 0:  MGlobal::displayInfo   (MString(msg)); break;
            case 1:  MGlobal::displayWarning(MString(msg)); break;
            default: MGlobal::displayError  (MString(msg)); break;
        }
    });

    FEM_LOG("===== initializePlugin START =====");
    // OpenMP runtime of the solver DLLs: Maya's libiomp5md.dll, delay-loaded at their first OpenMP call, the wait policy set
    // per thread from the code (OzOmpRuntime.h, docs/dev/performance.rst); no process-wide setting is touched
#ifdef _WIN32
    FEM_LOG(std::string("libiomp5md.dll ") + (GetModuleHandleW(L"libiomp5md.dll") ? "already loaded by the host" : "not loaded yet"));
#endif
    MFnPlugin fnPlugin(plugin, "Tristan Cordeboeuf", "0.0.1", "Any");

    // The solver DLLs: <OZ_SOLVER_ROOT>/bin when the variable is set (the solver package lives apart from the plug-in), else the
    // bin/ of the package holding the .mll (<root>/plug-ins/<maya>/femSolver.mll -> <root>/bin)
    std::filesystem::path binDir;
#ifndef _WIN32
    // Linux: the libraries find their dependencies (bin/sofa, bin/omp) through their RPATH, nothing to add to a search path
    {
        const char* solverRoot = std::getenv("OZ_SOLVER_ROOT");
        const std::string self = oz_dl::module_path(reinterpret_cast<const void*>(&initializePlugin));
        if (solverRoot && *solverRoot)
            binDir = std::filesystem::path(solverRoot) / "bin";
        else if (!self.empty())
            binDir = std::filesystem::path(self).parent_path().parent_path().parent_path() / "bin";
    }
#else
    {
        wchar_t mllPath[MAX_PATH];
        HMODULE hSelf = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)&initializePlugin, &hSelf);
        std::wstring solverRoot(GetEnvironmentVariableW(L"OZ_SOLVER_ROOT", nullptr, 0), L'\0');
        solverRoot.resize(solverRoot.empty() ? 0 : GetEnvironmentVariableW(L"OZ_SOLVER_ROOT", solverRoot.data(),
                                                                            (DWORD)solverRoot.size()));
        if (!solverRoot.empty())
            binDir = std::filesystem::path(solverRoot) / "bin";
        else if (hSelf && GetModuleFileNameW(hSelf, mllPath, MAX_PATH))
            binDir = std::filesystem::path(mllPath)
                         .parent_path()   // .../plug-ins/2026
                         .parent_path()   // .../plug-ins
                         .parent_path()   // package root
                         / "bin";
        if (!binDir.empty())
        {
            // Never SetDefaultDllDirectories here: it is process-wide and hides PATH from every plug-in loaded after
            // femSolver (Arnold's mtoa then fails to load). Our loaders pass LOAD_LIBRARY_SEARCH_DEFAULT_DIRS per call,
            // which searches the directories added here.
            // No CUDA folder: the GPU DLLs link the CUDA runtime statically and only need the NVIDIA driver
            const std::filesystem::path dllDirs[] = {binDir, binDir / L"sofa"};
            for (const auto& dir : dllDirs)
                AddDllDirectory(dir.c_str());
            // Third-party code loads DLLs with a plain LoadLibrary, whose
            // dependencies are searched through PATH: append our directories (never prepend, so that they never
            // shadow the DLLs of the other plug-ins)
            std::wstring path(GetEnvironmentVariableW(L"PATH", nullptr, 0), L'\0');
            path.resize(GetEnvironmentVariableW(L"PATH", path.data(), (DWORD)path.size()));
            std::wstring pathLower = path;
            for (auto& c : pathLower) c = (wchar_t)towlower(c);
            for (const auto& dir : dllDirs)
            {
                std::wstring d = dir.wstring();
                std::wstring dLower = d;
                for (auto& c : dLower) c = (wchar_t)towlower(c);
                if (pathLower.find(dLower) == std::wstring::npos)
                    path += L";" + d;
            }
            SetEnvironmentVariableW(L"PATH", path.c_str());
        }
    }
#endif
    FEM_LOG(std::string("bin dir: ") + binDir.string());

    // 1. Charger FEMGeom.dll
    {
        const std::filesystem::path femgeomPath = binDir / oz_dl::lib_file("FEMGeom");
        if (!femgeom_loader::load(oz_dl::utf8(femgeomPath)))
        {
            MGlobal::displayError("[FEMSolver] Failed to load FEMGeom.dll");
            return MS::kFailure;
        }
    }

    // 1b. Oz geometry DLLs (fat projection, retopo, fat tools): optional, a missing one is a warning
    oz_geom_loader::load(binDir);

    // 2. Charger SOFASolver.dll et initialiser SOFA
    {
        const std::filesystem::path sofaPath = binDir / oz_dl::lib_file("SOFASolver");
        if (!sofasolver_loader::load(oz_dl::utf8(sofaPath)))
        {
            MGlobal::displayError("[FEMSolver] Failed to load SOFASolver.dll");
            femgeom_loader::unload();
            oz_geom_loader::unload();
            return MS::kFailure;
        }
        std::string sofaBinDir = (binDir / "sofa").string();
        SOFAResult res = sofasolver_loader::init(sofaBinDir.c_str(), &maya_log_callback);
        if (res != SOFA_OK)
        {
            MGlobal::displayError("[FEMSolver] sofa_init failed");
            sofasolver_loader::unload();
            femgeom_loader::unload();
            oz_geom_loader::unload();
            return MS::kFailure;
        }
    }

    // 3. OzSim.dll (simulation runtime above SOFASolver.dll, imports it: loaded after it). Without it the plugin loads but
    //    every solver shape outputs nothing (it builds its scene through OzSim)
    {
        const std::filesystem::path ozSimPath = binDir / oz_dl::lib_file("OzSim");
        if (oz_sim_loader::load(oz_dl::utf8(ozSimPath)))
        {
            oz_sim_loader::set_log_callback(&maya_oz_sim_log_callback, nullptr);
            FEM_LOG(std::string("OzSim.dll loaded - version=") + oz_sim_loader::version());
            // licence of a client build: shown at load (an expired one is an error; OzSim then builds no scene)
            oz_license_check::show_at_load();
        }
        else
            MGlobal::displayWarning("[FEMSolver] OzSim.dll not loaded: every solver is disabled");
    }

    // 4b. Load embedder.dll (barycentric embedding for tEmbedder - optional)
    {
        const std::filesystem::path embPath = binDir / oz_dl::lib_file("embedder");
        FEM_LOG(std::string("embedder.dll path: ") + embPath.string());
        if (!embedder_loader::load(oz_dl::utf8(embPath)))
            MGlobal::displayWarning("[FEMSolver] embedder.dll missing or older than oz_embed_* — tEmbedder will pass-through (tissue and cloth)");
        else
            FEM_LOG("embedder.dll loaded OK");
    }

    // 5. Register the MPxData types FIRST
    {
        MStatus s = fnPlugin.registerData(GeoData::kTypeName, GeoData::kTypeId,
                                          GeoData::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register GeoData"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered data: " + GeoData::kTypeName);
    }
    {
        MStatus s = fnPlugin.registerData(SolverParamData::kTypeName, SolverParamData::kTypeId,
                                          SolverParamData::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register SolverParamData"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered data: " + SolverParamData::kTypeName);
    }
    {
        MStatus s = fnPlugin.registerData(SolverOutputData::kTypeName, SolverOutputData::kTypeId,
                                          SolverOutputData::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register SolverOutputData"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered data: " + SolverOutputData::kTypeName);
    }
    {
        MStatus s = fnPlugin.registerData(DrawOutputData::kTypeName, DrawOutputData::kTypeId,
                                          DrawOutputData::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register DrawOutputData"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered data: " + DrawOutputData::kTypeName);
    }

    {
        MStatus s = fnPlugin.registerData(LineOfActionData::kTypeName, LineOfActionData::kTypeId,
                                          LineOfActionData::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register LineOfActionData"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered data: " + LineOfActionData::kTypeName);
    }
    {
        MStatus s = fnPlugin.registerData(SetData::kTypeName, SetData::kTypeId,
                                          SetData::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register SetData"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered data: " + SetData::kTypeName);
    }
    {
        MStatus s = fnPlugin.registerData(DriverData::kTypeName, DriverData::kTypeId,
                                          DriverData::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register DriverData"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered data: " + DriverData::kTypeName);
    }
    {
        MStatus s = fnPlugin.registerData(LinkData::kTypeName, LinkData::kTypeId,
                                          LinkData::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register LinkData"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered data: " + LinkData::kTypeName);
    }

    // 6. Register the solver locator shape
    {
        MStatus s = fnPlugin.registerNode(
            SofaSolverShapeNode::typeName,
            SofaSolverShapeNode::typeId,
            SofaSolverShapeNode::creator,
            SofaSolverShapeNode::initialize,
            MPxNode::kLocatorNode,
            &SofaSolverShapeNode::drawDbClassification
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register sofaSolverShape"); return s; }
        s = MHWRender::MDrawRegistry::registerDrawOverrideCreator(
            SofaSolverShapeNode::drawDbClassification, SofaSolverShapeNode::typeName, SofaSolverShapeOverride::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register SofaSolverShapeOverride"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered locator: " + SofaSolverShapeNode::typeName);
    }

    // 5. Register the deformer nodes
    {
        MString paintableClass("paintable");
        MStatus s = fnPlugin.registerNode(TTetsNode::typeName, TTetsNode::typeId,
                                          TTetsNode::creator, TTetsNode::initialize,
                                          MPxNode::kDeformerNode, &paintableClass);
        MGlobal::displayInfo(MString("[FEMSolver] tTets registerNode status code: ") + s.statusCode());
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tTets — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tTets");
        MGlobal::executeCommand(
            "makePaintable -attrType \"multiFloat\" -shapeMode \"deformer\""
            " \"tTets\" \"weights\";",
            false, false);
    }
    {
        MString paintableClass("paintable");
        MStatus s = fnPlugin.registerNode(TMaterialNode::typeName, TMaterialNode::typeId,
                                          TMaterialNode::creator, TMaterialNode::initialize,
                                          MPxNode::kDeformerNode, &paintableClass);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tMaterial — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tMaterial");
        MGlobal::executeCommand(
            "makePaintable -attrType \"multiFloat\" -shapeMode \"deformer\""
            " \"tMaterial\" \"weights\";",
            false, false);
    }
    {
        MString paintableClass("paintable");
        MStatus s = fnPlugin.registerNode(TFiberNode::typeName, TFiberNode::typeId,
                                          TFiberNode::creator, TFiberNode::initialize,
                                          MPxNode::kDeformerNode, &paintableClass);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tFiber — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tFiber");
        MGlobal::executeCommand(
            "makePaintable -attrType \"multiFloat\" -shapeMode \"deformer\""
            " \"tFiber\" \"weights\";",
            false, false);
        // endPoints is a plain per-vertex doubleArray (like tFiber.endPoints), not a multi indexed by geometry:
        // no -shapeMode "deformer" (Artisan would require a multi parent and refuse to paint it)
        MGlobal::executeCommand(
            "makePaintable -attrType \"doubleArray\" \"tFiber\" \"endPoints\";",
            false, false);
    }
    {
        MString paintableClass("paintable");
        MStatus s = fnPlugin.registerNode(TFatProjectNode::typeName, TFatProjectNode::typeId,
                                          TFatProjectNode::creator, TFatProjectNode::initialize,
                                          MPxNode::kDeformerNode, &paintableClass);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tFatProject — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tFatProject");
        // Per-vertex doubleArray maps of the outer, painted like tFiber.endPoints (no -shapeMode "deformer")
        for (const char* map : {"depthMap", "tensionMap", "offsetMap", "relaxMap"})
            MGlobal::executeCommand(MString("makePaintable -attrType \"doubleArray\" \"tFatProject\" \"") + map + "\";",
                                    false, false);
    }
    {
        // tRetopo: a deformer after the tFatProject (or of a light copy), outputGeometry[0] = its light mesh
        MStatus s = fnPlugin.registerNode(TRetopoNode::typeName, TRetopoNode::typeId, TRetopoNode::creator, TRetopoNode::initialize,
                                          MPxNode::kDeformerNode);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tRetopo - ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tRetopo");
        // the maps of the node before, painted on the light mesh (like the tFatProject ones)
        for (const char* map : {"depthMap", "tensionMap", "offsetMap", "relaxMap"})
            MGlobal::executeCommand(MString("makePaintable -attrType \"doubleArray\" \"tRetopo\" \"") + map + "\";", false, false);
    }
    {
        MString paintableClass("paintable");
        MStatus s = fnPlugin.registerNode(TRestShapeNode::typeName, TRestShapeNode::typeId,
                                          TRestShapeNode::creator, TRestShapeNode::initialize,
                                          MPxNode::kDeformerNode, &paintableClass);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tRestShape — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tRestShape");
        MGlobal::executeCommand(
            "makePaintable -attrType \"multiFloat\" -shapeMode \"deformer\""
            " \"tRestShape\" \"weights\";",
            false, false);
    }
    {
        MString paintableClass("paintable");
        MStatus s = fnPlugin.registerNode(TCollisionMapNode::typeName, TCollisionMapNode::typeId,
                                          TCollisionMapNode::creator, TCollisionMapNode::initialize,
                                          MPxNode::kDeformerNode, &paintableClass);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tCollisionMap — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tCollisionMap");
        MGlobal::executeCommand(
            "makePaintable -attrType \"multiFloat\" -shapeMode \"deformer\""
            " \"tCollisionMap\" \"weights\";",
            false, false);
    }
    {
        MStatus s = fnPlugin.registerNode(TSplitNode::typeName, TSplitNode::typeId,
                                          TSplitNode::creator, TSplitNode::initialize,
                                          MPxNode::kDeformerNode);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tSplit - ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tSplit");
    }
    {
        MStatus s = fnPlugin.registerNode(TRivetToBoneNode::typeName, TRivetToBoneNode::typeId,
                                          TRivetToBoneNode::creator, TRivetToBoneNode::initialize,
                                          MPxNode::kDeformerNode);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tRivetToBone — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tRivetToBone");
    }
    // Meshing nodes (poly combine, iso mesh, Delaunay tet mesh)
    {
        struct MeshingNode { const MString* name; const MTypeId* id; MCreatorFunction creator; MInitializeFunction init; };
        const MeshingNode nodes[] = {
            { &TPolyCombineNode::typeName, &TPolyCombineNode::typeId, TPolyCombineNode::creator, TPolyCombineNode::initialize },
            { &TIsoMeshNode::typeName, &TIsoMeshNode::typeId, TIsoMeshNode::creator, TIsoMeshNode::initialize },
            { &TDelaunayTetMeshNode::typeName, &TDelaunayTetMeshNode::typeId, TDelaunayTetMeshNode::creator,
              TDelaunayTetMeshNode::initialize },
        };
        for (const MeshingNode& n : nodes)
        {
            MStatus s = fnPlugin.registerNode(*n.name, *n.id, n.creator, n.init);
            if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register node: ") + *n.name); return s; }
            MGlobal::displayInfo(MString("[FEMSolver] Registered node: ") + *n.name);
        }
    }
    {
        MStatus s = fnPlugin.registerNode(TEmbedderNode::typeName, TEmbedderNode::typeId,
                                          TEmbedderNode::creator, TEmbedderNode::initialize,
                                          MPxNode::kDeformerNode);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tEmbedder — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tEmbedder");
    }
    {
        MString paintableClass("paintable");
        MStatus s = fnPlugin.registerNode(TAttachmentNode::typeName, TAttachmentNode::typeId,
                                          TAttachmentNode::creator, TAttachmentNode::initialize,
                                          MPxNode::kDeformerNode, &paintableClass);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register deformer: tAttachment — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered deformer: tAttachment");
        MGlobal::executeCommand(
            "makePaintable -attrType \"multiFloat\" -shapeMode \"deformer\""
            " \"tAttachment\" \"weights\";",
            false, false);
    }

    // 6. Enregistrer sofaSolverTransform comme MPxTransform
    {
        MStatus s = fnPlugin.registerTransform(
            TSolverTransformNode::typeName,
            TSolverTransformNode::typeId,
            TSolverTransformNode::creator,
            TSolverTransformNode::initialize,
            MPxTransformationMatrix::creator,
            MPxTransformationMatrix::baseTransformationMatrixId
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register tSolverTransform"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered transform: " + TSolverTransformNode::typeName);
    }

    // 7. Register the pure DG nodes
    static const struct {
        MTypeId id; MString name;
        MCreatorFunction creator; MInitializeFunction init;
    }
    kNodes[] = {
        { TGeoNode::typeId,           TGeoNode::typeName,           TGeoNode::creator,           TGeoNode::initialize },
        { TTissueNode::typeId,        TTissueNode::typeName,        TTissueNode::creator,        TTissueNode::initialize },
        { TFatNode::typeId,           TFatNode::typeName,           TFatNode::creator,           TFatNode::initialize },
        { TPartNode::typeId,          TPartNode::typeName,          TPartNode::creator,          TPartNode::initialize },
        { TClothNode::typeId,         TClothNode::typeName,         TClothNode::creator,         TClothNode::initialize },
        { TBoneNode::typeId,          TBoneNode::typeName,          TBoneNode::creator,          TBoneNode::initialize },
        { TFieldAdaptorNode::typeId,  TFieldAdaptorNode::typeName,  TFieldAdaptorNode::creator,  TFieldAdaptorNode::initialize },
        { TLineOfActionNode::typeId,  TLineOfActionNode::typeName,  TLineOfActionNode::creator,  TLineOfActionNode::initialize },
        { FemGlobalsNode::typeId,     FemGlobalsNode::typeName,     FemGlobalsNode::creator,     FemGlobalsNode::initialize },
        { TAttributeOverrideNode::typeId, TAttributeOverrideNode::typeName, TAttributeOverrideNode::creator, TAttributeOverrideNode::initialize },
        { TSolverLinkNode::typeId,    TSolverLinkNode::typeName,    TSolverLinkNode::creator,    TSolverLinkNode::initialize },
    };
    for (const auto& n : kNodes)
    {
        MStatus s = fnPlugin.registerNode(n.name, n.id, n.creator, n.init);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register node: ") + n.name); return s; }
        MGlobal::displayInfo(MString("[FEMSolver] Registered node: ") + n.name);
    }

    // 7b. tSet: a real Maya object set (MPxObjectSet), registered as kObjectSet and not as a plain dependency node
    //     like the kNodes above (sets -add, Outliner and drag and drop treat it as a set)
    {
        MStatus s = fnPlugin.registerNode(TSetNode::typeName, TSetNode::typeId,
                                          TSetNode::creator, TSetNode::initialize,
                                          MPxNode::kObjectSet);
        if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register set: tSet — ") + s.errorString()); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered set: tSet");
    }

    // 8. Enregistrer tSolverDraw (locator + draw override VP2.0)
    {
        static const MString kTetsDrawClassification("drawdb/subscene/tSolverDraw");
        MStatus s = fnPlugin.registerNode(
            TSolverDrawNode::typeName, TSolverDrawNode::typeId,
            TSolverDrawNode::creator,  TSolverDrawNode::initialize,
            MPxNode::kLocatorNode,
            &kTetsDrawClassification
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register tSolverDraw"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered locator: " + TSolverDrawNode::typeName);

        s = MHWRender::MDrawRegistry::registerSubSceneOverrideCreator(
            kTetsDrawClassification,
            TSolverDrawNode::typeName,
            TSolverDrawOverride::creator
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register TSolverDrawOverride"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered draw override: " + TSolverDrawNode::typeName);
    }

    // 8b. Enregistrer tRivetLocator (handle of tRivetToBone: locator + draw override VP2.0)
    {
        MStatus s = fnPlugin.registerNode(
            TRivetLocatorNode::typeName, TRivetLocatorNode::typeId,
            TRivetLocatorNode::creator,  TRivetLocatorNode::initialize,
            MPxNode::kLocatorNode,
            &TRivetLocatorNode::drawDbClassification
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register tRivetLocator"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered locator: " + TRivetLocatorNode::typeName);

        s = MHWRender::MDrawRegistry::registerDrawOverrideCreator(
            TRivetLocatorNode::drawDbClassification,
            TRivetLocatorNode::typeName,
            TRivetLocatorOverride::creator
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register TRivetLocatorOverride"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered draw override: " + TRivetLocatorNode::typeName);
    }

    // 8b2. Enregistrer tDampingProbe (probe pinned to a bone: locator + draw override VP2.0)
    {
        MStatus s = fnPlugin.registerNode(
            TDampingProbeNode::typeName, TDampingProbeNode::typeId,
            TDampingProbeNode::creator,  TDampingProbeNode::initialize,
            MPxNode::kLocatorNode,
            &TDampingProbeNode::drawDbClassification
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register tDampingProbe"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered locator: " + TDampingProbeNode::typeName);

        s = MHWRender::MDrawRegistry::registerDrawOverrideCreator(
            TDampingProbeNode::drawDbClassification,
            TDampingProbeNode::typeName,
            TDampingProbeOverride::creator
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register TDampingProbeOverride"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered draw override: " + TDampingProbeNode::typeName);
    }

    // 8c. Enregistrer tSolverRunup (runup of a solver: locator + draw override VP2.0)
    {
        MStatus s = fnPlugin.registerNode(
            TSolverRunupNode::typeName, TSolverRunupNode::typeId,
            TSolverRunupNode::creator,  TSolverRunupNode::initialize,
            MPxNode::kLocatorNode,
            &TSolverRunupNode::drawDbClassification
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register tSolverRunup"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered locator: " + TSolverRunupNode::typeName);

        s = MHWRender::MDrawRegistry::registerDrawOverrideCreator(
            TSolverRunupNode::drawDbClassification,
            TSolverRunupNode::typeName,
            TSolverRunupOverride::creator
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register TSolverRunupOverride"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered draw override: " + TSolverRunupNode::typeName);
    }

    // 8c1. tOverrideController (animation controller of the override weights of a solver: locator + draw override VP2.0)
    {
        MStatus s = fnPlugin.registerNode(
            TOverrideControllerNode::typeName, TOverrideControllerNode::typeId,
            TOverrideControllerNode::creator,  TOverrideControllerNode::initialize,
            MPxNode::kLocatorNode,
            &TOverrideControllerNode::drawDbClassification
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register tOverrideController"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered locator: " + TOverrideControllerNode::typeName);

        s = MHWRender::MDrawRegistry::registerDrawOverrideCreator(
            TOverrideControllerNode::drawDbClassification,
            TOverrideControllerNode::typeName,
            TOverrideControllerOverride::creator
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register TOverrideControllerOverride"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered draw override: " + TOverrideControllerNode::typeName);
    }

    // 8c2. tCutPlane (rectangle cutting a fat or a tissue through: locator + draw override VP2.0)
    {
        MStatus s = fnPlugin.registerNode(
            TCutPlaneNode::typeName, TCutPlaneNode::typeId,
            TCutPlaneNode::creator,  TCutPlaneNode::initialize,
            MPxNode::kLocatorNode,
            &TCutPlaneNode::drawDbClassification
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register tCutPlane"); return s; }
        s = MHWRender::MDrawRegistry::registerDrawOverrideCreator(
            TCutPlaneNode::drawDbClassification,
            TCutPlaneNode::typeName,
            TCutPlaneOverride::creator
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register TCutPlaneOverride"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered locator: " + TCutPlaneNode::typeName);
    }

    // 8d. tCache (simulation cache of a solver: locator + draw override VP2.0)
    {
        MStatus s = fnPlugin.registerNode(
            TCacheNode::typeName, TCacheNode::typeId,
            TCacheNode::creator,  TCacheNode::initialize,
            MPxNode::kLocatorNode,
            &TCacheNode::drawDbClassification
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register tCache"); return s; }
        s = MHWRender::MDrawRegistry::registerDrawOverrideCreator(
            TCacheNode::drawDbClassification, TCacheNode::typeName, TCacheOverride::creator);
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register TCacheOverride"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered locator: " + TCacheNode::typeName);
    }

    // 9. Register the fem command
    {
        MStatus s = fnPlugin.registerCommand(
            FemCommand::kCommandName,
            FemCommand::creator,
            FemCommand::newSyntax
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register command: fem"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered command: fem");
    }

    // 10b. Register the femExport command
    {
        MStatus s = fnPlugin.registerCommand(
            FemExportCommand::kCommandName,
            FemExportCommand::creator,
            FemExportCommand::newSyntax
        );
        if (!s) { MGlobal::displayError("[FEMSolver] Failed to register command: femExport"); return s; }
        MGlobal::displayInfo("[FEMSolver] Registered command: femExport");
    }

    // 10c. Mesh inspection / proximity commands (mesh check, find intersections,
    // find vertices by proximity, paint attachments by proximity)
    {
        struct ToolCommand { const char* name; MCreatorFunction creator; MCreateSyntaxFunction syntax; };
        const ToolCommand tools[] = {
            { FemMeshCheckCommand::kCommandName, FemMeshCheckCommand::creator, FemMeshCheckCommand::newSyntax },
            { FemFindIntersectionsCommand::kCommandName, FemFindIntersectionsCommand::creator,
              FemFindIntersectionsCommand::newSyntax },
            { FemFindVerticesByProximityCommand::kCommandName, FemFindVerticesByProximityCommand::creator,
              FemFindVerticesByProximityCommand::newSyntax },
            { FemPaintAttachmentsByProximityCommand::kCommandName, FemPaintAttachmentsByProximityCommand::creator,
              FemPaintAttachmentsByProximityCommand::newSyntax },
            { FemPaintMaterialByProximityCommand::kCommandName, FemPaintMaterialByProximityCommand::creator,
              FemPaintMaterialByProximityCommand::newSyntax },
            { FemQueryCommand::kCommandName, FemQueryCommand::creator, FemQueryCommand::newSyntax },
            { FemSetQueryCommand::kCommandName, FemSetQueryCommand::creator, FemSetQueryCommand::newSyntax },
            { FemIsoMeshCommand::kCommandName, FemIsoMeshCommand::creator, FemIsoMeshCommand::newSyntax },
            { FemDelaunayTetMeshCommand::kCommandName, FemDelaunayTetMeshCommand::creator,
              FemDelaunayTetMeshCommand::newSyntax },
            { FemPolyCombineCommand::kCommandName, FemPolyCombineCommand::creator, FemPolyCombineCommand::newSyntax },
            { FemRetopoCommand::kCommandName, FemRetopoCommand::creator, FemRetopoCommand::newSyntax },
            { FemCacheCommand::kCommandName, FemCacheCommand::creator, FemCacheCommand::newSyntax },
        };
        for (const ToolCommand& t : tools)
        {
            MStatus s = fnPlugin.registerCommand(t.name, t.creator, t.syntax);
            if (!s) { MGlobal::displayError(MString("[FEMSolver] Failed to register command: ") + t.name); return s; }
            MGlobal::displayInfo(MString("[FEMSolver] Registered command: ") + t.name);
        }
    }

    // 10. kAfterOpen callback to apply the debugLevel from the scene
    g_afterOpenCbId = MSceneMessage::addCallback(MSceneMessage::kAfterOpen, femAfterOpenCallback);
    g_afterReadCbIds.append(MSceneMessage::addCallback(MSceneMessage::kAfterImport, femAfterReadCallback));
    g_afterReadCbIds.append(MSceneMessage::addCallback(MSceneMessage::kBeforeOpen, femForgetLinksCallback));
    g_afterReadCbIds.append(MSceneMessage::addCallback(MSceneMessage::kBeforeNew, femForgetLinksCallback));
    g_afterReadCbIds.append(MSceneMessage::addCallback(MSceneMessage::kBeforeSave, femClearDetachedCacheFilesCallback));
    g_afterReadCbIds.append(MSceneMessage::addCallback(MSceneMessage::kBeforeExport, femClearDetachedCacheFilesCallback));
    g_afterReadCbIds.append(MSceneMessage::addCallback(MSceneMessage::kAfterLoadReference, femAfterLoadReferenceCallback));
    // file -reference of a new reference fires kAfterCreateReference..., a reload of an unloaded one kAfterLoadReference...
    g_afterReadCbIds.append(MSceneMessage::addCallback(
        MSceneMessage::kAfterCreateReferenceAndRecordEdits, femAfterReferenceRepairCallback));
    g_afterReadCbIds.append(MSceneMessage::addCallback(
        MSceneMessage::kAfterLoadReferenceAndRecordEdits, femAfterReferenceRepairCallback));
    g_afterReadCbIds.append(MSceneMessage::addCallback(
        MSceneMessage::kAfterSceneReadAndRecordEdits, femAfterOpenRepairCallback));

    // 10b. Rename of a tAttributeOverride / tDampingProbe: alias of its controller element, rules of the tSets
    oz_override_controller::installCallbacks();
    oz_body_id::installCallbacks();
    oz_bone_stack::installCallbacks();
    TGeoNode::installRenameCallback();
    fem_globals::installCallbacks();

    // 11. FEM main menu (interactive Maya only; on idle so the main window exists)
    if (MGlobal::mayaState() == MGlobal::kInteractive)
    {
        MGlobal::executePythonCommandOnIdle(
            "import oz_maya.ui.fem_menu as _m; _m.create_menu()");
        g_selectionSwapCbId = MEventMessage::addEventCallback("SelectionChanged", femSelectionSwapCallback);
        g_proximityTimerCbId = MTimerMessage::addTimerCallback(0.05f, femProximityTimerCallback);
    }

    FEM_LOG("===== initializePlugin END (success) =====");
    MGlobal::displayInfo(MString("[FEMSolver] Plugin loaded — SOFASolver ")
                         + (sofasolver_loader::version ? sofasolver_loader::version() : "?"));
    return MS::kSuccess;
}

MStatus uninitializePlugin(MObject plugin)
{
    MFnPlugin fnPlugin(plugin);

    // Remove the FEM main menu (synchronously: the module may be unloaded right after)
    if (MGlobal::mayaState() == MGlobal::kInteractive)
        MGlobal::executePythonCommand(
            "import oz_maya.ui.fem_menu as _m; _m.delete_menu()");

    // Remove the kAfterOpen callback
    if (g_afterOpenCbId != 0)
    {
        MMessage::removeCallback(g_afterOpenCbId);
        g_afterOpenCbId = 0;
    }
    MMessage::removeCallbacks(g_afterReadCbIds);
    g_afterReadCbIds.clear();
    oz_override_controller::removeCallbacks();
    oz_body_id::removeCallbacks();
    oz_bone_stack::removeCallbacks();
    TGeoNode::removeRenameCallback();
    fem_globals::removeCallbacks();
    if (g_selectionSwapCbId != 0)
    {
        MMessage::removeCallback(g_selectionSwapCbId);
        g_selectionSwapCbId = 0;
    }
    if (g_proximityTimerCbId != 0)
    {
        MMessage::removeCallback(g_proximityTimerCbId);
        g_proximityTimerCbId = 0;
    }

    fnPlugin.deregisterCommand(FemRetopoCommand::kCommandName);
    fnPlugin.deregisterCommand(FemPolyCombineCommand::kCommandName);
    fnPlugin.deregisterCommand(FemCacheCommand::kCommandName);
    fnPlugin.deregisterCommand(FemDelaunayTetMeshCommand::kCommandName);
    fnPlugin.deregisterCommand(FemIsoMeshCommand::kCommandName);
    fnPlugin.deregisterCommand(FemSetQueryCommand::kCommandName);
    fnPlugin.deregisterCommand(FemQueryCommand::kCommandName);
    fnPlugin.deregisterCommand(FemPaintMaterialByProximityCommand::kCommandName);
    fnPlugin.deregisterCommand(FemPaintAttachmentsByProximityCommand::kCommandName);
    fnPlugin.deregisterCommand(FemFindVerticesByProximityCommand::kCommandName);
    fnPlugin.deregisterCommand(FemFindIntersectionsCommand::kCommandName);
    fnPlugin.deregisterCommand(FemMeshCheckCommand::kCommandName);
    fnPlugin.deregisterCommand(FemExportCommand::kCommandName);
    fnPlugin.deregisterCommand(FemCommand::kCommandName);

    // Deregister in reverse order
    MHWRender::MDrawRegistry::deregisterDrawOverrideCreator(
        TCacheNode::drawDbClassification, TCacheNode::typeName);
    fnPlugin.deregisterNode(TCacheNode::typeId);
    MHWRender::MDrawRegistry::deregisterDrawOverrideCreator(
        TSolverRunupNode::drawDbClassification, TSolverRunupNode::typeName);
    fnPlugin.deregisterNode(TSolverRunupNode::typeId);
    MHWRender::MDrawRegistry::deregisterDrawOverrideCreator(
        TOverrideControllerNode::drawDbClassification, TOverrideControllerNode::typeName);
    fnPlugin.deregisterNode(TOverrideControllerNode::typeId);
    MHWRender::MDrawRegistry::deregisterDrawOverrideCreator(
        TCutPlaneNode::drawDbClassification, TCutPlaneNode::typeName);
    fnPlugin.deregisterNode(TCutPlaneNode::typeId);
    MHWRender::MDrawRegistry::deregisterDrawOverrideCreator(
        TDampingProbeNode::drawDbClassification, TDampingProbeNode::typeName);
    fnPlugin.deregisterNode(TDampingProbeNode::typeId);
    MHWRender::MDrawRegistry::deregisterDrawOverrideCreator(
        TRivetLocatorNode::drawDbClassification, TRivetLocatorNode::typeName);
    fnPlugin.deregisterNode(TRivetLocatorNode::typeId);
    MHWRender::MDrawRegistry::deregisterSubSceneOverrideCreator(
        MString("drawdb/subscene/tSolverDraw"), TSolverDrawNode::typeName);
    fnPlugin.deregisterNode(TSolverDrawNode::typeId);
    fnPlugin.deregisterNode(TSetNode::typeId);
    fnPlugin.deregisterNode(TLineOfActionNode::typeId);
    fnPlugin.deregisterNode(TFieldAdaptorNode::typeId);
    fnPlugin.deregisterNode(TRivetToBoneNode::typeId);
    fnPlugin.deregisterNode(FemGlobalsNode::typeId);
    fnPlugin.deregisterNode(TAttributeOverrideNode::typeId);
    fnPlugin.deregisterNode(TSolverLinkNode::typeId);
    fnPlugin.deregisterNode(TAttachmentNode::typeId);
    fnPlugin.deregisterNode(TBoneNode::typeId);
    fnPlugin.deregisterNode(TTissueNode::typeId);
    fnPlugin.deregisterNode(TFatNode::typeId);
    fnPlugin.deregisterNode(TPartNode::typeId);
    fnPlugin.deregisterNode(TSplitNode::typeId);
    fnPlugin.deregisterNode(TClothNode::typeId);
    fnPlugin.deregisterNode(TGeoNode::typeId);
    fnPlugin.deregisterNode(TEmbedderNode::typeId);
    MGlobal::executeCommand("makePaintable -remove \"tFiber\" \"weights\";", false, false);
    MGlobal::executeCommand("makePaintable -remove \"tFiber\" \"endPoints\";", false, false);
    fnPlugin.deregisterNode(TFiberNode::typeId);
    for (const char* map : {"depthMap", "tensionMap", "offsetMap", "relaxMap"})
        MGlobal::executeCommand(MString("makePaintable -remove \"tFatProject\" \"") + map + "\";", false, false);
    fnPlugin.deregisterNode(TFatProjectNode::typeId);
    MGlobal::executeCommand("makePaintable -remove \"tRestShape\" \"weights\";", false, false);
    MGlobal::executeCommand("makePaintable -remove \"tCollisionMap\" \"weights\";", false, false);
    fnPlugin.deregisterNode(TCollisionMapNode::typeId);
    fnPlugin.deregisterNode(TDelaunayTetMeshNode::typeId);
    fnPlugin.deregisterNode(TIsoMeshNode::typeId);
    fnPlugin.deregisterNode(TPolyCombineNode::typeId);
    fnPlugin.deregisterNode(TRestShapeNode::typeId);
    fnPlugin.deregisterNode(TRetopoNode::typeId);
    fnPlugin.deregisterNode(TMaterialNode::typeId);
    fnPlugin.deregisterNode(TTetsNode::typeId);
    MHWRender::MDrawRegistry::deregisterDrawOverrideCreator(
        SofaSolverShapeNode::drawDbClassification, SofaSolverShapeNode::typeName);
    fnPlugin.deregisterNode(SofaSolverShapeNode::typeId);
    fnPlugin.deregisterNode(TSolverTransformNode::typeId);
    fnPlugin.deregisterData(LinkData::kTypeId);
    fnPlugin.deregisterData(DriverData::kTypeId);
    fnPlugin.deregisterData(SetData::kTypeId);
    fnPlugin.deregisterData(LineOfActionData::kTypeId);
    fnPlugin.deregisterData(DrawOutputData::kTypeId);
    fnPlugin.deregisterData(SolverOutputData::kTypeId);
    fnPlugin.deregisterData(SolverParamData::kTypeId);
    fnPlugin.deregisterData(GeoData::kTypeId);

    // Remove the Maya callback from FEMLog before unloading the plugin
    FEMLog::setMayaCallback(nullptr);

    // OzSim.dll first (it imports SOFASolver.dll): its log callback is detached before the .mll goes away. Its handles
    // (one per solver shape) are freed first, with their SOFA scenes while SOFA is still up: a shape destroyed later
    // (Maya exit, unloadPlugin -force) finds the loader pointers null and touches nothing.
    if (oz_sim_loader::is_loaded() && oz_sim_loader::shutdown)
        oz_sim_loader::shutdown();
    oz_sim_loader::unload();

    // Shut down SOFA before unloading the DLL
    if (sofasolver_loader::shutdown)
        sofasolver_loader::shutdown();

    sofasolver_loader::unload();
    embedder_loader::unload();
    femgeom_loader::unload();
    oz_geom_loader::unload();

    MGlobal::displayInfo("[FEMSolver] Plugin unloaded");
    return MS::kSuccess;
}
