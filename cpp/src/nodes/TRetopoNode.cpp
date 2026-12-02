#include "TRetopoNode.h"
#include "TFatProjectNode.h"
#include "dll_loader/OzGeomLoader.h"
#include "OzMeshReverse.h"
#include "dll_loader/OzGeomLoader.h"
#include "FEMLog.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnMatrixAttribute.h>
#include <maya/MFnMatrixData.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MFnPointArrayData.h>
#include <maya/MFnMeshData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MDoubleArray.h>
#include <maya/MIntArray.h>
#include <maya/MColorArray.h>
#include <maya/MPointArray.h>
#include <maya/MPlug.h>
#include <maya/MGlobal.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MArrayDataBuilder.h>
#include <maya/MFileIO.h>
#include <maya/MNodeMessage.h>
#include <maya/MPlugArray.h>
#include <maya/MItGeometry.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

MTypeId TRetopoNode::typeId   = MTypeId(0x00127751);
MString TRetopoNode::typeName = "tRetopo";

MObject TRetopoNode::aInMesh;
MObject TRetopoNode::aInMatrix;
MObject TRetopoNode::aInRest;
MObject TRetopoNode::aRestMatrix;
MObject TRetopoNode::aInLiftLimit;
MObject TRetopoNode::aInHitKind;
MObject TRetopoNode::aFaces;
MObject TRetopoNode::aAnchors;
MObject TRetopoNode::aWeights;
MObject TRetopoNode::aLifts;
MObject TRetopoNode::aFeatureEdges;
MObject TRetopoNode::aRatio;
MObject TRetopoNode::aMethod;
MObject TRetopoNode::aMinAngle;
MObject TRetopoNode::aSymmetry;
MObject TRetopoNode::aSymmetryCenter;
MObject TRetopoNode::aSymmetryTolerance;
MObject TRetopoNode::aSculpt;
MObject TRetopoNode::aSculptMatrix;
MObject TRetopoNode::aSculptMode;
MObject TRetopoNode::aSculptWeight;
MObject TRetopoNode::aSculptSmoothing;
MObject TRetopoNode::aSculptCapture;
MObject TRetopoNode::aReverseNormals;
MObject TRetopoNode::aComputeBackend;
MObject TRetopoNode::aOutMesh;
const char* const TRetopoNode::kMapNames[TRetopoNode::kMapCount] = {"depthMap", "tensionMap", "offsetMap", "relaxMap"};
MObject TRetopoNode::aMaps[TRetopoNode::kMapCount];
MObject TRetopoNode::aOutMaps[TRetopoNode::kMapCount];

void* TRetopoNode::creator() { return new TRetopoNode(); }

void TRetopoNode::postConstructor()
{
    MPxDeformerNode::postConstructor();
    MObject self = thisMObject();
    m_deleteCallback = MNodeMessage::addNodeAboutToDeleteCallback(self, onAboutToDelete, nullptr);
}

TRetopoNode::~TRetopoNode()
{
    if (m_deleteCallback) MMessage::removeCallback(m_deleteCallback);
}

MStatus TRetopoNode::deform(MDataBlock&, MItGeometry&, const MMatrix&, unsigned int)
{
    // Not used: compute() writes outputGeometry[0] (the light mesh) itself
    return MS::kSuccess;
}

void TRetopoNode::onAboutToDelete(MObject& node, MDGModifier& modifier, void*)
{
    if (MFileIO::isReadingFile() || MFileIO::isNewingFile() || MFileIO::isOpeningFile()) return;
    unwire(node, modifier);
}

bool TRetopoNode::unwire(const MObject& node, MDGModifier& mod)
{
    MFnDependencyNode fn(node);
    const MPlug outGeo = fn.findPlug(outputGeom, false).elementByLogicalIndex(0);
    const MPlug inGeo = fn.findPlug(input, false).elementByLogicalIndex(0).child(inputGeom);
    const MPlug outMesh = fn.findPlug(aOutMesh, false);
    MPlugArray src;
    inGeo.connectedTo(src, true, false);
    const MPlug stackSrc = src.length() > 0 && src[0].node() != node ? src[0] : MPlug();
    // the tFatProject of a fat inner (inMesh <- oProjected): it feeds the inner rest again
    MObject fpObj;
    fn.findPlug(aInMesh, false).connectedTo(src, true, false);
    if (src.length() > 0 && MFnDependencyNode(src[0].node()).typeName() == TFatProjectNode::typeName) fpObj = src[0].node();
    const MPlug restSrc = fpObj.isNull() ? stackSrc : MFnDependencyNode(fpObj).findPlug("oMesh", false);

    // The maps it drives keep their current value (the maps painted here at the resolution of the node before), read before any change
    std::vector<std::pair<MPlug, MObject>> mapValues;
    for (int k = 0; k < kMapCount; ++k)
    {
        const MPlug out = fn.findPlug(aOutMaps[k], false);
        MPlugArray dsts;
        out.connectedTo(dsts, false, true);
        if (dsts.length() == 0) continue;
        MObject cur = out.asMObject();
        const MDoubleArray values = cur.isNull() ? MDoubleArray() : MFnDoubleArrayData(cur).array();
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            if (dsts[i].node() == node) continue;
            mod.disconnect(out, dsts[i]);
            MFnDoubleArrayData fd;
            mapValues.push_back({dsts[i], fd.create(values)});
        }
    }

    // The disconnects are applied before the connects (a disconnect and a connect of the same destination queued together in the
    // modifier of a delete make the delete fail)
    std::vector<std::pair<MPlug, MPlug>> connects;
    auto move = [&](const MPlug& from, const MPlug& to) {
        MPlugArray dsts;
        from.connectedTo(dsts, false, true);
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            if (dsts[i].node() == node) continue;
            mod.disconnect(from, dsts[i]);
            if (!to.isNull()) connects.push_back({to, dsts[i]});
        }
    };
    move(outGeo, stackSrc);
    move(outMesh, restSrc);
    // nothing rewired: the node is already out of the graph (fem -retopoRemove, -fatBake)
    if (connects.empty() && mapValues.empty()) return false;
    mod.doIt();
    for (const auto& c : connects) mod.connect(c.first, c.second);
    for (auto& m : mapValues) mod.newPlugValue(m.first, m.second);
    return true;
}

