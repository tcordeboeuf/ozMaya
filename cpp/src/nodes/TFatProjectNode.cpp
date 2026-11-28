#include "TFatProjectNode.h"
#include "dll_loader/OzGeomLoader.h"
#include "FEMLog.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnMatrixAttribute.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MFnPointArrayData.h>
#include <maya/MFnMeshData.h>
#include <maya/MFnMatrixData.h>
#include <maya/MFnMesh.h>
#include <cstring>
#include <maya/MFnDependencyNode.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MArrayDataBuilder.h>
#include <maya/MDoubleArray.h>
#include <maya/MIntArray.h>
#include <maya/MColorArray.h>
#include <maya/MPointArray.h>
#include <maya/MFloatArray.h>
#include <maya/MStringArray.h>
#include <maya/MItGeometry.h>
#include <maya/MMatrix.h>
#include <maya/MPlug.h>
#include <maya/MGlobal.h>
#include <maya/MDGMessage.h>
#include <maya/MAnimControl.h>
#include <maya/MBoundingBox.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

MTypeId TFatProjectNode::typeId   = MTypeId(0x00127719);
MString TFatProjectNode::typeName = "tFatProject";

MObject TFatProjectNode::aTarget;
MObject TFatProjectNode::aTargetMesh;
MObject TFatProjectNode::aTargetRestMatrix;
MObject TFatProjectNode::aTargetEnable;
MObject TFatProjectNode::aOuterRestMatrix;
MObject TFatProjectNode::aRecompute;
MObject TFatProjectNode::aStartFrame;
MObject TFatProjectNode::aFrozenMesh;
MObject TFatProjectNode::aFrozenHitTarget;
MObject TFatProjectNode::aFrozenHitKind;
MObject TFatProjectNode::aFrozenThickness;
MObject TFatProjectNode::aFrozenTargetHits;
MObject TFatProjectNode::aFrozenCounts;
MObject TFatProjectNode::aProjectionMode;
MObject TFatProjectNode::aMaxDistance;
MObject TFatProjectNode::aOffset;
MObject TFatProjectNode::aMinThickness;
MObject TFatProjectNode::aSearchRadius;
MObject TFatProjectNode::aNormalSmoothIterations;
MObject TFatProjectNode::aSmoothIterations;
MObject TFatProjectNode::aSmoothStrength;
MObject TFatProjectNode::aDepthMap;
MObject TFatProjectNode::aTensionMap;
MObject TFatProjectNode::aOffsetMap;
MObject TFatProjectNode::aRelaxMap;
MObject TFatProjectNode::aSculpt;
MObject TFatProjectNode::aSculptMatrix;
MObject TFatProjectNode::aSculptMode;
MObject TFatProjectNode::aSculptWeight;
MObject TFatProjectNode::aSculptSmoothing;
MObject TFatProjectNode::aSculptCapture;
MObject TFatProjectNode::aReverseNormals;
MObject TFatProjectNode::aSource;
MObject TFatProjectNode::aSourceMatrix;
MObject TFatProjectNode::aRetopoFaces;
MObject TFatProjectNode::aRetopoAnchors;
MObject TFatProjectNode::aRetopoWeights;
MObject TFatProjectNode::aRetopoLifts;
MObject TFatProjectNode::aRetopoRatio;
MObject TFatProjectNode::aRetopoMethod;
MObject TFatProjectNode::aRetopoMinAngle;
MObject TFatProjectNode::aRetopoSymmetry;
MObject TFatProjectNode::aRetopoSymmetryCenter;
MObject TFatProjectNode::aRetopoSymmetryTolerance;
MObject TFatProjectNode::aDrawMode;
MObject TFatProjectNode::aDrawLines;
MObject TFatProjectNode::aComputeBackend;
MObject TFatProjectNode::aOutMesh;
MObject TFatProjectNode::aOutHitTarget;
MObject TFatProjectNode::aOutHitKind;
MObject TFatProjectNode::aOutThickness;
MObject TFatProjectNode::aOutMissCount;
MObject TFatProjectNode::aOutFlipCount;
MObject TFatProjectNode::aOutOverlapCount;
MObject TFatProjectNode::aOutTargetHits;

void* TFatProjectNode::creator() { return new TFatProjectNode(); }

void TFatProjectNode::postConstructor()
{
    MPxDeformerNode::postConstructor();
    m_timeCallback = MDGMessage::addTimeChangeCallback(onTimeChange, this);
}

TFatProjectNode::~TFatProjectNode()
{
    if (m_timeCallback) MMessage::removeCallback(m_timeCallback);
    if (m_ctx && m_ctxApi) m_ctxApi->context_destroy(m_ctx);
}

// A change held while the simulation ran is applied when the time comes back to the start frame
void TFatProjectNode::onTimeChange(MTime& time, void* clientData)
{
    TFatProjectNode* self = static_cast<TFatProjectNode*>(clientData);
    if (!self->m_pending) return;
    const int start = MPlug(self->thisMObject(), aStartFrame).asInt();
    if (std::abs(time.as(MTime::uiUnit()) - (double)start) > 1e-6) return;
    self->m_pending = false;
    const MString name = MFnDependencyNode(self->thisMObject()).name();
    FEM_LOG(std::string("[tFatProject] ") + name.asChar() + ": back at the start frame, held change applied");
    // the time change callback runs before the new frame evaluates: the frame pulls the new projection
    MGlobal::executeCommand(MString("dgdirty \"") + name + ".oMesh\" \"" + name + ".oHitTarget\" \"" + name
                            + ".oHitKind\" \"" + name + ".oThickness\" \"" + name + ".outputGeometry[0]\";", false, false);
}

MStatus TFatProjectNode::deform(MDataBlock&, MItGeometry&, const MMatrix&, unsigned int)
{
    // Not used: compute() writes outputGeometry[0] (the inner) itself
    return MS::kSuccess;
}

MStatus TFatProjectNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // The union of the targets is gathered again only after a change of a target, the outer or the search radius
    if (plug == aTarget || plug == aTargetMesh || plug == aTargetRestMatrix || plug == aTargetEnable || plug == input
        || plug == inputGeom || plug == aOuterRestMatrix || plug == aSearchRadius || plug == aMaxDistance
        || plug == aSource || plug == aSourceMatrix)
        m_targetsDirty = true;
    // Paint (Artisan) on a map must dirty the projection
    if (plug == aDepthMap || plug == aTensionMap || plug == aOffsetMap || plug == aRelaxMap)
    {
        const MObject outs[] = {aOutMesh, aOutHitTarget, aOutHitKind, aOutThickness,
                                aOutMissCount, aOutFlipCount, aOutOverlapCount, aOutTargetHits};
        for (const MObject& o : outs) plugArray.append(MPlug(thisMObject(), o));
        plugArray.append(MPlug(thisMObject(), outputGeom).elementByLogicalIndex(0));
    }
    return MPxDeformerNode::setDependentsDirty(plug, plugArray);
}

