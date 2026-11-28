#include "TPartNode.h"
#include "GeoData.h"
#include "FEMLog.h"
#include "OzPartRules.h"

#include <maya/MFnMesh.h>
#include <maya/MFnMeshData.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MFnMatrixAttribute.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MDagPath.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MPointArray.h>
#include <maya/MIntArray.h>
#include <maya/MFloatArray.h>
#include <maya/MMatrix.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MGlobal.h>

#include <vector>

MTypeId TPartNode::typeId   = MTypeId(0x0012771E);
MString TPartNode::typeName = "tPart";

MObject TPartNode::aPart;
MObject TPartNode::aPartMesh;
MObject TPartNode::aPartMatrix;
MObject TPartNode::aPartCounts;
MObject TPartNode::aOutMesh;
MObject TPartNode::aOutPartInfo;

void* TPartNode::creator() { return new TPartNode(); }

// Full DAG path of the transform of the shape feeding `plug` ("" when not connected to a DAG node).
static std::string transformPathOf(const MPlug& plug)
{
    MPlugArray sources;
    plug.connectedTo(sources, true, false);
    if (sources.length() == 0 || !sources[0].node().hasFn(MFn::kDagNode)) return std::string();
    MDagPath path;
    if (MDagPath::getAPathTo(sources[0].node(), path) != MS::kSuccess) return std::string();
    path.pop();
    return path.fullPathName().asChar();
}

void TPartNode::warnOnce(const std::string& reason)
{
    if (reason == m_warning) return;
    // Nothing reads the combined mesh (body being taken down: undo, remove): no message, and the problem is not recorded
    if (!reason.empty() && !MFnDependencyNode(thisMObject()).findPlug(aOutMesh, false).isConnected()) return;
    m_warning = reason;
    if (reason.empty()) return;
    MGlobal::displayError(MString("[tPart] ") + MFnDependencyNode(thisMObject()).name() + ": " + reason.c_str()
                          + " - the body is disabled (reconnect the part or rebuild the body)");
}

