#include "TFatProjectNode.h"
#include "OzMeshReverse.h"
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
#include <maya/MFileIO.h>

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
MObject TFatProjectNode::aMinThickness;
MObject TFatProjectNode::aSearchRadius;
MObject TFatProjectNode::aNormalSmoothIterations;
MObject TFatProjectNode::aSmoothIterations;
MObject TFatProjectNode::aDepthMap;
MObject TFatProjectNode::aTensionMap;
MObject TFatProjectNode::aOffsetMap;
MObject TFatProjectNode::aRelaxMap;
MObject TFatProjectNode::aDepthEnvelope;
MObject TFatProjectNode::aTensionEnvelope;
MObject TFatProjectNode::aOffsetEnvelope;
MObject TFatProjectNode::aRelaxEnvelope;
MObject TFatProjectNode::aReverseNormals;
MObject TFatProjectNode::aSource;
MObject TFatProjectNode::aSourceMatrix;
MObject TFatProjectNode::aComputeBackend;
MObject TFatProjectNode::aOutMesh;
MObject TFatProjectNode::aOutProjected;
MObject TFatProjectNode::aOutLiftLimit;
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
    MObject self = thisMObject();
    m_attrCallback = MNodeMessage::addAttributeChangedCallback(self, onAttributeChanged, this);
}

TFatProjectNode::~TFatProjectNode()
{
    if (m_timeCallback) MMessage::removeCallback(m_timeCallback);
    if (m_attrCallback) MMessage::removeCallback(m_attrCallback);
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
    MGlobal::executeCommand(MString("dgdirty \"") + name + ".oMesh\" \"" + name + ".oProjected\" \"" + name + ".oLiftLimit\" \"" + name + ".oHitTarget\" \"" + name
                            + ".oHitKind\" \"" + name + ".oThickness\" \"" + name + ".outputGeometry[0]\";", false, false);
}

// A mode change shows / hides the settings it uses in the channel box
void TFatProjectNode::onAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug&, void* clientData)
{
    if (MFileIO::isReadingFile() || MFileIO::isOpeningFile()) return;
    if (!(msg & (MNodeMessage::kAttributeSet | MNodeMessage::kConnectionMade | MNodeMessage::kConnectionBroken))) return;
    const MObject attr = plug.attribute();
    if (attr == aRecompute || attr == aSmoothIterations || attr == aSource)
        static_cast<TFatProjectNode*>(clientData)->updateChannelBox();
}

