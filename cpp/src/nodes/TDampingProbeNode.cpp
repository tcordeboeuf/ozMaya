#include "TDampingProbeNode.h"
#include "DriverData.h"
#include "OzBoneAnchor.h"
#include "SolverFrame.h"
#include "dll_loader/OzSimLoader.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnUnitAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnMatrixAttribute.h>
#include <maya/MFnMatrixData.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MFnStringData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnMesh.h>
#include <maya/MRampAttribute.h>
#include <maya/MFloatArray.h>
#include <maya/MDataHandle.h>
#include <maya/MDGContext.h>
#include <maya/MDGContextGuard.h>
#include <maya/MTime.h>
#include <maya/MVector.h>
#include <maya/MDagPath.h>
#include <maya/MUIDrawManager.h>
#include <maya/MFrameContext.h>
#include <maya/MHWGeometryUtilities.h>
#include <maya/MGlobal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

MTypeId TDampingProbeNode::typeId               = MTypeId(0x00127721);
MString TDampingProbeNode::typeName             = "tDampingProbe";
MString TDampingProbeNode::drawDbClassification = "drawdb/geometry/tDampingProbe";

MObject TDampingProbeNode::aBoneMesh;
MObject TDampingProbeNode::aBindTriangle;
MObject TDampingProbeNode::aBindTriVerts;
MObject TDampingProbeNode::aBindBary;
MObject TDampingProbeNode::aBindOffset;
MObject TDampingProbeNode::aTime;
MObject TDampingProbeNode::aStartFrame;
MObject TDampingProbeNode::aSolverMatrix;
MObject TDampingProbeNode::aWorldScale;
MObject TDampingProbeNode::aMode;
MObject TDampingProbeNode::aThresholdMin;
MObject TDampingProbeNode::aThresholdMax;
MObject TDampingProbeNode::aResponse;
MObject TDampingProbeNode::aAttack;
MObject TDampingProbeNode::aRelease;
MObject TDampingProbeNode::aInertialDampingMax;
MObject TDampingProbeNode::aAttachmentDampingMax;
MObject TDampingProbeNode::aTrailLength;
MObject TDampingProbeNode::aSize;
MObject TDampingProbeNode::aColor;
MObject TDampingProbeNode::aActiveColor;
MObject TDampingProbeNode::aShowText;
MObject TDampingProbeNode::aOutProbe;
MObject TDampingProbeNode::aOutInfo;
MObject TDampingProbeNode::aOutTrail;
MObject TDampingProbeNode::aOutAnchorMatrix;
MObject TDampingProbeNode::aOutWeight;
MObject TDampingProbeNode::aOutMeasure;

void* TDampingProbeNode::creator() { return new TDampingProbeNode(); }

TDampingProbeNode::~TDampingProbeNode()
{
    if (m_tool && oz_sim_loader::is_loaded()) oz_sim_loader::tool_destroy(m_tool);
}

// Default response: a straight line (0, 0) -> (1, 1). An empty ramp is read as the identity anyway.
// Also during a file read: Maya does not write an element whose values are all default, so the (0, 0, linear) entry is
// never saved; without it a reloaded ramp is the single point (1, 1), i.e. 1 everywhere. The saved entries come after
// and overwrite these ones.
void TDampingProbeNode::postConstructor()
{
    oz_locator_channels::hideLocalTransform(thisMObject());
    MStatus st;
    MRampAttribute ramp(MPlug(thisMObject(), aResponse), &st);
    if (st != MS::kSuccess || ramp.getNumEntries() > 0) return;
    MFloatArray pos, val;
    MIntArray   interps;
    pos.append(0.f); val.append(0.f); interps.append(MRampAttribute::kLinear);
    pos.append(1.f); val.append(1.f); interps.append(MRampAttribute::kLinear);
    ramp.addEntries(pos, val, interps);
}

MBoundingBox TDampingProbeNode::boundingBox() const
{
    const double s = MPlug(thisMObject(), aSize).asDouble();
    return MBoundingBox(MPoint(-s, -s, -s), MPoint(s, s, s));
}

// ---------------------------------------------------------------------------------------------------------------------
// Cache, dirty
// ---------------------------------------------------------------------------------------------------------------------

void TDampingProbeNode::flushCache()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    m_cache.clear();
    m_legacySurface.valid = false;
}

static bool isPlug(const MPlug& plug, const MObject& attr)
{
    if (plug.attribute() == attr) return true;
    return plug.isChild() && plug.parent().attribute() == attr;
}

MStatus TDampingProbeNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // The history depends on the bind, the start frame and the unit only (the bone mesh and the solver matrix are dirtied
    // on every frame: they cannot be used, the current frame is compared with the cache instead)
    if (isPlug(plug, aStartFrame) || isPlug(plug, aBindTriangle) || isPlug(plug, aBindTriVerts) || isPlug(plug, aBindBary) || isPlug(plug, aBindOffset)
        || isPlug(plug, aWorldScale))
        flushCache();
    return MPxLocatorNode::setDependentsDirty(plug, plugArray);
}

