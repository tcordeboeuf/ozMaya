#include "TCacheNode.h"
#include "OzStrokeText.h"
#include "dll_loader/OzSimLoader.h"

#include <maya/MFnNumericAttribute.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MFnStringData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MPlug.h>
#include <maya/MPoint.h>
#include <maya/MVector.h>
#include <maya/MDagPath.h>
#include <maya/MGlobal.h>
#include <maya/MAnimControl.h>
#include <maya/MTime.h>
#include <maya/MUIDrawManager.h>
#include <maya/MFrameContext.h>
#include <maya/MHWGeometryUtilities.h>

#include <cmath>
#include <cstdio>

MTypeId TCacheNode::typeId               = MTypeId(0x00127717);
MString TCacheNode::typeName             = "tCache";
MString TCacheNode::drawDbClassification = "drawdb/geometry/tCache";

MObject TCacheNode::aCache;
MObject TCacheNode::aCacheFile;
MObject TCacheNode::aStoreSolverState;
MObject TCacheNode::aStoreDraw;
MObject TCacheNode::aRevision;
MObject TCacheNode::aColor;
MObject TCacheNode::aOutCache;

void* TCacheNode::creator() { return new TCacheNode(); }

TCacheNode::~TCacheNode()
{
    // after uninitializePlugin, oz_sim_shutdown already freed the handle and the loader pointers are null
    if (m_cache && oz_sim_loader::is_loaded() && oz_sim_loader::cache_destroy)
        oz_sim_loader::cache_destroy(m_cache);
    m_cache = nullptr;
}

OzCacheHandle TCacheNode::cacheHandle()
{
    // never hand out a handle of an unloaded DLL (oz_sim_shutdown freed it)
    if (!oz_sim_loader::is_loaded()) return nullptr;
    if (!m_cache && oz_sim_loader::cache_create) m_cache = oz_sim_loader::cache_create();
    return m_cache;
}

MStatus TCacheNode::initialize()
{
    MFnNumericAttribute nAttr;
    MFnTypedAttribute   tAttr;

    aCache = nAttr.create("cache", "cen", MFnNumericData::kBoolean, 1);
    nAttr.setKeyable(false); nAttr.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCache));

    aCacheFile = tAttr.create("cacheFile", "cfl", MFnData::kString, MFnStringData().create(""));
    tAttr.setUsedAsFilename(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCacheFile));

    aStoreSolverState = nAttr.create("storeSolverState", "sss", MFnNumericData::kBoolean, 1);
    nAttr.setKeyable(false); nAttr.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStoreSolverState));

    aStoreDraw = nAttr.create("storeDraw", "sdr", MFnNumericData::kBoolean, 1);
    nAttr.setKeyable(false); nAttr.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStoreDraw));

    aRevision = nAttr.create("revision", "rev", MFnNumericData::kInt, 0);
    nAttr.setHidden(true); nAttr.setStorable(false); nAttr.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRevision));

    aColor = nAttr.createColor("color", "col");
    nAttr.setDefault(0.3f, 0.8f, 1.f);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aColor));

    aOutCache = nAttr.create("oCache", "oCch", MFnNumericData::kInt, 0);
    nAttr.setStorable(false); nAttr.setWritable(false); nAttr.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutCache));

    attributeAffects(aCache, aOutCache);
    attributeAffects(aCacheFile, aOutCache);
    attributeAffects(aRevision, aOutCache);
    attributeAffects(aStoreSolverState, aOutCache);
    attributeAffects(aStoreDraw, aOutCache);
    return MS::kSuccess;
}