MStatus TFatProjectNode::compute(const MPlug& plug, MDataBlock& data)
{
    // outputGeometry[0] = the inner (the node heads the inner stack, input[0] = the outer rest): a copy of oMesh
    // (docs/theory/fat.rst)
    if (plug == outputGeom || (plug.isElement() && plug.array() == outputGeom))
    {
        MStatus status;
        MObject inner = data.inputValue(aOutMesh, &status).asMesh();
        MArrayDataHandle outArray = data.outputArrayValue(outputGeom, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        MArrayDataBuilder builder = outArray.builder(&status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        MDataHandle out = builder.addElement(0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        MFnMeshData fnData;
        MObject copy = fnData.create(&status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        if (!inner.isNull()) MFnMesh().copy(inner, copy, &status);
        // the world matrix the inner Orig's worldMesh carried: a modelled inner keeps its transform, the generated one
        // is the identity
        if (MPlug(thisMObject(), aSource).isConnected())
            fnData.setMatrix(data.inputValue(aSourceMatrix).asMatrix());
        out.setMObject(copy);
        outArray.set(builder);
        outArray.setAllClean();
        return MS::kSuccess;
    }

    if (plug == aOutMesh || plug == aOutHitTarget || plug == aOutHitKind || plug == aOutThickness
        || plug == aOutMissCount || plug == aOutFlipCount || plug == aOutOverlapCount || plug == aOutTargetHits)
        return computeProjection(data);

    return MS::kUnknownParameter;
}

// Map of n values as floats, empty when unpainted or of another size (warning)
static std::vector<float> readMap(MDataBlock& data, const MObject& attr, unsigned int n, const char* name,
                                  std::string& warning)
{
    std::vector<float> out;
    MObject obj = data.inputValue(attr).data();
    if (obj.isNull()) return out;
    MDoubleArray values = MFnDoubleArrayData(obj).array();
    if (values.length() == 0) return out;
    if (values.length() != n)
    {
        warning += std::string(" ") + name + " has " + std::to_string(values.length()) + " values for "
                 + std::to_string(n) + " vertices (ignored);";
        return out;
    }
    out.resize(n);
    for (unsigned int i = 0; i < n; ++i) out[i] = (float)values[i];
    return out;
}

// Copy of a mesh with every face reversed (vertex order and UVs of every UV set), same vertex indices
static MStatus reversedMeshCopy(MFnMesh& src, MObject& outData)
{
    MStatus status;
    MIntArray counts, connects;
    src.getVertices(counts, connects);
    auto reverseFaces = [](const MIntArray& faceCounts, const MIntArray& ids) {
        // first index kept, the others reversed: [v0, v1, ..., vn-1] -> [v0, vn-1, ..., v1]
        MIntArray out(ids.length());
        unsigned int o = 0;
        for (unsigned int f = 0; f < faceCounts.length(); ++f)
        {
            const int n = faceCounts[f];
            if (n > 0) out[o] = ids[o];
            for (int k = 1; k < n; ++k) out[o + k] = ids[o + n - k];
            o += n;
        }
        return out;
    };
    MPointArray pts;
    src.getPoints(pts, MSpace::kObject);
    MFnMesh fn;
    fn.create(src.numVertices(), src.numPolygons(), pts, counts, reverseFaces(counts, connects), outData, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);

    MStringArray uvSets;
    src.getUVSetNames(uvSets);
    for (unsigned int s = 0; s < uvSets.length(); ++s)
    {
        MString name = uvSets[s];
        MFloatArray u, v;
        src.getUVs(u, v, &name);
        if (s == 0)
        {
            MString current = fn.currentUVSetName();
            if (current != name) fn.renameUVSet(current, name);
        }
        else
            fn.createUVSetDataMesh(name);
        if (u.length() == 0) continue;
        fn.setUVs(u, v, &name);
        MIntArray uvCounts, uvIds;
        src.getAssignedUVs(uvCounts, uvIds, &name);
        fn.assignUVs(uvCounts, reverseFaces(uvCounts, uvIds), &name);
    }
    return MS::kSuccess;
}

static void setIntArray(MDataBlock& data, const MObject& attr, const MIntArray& values)
{
    MFnIntArrayData fn;
    data.outputValue(attr).setMObject(fn.create(values));
    data.setClean(attr);
}

static MIntArray readIntArray(MDataBlock& data, const MObject& attr)
{
    MObject obj = data.inputValue(attr).data();
    return obj.isNull() ? MIntArray() : MFnIntArrayData(obj).array();
}

// Retopo stored on the node, validated against the outer vertex count; false (with a warning when set but invalid)
// when the inner keeps the outer topology
static bool readRetopo(MDataBlock& data, unsigned int nOuter, const oz_geom_loader::RetopoApi* rt,
                       std::vector<int>& faces, std::vector<int>& anchors, std::vector<float>& weights,
                       std::vector<float>& lifts, std::string& warning)
{
    auto ints = [&](const MObject& attr, std::vector<int>& out) {
        MObject obj = data.inputValue(attr).data();
        if (obj.isNull() || !obj.hasFn(MFn::kIntArrayData)) return;
        MFnIntArrayData fn(obj);
        out.resize(fn.length());
        for (unsigned int i = 0; i < fn.length(); ++i) out[i] = fn[i];
    };
    auto doubles = [&](const MObject& attr, std::vector<float>& out) {
        MObject obj = data.inputValue(attr).data();
        if (obj.isNull() || !obj.hasFn(MFn::kDoubleArrayData)) return;
        MFnDoubleArrayData fn(obj);
        out.resize(fn.length());
        for (unsigned int i = 0; i < fn.length(); ++i) out[i] = (float)fn[i];
    };
    ints(TFatProjectNode::aRetopoFaces, faces);
    if (faces.empty()) return false;
    ints(TFatProjectNode::aRetopoAnchors, anchors);
    doubles(TFatProjectNode::aRetopoWeights, weights);
    doubles(TFatProjectNode::aRetopoLifts, lifts);
    const size_t n = anchors.size() / 3;
    bool ok = rt && n > 0 && anchors.size() == 3 * n && weights.size() == 3 * n
              && (lifts.empty() || lifts.size() == n) && faces.size() % 3 == 0;
    for (size_t i = 0; ok && i < anchors.size(); ++i) ok = anchors[i] >= 0 && anchors[i] < (int)nOuter;
    for (size_t i = 0; ok && i < faces.size(); ++i) ok = faces[i] >= 0 && faces[i] < (int)n;
    if (!ok)
        warning += rt
            ? " the stored retopo does not match the outer (" + std::to_string(nOuter)
              + " vertices): ignored, run fem -fatRetopo again;"
            : std::string(" OzRetopo.dll missing: retopo ignored;");
    return ok;
}

MStatus TFatProjectNode::computeProjection(MDataBlock& data)
{
    MStatus status;
    const std::string self = MFnDependencyNode(thisMObject()).name().asChar();
    std::string warning;

    // Frozen: recompute off, or the simulation runs (time != solver start frame) -> the last projection, the change is
    // held until the start frame. Nothing frozen yet (new node): computed anyway.
    {
        const bool recompute = data.inputValue(aRecompute).asBool();
        const bool simRunning = MPlug(thisMObject(), aStartFrame).isConnected()
            && std::abs(MAnimControl::currentTime().as(MTime::uiUnit()) - (double)data.inputValue(aStartFrame).asInt()) > 1e-6;
        MObject frozen = data.inputValue(aFrozenMesh).asMesh();
        if ((!recompute || simRunning) && !frozen.isNull())
        {
            if (recompute && !m_pending)
            {
                m_pending = true;
                MGlobal::displayWarning(MString("[tFatProject] ") + self.c_str()
                                        + ": simulation running, the change is applied back at the start frame");
            }
            data.outputValue(aOutMesh).setMObject(frozen);
            data.setClean(aOutMesh);
            // the outputs saved with frozenMesh (stored attributes: valid in a new session too)
            setIntArray(data, aOutHitTarget, readIntArray(data, aFrozenHitTarget));
            setIntArray(data, aOutHitKind, readIntArray(data, aFrozenHitKind));
            MFnDoubleArrayData fn;
            MObject thickObj = data.inputValue(aFrozenThickness).data();
            data.outputValue(aOutThickness).setMObject(fn.create(thickObj.isNull() ? MDoubleArray()
                                                                                   : MFnDoubleArrayData(thickObj).array()));
            data.setClean(aOutThickness);
            const MIntArray counts = readIntArray(data, aFrozenCounts);
            auto count = [&counts](unsigned int k) { return counts.length() > k ? counts[k] : 0; };
            data.outputValue(aOutMissCount).setInt(count(0));    data.setClean(aOutMissCount);
            data.outputValue(aOutFlipCount).setInt(count(1));    data.setClean(aOutFlipCount);
            data.outputValue(aOutOverlapCount).setInt(count(2)); data.setClean(aOutOverlapCount);
            setIntArray(data, aOutTargetHits, readIntArray(data, aFrozenTargetHits));
            return MS::kSuccess;
        }
        m_pending = false;
    }

    // 1. Outer rest mesh (input[0] = Orig of the outer, the node is at the head of the stack)
    MObject outerObj;
    {
        MArrayDataHandle inArray = data.inputArrayValue(input, &status);
        if (status && inArray.elementCount() > 0 && inArray.jumpToElement(0))
            outerObj = inArray.inputValue().child(inputGeom).asMesh();
    }
    // Source = a modelled inner (fem -fatProjectInner): the projection starts from its copy (iSource, inner
    // object space x sourceMatrix) instead of the outer; the result keeps its topology, UVs and orientation
    const bool sourceMode = MPlug(thisMObject(), aSource).isConnected();
    if (sourceMode)
    {
        outerObj = data.inputValue(aSource).asMesh();
        if (outerObj.isNull()) warning += " the source mesh (iSource) is empty;";
    }

    MIntArray hitTarget, hitKind, targetHits;
    MDoubleArray thickness;
    int missCount = 0, flipCount = 0, overlapCount = 0;
    MObject outObj;

    if (!outerObj.isNull())
    {
        MFnMesh fnOuter(outerObj);
        const unsigned int nv = (unsigned int)fnOuter.numVertices();
        const MMatrix outerM = data.inputValue(sourceMode ? aSourceMatrix : aOuterRestMatrix).asMatrix();
        const int backend = data.inputValue(aComputeBackend).asShort();

        MPointArray outerPts;
        fnOuter.getPoints(outerPts, MSpace::kObject);
        std::vector<float> outerPos(nv * 3);
        for (unsigned int i = 0; i < nv; ++i)
        {
            const MPoint p = outerPts[i] * outerM;
            outerPos[3 * i] = (float)p.x; outerPos[3 * i + 1] = (float)p.y; outerPos[3 * i + 2] = (float)p.z;
        }
        std::vector<int> outerTris;
        oz_mesh_surface::triangles(fnOuter, outerPos.data(), nv, &m_outerSurface, outerTris);

        // 2. Union of the enabled targets in world cm, triangle -> iTarget logical index. Kept between computes (a
        //    paint stroke or a setting does not read the targets again); targets whose bounding box is farther than
        //    the search radius from the outer are left out (docs/theory/fat.rst)
        double gatherMs = 0.0;
        if (m_targetsDirty)
        {
            const auto g0 = std::chrono::steady_clock::now();
            MBoundingBox outerBox;
            for (unsigned int i = 0; i < nv; ++i) outerBox.expand(MPoint(outerPos[3 * i], outerPos[3 * i + 1], outerPos[3 * i + 2]));
            const double diag = outerBox.min().distanceTo(outerBox.max());
            const double userR = data.inputValue(aSearchRadius).asDouble();
            const double maxDist = data.inputValue(aMaxDistance).asDouble();
            double radius = userR > 0.0 ? userR
                          : maxDist > 0.0 ? maxDist
                          : m_lastMaxDistance > 0.0 ? std::max(2.0 * m_lastMaxDistance, 0.05 * diag)
                          : 0.25 * diag;
            MBoundingBox zone = outerBox;
            zone.expand(outerBox.min() - MVector(radius, radius, radius));
            zone.expand(outerBox.max() + MVector(radius, radius, radius));

            m_tPos.clear(); m_tTris.clear(); m_tMesh.clear();
            m_nTargets = 0;
            m_nTargetsSkipped = 0;
            MArrayDataHandle tArray = data.inputArrayValue(aTarget, &status);
            for (unsigned int e = 0; status && e < tArray.elementCount(); ++e)
            {
                tArray.jumpToArrayElement(e);
                const int logical = (int)tArray.elementIndex();
                MDataHandle h = tArray.inputValue();
                if (!h.child(aTargetEnable).asBool()) continue;
                MObject meshObj = h.child(aTargetMesh).asMesh();
                if (meshObj.isNull()) continue;
                const MMatrix m = h.child(aTargetRestMatrix).asMatrix();
                MFnMesh fnT(meshObj);
                const int nTV = fnT.numVertices();
                const float* raw = fnT.getRawPoints(&status);
                if (!raw || nTV == 0) continue;
                // world bounding box from the 8 corners of the object one
                MBoundingBox objBox;
                for (int i = 0; i < nTV; ++i) objBox.expand(MPoint(raw[3 * i], raw[3 * i + 1], raw[3 * i + 2]));
                objBox.transformUsing(m);
                if (!zone.intersects(objBox)) { ++m_nTargetsSkipped; continue; }
                const int base = (int)m_tPos.size() / 3;
                m_tPos.reserve(m_tPos.size() + 3 * (size_t)nTV);
                for (int i = 0; i < nTV; ++i)
                {
                    const MPoint p = MPoint(raw[3 * i], raw[3 * i + 1], raw[3 * i + 2]) * m;
                    m_tPos.push_back((float)p.x); m_tPos.push_back((float)p.y); m_tPos.push_back((float)p.z);
                }
                std::vector<int> local;
                oz_mesh_surface::triangles(fnT, m_tPos.data() + 3 * (size_t)base, (size_t)nTV, nullptr, local);
                for (size_t i = 0; i < local.size(); ++i) m_tTris.push_back(local[i] + base);
                m_tMesh.insert(m_tMesh.end(), local.size() / 3, logical);
                ++m_nTargets;
            }
            m_targetsDirty = false;
            gatherMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g0).count();
        }
        const std::vector<float>& tPos = m_tPos;
        const std::vector<int>& tTris = m_tTris;
        const std::vector<int>& tMesh = m_tMesh;
        const int nTargets = m_nTargets;

        // 3. Retopo stored (fem -fatRetopo): the light vertices replayed on the projection through their anchors (4.)
        std::vector<int> rFaces, rAnchors;
        std::vector<float> rWeights, rLifts;
        const auto* rt = oz_geom_loader::retopo((OzBackend)backend, nv);
        const bool retopo = !sourceMode && readRetopo(data, nv, rt, rFaces, rAnchors, rWeights, rLifts, warning);
        const unsigned int nOut = retopo ? (unsigned int)rAnchors.size() / 3 : nv;

        // Maps and settings. The maps are painted on the generated inner (nOut values) and used at the projection resolution (nv): a light inner map goes to the outer
        // vertices by closest point.
        auto map = [&](const MObject& attr, const char* name) {
            MObject obj = data.inputValue(attr).data();
            const unsigned int len = obj.isNull() ? 0 : MFnDoubleArrayData(obj).length();
            if (retopo && len == nOut && nOut != nv)
            {
                const std::vector<float> painted = readMap(data, attr, nOut, name, warning);
                buildRetopoMapping(outerPos, outerTris, rFaces, rAnchors, rWeights, backend);
                const auto* ft = oz_geom_loader::fat_tools((OzBackend)backend, nv);
                if (!ft || m_retopoMapIdx.size() != 3 * (size_t)nv)
                {
                    warning += std::string(" ") + name + " painted on the light inner not carried to the outer ("
                             + (ft ? "no closest point map" : "OzFatTools.dll missing") + ");";
                    return std::vector<float>();
                }
                std::vector<float> out(nv, 0.f);
                ft->point_map_apply(m_retopoMapIdx.data(), m_retopoMapW.data(), (int)nv, painted.data(), 1, out.data());
                return out;
            }
            if (len != 0 && len != nv)
            {
                warning += std::string(" ") + name + " has " + std::to_string(len) + " values for the "
                         + std::to_string(nOut) + " inner vertices (ignored, paint it again);";
                return std::vector<float>();
            }
            return readMap(data, attr, nv, name, warning);
        };
        m_projMaps[0] = map(aDepthMap,   "depthMap");
        m_projMaps[1] = map(aTensionMap, "tensionMap");
        m_projMaps[2] = map(aOffsetMap,  "offsetMap");
        m_projMaps[3] = map(aRelaxMap,   "relaxMap");
        // depthMap is a blend weight towards the outer (0 = the projection, 1 = minThickness under the outer, or the
        // modelled inner in source mode); the kernel depth is the opposite (1 = the projection)
        std::vector<float> depth(m_projMaps[0]);
        for (float& d : depth) d = 1.f - d;
        const std::vector<float>& tension = m_projMaps[1];
        const std::vector<float>& offsetM = m_projMaps[2];
        const std::vector<float>& relaxM  = m_projMaps[3];

        std::vector<float> innerPos(outerPos);
        bool projected = false;
        const auto* fp = oz_geom_loader::fat_project((OzBackend)backend, nv);
        if (!fp)
            warning += " OzFatProject.dll missing, inner = outer;";
        else if (nTargets == 0 || tTris.empty())
            warning += " no target mesh connected, inner = outer;";
        else
        {
            OzFatProjectParams params;
            fp->default_params(&params);
            params.projection_mode          = data.inputValue(aProjectionMode).asShort();
            params.max_distance             = (float)data.inputValue(aMaxDistance).asDouble();
            params.offset                   = (float)data.inputValue(aOffset).asDouble();
            params.min_thickness            = (float)data.inputValue(aMinThickness).asDouble();
            params.normal_smooth_iterations = data.inputValue(aNormalSmoothIterations).asInt();
            params.smooth_iterations        = data.inputValue(aSmoothIterations).asInt();
            params.smooth_strength          = (float)data.inputValue(aSmoothStrength).asDouble();
            params.source_mode              = sourceMode ? 1 : 0;
            params.relax_map                = relaxM.empty() ? nullptr : relaxM.data();

            std::vector<int> outHitMesh(nv, -1), outKind(nv, 0);
            std::vector<float> outThick(nv, 0.f);
            OzFatProjectStats stats = {};
            char err[512] = {};
            const auto t0 = std::chrono::steady_clock::now();
            // the context keeps the targets, the BVH and every stage result: only the changed stages run again. It
            // belongs to the library that created it (another backend starts a new one)
            if (m_ctx && m_ctxApi != fp)
            {
                m_ctxApi->context_destroy(m_ctx);
                m_ctx = nullptr;
            }
            if (!m_ctx)
            {
                m_ctx = fp->context_create();
                m_ctxApi = m_ctx ? fp : nullptr;
            }
            int restart = 0;
            double stageMs[OZ_FAT_STAGE_COUNT] = {};
            const OzResult r = m_ctx
                ? fp->project_cached(
                    m_ctx, outerPos.data(), (int)outerPos.size(), outerTris.data(), (int)outerTris.size(),
                    tPos.data(), (int)tPos.size(), tTris.data(), (int)tTris.size(), tMesh.data(),
                    depth.empty() ? nullptr : depth.data(), tension.empty() ? nullptr : tension.data(),
                    offsetM.empty() ? nullptr : offsetM.data(), &params,
                    innerPos.data(), outHitMesh.data(), nullptr, nullptr, outThick.data(), outKind.data(), nullptr,
                    &stats, &restart, stageMs, err, sizeof(err))
                : fp->project(
                    outerPos.data(), (int)outerPos.size(), outerTris.data(), (int)outerTris.size(),
                    tPos.data(), (int)tPos.size(), tTris.data(), (int)tTris.size(), tMesh.data(),
                    depth.empty() ? nullptr : depth.data(), tension.empty() ? nullptr : tension.data(),
                    offsetM.empty() ? nullptr : offsetM.data(), &params,
                    innerPos.data(), outHitMesh.data(), nullptr, nullptr, outThick.data(), outKind.data(), nullptr,
                    &stats, err, sizeof(err));
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (r != OZ_OK)
            {
                warning += std::string(" oz_fat_project failed: ") + err + ", inner = outer;";
                innerPos = outerPos;
            }
            else
            {
                projected = true;
                hitTarget.setLength(nv); hitKind.setLength(nv); thickness.setLength(nv);
                for (unsigned int i = 0; i < nv; ++i)
                {
                    hitTarget[i] = outHitMesh[i];
                    hitKind[i]   = outKind[i];
                    thickness[i] = outThick[i];
                }
                m_lastMaxDistance = stats.max_distance;
                // vertices on each target (ray / closest), by iTarget logical index
                int maxLogical = -1;
                for (int lg : tMesh) maxLogical = std::max(maxLogical, lg);
                targetHits.setLength((unsigned int)(maxLogical + 1));
                for (unsigned int k = 0; k < targetHits.length(); ++k) targetHits[k] = 0;
                for (unsigned int i = 0; i < nv; ++i)
                    if (outHitMesh[i] >= 0 && (outKind[i] == OZ_FAT_HIT_RAY || outKind[i] == OZ_FAT_HIT_CLOSEST))
                        ++targetHits[(unsigned int)outHitMesh[i]];
                missCount    = stats.kind_count[OZ_FAT_HIT_FILL];
                overlapCount = stats.kind_count[OZ_FAT_HIT_OVERLAP];
                flipCount    = stats.fold_count;
                FEM_LOG("[tFatProject] " + self + ": " + std::to_string(nv) + " vertices, " + std::to_string(nTargets)
                        + " targets (" + std::to_string(tTris.size() / 3) + " tris), ray/closest/fill/overlap/thin "
                        + std::to_string(stats.kind_count[0]) + "/" + std::to_string(stats.kind_count[1]) + "/"
                        + std::to_string(stats.kind_count[2]) + "/" + std::to_string(stats.kind_count[3]) + "/"
                        + std::to_string(stats.kind_count[4]) + ", folds " + std::to_string(stats.fold_count_before)
                        + " -> " + std::to_string(stats.fold_count) + ", inside " + std::to_string(stats.inside_count)
                        + ", " + std::to_string(ms) + " ms" + (fp->gpu ? " (gpu)" : ""));
                {
                    // timing (docs/theory/fat.rst): gather, first stage run, every stage
                    static const char* kStage[OZ_FAT_STAGE_COUNT] = {"targets", "outer", "classify", "fill", "relax",
                                                                      "lift", "folds", "outputs"};
                    std::string line = "[tFatProject] " + self + " timing: gather " + std::to_string(gatherMs)
                                     + " ms (" + std::to_string(nTargets) + " targets, "
                                     + std::to_string(m_nTargetsSkipped) + " out of the search radius), restart "
                                     + (m_ctx ? std::to_string(restart) : std::string("n/a"));
                    for (int k = 0; k < OZ_FAT_STAGE_COUNT; ++k)
                        if (stageMs[k] > 0.0) line += std::string(", ") + kStage[k] + " " + std::to_string(stageMs[k]);
                    FEM_LOG(line);
                }
            }
        }

        // Full resolution projection kept for fem -fatRetopo (outer topology and orientation)
        m_fullPos = innerPos;
        m_fullTris = outerTris;
        m_fullThickness.assign(nv, 0.f);
        if (projected)
            for (unsigned int i = 0; i < nv; ++i) m_fullThickness[i] = (float)thickness[i];

        // 4. Retopo: the light vertices replayed on this projection through their anchors
        std::vector<float> meshPos;
        if (retopo)
        {
            meshPos.resize(3 * (size_t)nOut);
            rt->retopo_apply(innerPos.data(), (int)nv, outerTris.data(), (int)outerTris.size(), rAnchors.data(),
                             rWeights.data(), rLifts.empty() ? nullptr : rLifts.data(), (int)nOut, meshPos.data());
        }
        else
            meshPos = innerPos;

        // 5. Inner mesh: the outer topology (UVs, colour sets) or the light triangles, world positions
        MFnMeshData fnData;
        outObj = fnData.create(&status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        MPointArray innerPts(nOut);
        for (unsigned int i = 0; i < nOut; ++i)
            innerPts[i] = MPoint(meshPos[3 * i], meshPos[3 * i + 1], meshPos[3 * i + 2]);
        const bool reverse = !sourceMode && data.inputValue(aReverseNormals).asBool();
        if (retopo)
        {
            const unsigned int nF = (unsigned int)rFaces.size() / 3;
            MIntArray counts(nF, 3), connects(3 * nF);
            for (unsigned int f = 0; f < nF; ++f)
            {
                connects[3 * f] = rFaces[3 * f];
                connects[3 * f + 1] = rFaces[3 * f + (reverse ? 2 : 1)];
                connects[3 * f + 2] = rFaces[3 * f + (reverse ? 1 : 2)];
            }
            MFnMesh fnNew;
            fnNew.create((int)nOut, (int)nF, innerPts, counts, connects, outObj, &status);
            CHECK_MSTATUS_AND_RETURN_IT(status);
        }
        else
        {
            if (reverse)
                status = reversedMeshCopy(fnOuter, outObj);
            else
                fnOuter.copy(outerObj, outObj, &status);
            CHECK_MSTATUS_AND_RETURN_IT(status);
        }
        MFnMesh fnOut(outObj);
        if (!retopo) fnOut.setPoints(innerPts, MSpace::kObject);
        // Sculpt on top of the projection (fnOut holds the projection: its triangulation for the offset mode)
        std::vector<double> finalPos(meshPos.begin(), meshPos.end());
        if (applySculpt(data, fnOut, finalPos, warning))
        {
            for (unsigned int i = 0; i < nOut; ++i)
                innerPts[i] = MPoint(finalPos[3 * i], finalPos[3 * i + 1], finalPos[3 * i + 2]);
            fnOut.setPoints(innerPts, MSpace::kObject);
        }
        // source mode: back to the object space of the modelled inner (its transform is kept)
        if (sourceMode)
        {
            const MMatrix toObject = outerM.inverse();
            for (unsigned int i = 0; i < nOut; ++i) innerPts[i] = MPoint(finalPos[3 * i], finalPos[3 * i + 1], finalPos[3 * i + 2]) * toObject;
            fnOut.setPoints(innerPts, MSpace::kObject);
        }

        // Projection kind per vertex as a colour set (visual feedback, not current: display unchanged); a light
        // vertex takes the kind of its heaviest anchor
        if (projected)
        {
            static const MColor kKindColor[5] = {
                MColor(0.2f, 0.4f, 1.0f),   // ray
                MColor(0.2f, 0.8f, 0.3f),   // closest
                MColor(1.0f, 0.85f, 0.1f),  // fill
                MColor(1.0f, 0.15f, 0.1f),  // overlap
                MColor(0.9f, 0.2f, 0.9f)};  // thin
            // mesh data (not a DAG shape): createColorSetDataMesh keeps the name
            const MString current = fnOut.currentColorSetName();
            MString setName("ozProjectKind");
            fnOut.createColorSetDataMesh(setName);
            fnOut.setCurrentColorSetName(setName);
            MColorArray colors(nOut);
            MIntArray ids(nOut);
            std::vector<int> heaviest;
            if (retopo)
            {
                const std::vector<double> w(rWeights.begin(), rWeights.end());
                heaviest.resize(nOut);
                rt->anchor_heaviest(rAnchors.data(), w.data(), (int)nOut, heaviest.data());
            }
            for (unsigned int i = 0; i < nOut; ++i)
            {
                const unsigned int src = retopo ? (unsigned int)heaviest[i] : i;
                const int k = hitKind[src];
                colors[i] = kKindColor[(k >= 0 && k < 5) ? k : 2];
                ids[i] = (int)i;
            }
            fnOut.setVertexColors(colors, ids);
            if (current.length() > 0) fnOut.setCurrentColorSetName(current);
        }
    }
    else
        warning += " no outer mesh on input[0];";

    if (!warning.empty() && warning != m_lastWarning)
        MGlobal::displayWarning(MString("[tFatProject] ") + self.c_str() + ":" + warning.c_str());
    m_lastWarning = warning;

    // Kept for the frozen state (recompute off, simulation running): saved with the scene
    if (!outObj.isNull())
    {
        MFnMeshData fnFrozen;
        MObject frozenObj = fnFrozen.create();
        MFnMesh().copy(outObj, frozenObj);
        data.outputValue(aFrozenMesh).setMObject(frozenObj);
    }
    {
        MFnIntArrayData fnI;
        MFnDoubleArrayData fnD;
        data.outputValue(aFrozenHitTarget).setMObject(fnI.create(hitTarget));
        data.outputValue(aFrozenHitKind).setMObject(fnI.create(hitKind));
        data.outputValue(aFrozenThickness).setMObject(fnD.create(thickness));
        data.outputValue(aFrozenTargetHits).setMObject(fnI.create(targetHits));
        MIntArray counts;
        counts.append(missCount); counts.append(flipCount); counts.append(overlapCount);
        data.outputValue(aFrozenCounts).setMObject(fnI.create(counts));
    }

    data.outputValue(aOutMesh).setMObject(outObj);
    data.setClean(aOutMesh);
    setIntArray(data, aOutHitTarget, hitTarget);
    setIntArray(data, aOutHitKind, hitKind);
    {
        MFnDoubleArrayData fn;
        data.outputValue(aOutThickness).setMObject(fn.create(thickness));
        data.setClean(aOutThickness);
    }
    data.outputValue(aOutMissCount).setInt(missCount);       data.setClean(aOutMissCount);
    data.outputValue(aOutFlipCount).setInt(flipCount);       data.setClean(aOutFlipCount);
    data.outputValue(aOutOverlapCount).setInt(overlapCount); data.setClean(aOutOverlapCount);
    setIntArray(data, aOutTargetHits, targetHits);
    return MS::kSuccess;
}

bool TFatProjectNode::applySculpt(MDataBlock& data, MFnMesh& neutral, std::vector<double>& pos, std::string& warning)
{
    const short mode = data.inputValue(aSculptMode).asShort();   // 0 off, 1 replace, 2 offset
    // a disconnected input keeps its last value: connected only
    if (mode == 0 || !MPlug(thisMObject(), aSculpt).isConnected()) return false;
    MObject sculptObj = data.inputValue(aSculpt).asMesh();
    if (sculptObj.isNull()) return false;

    const unsigned int nv = (unsigned int)pos.size() / 3;
    MFnMesh fnSculpt(sculptObj);
    if ((unsigned int)fnSculpt.numVertices() != nv)
    {
        warning += " the sculpt mesh has " + std::to_string(fnSculpt.numVertices()) + " vertices for "
                 + std::to_string(nv) + " (ignored);";
        return false;
    }
    const MMatrix m = data.inputValue(aSculptMatrix).asMatrix();
    MPointArray pts;
    fnSculpt.getPoints(pts, MSpace::kObject);
    std::vector<double> sculpt(nv * 3);
    for (unsigned int i = 0; i < nv; ++i)
    {
        const MPoint p = pts[i] * m;
        sculpt[3 * i] = p.x; sculpt[3 * i + 1] = p.y; sculpt[3 * i + 2] = p.z;
    }

    // offset: the sculpt corrections, captured on the projection of the connection, carried onto the current one
    std::vector<double> target;
    if (mode == 2)
    {
        // read in place while the data object is alive (no MPointArray copy of MFnPointArrayData::array())
        MObject capObj = data.inputValue(aSculptCapture).data();
        const bool hasCap = !capObj.isNull() && capObj.hasFn(MFn::kPointArrayData);
        MFnPointArrayData fnCap;
        if (hasCap) fnCap.setObject(capObj);
        const unsigned int nCap = hasCap ? fnCap.length() : 0;
        if (nCap != nv)
            warning += " sculptCapture has " + std::to_string(nCap) + " points for " + std::to_string(nv)
                     + " vertices, sculpt applied as replace;";
        else
        {
            std::vector<double> simulated(nv * 3);
            for (unsigned int i = 0; i < nv; ++i)
            {
                const MPoint c = fnCap[i];
                simulated[3 * i] = c.x; simulated[3 * i + 1] = c.y; simulated[3 * i + 2] = c.z;
            }
            std::vector<int> tris;
            oz_mesh_surface::triangles(neutral, pos.data(), nv, nullptr, tris);
            const int smoothing = std::max(0, data.inputValue(aSculptSmoothing).asInt());
            const auto* ft = oz_geom_loader::fat_tools((OzBackend)data.inputValue(aComputeBackend).asShort(), nv);
            target.resize(pos.size());
            const int skipped = ft ? ft->pull_back(tris.data(), (int)tris.size(), pos.data(), simulated.data(),
                                                   sculpt.data(), (int)pos.size(), smoothing, target.data())
                                   : -1;
            if (skipped < 0)
            {
                target.clear();
                warning += ft ? " sculpt offset failed, applied as replace;"
                              : " OzFatTools.dll missing: sculpt offset applied as replace;";
            }
            else if (skipped > 0)
                warning += " " + std::to_string(skipped) + " flat captured triangles skipped by the sculpt offset;";
        }
    }
    if (target.empty()) target.swap(sculpt);

    const double w = data.inputValue(aSculptWeight).asDouble();
    if (w == 1.0)
        pos.swap(target);
    else
        for (size_t i = 0; i < pos.size(); ++i) pos[i] += w * (target[i] - pos[i]);
    return true;
}

MStatus TFatProjectNode::initialize()
{
    MFnTypedAttribute    fnTyped;
    MFnNumericAttribute  fnNum;
    MFnEnumAttribute     fnEnum;
    MFnMatrixAttribute   fnMat;
    MFnCompoundAttribute fnComp;
    MStatus              status;

    // iTarget[] — rest mesh (Orig) of each target + its world matrix captured at the start frame
    aTargetMesh = fnTyped.create("iTargetMesh", "itm", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setKeyable(false);
    aTargetRestMatrix = fnMat.create("targetRestMatrix", "trm", MFnMatrixAttribute::kDouble, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMat.setStorable(true); fnMat.setKeyable(false);
    aTargetEnable = fnNum.create("targetEnable", "ten", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    aTarget = fnComp.create("iTarget", "itg", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnComp.addChild(aTargetMesh);
    fnComp.addChild(aTargetRestMatrix);
    fnComp.addChild(aTargetEnable);
    fnComp.setArray(true); fnComp.setUsesArrayDataBuilder(true);
    fnComp.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTarget));

    aOuterRestMatrix = fnMat.create("outerRestMatrix", "orm", MFnMatrixAttribute::kDouble, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMat.setStorable(true); fnMat.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOuterRestMatrix));

    // recompute / startFrame / frozenMesh 
    aRecompute = fnNum.create("recompute", "rcp", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRecompute));
    aStartFrame = fnNum.create("startFrame", "stf", MFnNumericData::kInt, 1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStartFrame));
    aFrozenMesh = fnTyped.create("frozenMesh", "frm", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(true); fnTyped.setKeyable(false); fnTyped.setHidden(true); fnTyped.setConnectable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aFrozenMesh));
    {
        // outputs of the projection saved with frozenMesh (same flags)
        struct FrozenArray { MObject* attr; const char* longName; const char* shortName; MFnData::Type type; };
        const FrozenArray arrays[] = {
            {&aFrozenHitTarget,  "frozenHitTarget",  "fzht", MFnData::kIntArray},
            {&aFrozenHitKind,    "frozenHitKind",    "fzhk", MFnData::kIntArray},
            {&aFrozenThickness,  "frozenThickness",  "fzth", MFnData::kDoubleArray},
            {&aFrozenTargetHits, "frozenTargetHits", "fztg", MFnData::kIntArray},
            {&aFrozenCounts,     "frozenCounts",     "fzcn", MFnData::kIntArray},
        };
        for (const FrozenArray& fa : arrays)
        {
            *fa.attr = fnTyped.create(fa.longName, fa.shortName, fa.type, MObject::kNullObj, &status);
            CHECK_MSTATUS_AND_RETURN_IT(status);
            fnTyped.setStorable(true); fnTyped.setKeyable(false); fnTyped.setHidden(true); fnTyped.setConnectable(false);
            CHECK_MSTATUS_AND_RETURN_IT(addAttribute(*fa.attr));
        }
    }

    // Settings (defaults = oz_fat_project_default_params)
    aProjectionMode = fnEnum.create("projectionMode", "pjm", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("closest", 0);
    fnEnum.addField("ray", 1);
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aProjectionMode));

    struct DoubleAttr { MObject* attr; const char* name; const char* shortName; double def; };
    const DoubleAttr doubles[] = {
        {&aMaxDistance,   "maxDistance",    "mxd", 0.0},
        {&aOffset,        "offset",         "ofs", 0.05},
        {&aMinThickness,  "minThickness",   "mth", 0.02},
        {&aSearchRadius,  "searchRadius",   "srd", 0.0},
        {&aSmoothStrength, "smoothStrength", "sms", 0.5}};
    for (const DoubleAttr& d : doubles)
    {
        *d.attr = fnNum.create(d.name, d.shortName, MFnNumericData::kDouble, d.def, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setMin(0.0);
        if (d.attr == &aSmoothStrength) fnNum.setMax(1.0);
        fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(*d.attr));
    }
    struct IntAttr { MObject* attr; const char* name; const char* shortName; int def; };
    const IntAttr ints[] = {
        {&aNormalSmoothIterations, "normalSmoothIterations", "nsi", 10},
        {&aSmoothIterations,       "smoothIterations",       "smi", 5}};
    for (const IntAttr& d : ints)
    {
        *d.attr = fnNum.create(d.name, d.shortName, MFnNumericData::kInt, d.def, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setMin(0);
        fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(*d.attr));
    }

    // Paintable per-vertex maps of the outer (makePaintable -attrType "doubleArray", like tFiber.endPoints)
    const char* mapNames[][2] = {{"depthMap", "dpm"}, {"tensionMap", "tnm"}, {"offsetMap", "ofm"}, {"relaxMap", "rlm"}};
    MObject* maps[] = {&aDepthMap, &aTensionMap, &aOffsetMap, &aRelaxMap};
    for (int k = 0; k < 4; ++k)
    {
        MFnDoubleArrayData fnDefault;
        MObject defObj = fnDefault.create(MDoubleArray());
        *maps[k] = fnTyped.create(mapNames[k][0], mapNames[k][1], MFnData::kDoubleArray, defObj, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true); fnTyped.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(*maps[k]));
    }

    // Sculpt 
    aSculpt = fnTyped.create("iSculpt", "isc", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSculpt));
    aSculptMatrix = fnMat.create("iSculptMatrix", "ism", MFnMatrixAttribute::kDouble, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMat.setStorable(true); fnMat.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSculptMatrix));
    aSculptMode = fnEnum.create("sculptMode", "scm", 1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("off", 0);
    fnEnum.addField("replace", 1);
    fnEnum.addField("offset", 2);
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSculptMode));
    aSculptWeight = fnNum.create("sculptWeight", "scw", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSculptWeight));
    aSculptSmoothing = fnNum.create("sculptSmoothing", "scs", MFnNumericData::kInt, 3, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSculptSmoothing));
    {
        MFnPointArrayData fnDefault;
        MObject defObj = fnDefault.create(MPointArray());
        aSculptCapture = fnTyped.create("sculptCapture", "scc", MFnData::kPointArray, defObj, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true); fnTyped.setKeyable(false); fnTyped.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSculptCapture));
    }

    aReverseNormals = fnNum.create("reverseNormals", "rvn", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aReverseNormals));

    // Source = modelled inner
    aSource = fnTyped.create("iSource", "isr", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSource));
    aSourceMatrix = fnMat.create("sourceMatrix", "srm", MFnMatrixAttribute::kDouble, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMat.setStorable(true); fnMat.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSourceMatrix));

    // Retopo (stored by fem -fatRetopo; empty = outer topology)
    {
        MFnIntArrayData fnI;
        MFnDoubleArrayData fnD;
        const struct { MObject* attr; const char* name; const char* shortName; bool ints; } arrays[] = {
            {&aRetopoFaces, "retopoFaces", "rtf", true}, {&aRetopoAnchors, "retopoAnchors", "rta", true},
            {&aRetopoWeights, "retopoWeights", "rtw", false}, {&aRetopoLifts, "retopoLifts", "rtl", false}};
        for (const auto& a : arrays)
        {
            MObject def = a.ints ? fnI.create(MIntArray()) : fnD.create(MDoubleArray());
            *a.attr = fnTyped.create(a.name, a.shortName, a.ints ? MFnData::kIntArray : MFnData::kDoubleArray, def, &status);
            CHECK_MSTATUS_AND_RETURN_IT(status);
            fnTyped.setStorable(true); fnTyped.setKeyable(false); fnTyped.setHidden(true);
            CHECK_MSTATUS_AND_RETURN_IT(addAttribute(*a.attr));
        }
    }
    aRetopoRatio = fnNum.create("retopoRatio", "rtr", MFnNumericData::kDouble, 3.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(1.0); fnNum.setSoftMax(10.0);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRetopoRatio));
    aRetopoMethod = fnEnum.create("retopoMethod", "rtm", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("qem", 0);
    fnEnum.addField("isotropic", 1);
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRetopoMethod));
    aRetopoMinAngle = fnNum.create("retopoMinAngle", "rtn", MFnNumericData::kDouble, 15.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(40.0);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRetopoMinAngle));
    aRetopoSymmetry = fnEnum.create("retopoSymmetry", "rts", 4, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("off", 0);
    fnEnum.addField("x", 1);
    fnEnum.addField("y", 2);
    fnEnum.addField("z", 3);
    fnEnum.addField("auto", 4);   // symmetric when the outer is its own mirror
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRetopoSymmetry));
    aRetopoSymmetryCenter = fnNum.create("retopoSymmetryCenter", "rsc", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRetopoSymmetryCenter));
    aRetopoSymmetryTolerance = fnNum.create("retopoSymmetryTolerance", "rst", MFnNumericData::kDouble, 0.01, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRetopoSymmetryTolerance));

    // Display (no attributeAffects: read by the solver draw)
    aDrawMode = fnEnum.create("drawMode", "dwm", 1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("side", 0);
    fnEnum.addField("projectionKind", 1);
    fnEnum.addField("thickness", 2);
    fnEnum.addField("target", 3);
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aDrawMode));
    aDrawLines = fnNum.create("drawLines", "dwl", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aDrawLines));

    // Compute backend of the Oz geometry DLLs (docs/theory/fat.rst)
    aComputeBackend = fnEnum.create("computeBackend", "cbk", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("cpu", 0);
    fnEnum.addField("gpu", 1);
    fnEnum.addField("auto", 2);
    fnEnum.setStorable(true); fnEnum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aComputeBackend));

    // Outputs
    aOutMesh = fnTyped.create("oMesh", "oMsh", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutMesh));

    aOutHitTarget = fnTyped.create("oHitTarget", "oht", MFnData::kIntArray, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutHitTarget));
    aOutHitKind = fnTyped.create("oHitKind", "ohk", MFnData::kIntArray, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutHitKind));
    aOutThickness = fnTyped.create("oThickness", "oth", MFnData::kDoubleArray, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutThickness));

    aOutTargetHits = fnTyped.create("oTargetHits", "oth2", MFnData::kIntArray, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutTargetHits));

    struct CountAttr { MObject* attr; const char* name; const char* shortName; };
    const CountAttr counts[] = {
        {&aOutMissCount, "oMissCount", "omc"}, {&aOutFlipCount, "oFlipCount", "ofc"},
        {&aOutOverlapCount, "oOverlapCount", "ooc"}};
    for (const CountAttr& c : counts)
    {
        *c.attr = fnNum.create(c.name, c.shortName, MFnNumericData::kInt, 0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setStorable(false); fnNum.setWritable(false); fnNum.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(*c.attr));
    }

    const MObject inputs[] = {input, inputGeom, aTarget, aTargetMesh, aTargetRestMatrix, aTargetEnable,
                              aOuterRestMatrix, aRecompute, aStartFrame, aProjectionMode, aMaxDistance, aOffset, aMinThickness,
                              aSearchRadius,
                              aNormalSmoothIterations, aSmoothIterations, aSmoothStrength,
                              aDepthMap, aTensionMap, aOffsetMap, aRelaxMap,
                              aSculpt, aSculptMatrix, aSculptMode, aSculptWeight, aSculptSmoothing, aSculptCapture,
                              aReverseNormals, aSource, aSourceMatrix, aRetopoFaces, aRetopoAnchors, aRetopoWeights, aRetopoLifts,
                              aComputeBackend};
    const MObject outputs[] = {aOutMesh, aOutHitTarget, aOutHitKind, aOutThickness,
                               aOutMissCount, aOutFlipCount, aOutOverlapCount, aOutTargetHits};
    for (const MObject& in : inputs)
        for (const MObject& out : outputs)
            attributeAffects(in, out);
    // outputGeometry[0] = the inner (head of the inner stack): everything the projection reads
    for (const MObject& in : inputs)
        if (in != input && in != inputGeom) attributeAffects(in, outputGeom);

    return MS::kSuccess;
}