MStatus TDampingProbeNode::connectionMade(const MPlug& plug, const MPlug& otherPlug, bool asSrc)
{
    if (plug.attribute() == aBoneMesh || plug.attribute() == aSolverMatrix)
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        m_cache.clear();
        m_legacySurface.valid = false;
    }
    return MPxLocatorNode::connectionMade(plug, otherPlug, asSrc);
}

MStatus TDampingProbeNode::connectionBroken(const MPlug& plug, const MPlug& otherPlug, bool asSrc)
{
    if (plug.attribute() == aBoneMesh || plug.attribute() == aSolverMatrix)
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        m_cache.clear();
        m_legacySurface.valid = false;
    }
    return MPxLocatorNode::connectionBroken(plug, otherPlug, asSrc);
}

// ---------------------------------------------------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------------------------------------------------

TDampingProbeNode::Cfg TDampingProbeNode::readCfg(MDataBlock& data)
{
    Cfg c;
    c.mode        = data.inputValue(aMode).asShort();
    c.tMin        = data.inputValue(aThresholdMin).asDouble();
    c.tMax        = data.inputValue(aThresholdMax).asDouble();
    c.attack      = std::max(0, data.inputValue(aAttack).asInt());
    c.release     = std::max(0, data.inputValue(aRelease).asInt());
    c.idMax       = data.inputValue(aInertialDampingMax).asDouble();
    c.adMax       = data.inputValue(aAttachmentDampingMax).asDouble();
    c.trailLength = std::max(0, data.inputValue(aTrailLength).asInt());
    c.start       = data.inputValue(aStartFrame).asInt();
    c.time        = data.inputValue(aTime).asTime().as(MTime::uiUnit());
    c.fps         = MTime(1.0, MTime::kSeconds).as(MTime::uiUnit());
    c.worldScale  = data.inputValue(aWorldScale).asFloat();
    c.tri         = data.inputValue(aBindTriangle).asInt();
    {
        const int3& v = data.inputValue(aBindTriVerts).asInt3();
        for (int i = 0; i < 3; ++i) c.verts[i] = v[i];
    }
    const double3& b = data.inputValue(aBindBary).asDouble3();
    const double3& o = data.inputValue(aBindOffset).asDouble3();
    for (int i = 0; i < 3; ++i) { c.bary[i] = b[i]; c.off[i] = o[i]; }
    return c;
}

TDampingProbeNode::Cfg TDampingProbeNode::readCfgPlugs()
{
    Cfg c;
    const MObject n = thisMObject();
    c.mode        = MPlug(n, aMode).asShort();
    c.tMin        = MPlug(n, aThresholdMin).asDouble();
    c.tMax        = MPlug(n, aThresholdMax).asDouble();
    c.attack      = std::max(0, MPlug(n, aAttack).asInt());
    c.release     = std::max(0, MPlug(n, aRelease).asInt());
    c.idMax       = MPlug(n, aInertialDampingMax).asDouble();
    c.adMax       = MPlug(n, aAttachmentDampingMax).asDouble();
    c.trailLength = std::max(0, MPlug(n, aTrailLength).asInt());
    c.start       = MPlug(n, aStartFrame).asInt();
    c.time        = MPlug(n, aTime).asMTime().as(MTime::uiUnit());
    c.fps         = MTime(1.0, MTime::kSeconds).as(MTime::uiUnit());
    c.worldScale  = MPlug(n, aWorldScale).asFloat();
    c.tri         = MPlug(n, aBindTriangle).asInt();
    {
        MPlug pv(n, aBindTriVerts);
        for (unsigned int i = 0; i < 3; ++i) c.verts[i] = pv.child(i).asInt();
    }
    MPlug pb(n, aBindBary), po(n, aBindOffset);
    for (unsigned int i = 0; i < 3; ++i) { c.bary[i] = pb.child(i).asDouble(); c.off[i] = po.child(i).asDouble(); }
    return c;
}

// ---------------------------------------------------------------------------------------------------------------------
// Point on the bone
// ---------------------------------------------------------------------------------------------------------------------

