#pragma once

#include <maya/MPxLocatorNode.h>
#include "OzLocatorChannels.h"
#include <maya/MPxDrawOverride.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MColor.h>
#include <maya/MMatrix.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MIntArray.h>
#include <maya/MFnMesh.h>
#include "OzMeshSurface.h"
#include <maya/MBoundingBox.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MDataBlock.h>
#include <maya/MRampAttribute.h>

#include "OzSimTools.h"

#include <map>
#include <mutex>
#include <vector>

// tDampingProbe (docs/theory/overrides_and_probes.rst): a point pinned to a bone mesh
// (triangle, barycentric, offset) that measures its acceleration (or velocity) in the frame of the solver and publishes a
// weight 0..1. The tSet cites the probe by name in its dampingRule ("@probe"); the solver raises the inertialDamping of the
// bodies of the set and the damping of their attachments to max(value, weight * ...Max).
//
// The law lives in OzSim.dll (control tool OZ_TOOL_DAMPING_PROBE); the node collects the bound point (current
// frame, past frames through its cache), evaluates the response ramp and emits.
// The measure is STATELESS: it is a function of the frame alone. p(t), p(t-1), p(t-2) are the bound point in the solver
// frame in solver meters (SolverFrame, world scale rule of docs/theory/units.rst); the past ones are evaluated in a
// time context (MDGContext) and kept in a per-frame cache. The cache is validated by comparing the point freshly evaluated
// at the current frame with the cached one (flushed on a mismatch, on a bind / startFrame / connection change).
// Scrub, playback and cache playback therefore give the same weight.
//
// The shape sits under its own transform (world root, like the tRivetLocator): oAnchorMatrix -> transform.offsetParentMatrix
// makes the transform follow the bone point. The settings are NOT keyable (the probes drive the sets like the overrides).
class TDampingProbeNode : public MPxLocatorNode
{
public:
    TDampingProbeNode() = default;
    ~TDampingProbeNode() override;

    void draw(M3dView&, const MDagPath&, M3dView::DisplayStyle, M3dView::DisplayStatus) override {}
    bool isBounded() const override { return true; }
    // localPosition / localScale kept out of the channel box (rule of the Oz custom shapes)
    void postConstructor() override;
    MBoundingBox boundingBox() const override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;
    // compute pulls the bone mesh at other frames (MDGContext) through plugs outside its datablock: never in parallel
    SchedulingType schedulingType() const override { return kUntrusted; }
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;
    MStatus connectionMade(const MPlug& plug, const MPlug& otherPlug, bool asSrc) override;
    MStatus connectionBroken(const MPlug& plug, const MPlug& otherPlug, bool asSrc) override;

    static void*   creator();
    static MStatus initialize();

    // Measure of every frame of [first, last] (solver m/s^2 or m/s, the mode of the node) evaluated in time contexts
    // WITHOUT moving the current time (fem -probeCalibrate). Frames whose history is missing give 0.
    bool sampleMeasure(int first, int last, std::vector<double>& out);
    // Drops the per-frame cache (bind change, edited bone animation)
    void flushCache();

    static MTypeId typeId;
    static MString typeName;
    static MString drawDbClassification;

    // inputs
    static MObject aBoneMesh;        // boneMesh / bnM        mesh, <- bone.worldMesh[0]
    static MObject aBindTriangle;    // bindTriangle / bTr    int, LEGACY: triangle index of a triangulation of the bone (-1 = none)
    static MObject aBindTriVerts;    // bindTriangleVertices / bTv  int3, the three bone vertices of the bound triangle (-1 = none)
    static MObject aBindBary;        // bindBary / bBr        double3, barycentric coordinates in that triangle
    static MObject aBindOffset;      // bindOffset / bOf      double3, offset (cm) in the frame (e1, e2, n) of the triangle
    static MObject aTime;            // time / tm             <- time1.outTime
    static MObject aStartFrame;      // startFrame / sf       int, <- tSolverTransform.startFrame
    static MObject aSolverMatrix;    // iSolverMatrix / iSm   matrix, <- tSolverTransform.worldMatrix[0]
    static MObject aWorldScale;      // iWorldScale / iWs     float, <- tSolverTransform.worldScale (unit = 1 / (scale * worldScale))
    // settings (channel box, not keyable)
    static MObject aMode;            // mode / md             0 acceleration, 1 velocity
    static MObject aThresholdMin;    // thresholdMin / tMn    solver m/s^2 or m/s: below, weight 0
    static MObject aThresholdMax;    // thresholdMax / tMx    above, response(1)
    static MObject aResponse;        // response / rsp        curve ramp 0..1 -> 0..1 (empty = linear)
    static MObject aAttack;          // attack / atk          frames, rise smoothed over that window (0 = none)
    static MObject aRelease;         // release / rel         frames, linear fall
    static MObject aInertialDampingMax;   // inertialDampingMax / idM   inertialDamping asked at weight 1
    static MObject aAttachmentDampingMax; // attachmentDampingMax / adM attachment damping asked at weight 1
    static MObject aTrailLength;     // trailLength / trL     frames
    static MObject aSize;            // size / sz             cm
    static MObject aColor;           // color / col           idle colour
    static MObject aActiveColor;     // activeColor / acl     colour at weight 1
    static MObject aShowText;        // showText / sht        bool
    // outputs
    static MObject aOutProbe;        // oProbe / oPb          DriverData (kind probe) -> sofaSolverShape.iProbes[k]
    static MObject aOutInfo;         // oProbeInfo / oPbi     text dump (tests)
    static MObject aOutTrail;        // oTrail / oTr          doubleArray: weight, measure, raw, n, then n x (x, y, z world cm, measure, raw)
    static MObject aOutAnchorMatrix; // oAnchorMatrix / oAm   matrix, frame of the bound point on the current bone pose (world cm)
    static MObject aOutWeight;       // oWeight / oWt         double 0..1, weight of the current frame (read-only feedback)
    static MObject aOutMeasure;      // oMeasure / oMs        double, measure of the current frame (solver m/s^2 or m/s)

private:
    struct Sample
    {
        bool    valid = false;
        MPoint  world;           // bound point, world cm
        double  s[3] = {0, 0, 0};   // bound point in the frame of the solver, solver meters
        MMatrix frame;           // anchor frame (rows e1, e2, n; origin = world point)
    };

