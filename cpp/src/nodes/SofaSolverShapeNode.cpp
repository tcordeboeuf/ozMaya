#include "SofaSolverShapeNode.h"
#include "OzLocatorChannels.h"
#include "SolverParamData.h"
#include "SolverOutputData.h"
#include "DrawOutputData.h"
#include "GeoData.h"
#include "GeoPayload.h"
#include "dll_loader/SOFASolverLoader.h"
#include "dll_loader/OzSimLoader.h"
#include "OzSetApply.h"
#include "SetData.h"
#include "DriverData.h"
#include "TCacheNode.h"

#include <algorithm>

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnMatrixAttribute.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MMatrix.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnData.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/M3dView.h>
#include <maya/MTime.h>
#include <maya/MPlugArray.h>
#include <maya/MDagPath.h>
#include <maya/MGlobal.h>
#include <maya/MPlug.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnDagNode.h>
#include <maya/MEventMessage.h>
#include <maya/MNodeMessage.h>
#include <maya/MFileIO.h>
#include <maya/MViewport2Renderer.h>

MTypeId SofaSolverShapeNode::typeId   = MTypeId(0x00127705);
MString SofaSolverShapeNode::typeName = "sofaSolverShape";
MString SofaSolverShapeNode::drawDbClassification = "drawdb/geometry/sofaSolverShape";

MObject SofaSolverShapeNode::aInSolverParams;
MObject SofaSolverShapeNode::aInSolverMatrix;
MObject SofaSolverShapeNode::aSubsteps;
MObject SofaSolverShapeNode::aGravity;
MObject SofaSolverShapeNode::aFramesPerSecond;
MObject SofaSolverShapeNode::aIntegrator;
MObject SofaSolverShapeNode::aSolverKind;
MObject SofaSolverShapeNode::aMaxNewtonIterations;
MObject SofaSolverShapeNode::aSolverToleranceFactor;
MObject SofaSolverShapeNode::aNumericalDamping;
MObject SofaSolverShapeNode::aInertialDampSubstep;
MObject SofaSolverShapeNode::aLogSteps;
MObject SofaSolverShapeNode::aStiffnessDamping;
MObject SofaSolverShapeNode::aMassDamping;
MObject SofaSolverShapeNode::aCollisionDetection;
MObject SofaSolverShapeNode::aCollisionSubdivision;
MObject SofaSolverShapeNode::aCollisionPointSpacing;
MObject SofaSolverShapeNode::aMaxContactLength;
MObject SofaSolverShapeNode::aInRunup;
MObject SofaSolverShapeNode::aInCache;
MObject SofaSolverShapeNode::aInertialDampingWeight;
MObject SofaSolverShapeNode::aSolverGravityWeight;
MObject SofaSolverShapeNode::aRestShapeEnvelopeWeight;
MObject SofaSolverShapeNode::aRestScaleEnvelopeWeight;
MObject SofaSolverShapeNode::aPressureEnvelopeWeight;
MObject SofaSolverShapeNode::aGlueEnvelopeWeight;
MObject SofaSolverShapeNode::aNumericalDampingWeight;
MObject SofaSolverShapeNode::aFieldEnvelopeWeight;
MObject SofaSolverShapeNode::aSurfaceTensionEnvelopeWeight;
MObject SofaSolverShapeNode::aFiberExcitationWeight;
MObject SofaSolverShapeNode::aIntegratorHistoryWeight;
MObject SofaSolverShapeNode::aInertialDampingRemapMin;
MObject SofaSolverShapeNode::aInertialDampingRemapMax;
MObject SofaSolverShapeNode::aRunupInertialLaw;
MObject SofaSolverShapeNode::aSolverTeleport;
MObject SofaSolverShapeNode::aEnableDampingProbes;
MObject SofaSolverShapeNode::aInGeo;
MObject SofaSolverShapeNode::aInAttachment;
MObject SofaSolverShapeNode::aInSets;
MObject SofaSolverShapeNode::aInOverrides;
MObject SofaSolverShapeNode::aInProbes;
MObject SofaSolverShapeNode::aInLinks;
MObject SofaSolverShapeNode::aOutSolved;
MObject SofaSolverShapeNode::aOutDraw;