namespace
{
    // Positions of a mesh in world cm (object points x matrix)
    void worldPositions(const MFnMesh& fn, const MMatrix& m, std::vector<float>& pos)
    {
        MPointArray pts;
        fn.getPoints(pts, MSpace::kObject);
        pos.resize(3 * (size_t)pts.length());
        for (unsigned int i = 0; i < pts.length(); ++i)
        {
            const MPoint p = pts[i] * m;
            pos[3 * i] = (float)p.x; pos[3 * i + 1] = (float)p.y; pos[3 * i + 2] = (float)p.z;
        }
    }

    MMatrix matrixOf(const MObject& obj)
    {
        return obj.isNull() ? MMatrix() : MFnMatrixData(obj).matrix();
    }

    std::vector<int> intsOf(const MObject& obj)
    {
        std::vector<int> out;
        if (obj.isNull() || !obj.hasFn(MFn::kIntArrayData)) return out;
        MFnIntArrayData fn(obj);
        out.resize(fn.length());
        for (unsigned int i = 0; i < fn.length(); ++i) out[i] = fn[i];
        return out;
    }

    std::vector<float> floatsOf(const MObject& obj)
    {
        std::vector<float> out;
        if (obj.isNull() || !obj.hasFn(MFn::kDoubleArrayData)) return out;
        MFnDoubleArrayData fn(obj);
        out.resize(fn.length());
        for (unsigned int i = 0; i < fn.length(); ++i) out[i] = (float)fn[i];
        return out;
    }

    // The stored topology validated against the input vertex count; false when empty or invalid (warning when set but invalid)
    bool validRetopo(const std::vector<int>& faces, const std::vector<int>& anchors, const std::vector<float>& weights,
                     const std::vector<float>& lifts, unsigned int nIn, std::string& warning)
    {
        if (faces.empty()) return false;
        const size_t n = anchors.size() / 3;
        bool ok = n > 0 && anchors.size() == 3 * n && weights.size() == 3 * n && (lifts.empty() || lifts.size() == n)
                  && faces.size() % 3 == 0;
        for (size_t i = 0; ok && i < anchors.size(); ++i) ok = anchors[i] >= 0 && anchors[i] < (int)nIn;
        for (size_t i = 0; ok && i < faces.size(); ++i) ok = faces[i] >= 0 && faces[i] < (int)n;
        if (!ok)
            warning += " the stored retopo does not match the input mesh (" + std::to_string(nIn)
                     + " vertices): passed through, run fem -retopo again;";
        return ok;
    }
}