// Vertices of the legacy bind (an index into the triangulation, from before the vertex ids were stored): the index read in the
// neutral triangulation of the bone at startFrame. The triangulation is kept while the polygons and the float positions of the bone at
// startFrame are bit-identical (m_legacySurface), so an edit of the bone at that frame is seen.
bool TDampingProbeNode::legacyVertices(const Cfg& cfg, int verts[3])
{
    if (cfg.tri < 0) return false;
    const MDGContext ctxStart(MTime((double)cfg.start, MTime::uiUnit()));
    const MDGContextGuard guardStart(ctxStart);
    const MObject startObj = MPlug(thisMObject(), aBoneMesh).asMObject();
    MPointArray startPts;
    if (startObj.isNull() || !oz_bone_anchor::readWorldPoints(startObj, startPts)) return false;
    std::vector<double> flat;
    oz_bone_anchor::flattenPoints(startPts, flat);
    std::vector<int32_t> tris;
    if (!oz_bone_anchor::boneTriangles(MFnMesh(startObj), flat, &m_legacySurface, tris) || cfg.tri >= (int)(tris.size() / 3))
        return false;
    for (int i = 0; i < 3; ++i) verts[i] = tris[3 * (size_t)cfg.tri + i];
    return true;
}

// The bound point on the bone mesh (data of a worldMesh) and its coordinates in the solver frame, in solver meters:
// m = (p_world * Winv') * ws with W' the rigid part of the solver matrix and ws = 1 / (scale * worldScale) (SolverFrame).
// The bind is the three stored vertices: no triangulation of the bone is read (a legacy index is resolved once, see legacyVertices).
bool TDampingProbeNode::pointOnBone(const MObject& meshObj, const MMatrix& solverMatrix, const Cfg& cfg, Sample& out)
{
    out.valid = false;
    if (meshObj.isNull()) return false;
    MPointArray pts;
    if (!oz_bone_anchor::readWorldPoints(meshObj, pts) || pts.length() == 0) return false;
    const int nV = (int)pts.length();
    int verts[3] = {cfg.verts[0], cfg.verts[1], cfg.verts[2]};
    if (verts[0] < 0 || verts[1] < 0 || verts[2] < 0)
    {
        if (!legacyVertices(cfg, verts)) return false;
    }
    OzAnchor a;
    for (int i = 0; i < 3; ++i)
    {
        a.tri[i]    = verts[i];
        a.bary[i]   = cfg.bary[i];
        a.offset[i] = cfg.off[i];
    }
    a.reserved = 0;
    if (a.tri[0] >= nV || a.tri[1] >= nV || a.tri[2] >= nV) return false;

    // offset in the frame of the triangle (e1, e2, n), cm
    std::vector<double> flat;
    oz_bone_anchor::flattenPoints(pts, flat);
    MMatrix frame;
    MPoint  p;
    if (!oz_bone_anchor::probePoint(flat, a, frame, p)) return false;
    out.frame = frame;
    out.world = MPoint(p.x, p.y, p.z);

    const SolverFrame sf = SolverFrame::from(solverMatrix);
    const MPoint q = sf.identity ? out.world : out.world * sf.winvMatrix();
    const double ws = (double)solverUnitFactor(sf.scale, cfg.worldScale);
    out.s[0] = q.x * ws; out.s[1] = q.y * ws; out.s[2] = q.z * ws;
    out.valid = true;
    return true;
}

bool TDampingProbeNode::evalAtFrame(int frame, const Cfg& cfg, Sample& out)
{
    // Bone mesh and solver matrix at that frame. The context variables are named: a temporary would parse as a function
    // declaration (MDGContextGuard guard(MDGContext(t))).
    const MDGContext ctxAt(MTime((double)frame, MTime::uiUnit()));
    const MDGContextGuard guardAt(ctxAt);
    const MObject meshObj = MPlug(thisMObject(), aBoneMesh).asMObject();
    const MObject matObj  = MPlug(thisMObject(), aSolverMatrix).asMObject();
    MMatrix W = MMatrix::identity;
    if (!matObj.isNull())
    {
        MFnMatrixData fnMat(matObj);
        W = fnMat.matrix();
    }
    return pointOnBone(meshObj, W, cfg, out);
}

bool TDampingProbeNode::sameSample(const Sample& a, const Sample& b)
{
    if (a.valid != b.valid) return false;
    if (!a.valid) return true;
    const double tol = 1e-7;
    return std::fabs(a.world.x - b.world.x) <= tol && std::fabs(a.world.y - b.world.y) <= tol && std::fabs(a.world.z - b.world.z) <= tol
        && std::fabs(a.s[0] - b.s[0]) <= tol && std::fabs(a.s[1] - b.s[1]) <= tol && std::fabs(a.s[2] - b.s[2]) <= tol;
}

const TDampingProbeNode::Sample& TDampingProbeNode::cached(int frame, const Cfg& cfg)
{
    auto it = m_cache.find(frame);
    if (it != m_cache.end()) return it->second;
    if (m_cache.size() > 100000) m_cache.clear();
    Sample s;
    evalAtFrame(frame, cfg, s);
    return m_cache.emplace(frame, s).first->second;
}