void* SofaSolverShapeNode::creator() { return new SofaSolverShapeNode(); }

SofaSolverShapeNode::~SofaSolverShapeNode()
{
    for (MCallbackId id : m_callbacks)
        MEventMessage::removeCallback(id);
    m_callbacks.clear();
    // the node's own SOFA scene, owned by its OzSim handle (unloaded, freed, its worker joined; OzSim only destroys it
    // while SOFA is ready: after sofa_shutdown it is already gone)
    if (m_sim && oz_sim_loader::is_loaded() && oz_sim_loader::release_scene)
        oz_sim_loader::release_scene(m_sim);
    // after uninitializePlugin, oz_sim_shutdown already freed the handle and the loader pointers are null
    if (m_sim && oz_sim_loader::is_loaded() && oz_sim_loader::destroy)
        oz_sim_loader::destroy(m_sim);
    m_sim = nullptr;
}

bool SofaSolverShapeNode::ensureSim()
{
    // OzSimLoader::load resolves every symbol or none: loaded means all of them are set
    if (!oz_sim_loader::is_loaded())
        return false;
    if (!m_sim) m_sim = oz_sim_loader::create();
    return m_sim != nullptr;
}

MStatus SofaSolverShapeNode::beginOzSimRecording(const std::string& pathUtf8, const std::string& hostInfo,
                                                 std::string& error)
{
    if (!ensureSim())
    {
        error = "OzSim.dll 0.22 is not loaded";
        return MS::kFailure;
    }
    const char* dllError = nullptr;
    const int rc = oz_sim_loader::record_begin(m_sim, pathUtf8.c_str(), 0, hostInfo.c_str(), &dllError);
    if (rc != OZ_SIM_OK)
    {
        error = dllError ? dllError : "oz_sim_record_begin failed";
        return MS::kFailure;
    }
    // the handle was reset and released its SOFA scene (0.22: the node keeps no mirror of it)
    return MS::kSuccess;
}

MStatus SofaSolverShapeNode::endOzSimRecording(OzSimRecordStats& stats, std::string& error)
{
    if (!m_sim || !oz_sim_loader::is_loaded() || !oz_sim_loader::record_end)
    {
        error = "no OzSim handle";
        return MS::kFailure;
    }
    stats.struct_size = sizeof(OzSimRecordStats);
    const int rc = oz_sim_loader::record_end(m_sim, &stats);
    if (rc != OZ_SIM_OK)
    {
        error = stats.reason ? stats.reason : "oz_sim_record_end failed";
        return MS::kFailure;
    }
    return MS::kSuccess;
}

void SofaSolverShapeNode::postConstructor()
{
    oz_locator_channels::hideLocalTransform(thisMObject());
    MStatus status;
    MCallbackId id = MEventMessage::addEventCallback(
        "SelectionChanged", selectionChangedCB, this, &status);
    if (status == MS::kSuccess)
        m_callbacks.push_back(id);

    // Callback marking aOutDraw dirty every frame so the draw recomputes even before the simulation
    id = MEventMessage::addEventCallback(
        "timeChanged", timeChangedCB, this, &status);
    if (status == MS::kSuccess)
        m_callbacks.push_back(id);

    // A deleted node stays in the undo queue: its SOFA scene (RAM, worker thread) is freed now, rebuilt at the first step after an undo
    MObject self = thisMObject();
    id = MNodeMessage::addNodeAboutToDeleteCallback(self, aboutToDeleteCB, this, &status);
    if (status == MS::kSuccess)
        m_callbacks.push_back(id);
}

// Marks dirty the DAG nodes connected to oDraw (the tSolverDraw): a refresh without reading oDraw, which would evaluate the
// whole rig (tTets lattice) on every call
void SofaSolverShapeNode::dirtyConnectedDraws()
{
    MPlug drawPlug = MFnDependencyNode(thisMObject()).findPlug("oDrw", false);
    if (drawPlug.isNull()) return;
    MPlugArray connections;
    drawPlug.connectedTo(connections, false, true);
    for (unsigned int i = 0; i < connections.length(); ++i)
        if (connections[i].node().hasFn(MFn::kDagNode))
            MHWRender::MRenderer::setGeometryDrawDirty(connections[i].node(), true);
}