MStatus TRetopoNode::compute(const MPlug& plug, MDataBlock& data)
{
    // outputGeometry[0] = the light mesh (a copy of outMesh), the head of the stack of the mesh it feeds
    if (plug == outputGeom || (plug.isElement() && plug.array() == outputGeom))
    {
        MStatus status;
        MObject light = data.inputValue(aOutMesh, &status).asMesh();
        MArrayDataHandle outArray = data.outputArrayValue(outputGeom, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        MArrayDataBuilder builder = outArray.builder(&status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        MDataHandle out = builder.addElement(0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        MFnMeshData fnData;
        MObject copy = fnData.create(&status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        if (!light.isNull()) MFnMesh().copy(light, copy, &status);
        out.setMObject(copy);
        outArray.set(builder);
        outArray.setAllClean();
        return MS::kSuccess;
    }
    if (plug == aOutMesh) return computeMesh(data);
    for (int k = 0; k < kMapCount; ++k)
        if (plug == aOutMaps[k]) return computeMaps(data);
    return MS::kUnknownParameter;
}

MObject TRetopoNode::inputMesh() const
{
    MPlug in(thisMObject(), aInMesh);
    if (in.isConnected()) return in.asMObject();
    return MPlug(thisMObject(), input).elementByLogicalIndex(0).child(inputGeom).asMObject();
}

MObject TRetopoNode::inputMesh(MDataBlock& data)
{
    if (MPlug(thisMObject(), aInMesh).isConnected()) return data.inputValue(aInMesh).asMesh();
    MStatus status;
    MArrayDataHandle inArray = data.inputArrayValue(input, &status);
    if (status && inArray.elementCount() > 0 && inArray.jumpToElement(0)) return inArray.inputValue().child(inputGeom).asMesh();
    return MObject();
}

int TRetopoNode::inputVertexCount() const
{
    MObject mesh = inputMesh();
    return mesh.isNull() || !mesh.hasFn(MFn::kMesh) ? 0 : MFnMesh(mesh).numVertices();
}

bool TRetopoNode::restPositions(std::vector<float>& out) const
{
    MObject rest = MPlug(thisMObject(), aInRest).asMObject();
    if (!rest.isNull() && rest.hasFn(MFn::kMesh))
    {
        worldPositions(MFnMesh(rest), matrixOf(MPlug(thisMObject(), aRestMatrix).asMObject()), out);
        return true;
    }
    MObject in = inputMesh();
    if (in.isNull() || !in.hasFn(MFn::kMesh)) return false;
    worldPositions(MFnMesh(in), matrixOf(MPlug(thisMObject(), aInMatrix).asMObject()), out);
    return true;
}

MStatus TRetopoNode::computeMesh(MDataBlock& data)
{
    MStatus status;
    const std::string self = MFnDependencyNode(thisMObject()).name().asChar();
    std::string warning;
    MObject inObj = inputMesh(data);
    MObject outObj;

    if (!inObj.isNull())
    {
        MFnMesh fnIn(inObj);
        const unsigned int nv = (unsigned int)fnIn.numVertices();
        std::vector<float> pos;
        worldPositions(fnIn, data.inputValue(aInMatrix).asMatrix(), pos);
        const bool reverse = data.inputValue(aReverseNormals).asBool();
        const int backend = data.inputValue(aComputeBackend).asShort();

        std::vector<int> faces = intsOf(data.inputValue(aFaces).data()), anchors = intsOf(data.inputValue(aAnchors).data());
        std::vector<float> weights = floatsOf(data.inputValue(aWeights).data()), lifts = floatsOf(data.inputValue(aLifts).data());
        const auto* rt = oz_geom_loader::retopo((OzBackend)backend, nv);
        bool retopo = validRetopo(faces, anchors, weights, lifts, nv, warning);
        if (retopo && !rt)
        {
            warning += " OzRetopo.dll missing: retopo passed through;";
            retopo = false;
        }

        MFnMeshData fnData;
        outObj = fnData.create(&status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        if (!retopo)
        {
            // the input as it is (reversed or not), world positions
            if (reverse)
                status = oz_mesh_reverse::reversed_copy(fnIn, outObj);
            else
                fnIn.copy(inObj, outObj, &status);
            CHECK_MSTATUS_AND_RETURN_IT(status);
            MPointArray pts(nv);
            for (unsigned int i = 0; i < nv; ++i) pts[i] = MPoint(pos[3 * i], pos[3 * i + 1], pos[3 * i + 2]);
            MFnMesh(outObj).setPoints(pts, MSpace::kObject);
        }
        else
        {
            // the triangles of the rest shape (the same law that built the stored topology), else of the input
            std::vector<float> restPos;
            MObject restObj = data.inputValue(aInRest).asMesh();
            MFnMesh fnRest(restObj.isNull() || !restObj.hasFn(MFn::kMesh) ? inObj : restObj);
            if (!restObj.isNull() && (unsigned int)fnRest.numVertices() == nv)
                worldPositions(fnRest, data.inputValue(aRestMatrix).asMatrix(), restPos);
            else
            {
                if (!restObj.isNull()) warning += " the rest shape has another vertex count: the input is triangulated;";
                fnRest.setObject(inObj);
                restPos = pos;
            }
            std::vector<int> tris;
            oz_mesh_surface::triangles(fnRest, restPos.data(), nv, &m_surface, tris);
            const unsigned int nOut = (unsigned int)anchors.size() / 3;
            std::vector<float> meshPos(3 * (size_t)nOut);
            rt->retopo_apply(pos.data(), (int)nv, tris.data(), (int)tris.size(), anchors.data(), weights.data(),
                             lifts.empty() ? nullptr : lifts.data(), (int)nOut, meshPos.data());
            MPointArray pts(nOut);
            for (unsigned int i = 0; i < nOut; ++i) pts[i] = MPoint(meshPos[3 * i], meshPos[3 * i + 1], meshPos[3 * i + 2]);
            const unsigned int nF = (unsigned int)faces.size() / 3;
            MIntArray counts(nF, 3), connects(3 * nF);
            for (unsigned int f = 0; f < nF; ++f)
            {
                connects[3 * f] = faces[3 * f];
                connects[3 * f + 1] = faces[3 * f + (reverse ? 2 : 1)];
                connects[3 * f + 2] = faces[3 * f + (reverse ? 1 : 2)];
            }
            MFnMesh fnNew;
            fnNew.create((int)nOut, (int)nF, pts, counts, connects, outObj, &status);
            CHECK_MSTATUS_AND_RETURN_IT(status);

            // projection kind per vertex (visual feedback, not current): a light vertex takes the kind of its heaviest anchor
            const std::vector<int> kinds = intsOf(data.inputValue(aInHitKind).data());
            if (kinds.size() == nv)
            {
                static const MColor kKindColor[5] = {
                    MColor(0.2f, 0.4f, 1.0f), MColor(0.2f, 0.8f, 0.3f), MColor(1.0f, 0.85f, 0.1f),
                    MColor(1.0f, 0.15f, 0.1f), MColor(0.9f, 0.2f, 0.9f)};
                MFnMesh fnOut(outObj);
                const MString current = fnOut.currentColorSetName();
                MString setName("ozProjectKind");
                fnOut.createColorSetDataMesh(setName);
                fnOut.setCurrentColorSetName(setName);
                const std::vector<double> w(weights.begin(), weights.end());
                std::vector<int> heaviest(nOut);
                rt->anchor_heaviest(anchors.data(), w.data(), (int)nOut, heaviest.data());
                MColorArray colors(nOut);
                MIntArray ids(nOut);
                for (unsigned int i = 0; i < nOut; ++i)
                {
                    const int k = kinds[(size_t)heaviest[i]];
                    colors[i] = kKindColor[(k >= 0 && k < 5) ? k : 2];
                    ids[i] = (int)i;
                }
                fnOut.setVertexColors(colors, ids);
                if (current.length() > 0) fnOut.setCurrentColorSetName(current);
            }
        }

        // Sculpt on the light mesh (fnLight holds the neutral light mesh: its triangulation for the offset mode)
        MFnMesh fnLight(outObj);
        MPointArray lightPts;
        fnLight.getPoints(lightPts, MSpace::kObject);
        std::vector<double> lightPos(3 * (size_t)lightPts.length());
        for (unsigned int i = 0; i < lightPts.length(); ++i)
        {
            lightPos[3 * i] = lightPts[i].x; lightPos[3 * i + 1] = lightPts[i].y; lightPos[3 * i + 2] = lightPts[i].z;
        }
        if (applySculpt(data, fnLight, lightPos, warning))
        {
            for (unsigned int i = 0; i < lightPts.length(); ++i)
                lightPts[i] = MPoint(lightPos[3 * i], lightPos[3 * i + 1], lightPos[3 * i + 2]);
            fnLight.setPoints(lightPts, MSpace::kObject);
        }
    }

    if (!warning.empty() && warning != m_lastWarning)
        MGlobal::displayWarning(MString("[tRetopo] ") + self.c_str() + ":" + warning.c_str());
    m_lastWarning = warning;
    data.outputValue(aOutMesh).setMObject(outObj);
    data.setClean(aOutMesh);
    return MS::kSuccess;
}

bool TRetopoNode::applySculpt(MDataBlock& data, MFnMesh& neutral, std::vector<double>& pos, std::string& warning)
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
        warning += " the sculpt mesh has " + std::to_string(fnSculpt.numVertices()) + " vertices for the " + std::to_string(nv)
                 + " of the light mesh (ignored, sculpt again after a new retopo);";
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

    // offset: the sculpt corrections, captured on the light mesh of the connection, carried onto the current one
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

bool TRetopoNode::closestMap(MDataBlock& data, unsigned int& nRest)
{
    // The closest point of every input vertex at rest on the light mesh laid on the rest shape (no lift): a map painted on the
    // light mesh goes back to the input vertices (docs/theory/fat.rst). Built once per rest shape and stored topology.
    std::vector<float> weights = floatsOf(data.inputValue(aWeights).data());
    std::vector<int> faces = intsOf(data.inputValue(aFaces).data()), anchors = intsOf(data.inputValue(aAnchors).data());
    std::vector<float> noLift;
    MObject restObj = data.inputValue(aInRest).asMesh();
    const bool restIsInput = restObj.isNull() || !restObj.hasFn(MFn::kMesh);
    if (restIsInput) restObj = inputMesh(data);
    const bool haveRest = !restObj.isNull() && restObj.hasFn(MFn::kMesh);
    unsigned int nv = haveRest ? (unsigned int)MFnMesh(restObj).numVertices() : 0;
    nRest = nv;
    std::string warning;
    const bool retopo = haveRest && validRetopo(faces, anchors, weights, noLift, nv, warning);

    if (!retopo)
    {
        m_mapKey.clear(); m_mapIdx.clear(); m_mapW.clear(); m_mapCount = 0;
    }
    else
    {
        const int backend = data.inputValue(aComputeBackend).asShort();
        MFnMesh fnRest(restObj);
        std::vector<float> restPos;
        worldPositions(fnRest, data.inputValue(restIsInput ? aInMatrix : aRestMatrix).asMatrix(), restPos);
        uint64_t h = 1469598103934665603ull;
        auto mixBits = [&h](uint32_t bits) { h = (h ^ bits) * 1099511628211ull; };
        auto mixF = [&mixBits](float f) { uint32_t b; std::memcpy(&b, &f, sizeof(b)); mixBits(b); };
        for (float c : restPos) mixF(c);
        for (int i : faces) mixBits((uint32_t)i);
        for (int i : anchors) mixBits((uint32_t)i);
        for (float w : weights) mixF(w);
        const std::string key = std::to_string(restPos.size()) + "/" + std::to_string(anchors.size()) + "/" + std::to_string(h);
        if (key != m_mapKey)
        {
            m_mapKey = key;
            m_mapIdx.clear(); m_mapW.clear(); m_mapCount = 0;
            const auto* rt = oz_geom_loader::retopo((OzBackend)backend, nv);
            const auto* ft = oz_geom_loader::fat_tools((OzBackend)backend, nv);
            if (rt && ft)
            {
                std::vector<int> tris;
                oz_mesh_surface::triangles(fnRest, restPos.data(), nv, &m_surface, tris);
                const int nLight = (int)anchors.size() / 3;
                std::vector<float> lightPos(3 * (size_t)nLight);
                rt->retopo_apply(restPos.data(), (int)nv, tris.data(), (int)tris.size(), anchors.data(), weights.data(), nullptr,
                                 nLight, lightPos.data());
                std::vector<int> idx(3 * (size_t)nv, 0);
                std::vector<float> w(3 * (size_t)nv, 0.f);
                char err[256] = {};
                if (ft->closest_point_map(lightPos.data(), (int)lightPos.size(), faces.data(), (int)faces.size(), restPos.data(),
                                          (int)restPos.size(), idx.data(), w.data(), nullptr, err, sizeof(err)) == OZ_OK)
                {
                    m_mapIdx = idx;
                    m_mapW.assign(w.begin(), w.end());
                    m_mapCount = nLight;
                }
                else
                    FEM_LOG(std::string("[tRetopo] closest point map: ") + err);
            }
            else
                MGlobal::displayWarning("[tRetopo] OzRetopo.dll / OzFatTools.dll missing: no closest point map");
        }
    }
    return m_mapCount > 0 && m_mapIdx.size() == 3 * (size_t)nv;
}

MStatus TRetopoNode::computeMaps(MDataBlock& data)
{
    // Each map painted on the light mesh, at the resolution of the input (the node before): through the closest point map, or as it is
    // when it already has the input vertex count (no topology: the light mesh is the input)
    unsigned int nv = 0;
    const bool mapped = closestMap(data, nv);
    const auto* ft = mapped ? oz_geom_loader::fat_tools((OzBackend)data.inputValue(aComputeBackend).asShort(), nv) : nullptr;
    std::string warning;
    std::vector<float> idxW(m_mapW.size());
    for (size_t i = 0; i < m_mapW.size(); ++i) idxW[i] = (float)m_mapW[i];
    for (int k = 0; k < kMapCount; ++k)
    {
        MObject obj = data.inputValue(aMaps[k]).data();
        MDoubleArray painted = obj.isNull() || !obj.hasFn(MFn::kDoubleArrayData) ? MDoubleArray() : MFnDoubleArrayData(obj).array();
        // Artisan writes the array up to the last painted vertex: the light vertices past its end are unpainted (1)
        {
            const unsigned int want = mapped ? (unsigned int)m_mapCount : nv;
            if (painted.length() > 0 && painted.length() < want)
            {
                const unsigned int from = painted.length();
                painted.setLength(want);
                for (unsigned int i = from; i < want; ++i) painted[i] = 1.0;
            }
        }
        MDoubleArray out;
        if (painted.length() > 0 && painted.length() == nv && !mapped)
            out = painted;
        else if (painted.length() > 0 && mapped && painted.length() == (unsigned int)m_mapCount)
        {
            if (!ft)
                warning += std::string(" ") + kMapNames[k] + " not given back (OzFatTools.dll missing);";
            else
            {
                std::vector<float> src(painted.length()), dst(nv, 0.f);
                for (unsigned int i = 0; i < painted.length(); ++i) src[i] = (float)painted[i];
                ft->point_map_apply(m_mapIdx.data(), idxW.data(), (int)nv, src.data(), 1, dst.data());
                out.setLength(nv);
                for (unsigned int i = 0; i < nv; ++i) out[i] = dst[i];
            }
        }
        else if (painted.length() > 0)
            warning += std::string(" ") + kMapNames[k] + " has " + std::to_string(painted.length()) + " values for "
                     + std::to_string(mapped ? m_mapCount : (int)nv) + " light vertices (ignored, paint it again);";
        MFnDoubleArrayData fd;
        data.outputValue(aOutMaps[k]).setMObject(fd.create(out));
        data.setClean(aOutMaps[k]);
    }
    if (!warning.empty() && warning != m_lastWarning)
        MGlobal::displayWarning(MString("[tRetopo] ") + MFnDependencyNode(thisMObject()).name() + ":" + warning.c_str());
    if (!warning.empty()) m_lastWarning = warning;
    return MS::kSuccess;
}

int TRetopoNode::adoptMaps(MDGModifier& mod, const MObject& node, const MIntArray& anchors, const MDoubleArray& weights,
                           std::string& warning)
{
    MFnDependencyNode fn(node);
    const MPlug inGeo = fn.findPlug(input, false).elementByLogicalIndex(0).child(inputGeom);
    MPlugArray src;
    inGeo.connectedTo(src, true, false);
    if (src.length() == 0) return 0;
    MFnDependencyNode fnPrev(src[0].node());
    // the input vertex count: the resolution of the maps of the node before
    MObject inObj = inGeo.asMObject();
    const unsigned int nIn = inObj.isNull() || !inObj.hasFn(MFn::kMesh) ? 0u : (unsigned int)MFnMesh(inObj).numVertices();
    const unsigned int nLight = anchors.length() / 3;
    const bool retopo = nLight > 0 && weights.length() == anchors.length();
    const auto* rt = retopo ? oz_geom_loader::retopo((OzBackend)fn.findPlug(aComputeBackend, false).asShort()) : nullptr;
    if (retopo && !rt)
    {
        warning += " OzRetopo.dll missing: maps not carried;";
        return 0;
    }
    std::vector<int> a(anchors.length());
    for (unsigned int i = 0; i < anchors.length(); ++i) a[i] = anchors[i];
    std::vector<double> w(weights.length());
    for (unsigned int i = 0; i < weights.length(); ++i) w[i] = weights[i];
    int written = 0;
    for (int k = 0; k < kMapCount; ++k)
    {
        MPlug prev = fnPrev.findPlug(kMapNames[k], false);
        if (prev.isNull()) continue;
        MObject cur = prev.asMObject();
        MDoubleArray full = cur.isNull() || !cur.hasFn(MFn::kDoubleArrayData) ? MDoubleArray() : MFnDoubleArrayData(cur).array();
        // Artisan writes the array up to the last painted vertex: the vertices past its end are unpainted (1)
        if (full.length() > 0 && full.length() < nIn)
        {
            const unsigned int from = full.length();
            full.setLength(nIn);
            for (unsigned int i = from; i < nIn; ++i) full[i] = 1.0;
        }
        MDoubleArray values;
        if (full.length() > 0 && full.length() != nIn)
        {
            warning += std::string(" ") + fnPrev.name().asChar() + "." + kMapNames[k] + " has " + std::to_string(full.length())
                     + " values for " + std::to_string(nIn) + " vertices: not carried (paint it again on the light mesh);";
        }
        else if (full.length() > 0 && retopo)
        {
            bool valid = true;
            for (size_t i = 0; valid && i < a.size(); ++i) valid = a[i] >= 0 && a[i] < (int)full.length();
            if (valid)
            {
                std::vector<double> in(full.length()), out(nLight);
                for (unsigned int i = 0; i < full.length(); ++i) in[i] = full[i];
                rt->anchor_interpolate(a.data(), w.data(), (int)nLight, in.data(), 1, out.data());
                values = MDoubleArray(out.data(), nLight);
            }
        }
        else
            values = full;
        // never empty (Artisan shows a missing value as 0): an unpainted map is 1 on every light vertex
        if (values.length() == 0)
        {
            const unsigned int n = retopo ? nLight : nIn;
            values = MDoubleArray(n, 1.0);
        }
        MFnDoubleArrayData fd;
        MObject data = fd.create(values);
        mod.newPlugValue(fn.findPlug(aMaps[k], false), data);
        bool painted = false;
        for (unsigned int i = 0; i < full.length() && !painted; ++i) painted = std::abs(full[i] - 1.0) > 1e-6;
        if (painted) ++written;
        // the node before reads the maps given back by this node
        const MPlug out = fn.findPlug(aOutMaps[k], false);
        MPlugArray cur2;
        prev.connectedTo(cur2, true, false);
        if (cur2.length() == 0 || cur2[0] != out)
        {
            if (cur2.length() > 0) mod.disconnect(cur2[0], prev);
            mod.connect(out, prev);
        }
    }
    return written;
}

MStatus TRetopoNode::initialize()
{
    MStatus status;
    MFnTypedAttribute fnTyped;
    MFnNumericAttribute fnNum;
    MFnEnumAttribute fnEnum;
    MFnMatrixAttribute fnMat;
    MFnIntArrayData fnI;
    MFnDoubleArrayData fnD;

    auto meshIn = [&](MObject& attr, const char* name, const char* shortName) {
        attr = fnTyped.create(name, shortName, MFnData::kMesh, MObject::kNullObj, &status);
        fnTyped.setStorable(false); fnTyped.setKeyable(false);
        return addAttribute(attr);
    };
    auto matrixIn = [&](MObject& attr, const char* name, const char* shortName) {
        attr = fnMat.create(name, shortName, MFnMatrixAttribute::kDouble, &status);
        fnMat.setStorable(true); fnMat.setKeyable(false);
        return addAttribute(attr);
    };
    CHECK_MSTATUS_AND_RETURN_IT(meshIn(aInMesh, "inMesh", "imsh"));
    CHECK_MSTATUS_AND_RETURN_IT(matrixIn(aInMatrix, "inMatrix", "imx"));
    CHECK_MSTATUS_AND_RETURN_IT(meshIn(aInRest, "inRest", "irs"));
    CHECK_MSTATUS_AND_RETURN_IT(matrixIn(aRestMatrix, "restMatrix", "rsm"));
    aInLiftLimit = fnTyped.create("inLiftLimit", "ill", MFnData::kDoubleArray, MObject::kNullObj, &status);
    fnTyped.setStorable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInLiftLimit));
    aInHitKind = fnTyped.create("inHitKind", "ihk", MFnData::kIntArray, MObject::kNullObj, &status);
    fnTyped.setStorable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInHitKind));

    const struct { MObject* attr; const char* name; const char* shortName; bool ints; } arrays[] = {
        {&aFaces, "retopoFaces", "rtf", true}, {&aAnchors, "retopoAnchors", "rta", true},
        {&aWeights, "retopoWeights", "rtw", false}, {&aLifts, "retopoLifts", "rtl", false},
        {&aFeatureEdges, "featureEdges", "fte", true}};
    for (const auto& a : arrays)
    {
        MObject def = a.ints ? fnI.create(MIntArray()) : fnD.create(MDoubleArray());
        *a.attr = fnTyped.create(a.name, a.shortName, a.ints ? MFnData::kIntArray : MFnData::kDoubleArray, def, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true); fnTyped.setKeyable(false); fnTyped.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(*a.attr));
    }

    aRatio = fnNum.create("retopoRatio", "rtr", MFnNumericData::kDouble, 3.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(1.0); fnNum.setSoftMax(10.0);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRatio));
    aMethod = fnEnum.create("retopoMethod", "rtm", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("qem", 0);
    fnEnum.addField("isotropic", 1);
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMethod));
    aMinAngle = fnNum.create("retopoMinAngle", "rtn", MFnNumericData::kDouble, 15.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(40.0);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMinAngle));
    aSymmetry = fnEnum.create("retopoSymmetry", "rts", 4, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("off", 0);
    fnEnum.addField("x", 1);
    fnEnum.addField("y", 2);
    fnEnum.addField("z", 3);
    fnEnum.addField("auto", 4);   // symmetric when the input is its own mirror
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSymmetry));
    aSymmetryCenter = fnNum.create("retopoSymmetryCenter", "rsc", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSymmetryCenter));
    aSymmetryTolerance = fnNum.create("retopoSymmetryTolerance", "rst", MFnNumericData::kDouble, 0.01, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSymmetryTolerance));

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

    aReverseNormals = fnNum.create("reverseNormals", "rvn", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aReverseNormals));
    aComputeBackend = fnEnum.create("computeBackend", "cbk", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("cpu", 0);
    fnEnum.addField("gpu", 1);
    fnEnum.addField("auto", 2);
    fnEnum.setStorable(true); fnEnum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aComputeBackend));

    aOutMesh = fnTyped.create("outMesh", "omsh", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutMesh));
    {
        // the maps painted on the light mesh (makePaintable in plugin_main) and given back at the input resolution
        const char* shortNames[kMapCount] = {"dpm", "tnm", "ofm", "rlm"};
        const char* outNames[kMapCount][2] = {{"oDepthMap", "odpm"}, {"oTensionMap", "otnm"}, {"oOffsetMap", "oofm"}, {"oRelaxMap", "orlm"}};
        for (int k = 0; k < kMapCount; ++k)
        {
            MObject def = fnD.create(MDoubleArray());
            aMaps[k] = fnTyped.create(kMapNames[k], shortNames[k], MFnData::kDoubleArray, def, &status);
            CHECK_MSTATUS_AND_RETURN_IT(status);
            fnTyped.setStorable(true); fnTyped.setKeyable(false);
            CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaps[k]));
            aOutMaps[k] = fnTyped.create(outNames[k][0], outNames[k][1], MFnData::kDoubleArray, MObject::kNullObj, &status);
            CHECK_MSTATUS_AND_RETURN_IT(status);
            fnTyped.setStorable(false); fnTyped.setWritable(false);
            CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutMaps[k]));
        }
    }

    // The light mesh follows the input and the stored topology; the closest point map never reads the input mesh (no cycle with
    // the tFatProject that reads it back)
    const MObject meshIns[] = {aInMesh, aInMatrix, aInRest, aRestMatrix, aInHitKind, aFaces, aAnchors, aWeights, aLifts,
                               aReverseNormals, aComputeBackend, aSculpt, aSculptMatrix, aSculptMode, aSculptWeight,
                               aSculptSmoothing, aSculptCapture};
    for (const MObject& in : meshIns)
    {
        attributeAffects(in, aOutMesh);
        attributeAffects(in, outputGeom);
    }
    // input[0]: the geometry of a plain mesh (inMesh not connected)
    attributeAffects(input, aOutMesh);
    attributeAffects(inputGeom, aOutMesh);
    const MObject mapIns[] = {aInRest, aRestMatrix, aFaces, aAnchors, aWeights, aComputeBackend};
    for (int k = 0; k < kMapCount; ++k)
    {
        for (const MObject& in : mapIns) attributeAffects(in, aOutMaps[k]);
        attributeAffects(aMaps[k], aOutMaps[k]);
    }
    return MS::kSuccess;
}

