#include "TFieldAdaptorNode.h"

#include <maya/MFnMessageAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MUuid.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>

#include <algorithm>
#include <utility>

MTypeId TFieldAdaptorNode::typeId   = MTypeId(0x0012770F);
MString TFieldAdaptorNode::typeName = "tFieldAdaptor";

MObject TFieldAdaptorNode::aField;
MObject TFieldAdaptorNode::aIsNormal;
MObject TFieldAdaptorNode::aOutField;

void* TFieldAdaptorNode::creator() { return new TFieldAdaptorNode(); }

MStatus TFieldAdaptorNode::compute(const MPlug& /*plug*/, MDataBlock& /*data*/)
{
    return MS::kUnknownParameter;
}

MStatus TFieldAdaptorNode::initialize()
{
    MFnMessageAttribute fnMsg;
    MFnNumericAttribute fnNum;
    MStatus status;

    aField = fnMsg.create("field", "fld", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aField));

    aIsNormal = fnNum.create("isNormal", "isn", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aIsNormal));

    aOutField = fnMsg.create("outField", "ofd", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutField));

    return MS::kSuccess;
}

void TFieldAdaptorNode::collectAdaptorNames(const MObject& node, const MObject& fieldsAttr, std::vector<std::string>& out)
{
    out.clear();
    MPlug arr(node, fieldsAttr);
    std::vector<std::pair<unsigned int, std::string>> found;
    for (unsigned int i = 0; i < arr.numElements(); ++i)
    {
        MPlug el = arr.elementByPhysicalIndex(i);
        MPlugArray srcs;
        el.connectedTo(srcs, true, false);
        if (srcs.length() == 0) continue;
        MObject src = srcs[0].node();
        if (MFnDependencyNode(src).typeId() != typeId) continue;
        // the uuid, not the name: a rename of the adaptor keeps the field applied (resolved through MUuid by the solver shape)
        found.emplace_back(el.logicalIndex(), std::string(MFnDependencyNode(src).uuid().asString().asChar()));
    }
    std::sort(found.begin(), found.end());
    for (const auto& f : found) out.push_back(f.second);
}