MStatus TFatProjectNode::buildRetopo(MObject& faces, MObject& anchors, MObject& weights, MObject& lifts,
                                     std::string& report)
{
    MFnDependencyNode fnSelf(thisMObject());
    const auto* rt = oz_geom_loader::retopo((OzBackend)fnSelf.findPlug(aComputeBackend, false).asShort(),
                                            (long long)m_fullPos.size() / 3);
    if (!rt)
    {
        report = "OzRetopo.dll missing";
        return MS::kFailure;
    }
    // the full resolution projection of this session (a frozen node serves its saved mesh without projecting)
    MPlug(thisMObject(), aOutMesh).asMObject();
    if (m_fullPos.empty() || m_fullTris.empty())
    {
        report = "no projection computed in this session: set recompute on at the solver start frame";
        return MS::kFailure;
    }
    MFnDependencyNode fn(thisMObject());
    OzRemeshParams prm;
    rt->default_params(&prm);
    const int method = fn.findPlug(aRetopoMethod, false).asShort();
    prm.method = method == 1 ? OZ_REMESH_ISOTROPIC : OZ_REMESH_QEM;
    prm.vertex_ratio = (float)std::max(1.0, fn.findPlug(aRetopoRatio, false).asDouble());
    if (prm.method == OZ_REMESH_QEM)
    {
        prm.min_angle_deg = (float)fn.findPlug(aRetopoMinAngle, false).asDouble();
        prm.flip_passes = 5;
    }
    // the light inner may be lifted up to the fat thickness above the minimum, never through the outer
    const double minThick = fn.findPlug(aMinThickness, false).asDouble();
    std::vector<float> limit(m_fullThickness.size());
    for (size_t i = 0; i < limit.size(); ++i) limit[i] = (float)std::max(0.0, (double)m_fullThickness[i] - minThick);

    // symmetric retopo: mirror map of the outer at rest (the projection itself is not exactly symmetric)
    std::vector<int> sym;
    const int symAttr = fn.findPlug(aRetopoSymmetry, false).asShort();
    const int symAxis = symAttr >= 1 && symAttr <= 3 ? symAttr - 1 : -1;
    bool autoSym = false;
    if (symAttr == 4)
    {
        // auto: a symmetric outer gets a symmetric retopo
        std::vector<float> outer;
        int ax = -1;
        float center = 0.f;
        if (outerRestPositions(outer) && outer.size() == m_fullPos.size())
        {
            sym.resize(outer.size() / 3);
            if (rt->detect_symmetry(outer.data(), (int)sym.size(),
                                                (float)fn.findPlug(aRetopoSymmetryTolerance, false).asDouble(), &ax,
                                                &center, sym.data()))
            {
                prm.symmetry_axis = ax;
                prm.symmetry_center = center;
                prm.symmetry_map = sym.data();
                autoSym = true;
            }
            else
                sym.clear();
        }
    }
    if (symAxis >= 0)
    {
        std::vector<float> outer;
        if (!outerRestPositions(outer) || outer.size() != m_fullPos.size())
        {
            report = "symmetric retopo: no outer at rest";
            return MS::kFailure;
        }
        sym.resize(outer.size() / 3);
        const float center = (float)fn.findPlug(aRetopoSymmetryCenter, false).asDouble();
        const int missing = rt->mirror_vertex_map(
            outer.data(), (int)sym.size(), outer.data(), (int)sym.size(), symAxis, center,
            (float)fn.findPlug(aRetopoSymmetryTolerance, false).asDouble(), sym.data());
        if (missing > 0)
        {
            report = "symmetric retopo: " + std::to_string(missing) + " outer vertices have no mirror vertex across "
                   + std::string(1, "xyz"[symAxis]) + " = " + std::to_string(center)
                   + " (raise retopoSymmetryTolerance, or the outer is not symmetric)";
            return MS::kFailure;
        }
        prm.symmetry_axis = symAxis;
        prm.symmetry_center = center;
        prm.symmetry_map = sym.data();
    }

    OzRemeshResult res = {};
    char err[512] = {};
    const auto t0 = std::chrono::steady_clock::now();
    OzResult r = rt->remesh_fixed_border(
        m_fullPos.data(), (int)m_fullPos.size(), m_fullTris.data(), (int)m_fullTris.size(),
        limit.size() == m_fullPos.size() / 3 ? limit.data() : nullptr, &prm, &res, err, sizeof(err));
    std::string symNote = prm.symmetry_axis >= 0
        ? std::string(", symmetric across ") + "xyz"[prm.symmetry_axis] + " = " + std::to_string(prm.symmetry_center) : "";
    if (r == OZ_ERR_INVALID_INPUT && autoSym)
    {
        // symmetric outer the symmetric remesh refuses (no central edge loop): plain retopo
        symNote = std::string(", symmetric outer but ") + err + ": plain retopo";
        rt->free_remesh_result(&res);
        prm.symmetry_axis = -1;
        prm.symmetry_map = nullptr;
        r = rt->remesh_fixed_border(
            m_fullPos.data(), (int)m_fullPos.size(), m_fullTris.data(), (int)m_fullTris.size(),
            limit.size() == m_fullPos.size() / 3 ? limit.data() : nullptr, &prm, &res, err, sizeof(err));
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (r != OZ_OK)
    {
        report = std::string("oz_remesh_fixed_border failed: ") + err;
        rt->free_remesh_result(&res);
        return MS::kFailure;
    }
    MIntArray f(res.triangles, (unsigned int)res.n_triangles), a(res.anchors, (unsigned int)res.n_anchors);
    MDoubleArray w((unsigned int)res.n_weights), l((unsigned int)res.n_lifts);
    for (int i = 0; i < res.n_weights; ++i) w[i] = res.weights[i];
    for (int i = 0; i < res.n_lifts; ++i) l[i] = res.lifts[i];
    MFnIntArrayData fi;
    MFnDoubleArrayData fd;
    faces = fi.create(f);
    anchors = fi.create(a);
    weights = fd.create(w);
    lifts = fd.create(l);
    report = std::to_string(m_fullPos.size() / 3) + " -> " + std::to_string(res.n_anchors / 3) + " vertices ("
           + (prm.method == OZ_REMESH_QEM ? "qem" : "isotropic") + ", " + std::to_string(res.n_fixed)
           + " border vertices kept, " + std::to_string(res.n_triangles / 3) + " triangles, max lift "
           + std::to_string(res.max_lift) + " cm, " + std::to_string(res.fold_count) + " folded, "
           + std::to_string((int)ms) + " ms" + symNote + (rt->gpu ? ", gpu" : "") + ")";
    rt->free_remesh_result(&res);
    return MS::kSuccess;
}

bool TFatProjectNode::outerRestPositions(std::vector<float>& out) const
{
    MFnDependencyNode fn(thisMObject());
    MPlug geom = fn.findPlug(input, false).elementByLogicalIndex(0).child(inputGeom);
    MObject meshObj = geom.asMObject();
    MObject mObj = fn.findPlug(aOuterRestMatrix, false).asMObject();
    if (meshObj.isNull() || !meshObj.hasFn(MFn::kMesh)) return false;
    const MMatrix m = mObj.isNull() ? MMatrix() : MFnMatrixData(mObj).matrix();
    MPointArray pts;
    MFnMesh(meshObj).getPoints(pts, MSpace::kObject);
    out.resize(3 * (size_t)pts.length());
    for (unsigned int i = 0; i < pts.length(); ++i)
    {
        const MPoint p = pts[i] * m;
        out[3 * i] = (float)p.x; out[3 * i + 1] = (float)p.y; out[3 * i + 2] = (float)p.z;
    }
    return true;
}

void TFatProjectNode::buildRetopoMapping(const std::vector<float>& outerPos, const std::vector<int>& outerTris,
                                         const std::vector<int>& faces, const std::vector<int>& anchors,
                                         const std::vector<float>& weights, int backend)
{
    // key: the sizes and a hash of the outer at rest and of the retopo (built once per retopo)
    uint64_t h = 1469598103934665603ull;
    auto mixBits = [&h](uint32_t bits) { h = (h ^ bits) * 1099511628211ull; };
    auto mixF = [&mixBits](float f) { uint32_t b; std::memcpy(&b, &f, sizeof(b)); mixBits(b); };
    for (float c : outerPos) mixF(c);
    for (int i : faces) mixBits((uint32_t)i);
    for (int i : anchors) mixBits((uint32_t)i);
    for (float w : weights) mixF(w);
    const std::string key = std::to_string(outerPos.size()) + "/" + std::to_string(anchors.size()) + "/"
                          + std::to_string(h);
    if (key == m_retopoMapKey) return;
    m_retopoMapKey = key;
    m_retopoMapIdx.clear();
    m_retopoMapW.clear();
    const int nv = (int)outerPos.size() / 3;
    const int nLight = (int)anchors.size() / 3;
    const auto* rt = oz_geom_loader::retopo((OzBackend)backend, nv);
    const auto* ft = oz_geom_loader::fat_tools((OzBackend)backend, nv);
    if (!rt || !ft || nLight == 0) return;
    // the light mesh laid on the outer at rest (no lift)
    std::vector<float> lightPos(3 * (size_t)nLight);
    rt->retopo_apply(outerPos.data(), nv, outerTris.data(), (int)outerTris.size(), anchors.data(), weights.data(),
                     nullptr, nLight, lightPos.data());
    m_retopoMapIdx.assign(3 * (size_t)nv, 0);
    m_retopoMapW.assign(3 * (size_t)nv, 0.f);
    char err[256] = {};
    if (ft->closest_point_map(lightPos.data(), (int)lightPos.size(), faces.data(), (int)faces.size(), outerPos.data(),
                              (int)outerPos.size(), m_retopoMapIdx.data(), m_retopoMapW.data(), nullptr, err, sizeof(err))
        != OZ_OK)
    {
        FEM_LOG(std::string("[tFatProject] retopo map: ") + err);
        m_retopoMapIdx.clear();
        m_retopoMapW.clear();
    }
}