void SofaSolverShapeNode::selectionChangedCB(void* clientData)
{
    SofaSolverShapeNode* self = static_cast<SofaSolverShapeNode*>(clientData);
    if (!self) return;
    // Only mark the connected draw dirty: reading oDraw here evaluated the whole rig (tTets lattice) on every selection
    // change, several times inside one fem command (docs/theory/fat.rst). The draw pulls oDraw itself.
    self->dirtyConnectedDraws();
}

void SofaSolverShapeNode::aboutToDeleteCB(MObject&, MDGModifier&, void* clientData)
{
    SofaSolverShapeNode* self = static_cast<SofaSolverShapeNode*>(clientData);
    if (!self || MFileIO::isReadingFile()) return;
    if (self->m_sim && oz_sim_loader::is_loaded() && oz_sim_loader::release_scene)
        oz_sim_loader::release_scene(self->m_sim);
}

void SofaSolverShapeNode::timeChangedCB(void* clientData)
{
    SofaSolverShapeNode* self = static_cast<SofaSolverShapeNode*>(clientData);
    if (!self) return;

    // Dirty the tSolverDraw node connected to oDraw to force its refresh
    self->dirtyConnectedDraws();
    // tCache draw: cached ranges and the state of the current frame
    MPlugArray cacheSrc;
    MPlug(self->thisMObject(), aInCache).connectedTo(cacheSrc, true, false);
    if (cacheSrc.length() > 0 && cacheSrc[0].node().hasFn(MFn::kDagNode))
        MHWRender::MRenderer::setGeometryDrawDirty(cacheSrc[0].node(), true);
}

void SofaSolverShapeNode::draw(M3dView&, const MDagPath&,
                             M3dView::DisplayStyle, M3dView::DisplayStatus)
{
    // Viewport 2.0 only: SofaSolverShapeOverride (solver axes + P marker)
}

MStatus SofaSolverShapeNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // When an input changes, mark aOutDraw dirty to force its recompute
    if (plug == aInSolverParams || plug == aInSolverMatrix || plug == aInGeo || plug == aInAttachment || plug == aInSets
        || plug == aInOverrides || plug == aInProbes)
    {
        MObject thisNode = thisMObject();
        MFnDependencyNode fn(thisNode);
        MPlug drawPlug = fn.findPlug("oDrw", false);
        if (!drawPlug.isNull())
            plugArray.append(drawPlug);
    }
    return MPxLocatorNode::setDependentsDirty(plug, plugArray);
}

OzCacheHandle SofaSolverShapeNode::connectedCache() const
{
    MPlugArray src;
    MPlug(thisMObject(), aInCache).connectedTo(src, true, false);
    if (src.length() == 0) return nullptr;
    TCacheNode* node = dynamic_cast<TCacheNode*>(MFnDependencyNode(src[0].node()).userNode());
    return node ? node->cacheHandle() : nullptr;
}


bool SofaSolverShapeNode::liveElement(const MObject& arrayAttr, unsigned int logicalIndex) const
{
    return MPlug(thisMObject(), arrayAttr).elementByLogicalIndex(logicalIndex).isDestination();
}

void SofaSolverShapeNode::collectPayloads(MDataBlock& data, std::vector<const GeoPayload*>& out)
{
    MArrayDataHandle inH = data.inputArrayValue(aInGeo);
    unsigned int n = inH.elementCount();
    out.reserve(n);
    for (unsigned int i = 0; i < n; ++i)
    {
        inH.jumpToArrayElement(i);
        if (!liveElement(aInGeo, inH.elementIndex())) continue;
        MObject obj = inH.inputValue().data();
        if (obj.isNull() || obj.apiType() != MFn::kPluginData) continue;
        MFnPluginData fnData(obj);
        GeoData* gd = static_cast<GeoData*>(fnData.data());
        if (gd) out.push_back(&gd->payload);
    }
}