// Host side of the control tool (OZ_TOOL_DAMPING_PROBE): the law lives in OzSim.dll, the node serves the bound point of a frame
// from its per-frame cache and evaluates the response ramp
struct TDampingProbeNode::ToolCtx
{
    TDampingProbeNode* node = nullptr;
    const Cfg* cfg = nullptr;
    MRampAttribute* ramp = nullptr;   // null = no ramp (identity)
};

int TDampingProbeNode::sampleAt(void* user, int frame, double* values, int n_values)
{
    ToolCtx* c = static_cast<ToolCtx*>(user);
    if (n_values < OZ_PROBE_C_COUNT) return 0;
    const Sample& s = c->node->cached(frame, *c->cfg);
    if (!s.valid) return 0;
    for (int i = 0; i < 3; ++i) values[OZ_PROBE_C_SX + i] = s.s[i];
    values[OZ_PROBE_C_WX] = s.world.x; values[OZ_PROBE_C_WY] = s.world.y; values[OZ_PROBE_C_WZ] = s.world.z;
    return 1;
}

int TDampingProbeNode::responseAt(void* user, int curve, double x, double* y)
{
    ToolCtx* c = static_cast<ToolCtx*>(user);
    if (curve != OZ_PROBE_CURVE_RESPONSE || !c->ramp) return 0;
    MStatus st;
    float yf = 0.f;
    c->ramp->getValueAtPosition((float)x, yf, &st);
    if (st != MS::kSuccess) return 0;
    *y = (double)yf;
    return 1;
}

bool TDampingProbeNode::runTool(const Cfg& cfg, const Sample* cur, MRampAttribute* ramp, int seriesFirst, int seriesLast,
                                OzToolOutput& out)
{
    double settings[OZ_PROBE_S_COUNT];
    settings[OZ_PROBE_S_MODE]          = (double)cfg.mode;
    settings[OZ_PROBE_S_THRESHOLD_MIN] = cfg.tMin;
    settings[OZ_PROBE_S_THRESHOLD_MAX] = cfg.tMax;
    settings[OZ_PROBE_S_ATTACK]        = (double)cfg.attack;
    settings[OZ_PROBE_S_RELEASE]       = (double)cfg.release;
    settings[OZ_PROBE_S_TRAIL_LENGTH]  = (double)cfg.trailLength;
    double current[OZ_PROBE_C_COUNT] = {0.0};
    if (cur && cur->valid)
    {
        for (int i = 0; i < 3; ++i) current[OZ_PROBE_C_SX + i] = cur->s[i];
        current[OZ_PROBE_C_WX] = cur->world.x; current[OZ_PROBE_C_WY] = cur->world.y; current[OZ_PROBE_C_WZ] = cur->world.z;
    }
    ToolCtx ctx;
    ctx.node = this;
    ctx.cfg  = &cfg;
    ctx.ramp = ramp;

    OzToolInput in = {};
    in.kind              = OZ_TOOL_DAMPING_PROBE;
    in.struct_size       = (int32_t)sizeof(OzToolInput);
    in.frame             = (int)std::lround(cfg.time);
    in.start_frame       = cfg.start;
    in.time              = cfg.time;
    in.frame_seconds     = MTime(1.0, MTime::uiUnit()).asUnits(MTime::kSeconds);
    in.frames_per_second = cfg.fps;
    in.settings          = settings;
    in.n_settings        = OZ_PROBE_S_COUNT;
    in.current_valid     = (cur && cur->valid) ? 1 : 0;
    in.current           = current;
    in.n_current         = OZ_PROBE_C_COUNT;
    in.sample            = sampleAt;
    in.sample_user       = &ctx;
    in.curve             = responseAt;
    in.curve_user        = &ctx;
    in.series            = seriesLast >= seriesFirst ? 1 : 0;
    in.series_first      = seriesFirst;
    in.series_last       = seriesLast;

    out = OzToolOutput{};
    if (!m_tool && oz_sim_loader::is_loaded()) m_tool = oz_sim_loader::tool_create(OZ_TOOL_DAMPING_PROBE);
    const bool ok = m_tool && oz_sim_loader::tool_evaluate(m_tool, &in, &out) == OZ_SIM_OK;
    if (!ok && !m_toolWarned)
    {
        m_toolWarned = true;
        MGlobal::displayWarning(MString("tDampingProbe ") + name()
                                + ": the OzSim.dll control tool is unavailable or refused the input, weight 0");
    }
    return ok;
}

