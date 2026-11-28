#include "TSplitNode.h"
#include "GeoData.h"
#include "FEMLog.h"

#include <maya/MFnMesh.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MItGeometry.h>
#include <maya/MPointArray.h>
#include <maya/MMatrix.h>
#include <maya/MGlobal.h>

#include <string>

MTypeId TSplitNode::typeId   = MTypeId(0x0012771F);
MString TSplitNode::typeName = "tSplit";

MObject TSplitNode::aSimMesh;
MObject TSplitNode::aPartInfo;
MObject TSplitNode::aPartIndex;

void* TSplitNode::creator() { return new TSplitNode(); }

MStatus TSplitNode::deform(MDataBlock& data, MItGeometry& iter, const MMatrix& localToWorld, unsigned int /*multiIndex*/)
{
    const std::string name = MFnDependencyNode(thisMObject()).name().asChar();
    auto fail = [&](const std::string& why)
    {
        if (why != m_warning && !why.empty())
            MGlobal::displayWarning(MString("[tSplit] ") + name.c_str() + ": " + why.c_str() + " - mesh left as it is");
        m_warning = why;
        return MS::kSuccess;
    };

    const MObject infoObj = data.inputValue(aPartInfo).data();
    if (infoObj.isNull() || infoObj.apiType() != MFn::kPluginData) return fail("");
    const GeoData* info = static_cast<const GeoData*>(MFnPluginData(infoObj).data());
    const int part = data.inputValue(aPartIndex).asInt();
    if (!info || part < 0 || (size_t)part >= info->payload.part_counts.size())
        return fail("part " + std::to_string(part) + " not in the tPart");
    const int offset = info->payload.part_offsets[(size_t)part];
    const int count  = info->payload.part_counts[(size_t)part];

    const MObject simObj = data.inputValue(aSimMesh).asMesh();
    if (simObj.isNull()) return fail("");
    MFnMesh fnSim(simObj);
    if (offset < 0 || offset + count > fnSim.numVertices()) return fail("the sim mesh is smaller than the part range");
    if ((int)iter.exactCount() != count)
        return fail("the mesh has " + std::to_string(iter.exactCount()) + " vertices, " + std::to_string(count) + " expected");
    m_warning.clear();

    MPointArray simPts;
    fnSim.getPoints(simPts, MSpace::kObject);
    const MMatrix worldToLocal = localToWorld.inverse();
    for (iter.reset(); !iter.isDone(); iter.next())
        iter.setPosition(simPts[(unsigned int)(offset + iter.index())] * worldToLocal);
    return MS::kSuccess;
}

MStatus TSplitNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MStatus             status;

    aSimMesh = fnTyped.create("iSimMesh", "ism", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSimMesh));

    aPartInfo = fnTyped.create("iPartInfo", "ipi", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPartInfo));

    aPartIndex = fnNum.create("partIndex", "pix", MFnNumericData::kInt, 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPartIndex));

    for (const MObject& in : {aSimMesh, aPartInfo, aPartIndex})
        attributeAffects(in, outputGeom);
    return MS::kSuccess;
}