void SofaSolverShapeNode::collectAttachments(MDataBlock& data, std::vector<const GeoPayload*>& out, int& elementCount)
{
    // Same guards as the payloads: a live element carrying a GeoData; no kind filter (the scene signature mixes every
    // element, the build keeps the attachments)
    MArrayDataHandle attH = data.inputArrayValue(aInAttachment);
    elementCount = (int)attH.elementCount();
    for (unsigned int i = 0; i < attH.elementCount(); ++i)
    {
        attH.jumpToArrayElement(i);
        if (!liveElement(aInAttachment, attH.elementIndex())) continue;
        MObject obj = attH.inputValue().data();
        if (obj.isNull() || obj.apiType() != MFn::kPluginData) continue;
        MFnPluginData fnData(obj);
        GeoData* gd = static_cast<GeoData*>(fnData.data());
        if (!gd) continue;
        out.push_back(&gd->payload);
    }
}

void SofaSolverShapeNode::collectSetRecords(MDataBlock& data, std::vector<const SetRecord*>& out)
{
    // Pointers into the datablock (valid for this compute): one SetData per connected tSet, in iSets order
    MArrayDataHandle inH = data.inputArrayValue(aInSets);
    const unsigned int n = inH.elementCount();
    out.reserve(n);
    for (unsigned int i = 0; i < n; ++i)
    {
        inH.jumpToArrayElement(i);
        if (!liveElement(aInSets, inH.elementIndex())) continue;
        MObject obj = inH.inputValue().data();
        if (obj.isNull() || obj.apiType() != MFn::kPluginData) continue;
        MFnPluginData fnData(obj);
        if (fnData.typeId() != SetData::kTypeId) continue;
        const SetData* sd = static_cast<const SetData*>(fnData.data());
        if (sd) out.push_back(&sd->record);
    }
}

void SofaSolverShapeNode::collectDrivers(MDataBlock& data, const MObject& attr, std::vector<oz_driver::Driver>& out)
{
    // One DriverData per connected driver node, in plug order. Copied (small: a name, a weight and a few entries).
    MArrayDataHandle inH = data.inputArrayValue(attr);
    const unsigned int n = inH.elementCount();
    out.reserve(n);
    for (unsigned int i = 0; i < n; ++i)
    {
        inH.jumpToArrayElement(i);
        if (!liveElement(attr, inH.elementIndex())) continue;
        MObject obj = inH.inputValue().data();
        if (obj.isNull() || obj.apiType() != MFn::kPluginData) continue;
        MFnPluginData fnData(obj);
        if (fnData.typeId() != DriverData::kTypeId) continue;
        const DriverData* dd = static_cast<const DriverData*>(fnData.data());
        if (dd) out.push_back(oz_set_apply::driverOf(*dd));
    }
}

void SofaSolverShapeNode::collectLinks(MDataBlock& data, std::vector<LinkPayload>& out)
{
    // One LinkData per connected tSolverLink, in plug order. Copied (settings and a few strings).
    MArrayDataHandle inH = data.inputArrayValue(aInLinks);
    const unsigned int n = inH.elementCount();
    out.reserve(n);
    for (unsigned int i = 0; i < n; ++i)
    {
        inH.jumpToArrayElement(i);
        if (!liveElement(aInLinks, inH.elementIndex())) continue;
        MObject obj = inH.inputValue().data();
        if (obj.isNull() || obj.apiType() != MFn::kPluginData) continue;
        MFnPluginData fnData(obj);
        if (fnData.typeId() != LinkData::kTypeId) continue;
        const LinkData* ld = static_cast<const LinkData*>(fnData.data());
        if (ld) out.push_back(ld->record);
    }
}