void TFatProjectNode::updateChannelBox()
{
    const MObject self = thisMObject();
    const bool recompute = MPlug(self, aRecompute).asBool();
    const bool source = MPlug(self, aSource).isConnected();
    const struct { const MObject* attr; bool used; } settings[] = {
        {&aProjectionMode, recompute}, {&aMaxDistance, recompute}, {&aMinThickness, recompute},
        {&aNormalSmoothIterations, recompute}, {&aSmoothIterations, recompute},
        {&aReverseNormals, recompute && !source}, {&aDepthEnvelope, recompute}, {&aTensionEnvelope, recompute},
        {&aOffsetEnvelope, recompute}, {&aRelaxEnvelope, recompute}};
    for (const auto& s : settings)
    {
        MPlug p(self, *s.attr);
        p.setChannelBox(s.used);
    }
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
        const MObject outs[] = {aOutMesh, aOutProjected, aOutLiftLimit, aOutHitTarget, aOutHitKind, aOutThickness,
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

    if (plug == aOutMesh || plug == aOutProjected || plug == aOutLiftLimit || plug == aOutHitTarget || plug == aOutHitKind || plug == aOutThickness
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

// Lift limit of a tRetopo: the thickness above the minimum, per vertex (cm), never negative
static void writeLiftLimit(MDataBlock& data, const MDoubleArray& thickness, double minThickness)
{
    MDoubleArray limit(thickness.length());
    for (unsigned int i = 0; i < thickness.length(); ++i) limit[i] = std::max(0.0, thickness[i] - minThickness);
    MFnDoubleArrayData fn;
    data.outputValue(TFatProjectNode::aOutLiftLimit).setMObject(fn.create(limit));
    data.setClean(TFatProjectNode::aOutLiftLimit);
}

// The projection in the orientation of the outer (the input of a tRetopo): oMesh with its faces reversed back when reverseNormals
// flipped them (reversing twice gives the polygons of the outer again)
static void writeProjected(MDataBlock& data, const MObject& inner, bool reversed)
{
    MFnMeshData fnData;
    MObject out = fnData.create();
    if (!inner.isNull() && inner.hasFn(MFn::kMesh))
    {
        MFnMesh fnInner(inner);
        if (reversed)
            oz_mesh_reverse::reversed_copy(fnInner, out);
        else
            fnInner.copy(inner, out);
    }
    data.outputValue(TFatProjectNode::aOutProjected).setMObject(out);
    data.setClean(TFatProjectNode::aOutProjected);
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
            writeProjected(data, frozen, !MPlug(thisMObject(), aSource).isConnected() && data.inputValue(aReverseNormals).asBool());
            // the outputs saved with frozenMesh (stored attributes: valid in a new session too)
            setIntArray(data, aOutHitTarget, readIntArray(data, aFrozenHitTarget));
            setIntArray(data, aOutHitKind, readIntArray(data, aFrozenHitKind));
            MFnDoubleArrayData fn;
            MObject thickObj = data.inputValue(aFrozenThickness).data();
            const MDoubleArray frozenThick = thickObj.isNull() ? MDoubleArray() : MFnDoubleArrayData(thickObj).array();
            data.outputValue(aOutThickness).setMObject(fn.create(frozenThick));
            data.setClean(aOutThickness);
            writeLiftLimit(data, frozenThick, data.inputValue(aMinThickness).asDouble());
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

        // 3. Maps and settings, one value per projected vertex (a tRetopo after the node drives them from the maps painted on
        //    its light mesh)
        // Each map times its envelope (the only amount): a map is 1 where unpainted, painted values clamped to [0, 1]; envelope 0 =
        // no effect (empty: the kernel neutral). scale: the envelope multiplies the map, else the map alone (offset: the envelope
        // is the cm of params.offset)
        auto map = [&](const MObject& attr, const MObject& envAttr, bool scale, const char* name) {
            const float env = (float)data.inputValue(envAttr).asDouble();
            if (env <= 0.f) return std::vector<float>();
            MObject obj = data.inputValue(attr).data();
            const unsigned int len = obj.isNull() ? 0 : MFnDoubleArrayData(obj).length();
            // Artisan writes the array up to the last painted vertex: the vertices past its end are unpainted (1)
            std::vector<float> m(nv, 1.f);
            if (len > nv)
                warning += std::string(" ") + name + " has " + std::to_string(len) + " values for " + std::to_string(nv)
                         + " vertices (ignored, paint it again);";
            else if (len > 0)
            {
                const MDoubleArray values = MFnDoubleArrayData(obj).array();
                for (unsigned int i = 0; i < len; ++i) m[i] = (float)values[i];
            }
            for (float& v : m)
            {
                v = std::min(1.f, std::max(0.f, v));
                if (scale) v = std::min(1.f, env * v);
            }
            return m;
        };
        // depthMap is a blend weight towards the outer (0 = the projection, 1 = minThickness under the outer, or the
        // modelled inner in source mode); the kernel depth is the opposite (1 = the projection)
        std::vector<float> depth = map(aDepthMap, aDepthEnvelope, true, "depthMap");
        for (float& d : depth) d = 1.f - d;
        const std::vector<float> tension = map(aTensionMap, aTensionEnvelope, true, "tensionMap");
        const std::vector<float> offsetM = map(aOffsetMap, aOffsetEnvelope, false, "offsetMap");
        const std::vector<float> relaxM  = map(aRelaxMap, aRelaxEnvelope, true, "relaxMap");
        const float offsetCm = (float)std::max(0.0, data.inputValue(aOffsetEnvelope).asDouble());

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
            params.offset                   = offsetCm;   // offsetEnvelope (cm) x offsetMap
            params.min_thickness            = (float)data.inputValue(aMinThickness).asDouble();
            params.normal_smooth_iterations = data.inputValue(aNormalSmoothIterations).asInt();
            params.smooth_iterations        = data.inputValue(aSmoothIterations).asInt();
            params.smooth_strength          = relaxM.empty() ? 0.f : 1.f;   // the relax step is relaxEnvelope x relaxMap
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

        // 4. The projection (outer topology and orientation, or the faces reversed); the light mesh is a tRetopo downstream
        const std::vector<float>& meshPos = innerPos;
        const unsigned int nOut = nv;

        // 5. Inner mesh: the outer topology (UVs, colour sets), world positions
        MFnMeshData fnData;
        outObj = fnData.create(&status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        MPointArray innerPts(nOut);
        for (unsigned int i = 0; i < nOut; ++i)
            innerPts[i] = MPoint(meshPos[3 * i], meshPos[3 * i + 1], meshPos[3 * i + 2]);
        const bool reverse = !sourceMode && data.inputValue(aReverseNormals).asBool();
        if (reverse)
            status = oz_mesh_reverse::reversed_copy(fnOuter, outObj);
        else
            fnOuter.copy(outerObj, outObj, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        MFnMesh fnOut(outObj);
        fnOut.setPoints(innerPts, MSpace::kObject);
        // source mode: back to the object space of the modelled inner (its transform is kept)
        if (sourceMode)
        {
            const MMatrix toObject = outerM.inverse();
            for (unsigned int i = 0; i < nOut; ++i) innerPts[i] = MPoint(meshPos[3 * i], meshPos[3 * i + 1], meshPos[3 * i + 2]) * toObject;
            fnOut.setPoints(innerPts, MSpace::kObject);
        }

        // Projection kind per vertex as a colour set (visual feedback, not current: display unchanged)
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
            for (unsigned int i = 0; i < nOut; ++i)
            {
                const int k = hitKind[i];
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
    writeProjected(data, outObj, !sourceMode && data.inputValue(aReverseNormals).asBool());
    writeLiftLimit(data, thickness, data.inputValue(aMinThickness).asDouble());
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

    // Paintable per-vertex maps of the inner (makePaintable -attrType "doubleArray", like tFiber.endPoints)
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

    // Settings in channel box order (the creation order): each envelope (the amount of its map, 0 = off, softMax 1) above the setting
    // it goes with: depth above minThickness (its limit), relax and tension above smoothIterations (the relax passes)
    struct Setting { MObject* attr; const char* name; const char* shortName; bool isInt; double def; bool envelope; };
    const Setting settings[] = {
        {&aMaxDistance,            "maxDistance",            "mxd", false, 0.0,  false},
        {&aOffsetEnvelope,         "offsetEnvelope",         "ofe", false, 0.0,  true},
        {&aDepthEnvelope,          "depthEnvelope",          "dpe", false, 0.0,  true},
        {&aMinThickness,           "minThickness",           "mth", false, 0.02, false},
        {&aSearchRadius,           "searchRadius",           "srd", false, 0.0,  false},
        {&aRelaxEnvelope,          "relaxEnvelope",          "rle", false, 0.0,  true},
        {&aTensionEnvelope,        "tensionEnvelope",        "tne", false, 0.0,  true},
        {&aSmoothIterations,       "smoothIterations",       "smi", true,  5.0,  false},
        {&aNormalSmoothIterations, "normalSmoothIterations", "nsi", true,  10.0, false}};
    for (const Setting& d : settings)
    {
        *d.attr = d.isInt ? fnNum.create(d.name, d.shortName, MFnNumericData::kInt, (int)d.def, &status)
                          : fnNum.create(d.name, d.shortName, MFnNumericData::kDouble, d.def, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        if (d.isInt) fnNum.setMin(0); else fnNum.setMin(0.0);
        if (d.envelope) fnNum.setSoftMax(1.0);
        fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(*d.attr));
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

    aOutProjected = fnTyped.create("oProjected", "opj", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutProjected));
    aOutLiftLimit = fnTyped.create("oLiftLimit", "oll", MFnData::kDoubleArray, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutLiftLimit));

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
                              aOuterRestMatrix, aRecompute, aStartFrame, aProjectionMode, aMaxDistance, aMinThickness,
                              aSearchRadius,
                              aNormalSmoothIterations, aSmoothIterations,
                              aDepthMap, aTensionMap, aOffsetMap, aRelaxMap,
                              aDepthEnvelope, aTensionEnvelope, aOffsetEnvelope, aRelaxEnvelope,
                              aReverseNormals, aSource, aSourceMatrix,
                              aComputeBackend};
    const MObject outputs[] = {aOutMesh, aOutProjected, aOutLiftLimit, aOutHitTarget, aOutHitKind, aOutThickness,
                               aOutMissCount, aOutFlipCount, aOutOverlapCount, aOutTargetHits};
    for (const MObject& in : inputs)
        for (const MObject& out : outputs)
            attributeAffects(in, out);
    // outputGeometry[0] = the inner (head of the inner stack): everything the projection reads
    for (const MObject& in : inputs)
        if (in != input && in != inputGeom) attributeAffects(in, outputGeom);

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