bool TDampingProbeNode::sampleMeasure(int first, int last, std::vector<double>& out)
{
    out.clear();
    if (last < first) return false;
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    const Cfg cfg = readCfgPlugs();
    OzToolOutput res;
    if (!runTool(cfg, nullptr, nullptr, first, last, res) || res.n_rows != last - first + 1 || !res.rows) return false;
    out.assign(res.rows, res.rows + res.n_rows);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Weight
// ---------------------------------------------------------------------------------------------------------------------

void TDampingProbeNode::evaluate(MDataBlock& data, const Cfg& cfg, Result& res)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    const double tf = cfg.time;
    const int f = (int)std::lround(tf);
    const bool integral = std::fabs(tf - (double)f) < 1e-4;
    res.frame = f;

    // The bound point at the current time, exact (also between frames)
    {
        const MObject meshObj = data.inputValue(aBoneMesh).asMesh();
        const MMatrix W = data.inputValue(aSolverMatrix).asMatrix();
        pointOnBone(meshObj, W, cfg, res.cur);
    }

    // Cache check: the point freshly evaluated at this frame must be the cached one, else the animation changed
    if (integral && f >= cfg.start)
    {
        auto it = m_cache.find(f);
        if (it != m_cache.end() && !sameSample(it->second, res.cur)) m_cache.clear();
        m_cache[f] = res.cur;
    }

    // Response curve: an empty ramp is the identity
    MStatus st;
    MRampAttribute ramp(MPlug(thisMObject(), aResponse), &st);
    const bool hasRamp = st == MS::kSuccess && ramp.getNumEntries() > 0;

    // Measure, raw weight, attack / release and the trail: OzSim.dll (control tool)
    OzToolOutput out;
    res.trail.clear();
    res.nTrail = 0;
    if (!runTool(cfg, &res.cur, hasRamp ? &ramp : nullptr, 0, -1, out) || out.n_values < OZ_PROBE_V_COUNT) return;
    res.weight  = out.values[OZ_PROBE_V_WEIGHT];
    res.measure = out.values[OZ_PROBE_V_MEASURE];
    res.raw     = out.values[OZ_PROBE_V_RAW];
    if (out.rows && out.row_stride == OZ_PROBE_TRAIL_STRIDE)
    {
        res.trail.assign(out.rows, out.rows + (size_t)out.n_rows * OZ_PROBE_TRAIL_STRIDE);
        res.nTrail = out.n_rows;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// compute
// ---------------------------------------------------------------------------------------------------------------------

MStatus TDampingProbeNode::compute(const MPlug& plug, MDataBlock& data)
{
    const MObject attr = plug.attribute();
    if (attr != aOutProbe && attr != aOutInfo && attr != aOutTrail && attr != aOutAnchorMatrix && attr != aOutWeight
        && attr != aOutMeasure)
        return MS::kUnknownParameter;

    MStatus status;
    const MObject thisNode = thisMObject();
    const Cfg cfg = readCfg(data);
    Result res;
    evaluate(data, cfg, res);

    // The node the sets cite: the transform above the shape (a shape is never renamed on its own)
    MObject owner = thisNode;
    {
        MFnDagNode fnDag(thisNode);
        if (fnDag.parentCount() > 0) owner = fnDag.parent(0);
    }
    oz_driver::Driver rec;
    rec.name = MFnDependencyNode(owner).absoluteName().asChar();
    if (!rec.name.empty() && rec.name[0] == ':') rec.name.erase(0, 1);
    rec.kind   = oz_driver::kProbe;
    rec.weight = res.weight;
    rec.inertialDampingMax   = cfg.idMax;
    rec.attachmentDampingMax = cfg.adMax;

    // oProbe
    {
        MFnPluginData fnOut;
        MObject outObj = fnOut.create(DriverData::kTypeId, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        DriverData* out = static_cast<DriverData*>(fnOut.data(&status));
        CHECK_MSTATUS_AND_RETURN_IT(status);
        out->record = rec;
        out->self   = MObjectHandle(owner);
        data.outputValue(aOutProbe).setMPxData(out);
        data.setClean(aOutProbe);
    }
    // oProbeInfo
    {
        auto num = [](double v) { char b[48]; std::snprintf(b, sizeof(b), "%.9g", v); return std::string(b); };
        std::string t = "name=" + rec.name + "\nkind=probe\nmode=" + (cfg.mode == 1 ? "velocity" : "acceleration")
                      + "\nframe=" + std::to_string(res.frame) + "\nvalid=" + (res.cur.valid ? "1" : "0")
                      + "\nmeasure=" + num(res.measure) + "\nraw=" + num(res.raw) + "\nweight=" + num(res.weight)
                      + "\ninertialDampingMax=" + num(cfg.idMax) + "\nattachmentDampingMax=" + num(cfg.adMax)
                      + "\np=" + num(res.cur.s[0]) + " " + num(res.cur.s[1]) + " " + num(res.cur.s[2])
                      + "\nworld=" + num(res.cur.world.x) + " " + num(res.cur.world.y) + " " + num(res.cur.world.z) + "\n";
        data.outputValue(aOutInfo).setString(MString(t.c_str()));
        data.setClean(aOutInfo);
    }
    // oTrail
    {
        MDoubleArray arr;
        arr.append(res.weight); arr.append(res.measure); arr.append(res.raw); arr.append((double)res.nTrail);
        for (double v : res.trail) arr.append(v);
        MFnDoubleArrayData fnArr;
        MObject arrObj = fnArr.create(arr);
        data.outputValue(aOutTrail).setMObject(arrObj);
        data.setClean(aOutTrail);
    }
    // oAnchorMatrix: never reads anything the transform below it feeds (no cycle through offsetParentMatrix)
    {
        data.outputValue(aOutAnchorMatrix).setMMatrix(res.cur.valid ? res.cur.frame : MMatrix::identity);
        data.setClean(aOutAnchorMatrix);
    }
    // oWeight / oMeasure: read-only feedback (channel box, graphs)
    data.outputValue(aOutWeight).setDouble(res.weight);
    data.setClean(aOutWeight);
    data.outputValue(aOutMeasure).setDouble(res.measure);
    data.setClean(aOutMeasure);
    return MS::kSuccess;
}

// ---------------------------------------------------------------------------------------------------------------------
// initialize
// ---------------------------------------------------------------------------------------------------------------------

MStatus TDampingProbeNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MFnUnitAttribute    fnUnit;
    MFnEnumAttribute    fnEnum;
    MFnMatrixAttribute  fnMat;
    MStatus             status;

    // inputs
    aBoneMesh = fnTyped.create("boneMesh", "bnM", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBoneMesh));

    aBindTriangle = fnNum.create("bindTriangle", "bTr", MFnNumericData::kInt, -1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBindTriangle));

    aBindTriVerts = fnNum.create("bindTriangleVertices", "bTv", MFnNumericData::k3Int, -1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setDefault(-1, -1, -1);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBindTriVerts));

    aBindBary = fnNum.create("bindBary", "bBr", MFnNumericData::k3Double, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setDefault(1.0, 0.0, 0.0);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBindBary));

    aBindOffset = fnNum.create("bindOffset", "bOf", MFnNumericData::k3Double, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBindOffset));

    aTime = fnUnit.create("time", "tm", MFnUnitAttribute::kTime, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnUnit.setStorable(false); fnUnit.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTime));

    aStartFrame = fnNum.create("startFrame", "sf", MFnNumericData::kInt, 1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStartFrame));

    aSolverMatrix = fnMat.create("iSolverMatrix", "iSm", MFnMatrixAttribute::kDouble, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMat.setStorable(false); fnMat.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSolverMatrix));

    aWorldScale = fnNum.create("iWorldScale", "iWs", MFnNumericData::kFloat, 100.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aWorldScale));

    // settings: in the channel box, not keyable
    aMode = fnEnum.create("mode", "md", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("acceleration", 0);
    fnEnum.addField("velocity", 1);
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMode));

    auto addSetting = [&](MObject& attr, const char* longName, const char* shortName, double def, double lo, double hi, bool hasHi) -> MStatus
    {
        MStatus st;
        attr = fnNum.create(longName, shortName, MFnNumericData::kDouble, def, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setMin(lo);
        if (hasHi) fnNum.setMax(hi);
        fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
        return addAttribute(attr);
    };
    CHECK_MSTATUS_AND_RETURN_IT(addSetting(aThresholdMin, "thresholdMin", "tMn", 5.0, 0.0, 0.0, false));
    CHECK_MSTATUS_AND_RETURN_IT(addSetting(aThresholdMax, "thresholdMax", "tMx", 50.0, 0.0, 0.0, false));

    {
        MRampAttribute fnRamp;
        aResponse = fnRamp.createCurveRamp("response", "rsp", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aResponse));
    }

    auto addIntSetting = [&](MObject& attr, const char* longName, const char* shortName, int def, int lo) -> MStatus
    {
        MStatus st;
        attr = fnNum.create(longName, shortName, MFnNumericData::kInt, def, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setMin(lo);
        fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
        return addAttribute(attr);
    };
    CHECK_MSTATUS_AND_RETURN_IT(addIntSetting(aAttack,  "attack",  "atk", 0, 0));
    CHECK_MSTATUS_AND_RETURN_IT(addIntSetting(aRelease, "release", "rel", 4, 0));
    CHECK_MSTATUS_AND_RETURN_IT(addSetting(aInertialDampingMax,   "inertialDampingMax",   "idM", 0.0,  0.0, 1.0, true));
    CHECK_MSTATUS_AND_RETURN_IT(addSetting(aAttachmentDampingMax, "attachmentDampingMax", "adM", 0.01, 0.0, 1.0, true));
    CHECK_MSTATUS_AND_RETURN_IT(addIntSetting(aTrailLength, "trailLength", "trL", 24, 0));
    CHECK_MSTATUS_AND_RETURN_IT(addSetting(aSize, "size", "sz", 2.0, 0.0, 0.0, false));

    aColor = fnNum.createColor("color", "col", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setDefault(0.2f, 0.6f, 1.0f);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aColor));
    aActiveColor = fnNum.createColor("activeColor", "acl", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setDefault(1.0f, 0.2f, 0.1f);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aActiveColor));
    aShowText = fnNum.create("showText", "sht", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShowText));

    // outputs
    aOutProbe = fnTyped.create("oProbe", "oPb", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutProbe));
    {
        MFnStringData fnStr;
        MObject emptyText = fnStr.create("");
        aOutInfo = fnTyped.create("oProbeInfo", "oPbi", MFnData::kString, emptyText, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutInfo));
    }
    {
        MFnDoubleArrayData fnDef;
        aOutTrail = fnTyped.create("oTrail", "oTr", MFnData::kDoubleArray, fnDef.create(MDoubleArray()), &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutTrail));
    }
    aOutAnchorMatrix = fnMat.create("oAnchorMatrix", "oAm", MFnMatrixAttribute::kDouble, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMat.setStorable(false); fnMat.setWritable(false); fnMat.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutAnchorMatrix));
    aOutWeight = fnNum.create("oWeight", "oWt", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(false); fnNum.setWritable(false); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutWeight));
    aOutMeasure = fnNum.create("oMeasure", "oMs", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(false); fnNum.setWritable(false); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutMeasure));

    // Everything that changes a value; the bone mesh and the solver matrix too (the history is read in contexts)
    const MObject inputs[] = {aBoneMesh, aBindTriangle, aBindTriVerts, aBindBary, aBindOffset, aTime, aStartFrame, aSolverMatrix, aWorldScale,
                              aMode, aThresholdMin, aThresholdMax, aResponse, aAttack, aRelease, aInertialDampingMax,
                              aAttachmentDampingMax, aTrailLength};
    const MObject outputs[] = {aOutProbe, aOutInfo, aOutTrail, aOutAnchorMatrix, aOutWeight, aOutMeasure};
    for (const MObject& in : inputs)
        for (const MObject& out : outputs)
            CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(in, out));
    return MS::kSuccess;
}