MStatus SofaSolverShapeNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MFnEnumAttribute    fnEnum;
    MStatus             status;

    // iSolverParams — shortName aligned with the reference solver (isp)
    aInSolverParams = fnTyped.create("iSolverParams", "isp", MFnData::kPlugin,
                                     MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInSolverParams));

    // iSolverMatrix: worldMatrix of the tSolverTransform (connected by FemBuilder); the scene is simulated in this frame
    {
        MFnMatrixAttribute fnMat;
        aInSolverMatrix = fnMat.create("iSolverMatrix", "ism", MFnMatrixAttribute::kDouble, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnMat.setStorable(false); fnMat.setWritable(true); fnMat.setReadable(false); fnMat.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInSolverMatrix));
    }

    // --- Solver parameters: direct attributes of the shape (all visible in the channelBox) ---

    aSubsteps = fnNum.create("substeps", "sub", MFnNumericData::kInt, 1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(1); fnNum.setMax(100);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSubsteps));

    aFramesPerSecond = fnNum.create("framesPerSecond", "fPs", MFnNumericData::kFloat, 24.0f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(1.0f); fnNum.setMax(240.0f);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aFramesPerSecond));

    aCollisionDetection = fnNum.create("collisionDetection", "cde", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisionDetection));

    aCollisionSubdivision = fnNum.create("collisionSubdivision", "cSd", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(false); fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisionSubdivision));

    aCollisionPointSpacing = fnNum.create("collisionPointSpacing", "cPs", MFnNumericData::kFloat, 0.1f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0001f); fnNum.setSoftMax(0.1f);   // 0.001 sent from Python was refused (float rounding)
    fnNum.setKeyable(false); fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisionPointSpacing));

    // Reference solver maxContactLength: contacts deeper than this are ignored, in METRES (solver space, measured on the reference solver); live
    aMaxContactLength = fnNum.create("maxContactLength", "mcl", MFnNumericData::kFloat, 0.0f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0f);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaxContactLength));

    // Runup input iRunup <- tSolverRunup.oRunup (children in the order and types of oRunup): the weight of each kind
    // of value; unconnected, the defaults are the neutral runup (every weight 1).
    // Never part of the scene signature.
    {
        auto inChild = [&](MObject& attr, const char* longName, const char* shortName, MFnNumericData::Type type,
                           double def) -> MStatus
        {
            MStatus st;
            attr = fnNum.create(longName, shortName, type, def, &st);
            CHECK_MSTATUS_AND_RETURN_IT(st);
            fnNum.setKeyable(false); fnNum.setStorable(true);
            return st;
        };
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aInertialDampingWeight,        "iInertialDampingWeight",        "iidw", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aSolverGravityWeight,          "iSolverGravityWeight",          "isgw", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aRestShapeEnvelopeWeight,      "iRestShapeEnvelopeWeight",      "irsw", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aRestScaleEnvelopeWeight,      "iRestScaleEnvelopeWeight",      "ircw", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aPressureEnvelopeWeight,       "iPressureEnvelopeWeight",       "ipew", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aSurfaceTensionEnvelopeWeight, "iSurfaceTensionEnvelopeWeight", "istw", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aFiberExcitationWeight,        "iFiberExcitationWeight",        "ifew", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aIntegratorHistoryWeight,      "iIntegratorHistoryWeight",      "iihw", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aInertialDampingRemapMin,      "iInertialDampingRemapMin",      "iidn", MFnNumericData::kDouble, 0.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aInertialDampingRemapMax,      "iInertialDampingRemapMax",      "iidx", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aRunupInertialLaw,             "iRunupInertialLaw",             "iril", MFnNumericData::kShort,  0.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aSolverTeleport,               "iSolverTeleport",               "istp", MFnNumericData::kBoolean, 0.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aEnableDampingProbes,          "iEnableDampingProbes",          "iedp", MFnNumericData::kBoolean, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aGlueEnvelopeWeight,           "iGlueEnvelopeWeight",           "igew", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aNumericalDampingWeight,       "iNumericalDampingWeight",       "indw", MFnNumericData::kDouble, 1.0));
        CHECK_MSTATUS_AND_RETURN_IT(inChild(aFieldEnvelopeWeight,          "iFieldEnvelopeWeight",          "iflw", MFnNumericData::kDouble, 1.0));

        MFnCompoundAttribute fnComp;
        aInRunup = fnComp.create("iRunup", "iRu", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnComp.addChild(aInertialDampingWeight);
        fnComp.addChild(aSolverGravityWeight);
        fnComp.addChild(aRestShapeEnvelopeWeight);
        fnComp.addChild(aRestScaleEnvelopeWeight);
        fnComp.addChild(aPressureEnvelopeWeight);
        fnComp.addChild(aSurfaceTensionEnvelopeWeight);
        fnComp.addChild(aFiberExcitationWeight);
        fnComp.addChild(aIntegratorHistoryWeight);
        fnComp.addChild(aInertialDampingRemapMin);
        fnComp.addChild(aInertialDampingRemapMax);
        fnComp.addChild(aRunupInertialLaw);
        fnComp.addChild(aSolverTeleport);
        fnComp.addChild(aEnableDampingProbes);
        fnComp.addChild(aGlueEnvelopeWeight);
        fnComp.addChild(aNumericalDampingWeight);
        fnComp.addChild(aFieldEnvelopeWeight);
        fnComp.setKeyable(false); fnComp.setStorable(true); fnComp.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInRunup));
    }

    // iCache <- tCache.oCache: 0 = no cache, otherwise the revision of the cache (re-evaluates after femCache)
    aInCache = fnNum.create("iCache", "iCch", MFnNumericData::kInt, 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(false); fnNum.setStorable(false); fnNum.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInCache));

    aIntegrator = fnEnum.create("integrator", "inT", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("BackwardEuler", 0);
    fnEnum.addField("BDF2",          1);
    fnEnum.addField("TR-BDF2",       2);
    fnEnum.addField("QuasiStatic",   3);
    fnEnum.setKeyable(true); fnEnum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aIntegrator));

    aSolverKind = fnEnum.create("solver", "solver", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("Direct",    0);
    fnEnum.addField("Iterative", 1);
    fnEnum.addField("GPU-Iterative", 2);
    fnEnum.setKeyable(true); fnEnum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSolverKind));

    // logSteps: one line per substep in the Script Editor (time, Newton / linear iterations, main phases) and one per frame.
    // Display only: it affects no output and the measures do not change the results.
    aLogSteps = fnNum.create("logSteps", "lgs", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(false); fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aLogSteps));

    // solverToleranceFactor: multiplies the Newton update tolerance (live)
    aSolverToleranceFactor = fnNum.create("solverToleranceFactor", "stf", MFnNumericData::kFloat, 1.0f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.01f); fnNum.setSoftMax(10.0f);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSolverToleranceFactor));

    // numericalDamping: free-body predictor of the Newton (live, keyable). 0.1 = the default prediction, 1 = every body starts
    // the Newton at x_n (the most damped); the solver clamps it to >= 0.02 (docs/theory/time_integration.rst)
    aNumericalDamping = fnNum.create("numericalDamping", "ndp", MFnNumericData::kDouble, 0.1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aNumericalDamping));

    // inertialDampSubstep: the bones move in the substeps along a cubic Hermite whose frame-boundary velocities (history-only
    // BDF2) are clamped per vertex to this factor times the frame's chord; the inertial damping carrier then sees no kink at
    // the frame starts (live, keyable; docs/theory/time_integration.rst, "Sub-steps"). Without substeps it changes nothing.
    aInertialDampSubstep = fnNum.create("inertialDampSubstep", "idsb", MFnNumericData::kDouble, 3.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(1.0); fnNum.setSoftMax(5.0);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInertialDampSubstep));

    // 10 = reference default: sudden loads (restScale, pressure) need it on soft bodies
    aMaxNewtonIterations = fnNum.create("maxNewtonIterations", "newt", MFnNumericData::kInt, 10, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(1); fnNum.setMax(50);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaxNewtonIterations));

    aStiffnessDamping = fnNum.create("stiffnessDamping", "sdp", MFnNumericData::kFloat, 0.001f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0f); fnNum.setSoftMax(1.0f);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStiffnessDamping));

    aMassDamping = fnNum.create("massDamping", "mdp", MFnNumericData::kFloat, 0.0f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0f); fnNum.setSoftMax(1.0f);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMassDamping));

    // gravity — float3 compound
    MObject gx = fnNum.create("gravityX", "grx", MFnNumericData::kFloat, 0.f,    &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    MObject gy = fnNum.create("gravityY", "gry", MFnNumericData::kFloat, -9.81f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    MObject gz = fnNum.create("gravityZ", "grz", MFnNumericData::kFloat, 0.f,    &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    aGravity = fnNum.create("gravity", "grav", gx, gy, gz, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGravity));

    // iGeo[] — shortName aligned with the reference solver (iGo)
    aInGeo = fnTyped.create("iGeo", "iGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setArray(true);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    fnTyped.setDisconnectBehavior(MFnAttribute::kDelete);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInGeo));

    // iAttachment[] — attachments from tAttachment.oAttachment
    aInAttachment = fnTyped.create("iAttachment", "iC", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setArray(true);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    fnTyped.setDisconnectBehavior(MFnAttribute::kDelete);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInAttachment));

    // iSets[] — collision sets from tSet.oSet (SetData). Live data: not part of the scene signature (OzSim).
    // Short name "iSt": free on the shape (checked against the names of every attribute of the node).
    aInSets = fnTyped.create("iSets", "iSt", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setArray(true);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    fnTyped.setDisconnectBehavior(MFnAttribute::kDelete);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInSets));

    // iOverrides[] / iProbes[] — drivers cited by name by the overrideRule / dampingRule of the sets (DriverData). The
    // connection makes the animated weights re-evaluate the solver; the sets address the drivers by name. Live data: not
    // part of the scene signature (OzSim). Short names "iOv" / "iPb" are free on the shape.
    aInOverrides = fnTyped.create("iOverrides", "iOv", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setArray(true);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    fnTyped.setDisconnectBehavior(MFnAttribute::kDelete);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInOverrides));

    aInProbes = fnTyped.create("iProbes", "iPb", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setArray(true);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    fnTyped.setDisconnectBehavior(MFnAttribute::kDelete);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInProbes));

    // iLinks[] — settings of the contacts with another solver, from tSolverLink.oLink (LinkData). One element per link, on
    // both linked solvers. Live data: not part of the scene signature (OzSim). Short name "iLk" is free on the shape.
    aInLinks = fnTyped.create("iLinks", "iLk", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setArray(true);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    fnTyped.setDisconnectBehavior(MFnAttribute::kDelete);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInLinks));

    // oSolved — shortName aligned with the reference solver (oSd)
    aOutSolved = fnTyped.create("oSolved", "oSd", MFnData::kPlugin,
                                MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutSolved));

    // oDraw: semantic alias of oSolved for the visualization nodes (tSolverDraw).
    // Same content as oSolved, separate connection so the simulation flow (tEmbedder)
    // and the visualization flow (tSolverDraw) are not mixed.
    aOutDraw = fnTyped.create("oDraw", "oDrw", MFnData::kPlugin,
                              MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutDraw));

    MObject solverInputs[] = {
        aInSolverParams, aInSolverMatrix, aSubsteps, aFramesPerSecond, aCollisionDetection,
        aIntegrator, aSolverKind, aGravity,
        aMaxNewtonIterations, aSolverToleranceFactor, aStiffnessDamping, aMassDamping,
        aCollisionSubdivision, aCollisionPointSpacing, aMaxContactLength,
        aInRunup, aInertialDampingWeight, aSolverGravityWeight, aRestShapeEnvelopeWeight, aRestScaleEnvelopeWeight,
        aPressureEnvelopeWeight, aSurfaceTensionEnvelopeWeight, aFiberExcitationWeight, aIntegratorHistoryWeight, aRunupInertialLaw, aSolverTeleport, aEnableDampingProbes, aGlueEnvelopeWeight,
        aNumericalDampingWeight, aFieldEnvelopeWeight, aNumericalDamping, aInertialDampSubstep,
        aInertialDampingRemapMin, aInertialDampingRemapMax, aInCache,
        aInGeo, aInAttachment, aInSets, aInOverrides, aInProbes, aInLinks
    };
    for (auto& a : solverInputs)
    {
        attributeAffects(a, aOutSolved);
        attributeAffects(a, aOutDraw);
    }

    return MS::kSuccess;
}