    struct Cfg
    {
        int    mode = 0, start = 1, attack = 0, release = 4, trailLength = 24;
        int    tri = -1;                 // legacy index (used only while verts is not set)
        int    verts[3] = {-1, -1, -1};  // bound triangle (vertex ids)
        double bary[3] = {1, 0, 0}, off[3] = {0, 0, 0};
        double tMin = 5.0, tMax = 50.0, idMax = 0.0, adMax = 0.01;
        double time = 0.0;       // current time in frames
        double fps = 24.0;
        float  worldScale = 100.f;
    };

    struct Result
    {
        Sample cur;              // bound point at the current time (exact, also between frames)
        int    frame = 0;
        double measure = 0.0, raw = 0.0, weight = 0.0;
        std::vector<double> trail;   // 5 per sample
        int    nTrail = 0;
    };

    Cfg  readCfg(MDataBlock& data);
    Cfg  readCfgPlugs();
    bool pointOnBone(const MObject& meshObj, const MMatrix& solverMatrix, const Cfg& cfg, Sample& out);
    // Sample of a frame in a time context (bone mesh and solver matrix at that frame)
    bool evalAtFrame(int frame, const Cfg& cfg, Sample& out);
    const Sample& cached(int frame, const Cfg& cfg);
    void   evaluate(MDataBlock& data, const Cfg& cfg, Result& res);
    // The law (measure, response, attack / release, trail, calibration series) lives in OzSim.dll: one control tool per node
    // (oz_tool_*, OZ_TOOL_DAMPING_PROBE), created at the first evaluation, freed with the node. The node serves the bound
    // point of a frame (cached) and the response ramp through the callbacks below. Series [seriesFirst, seriesLast] when
    // seriesLast >= seriesFirst.
    struct ToolCtx;
    bool   runTool(const Cfg& cfg, const Sample* cur, MRampAttribute* ramp, int seriesFirst, int seriesLast, OzToolOutput& out);
    static int sampleAt(void* user, int frame, double* values, int n_values);
    static int responseAt(void* user, int curve, double x, double* y);
    OzToolHandle m_tool = nullptr;
    bool m_toolWarned = false;   // tool missing or refused (old OzSim.dll, struct_size): warned once per node
    // Vertices of a legacy index bind (neutral triangulation of the bone at startFrame, kept in m_legacySurface)
    bool   legacyVertices(const Cfg& cfg, int verts[3]);
    static bool sameSample(const Sample& a, const Sample& b);

    std::recursive_mutex m_mutex;
    std::map<int, Sample> m_cache;
    oz_mesh_surface::Cache m_legacySurface;
};

// Per-draw copy of the data (addUIDrawables is read-only)
struct TDampingProbeData : public MUserData
{
    TDampingProbeData() : MUserData() {}

    std::vector<double> trail;       // oTrail
    double  weight = 0.0, measure = 0.0, thresholdMin = 0.0;
    int     mode = 0;
    bool    showText = true;
    MColor  color = MColor(0.2f, 0.6f, 1.f, 1.f), activeColor = MColor(1.f, 0.2f, 0.1f, 1.f);
    float   size = 2.f;
    MMatrix handle;                  // inclusive matrix of the transform (world cm)
};

class TDampingProbeOverride : public MHWRender::MPxDrawOverride
{
public:
    static MHWRender::MPxDrawOverride* creator(const MObject& obj);

    ~TDampingProbeOverride() override = default;

    MHWRender::DrawAPI supportedDrawAPIs() const override;

    // The trail is world cm: no object transform
    MMatrix transform(const MDagPath&, const MDagPath&) const override { return MMatrix::identity; }
    bool    isBounded(const MDagPath&, const MDagPath&) const override { return true; }
    MBoundingBox boundingBox(const MDagPath& objPath, const MDagPath& cameraPath) const override;

    MUserData* prepareForDraw(const MDagPath& objPath, const MDagPath& cameraPath,
                              const MHWRender::MFrameContext& frameContext, MUserData* oldData) override;

    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;

    bool hasUIDrawables() const override { return true; }

private:
    explicit TDampingProbeOverride(const MObject& obj);
};