// ---------------------------------------------------------------------------------------------------------------------
// Draw override
// ---------------------------------------------------------------------------------------------------------------------

MHWRender::MPxDrawOverride* TDampingProbeOverride::creator(const MObject& obj)
{
    return new TDampingProbeOverride(obj);
}

TDampingProbeOverride::TDampingProbeOverride(const MObject& obj)
    : MPxDrawOverride(obj, nullptr, true)
{}

MHWRender::DrawAPI TDampingProbeOverride::supportedDrawAPIs() const
{
    return MHWRender::kOpenGL | MHWRender::kDirectX11 | MHWRender::kOpenGLCoreProfile;
}

static void readTrail(const MObject& node, std::vector<double>& trail)
{
    trail.clear();
    const MFnDependencyNode fn(node);
    MObject obj = fn.findPlug(TDampingProbeNode::aOutTrail, false).asMObject();
    if (obj.isNull()) return;
    MFnDoubleArrayData fnArr(obj);
    trail.resize(fnArr.length());
    for (unsigned int i = 0; i < fnArr.length(); ++i) trail[i] = fnArr[i];
}

MBoundingBox TDampingProbeOverride::boundingBox(const MDagPath& objPath, const MDagPath&) const
{
    // World space (transform() is the identity): marker around the point + the trail
    const MObject node = objPath.node();
    const MFnDependencyNode fn(node);
    const double s = std::max(0.1, fn.findPlug(TDampingProbeNode::aSize, false).asDouble());
    const MMatrix m = objPath.inclusiveMatrix();
    const MPoint o(m[3][0], m[3][1], m[3][2]);
    MBoundingBox box(MPoint(o.x - s, o.y - s, o.z - s), MPoint(o.x + s, o.y + s, o.z + s));
    std::vector<double> trail;
    readTrail(node, trail);
    if (trail.size() >= 4)
    {
        const int n = (int)trail[3];
        for (int i = 0; i < n && 4 + 5 * i + 2 < (int)trail.size(); ++i)
            box.expand(MPoint(trail[(size_t)(4 + 5 * i)], trail[(size_t)(4 + 5 * i + 1)], trail[(size_t)(4 + 5 * i + 2)]));
    }
    return box;
}