MStatus TCacheNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutCache) return MS::kUnknownParameter;

    // cacheFile: reloaded once (scene open). A failure only warns, the cache stays empty and the solver simulates.
    if (!m_fileHandled)
    {
        m_fileHandled = true;
        const std::string path = data.inputValue(aCacheFile).asString().asUTF8();   // UTF-8 for the DLL
        if (!path.empty())
        {
            OzCacheHandle c = cacheHandle();
            OzCacheInfo info = {};
            info.struct_size = (int)sizeof(OzCacheInfo);
            if (!c)
                MGlobal::displayWarning("[tCache] cacheFile not loaded: OzSim.dll is not loaded");
            else if (oz_sim_loader::cache_get_info(c, &info) == OZ_SIM_OK && info.frame_count == 0)
            {
                const char* err = nullptr;
                if (oz_sim_loader::cache_load(c, path.c_str(), &err) == OZ_SIM_OK)
                {
                    const char* ranges = nullptr;
                    if (oz_sim_loader::cache_ranges(c, &ranges) != OZ_SIM_OK || !ranges) ranges = "";
                    MString pathText;
                    pathText.setUTF8(path.c_str());
                    MGlobal::displayInfo(MString("[tCache] ") + MFnDependencyNode(thisMObject()).name() + ": loaded " + pathText
                                         + " (frames " + ranges + ")");
                }
                else
                    {
                    MString msg;
                    msg.setUTF8(err ? err : "oz_cache_load failed");
                    MGlobal::displayWarning(MString("[tCache] cacheFile not loaded: ") + msg);
                }
            }
        }
    }

    const bool on = data.inputValue(aCache).asBool();
    const int store = (data.inputValue(aStoreSolverState).asBool() ? 1 : 0) | (data.inputValue(aStoreDraw).asBool() ? 2 : 0);
    data.outputValue(aOutCache).setInt(on ? ((data.inputValue(aRevision).asInt() + 1) << 2) | store : 0);
    data.setClean(plug);
    return MS::kSuccess;
}

void TCacheNode::touch(const MObject& cacheNode)
{
    MPlug p(cacheNode, aRevision);
    p.setInt(p.asInt() + 1);
}

// -----------------------------------------------------------------------
// Draw override: a floppy disk on the ground beside the end of the Z axis of the solver (grey when the cache is
// disabled, OzStrokeText.h). The cached ranges are shown by the Maya HUD
// (python/oz_maya/ui/fem_hud.py)
// -----------------------------------------------------------------------

MHWRender::MPxDrawOverride* TCacheOverride::creator(const MObject& obj) { return new TCacheOverride(obj); }

TCacheOverride::TCacheOverride(const MObject& obj) : MPxDrawOverride(obj, nullptr, true) {}

MHWRender::DrawAPI TCacheOverride::supportedDrawAPIs() const
{
    return MHWRender::kOpenGL | MHWRender::kDirectX11 | MHWRender::kOpenGLCoreProfile;
}

MUserData* TCacheOverride::prepareForDraw(const MDagPath& objPath, const MDagPath&,
                                          const MHWRender::MFrameContext&, MUserData* oldData)
{
    TCacheDrawData* dd = oldData ? static_cast<TCacheDrawData*>(oldData) : new TCacheDrawData();
    MFnDependencyNode fn(objPath.node());

    const bool enabled = fn.findPlug(TCacheNode::aCache, false).asBool();

    MPlug pCol = fn.findPlug(TCacheNode::aColor, false);
    dd->color = MColor(pCol.child(0).asFloat(), pCol.child(1).asFloat(), pCol.child(2).asFloat(), 1.f);
    if (!enabled) dd->color = MColor(0.45f, 0.45f, 0.45f, 1.f);
    const MHWRender::DisplayStatus status = MHWRender::MGeometryUtilities::displayStatus(objPath);
    if (status == MHWRender::kActive || status == MHWRender::kLead || status == MHWRender::kHilite)
        dd->color = MHWRender::MGeometryUtilities::wireframeColor(objPath);
    dd->handle = objPath.inclusiveMatrix();
    return dd;
}

void TCacheOverride::addUIDrawables(const MDagPath&, MHWRender::MUIDrawManager& dm,
                                    const MHWRender::MFrameContext&, const MUserData* data)
{
    const TCacheDrawData* dd = static_cast<const TCacheDrawData*>(data);
    if (!dd) return;
    // Floppy disk on the ground beside the end of the Z axis of the solver (its units: follows the scale), selectable
    MPointArray lines;
    oz_stroke_text::appendCacheMarker(lines, dd->handle);
    dm.beginDrawable(MHWRender::MUIDrawManager::kSelectable);
    dm.setColor(dd->color);
    dm.setLineWidth(2.f);
    dm.mesh(MHWRender::MUIDrawManager::kLines, lines);
    dm.setLineWidth(1.f);
    dm.endDrawable();
}
