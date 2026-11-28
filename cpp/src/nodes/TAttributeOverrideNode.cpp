#include "TAttributeOverrideNode.h"
#include "DriverData.h"
#include "OzOverrideAttrs.h"
#include "OzOverrideController.h"

#include <maya/MFnAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnStringData.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MDataHandle.h>
#include <maya/MNodeMessage.h>

#include <algorithm>
#include <cstdio>
#include <string>

MTypeId TAttributeOverrideNode::typeId   = MTypeId(0x00127720);
MString TAttributeOverrideNode::typeName = "tAttributeOverride";

MObject TAttributeOverrideNode::aWeight;
MObject TAttributeOverrideNode::aOutOverride;
MObject TAttributeOverrideNode::aOutInfo;

void* TAttributeOverrideNode::creator() { return new TAttributeOverrideNode(); }

void TAttributeOverrideNode::postConstructor()
{
    MObject self = thisMObject();
    m_deleteCb = MNodeMessage::addNodeAboutToDeleteCallback(self, oz_override_controller::onOverrideAboutToDelete, nullptr);
}

TAttributeOverrideNode::~TAttributeOverrideNode()
{
    if (m_deleteCb != 0) MMessage::removeCallback(m_deleteCb);
}

// A dynamic attribute (an entry) changed: the outputs are stale. The static attributes are covered by attributeAffects.
MStatus TAttributeOverrideNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    if (plug.isDynamic())
    {
        plugArray.append(MPlug(thisMObject(), aOutOverride));
        plugArray.append(MPlug(thisMObject(), aOutInfo));
    }
    return MPxNode::setDependentsDirty(plug, plugArray);
}

MStatus TAttributeOverrideNode::compute(const MPlug& plug, MDataBlock& data)
{
    const bool wantInfo = plug.attribute() == aOutInfo;
    if (plug.attribute() != aOutOverride && !wantInfo)
        return MS::kUnknownParameter;

    MStatus status;
    const MObject thisNode = thisMObject();
    const MFnDependencyNode fnNode(thisNode);

    oz_driver::Driver rec;
    rec.name = fnNode.absoluteName().asChar();
    if (!rec.name.empty() && rec.name[0] == ':') rec.name.erase(0, 1);
    rec.kind   = oz_driver::kOverride;
    rec.weight = std::min(1.0, std::max(0.0, data.inputValue(aWeight).asDouble()));

    // Entries: the dynamic attributes whose name is in the table, in the table order (stable whatever the creation order)
    std::vector<std::string> ignored;
    std::vector<oz_driver::Entry> found;
    for (unsigned int i = 0; i < fnNode.attributeCount(); ++i)
    {
        const MObject attr = fnNode.attribute(i);
        const MFnAttribute fnAttr(attr);
        if (!fnAttr.isDynamic()) continue;
        const std::string name = fnAttr.name().asChar();
        const int id = oz_override::attrIdFromDynamicName(name);
        if (id < 0) { ignored.push_back(name); continue; }
        found.push_back({id, data.inputValue(attr).asDouble()});
    }
    std::sort(found.begin(), found.end(), [](const oz_driver::Entry& a, const oz_driver::Entry& b) { return a.attr < b.attr; });
    rec.entries = found;

    if (wantInfo)
    {
        auto num = [](double v) { char b[48]; std::snprintf(b, sizeof(b), "%.9g", v); return std::string(b); };
        std::string out = "name=" + rec.name + "\nkind=override\nweight=" + num(rec.weight) + "\n";
        for (const oz_driver::Entry& e : rec.entries)
            out += "entry=" + oz_override::dynamicName(e.attr) + "=" + num(e.value) + "\n";
        for (const std::string& n : ignored)
            out += "ignored=" + n + "\n";
        data.outputValue(aOutInfo).setString(MString(out.c_str()));
        data.setClean(plug);
        return MS::kSuccess;
    }

    MFnPluginData fnOut;
    MObject outObj = fnOut.create(DriverData::kTypeId, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    DriverData* out = static_cast<DriverData*>(fnOut.data(&status));
    CHECK_MSTATUS_AND_RETURN_IT(status);
    out->record = std::move(rec);
    out->self   = MObjectHandle(thisNode);

    data.outputValue(aOutOverride).setMPxData(out);
    data.setClean(plug);
    return MS::kSuccess;
}

MStatus TAttributeOverrideNode::initialize()
{
    MFnNumericAttribute fnNum;
    MFnTypedAttribute   fnTyped;
    MStatus             status;

    aWeight = fnNum.create("weight", "wgt", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aWeight));

    aOutOverride = fnTyped.create("oOverride", "oOv", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutOverride));

    {
        MFnStringData fnStr;
        MObject emptyText = fnStr.create("");
        aOutInfo = fnTyped.create("oOverrideInfo", "oOvi", MFnData::kString, emptyText, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutInfo));
    }

    CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(aWeight, aOutOverride));
    CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(aWeight, aOutInfo));
    return MS::kSuccess;
}