MUserData* TDampingProbeOverride::prepareForDraw(const MDagPath& objPath, const MDagPath&,
                                                 const MHWRender::MFrameContext&, MUserData* oldData)
{
    TDampingProbeData* dd = oldData ? static_cast<TDampingProbeData*>(oldData) : new TDampingProbeData();

    const MObject node = objPath.node();
    const MFnDependencyNode fn(node);
    readTrail(node, dd->trail);
    dd->weight       = dd->trail.size() >= 4 ? dd->trail[0] : 0.0;
    dd->measure      = dd->trail.size() >= 4 ? dd->trail[1] : 0.0;
    dd->thresholdMin = fn.findPlug(TDampingProbeNode::aThresholdMin, false).asDouble();    dd->mode         = fn.findPlug(TDampingProbeNode::aMode, false).asShort();
    dd->showText     = fn.findPlug(TDampingProbeNode::aShowText, false).asBool();
    dd->size         = (float)fn.findPlug(TDampingProbeNode::aSize, false).asDouble();
    MPlug pc = fn.findPlug(TDampingProbeNode::aColor, false);
    dd->color = MColor(pc.child(0).asFloat(), pc.child(1).asFloat(), pc.child(2).asFloat(), 1.f);
    MPlug pa = fn.findPlug(TDampingProbeNode::aActiveColor, false);
    dd->activeColor = MColor(pa.child(0).asFloat(), pa.child(1).asFloat(), pa.child(2).asFloat(), 1.f);
    dd->handle = objPath.inclusiveMatrix();
    return dd;
}