MStatus TPartNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutMesh && plug != aOutPartInfo)
        return MS::kUnknownParameter;

    MStatus status;
    MFnDependencyNode fnSelf(thisMObject());
    const MPlug partArr = fnSelf.findPlug(aPart, false);

    // Counts stored when the body was built (empty = not checked)
    std::vector<int> expected;
    {
        MObject cObj = data.inputValue(aPartCounts).data();
        if (!cObj.isNull())
        {
            const MIntArray c = MFnIntArrayData(cObj).array();
            for (unsigned int i = 0; i < c.length(); ++i) expected.push_back(c[i]);
        }
    }

    // --- Concatenate the parts in logical index order ---
    MPointArray points;
    MIntArray polyCounts, polyConnects;
    MFloatArray us, vs;                 // UVs of the parts, kept only when every part has them on every face
    MIntArray uvCounts, uvIds;
    bool allUv = true;
    std::vector<std::string> paths;

    // Pass 1: what every part is (logical index, connected to a mesh shape, vertex count); oz_part::layout places them
    struct PartRead { unsigned int idx; MObject mesh; MMatrix matrix; };
    std::vector<PartRead> read;
    std::vector<oz_part::PartIn> partIn;
    MArrayDataHandle partsH = data.inputArrayValue(aPart);
    const unsigned int nParts = partsH.elementCount();
    for (unsigned int e = 0; e < nParts; ++e, partsH.next())
    {
        MDataHandle elemH = partsH.inputValue();
        const unsigned int idx = partsH.elementIndex();
        const MObject partMesh = elemH.child(aPartMesh).asMesh();
        // A part must come from a mesh shape: when a mesh with construction history is deleted, Maya reconnects its
        // history (polySphere.output...) to the inputs its Orig fed, which would simulate a mesh that no longer exists
        MPlugArray src;
        partArr.elementByLogicalIndex(idx).child(aPartMesh).connectedTo(src, true, false);
        oz_part::PartIn in;
        in.index     = (int)idx;
        in.connected = !(partMesh.isNull() || src.length() == 0 || !src[0].node().hasFn(MFn::kMesh));
        if (in.connected) in.n_vertices = MFnMesh(partMesh).numVertices();
        partIn.push_back(in);
        read.push_back({idx, partMesh, in.connected ? elemH.child(aPartMatrix).asMatrix() : MMatrix()});
    }
    const oz_part::Layout layout = oz_part::layout(partIn, expected);
    const std::string problem = layout.problem;
    std::vector<int> offsets = layout.offsets, counts = layout.counts;

    // Pass 2: the combined mesh of the connected parts, at the offsets of the layout
    for (size_t k = 0; k < read.size(); ++k)
    {
        if (!partIn[k].connected) continue;
        const unsigned int idx = read[k].idx;
        MFnMesh fnMesh(read[k].mesh);
        const MMatrix m = read[k].matrix;
        const int base = (int)points.length();
        MPointArray pts;
        fnMesh.getPoints(pts, MSpace::kObject);
        for (unsigned int i = 0; i < pts.length(); ++i) points.append(pts[i] * m);
        MIntArray pc, pv;
        fnMesh.getVertices(pc, pv);
        for (unsigned int i = 0; i < pc.length(); ++i) polyCounts.append(pc[i]);
        for (unsigned int i = 0; i < pv.length(); ++i) polyConnects.append(pv[i] + base);
        MFloatArray pu, pvv;
        MIntArray puc, pui;
        fnMesh.getUVs(pu, pvv);
        fnMesh.getAssignedUVs(puc, pui);
        if (pui.length() != pv.length() || pu.length() == 0)
            allUv = false;
        else
        {
            const int uvBase = (int)us.length();
            for (unsigned int i = 0; i < pu.length(); ++i) { us.append(pu[i]); vs.append(pvv[i]); }
            for (unsigned int i = 0; i < puc.length(); ++i) uvCounts.append(puc[i]);
            for (unsigned int i = 0; i < pui.length(); ++i) uvIds.append(pui[i] + uvBase);
        }
        paths.push_back(transformPathOf(partArr.elementByLogicalIndex(idx).child(aPartMesh)));
    }
    warnOnce(problem);
    if (!allUv) { us.clear(); vs.clear(); uvCounts.clear(); uvIds.clear(); }
    if (problem.empty())
    {
        m_lastPoints = points; m_lastPolyCounts = polyCounts; m_lastPolyConnects = polyConnects;
        m_lastU = us; m_lastV = vs; m_lastUvCounts = uvCounts; m_lastUvIds = uvIds;
        m_lastPaths = paths; m_lastOffsets = offsets; m_lastCounts = counts;
    }
    else if (m_lastPoints.length() > 0)
    {
        // a part is missing: the sim mesh keeps the combined mesh of the last valid state (maps stay aligned)
        points = m_lastPoints; polyCounts = m_lastPolyCounts; polyConnects = m_lastPolyConnects;
        us = m_lastU; vs = m_lastV; uvCounts = m_lastUvCounts; uvIds = m_lastUvIds;
        paths = m_lastPaths; offsets = m_lastOffsets; counts = m_lastCounts;
    }

    // --- Combined mesh ---
    MFnMeshData fnMeshData;
    MObject meshData = fnMeshData.create(&status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    if (points.length() > 0 && polyCounts.length() > 0)
    {
        MFnMesh fnOut;
        fnOut.create(points.length(), polyCounts.length(), points, polyCounts, polyConnects, meshData, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        if (us.length() > 0)
        {
            fnOut.setUVs(us, vs);
            fnOut.assignUVs(uvCounts, uvIds);
        }
    }
    data.outputValue(aOutMesh).setMObject(meshData);
    data.setClean(aOutMesh);

    // --- Part ranges ---
    MFnPluginData fnInfo;
    fnInfo.create(GeoData::kTypeId, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    GeoData* gd = static_cast<GeoData*>(fnInfo.data());
    gd->payload.name          = fnSelf.name().asChar();
    gd->payload.part_paths    = paths;
    gd->payload.part_offsets  = offsets;
    gd->payload.part_counts   = counts;
    gd->payload.tissue_enable = problem.empty();
    data.outputValue(aOutPartInfo).setMPxData(gd);
    data.setClean(aOutPartInfo);
    return MS::kSuccess;
}

MStatus TPartNode::initialize()
{
    MFnTypedAttribute    fnTyped;
    MFnMatrixAttribute   fnMat;
    MFnCompoundAttribute fnComp;
    MStatus              status;

    aPartMesh = fnTyped.create("iPartMesh", "ipm", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    aPartMatrix = fnMat.create("iPartMatrix", "ipmx", MFnMatrixAttribute::kDouble, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMat.setStorable(false); fnMat.setWritable(true);
    aPart = fnComp.create("iPart", "ipt", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnComp.addChild(aPartMesh);
    fnComp.addChild(aPartMatrix);
    fnComp.setArray(true);
    fnComp.setIndexMatters(true);
    fnComp.setStorable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPart));

    aPartCounts = fnTyped.create("partCounts", "pct", MFnData::kIntArray, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(true); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPartCounts));

    aOutMesh = fnTyped.create("outMesh", "om", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutMesh));

    aOutPartInfo = fnTyped.create("oPartInfo", "opi", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutPartInfo));

    for (const MObject& in : {aPart, aPartMesh, aPartMatrix, aPartCounts})
    {
        attributeAffects(in, aOutMesh);
        attributeAffects(in, aOutPartInfo);
    }
    return MS::kSuccess;
}