MStatus TRetopoNode::buildRetopo(MObject& faces, MObject& anchors, MObject& weights, MObject& lifts, std::string& report)
{
    MFnDependencyNode fn(thisMObject());
    const auto* rt = oz_geom_loader::retopo((OzBackend)fn.findPlug(aComputeBackend, false).asShort(), (long long)inputVertexCount());
    if (!rt)
    {
        report = "OzRetopo.dll missing";
        return MS::kFailure;
    }
    MObject inObj = inputMesh();
    if (inObj.isNull() || !inObj.hasFn(MFn::kMesh) || MFnMesh(inObj).numVertices() == 0)
    {
        report = "no input mesh (inMesh / input[0] are not connected, or the mesh upstream does not evaluate: a projection that is off or has no target)";
        return MS::kFailure;
    }
    MFnMesh fnIn(inObj);
    std::vector<float> pos, restPos;
    worldPositions(fnIn, matrixOf(MPlug(thisMObject(), aInMatrix).asMObject()), pos);
    if (!restPositions(restPos) || restPos.size() != pos.size()) restPos = pos;
    std::vector<int> tris;
    {
        MObject restObj = MPlug(thisMObject(), aInRest).asMObject();
        MFnMesh fnRest(!restObj.isNull() && restObj.hasFn(MFn::kMesh) && MFnMesh(restObj).numVertices() == fnIn.numVertices()
                           ? restObj : inObj);
        oz_mesh_surface::triangles(fnRest, restPos.data(), pos.size() / 3, &m_surface, tris);
    }

    OzRemeshParams prm;
    rt->default_params(&prm);
    const int method = fn.findPlug(aMethod, false).asShort();
    prm.method = method == 1 ? OZ_REMESH_ISOTROPIC : OZ_REMESH_QEM;
    prm.vertex_ratio = (float)std::max(1.0, fn.findPlug(aRatio, false).asDouble());
    if (prm.method == OZ_REMESH_QEM)
    {
        prm.min_angle_deg = (float)fn.findPlug(aMinAngle, false).asDouble();
        prm.flip_passes = 5;
    }
    // lifted up to the fat thickness above the minimum, never through the outer; without a limit the surface stays on the input
    std::vector<float> limit = floatsOf(MPlug(thisMObject(), aInLiftLimit).asMObject());
    if (limit.size() != pos.size() / 3)
    {
        limit.clear();
        prm.lift = 0;
    }
    std::vector<int> features = intsOf(fn.findPlug(aFeatureEdges, false).asMObject());
    prm.feature_edges = features.empty() ? nullptr : features.data();
    prm.n_feature_edges = (int)features.size();

    // symmetric retopo: mirror map of the rest shape (the input itself is not exactly symmetric)
    std::vector<int> sym;
    const int symAttr = fn.findPlug(aSymmetry, false).asShort();
    const int symAxis = symAttr >= 1 && symAttr <= 3 ? symAttr - 1 : -1;
    const float tol = (float)fn.findPlug(aSymmetryTolerance, false).asDouble();
    bool autoSym = false;
    if (symAttr == 4)
    {
        int ax = -1;
        float center = 0.f;
        sym.resize(restPos.size() / 3);
        if (rt->detect_symmetry(restPos.data(), (int)sym.size(), tol, &ax, &center, sym.data()))
        {
            prm.symmetry_axis = ax;
            prm.symmetry_center = center;
            prm.symmetry_map = sym.data();
            autoSym = true;
        }
        else
            sym.clear();
    }
    if (symAxis >= 0)
    {
        sym.resize(restPos.size() / 3);
        const float center = (float)fn.findPlug(aSymmetryCenter, false).asDouble();
        const int missing = rt->mirror_vertex_map(restPos.data(), (int)sym.size(), restPos.data(), (int)sym.size(), symAxis,
                                                  center, tol, sym.data());
        if (missing > 0)
        {
            report = "symmetric retopo: " + std::to_string(missing) + " vertices have no mirror vertex across "
                   + std::string(1, "xyz"[symAxis]) + " = " + std::to_string(center)
                   + " (raise retopoSymmetryTolerance, or the mesh is not symmetric)";
            return MS::kFailure;
        }
        prm.symmetry_axis = symAxis;
        prm.symmetry_center = center;
        prm.symmetry_map = sym.data();
    }

    OzRemeshResult res = {};
    char err[512] = {};
    const auto t0 = std::chrono::steady_clock::now();
    const float* lim = limit.empty() ? nullptr : limit.data();
    OzResult r = rt->remesh_fixed_border(pos.data(), (int)pos.size(), tris.data(), (int)tris.size(), lim, &prm, &res, err, sizeof(err));
    std::string symNote = prm.symmetry_axis >= 0
        ? std::string(", symmetric across ") + "xyz"[prm.symmetry_axis] + " = " + std::to_string(prm.symmetry_center) : "";
    if (r == OZ_ERR_INVALID_INPUT && autoSym)
    {
        // symmetric input the symmetric remesh refuses (no central edge loop): plain retopo
        symNote = std::string(", symmetric input but ") + err + ": plain retopo";
        rt->free_remesh_result(&res);
        prm.symmetry_axis = -1;
        prm.symmetry_map = nullptr;
        r = rt->remesh_fixed_border(pos.data(), (int)pos.size(), tris.data(), (int)tris.size(), lim, &prm, &res, err, sizeof(err));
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
    report = std::to_string(pos.size() / 3) + " -> " + std::to_string(res.n_anchors / 3) + " vertices ("
           + (prm.method == OZ_REMESH_QEM ? "qem" : "isotropic") + ", " + std::to_string(res.n_fixed)
           + " border vertices kept, " + std::to_string(res.n_triangles / 3) + " triangles, max lift "
           + std::to_string(res.max_lift) + " cm, " + std::to_string(res.fold_count) + " folded, "
           + std::to_string((int)ms) + " ms" + symNote + (rt->gpu ? ", gpu" : "") + ")";
    rt->free_remesh_result(&res);
    return MS::kSuccess;
}