static MColor lerpColor(const MColor& a, const MColor& b, double t)
{
    const float u = (float)std::min(1.0, std::max(0.0, t));
    return MColor(a.r + (b.r - a.r) * u, a.g + (b.g - a.g) * u, a.b + (b.b - a.b) * u, 1.f);
}

void TDampingProbeOverride::addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& dm,
                                           const MHWRender::MFrameContext&, const MUserData* data)
{
    const TDampingProbeData* dd = static_cast<const TDampingProbeData*>(data);
    if (!dd) return;

    // Selected: the Maya selection colour for the marker
    MColor markerColor = lerpColor(dd->color, dd->activeColor, dd->weight);
    const MHWRender::DisplayStatus status = MHWRender::MGeometryUtilities::displayStatus(objPath);
    if (status == MHWRender::kActive || status == MHWRender::kLead || status == MHWRender::kHilite)
        markerColor = MHWRender::MGeometryUtilities::wireframeColor(objPath);

    // Trail: a segment only when the measure of its end frame exceeds thresholdMin (slow = nothing); width and colour by the
    // raw weight of that frame. Not pickable.
    if (dd->trail.size() >= 4)
    {
        const int n = (int)dd->trail[3];
        if (n >= 2 && (int)dd->trail.size() >= 4 + 5 * n)
        {
            dm.beginDrawable(MHWRender::MUIDrawManager::kNonSelectable);
            for (int i = 1; i < n; ++i)
            {
                const double* a = &dd->trail[(size_t)(4 + 5 * (i - 1))];
                const double* b = &dd->trail[(size_t)(4 + 5 * i)];
                if (b[3] <= dd->thresholdMin) continue;
                dm.setColor(lerpColor(dd->color, dd->activeColor, b[4]));
                dm.setLineWidth((float)(1.5 + 4.0 * b[4]));
                dm.line(MPoint(a[0], a[1], a[2]), MPoint(b[0], b[1], b[2]));
            }
            dm.setLineWidth(1.f);
            dm.endDrawable();
        }
    }

    // Marker: a sphere and a 3-axis cross, coloured by the weight, selectable
    const MMatrix& m = dd->handle;
    const MPoint o(m[3][0], m[3][1], m[3][2]);
    dm.beginDrawable(MHWRender::MUIDrawManager::kSelectable);
    dm.setColor(markerColor);
    dm.sphere(o, (double)dd->size * 0.35, true);
    dm.setLineWidth(2.f);
    for (int ax = 0; ax < 3; ++ax)
    {
        MVector v(m[ax][0], m[ax][1], m[ax][2]);
        if (v.length() > 1e-12) v.normalize();
        v *= (double)dd->size;
        dm.line(o - v, o + v);
    }
    dm.setLineWidth(1.f);
    dm.endDrawable();

    // Text above the marker: "acc 12.3 m/s2  w 0.62" (or "vel 1.2 m/s  w 0.62"), w = the weight 0..1.
    // ASCII only: a non-ASCII glyph (the superscript 2) makes the VP2 text renderer dump its whole font atlas.
    if (dd->showText)
    {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s %.1f %s  w %.2f", dd->mode == 1 ? "vel" : "acc", dd->measure,
                      dd->mode == 1 ? "m/s" : "m/s2", dd->weight);
        dm.beginDrawable(MHWRender::MUIDrawManager::kNonSelectable);
        dm.setColor(lerpColor(MColor(1.f, 1.f, 1.f, 1.f), dd->activeColor, dd->weight));
        dm.text(MPoint(o.x, o.y + (double)dd->size * 1.6, o.z), MString(buf), MHWRender::MUIDrawManager::kCenter);
        dm.endDrawable();
    }
}
