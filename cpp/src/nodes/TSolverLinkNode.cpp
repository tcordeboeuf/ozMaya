#include "TSolverLinkNode.h"
#include "LinkData.h"
#include "SofaSolverShapeNode.h"
#include "OzLinkRules.h"

#include <maya/MFnDependencyNode.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnMessageAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnStringData.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MDataHandle.h>
#include <maya/MPlugArray.h>
#include <maya/MUuid.h>

#include <algorithm>
#include <cstdio>
#include <string>

MTypeId TSolverLinkNode::typeId   = MTypeId(0x00127724);
MString TSolverLinkNode::typeName = "tSolverLink";

MObject TSolverLinkNode::aSolverA;
MObject TSolverLinkNode::aSolverB;
MObject TSolverLinkNode::aEnable;
MObject TSolverLinkNode::aContactWeight;
MObject TSolverLinkNode::aActivationFrame;
MObject TSolverLinkNode::aRampFrames;
MObject TSolverLinkNode::aYieldA;
MObject TSolverLinkNode::aYieldB;
MObject TSolverLinkNode::aStiffnessScale;
MObject TSolverLinkNode::aMaxContactLength;
MObject TSolverLinkNode::aArmDepth;
MObject TSolverLinkNode::aContactRunup;
MObject TSolverLinkNode::aStartFrameA;
MObject TSolverLinkNode::aStartFrameB;
MObject TSolverLinkNode::aExtrapolate;
MObject TSolverLinkNode::aColliderMode;
MObject TSolverLinkNode::aRelaxation;
MObject TSolverLinkNode::aSetsA;
MObject TSolverLinkNode::aSetsB;
MObject TSolverLinkNode::aSyncConnections;
MObject TSolverLinkNode::aOutLink;
MObject TSolverLinkNode::aOutInfo;

void* TSolverLinkNode::creator() { return new TSolverLinkNode(); }

// Identity (oz_link::nodeIdentity: UUID, + name when referenced) of the node connected to a message input ("" when not
// connected). Reads the graph structure only: no output of the solver is evaluated.
static std::string uuidOfSource(const MObject& self, const MObject& messageAttr)
{
    MPlugArray srcs;
    MPlug(self, messageAttr).connectedTo(srcs, true, false);
    // an unloaded reference leaves its reference node on the connection: not a solver, the side stays empty
    if (srcs.length() == 0 || MFnDependencyNode(srcs[0].node()).typeId() != SofaSolverShapeNode::typeId) return std::string();
    return oz_link::nodeIdentity(srcs[0].node());
}

MStatus TSolverLinkNode::compute(const MPlug& plug, MDataBlock& data)
{
    const bool wantInfo = plug.attribute() == aOutInfo;
    if (plug.attribute() != aOutLink && !wantInfo)
        return MS::kUnknownParameter;

    MStatus status;
    const MObject thisNode = thisMObject();
    const MFnDependencyNode fnNode(thisNode);

    LinkPayload rec;
    rec.name = fnNode.absoluteName().asChar();
    if (!rec.name.empty() && rec.name[0] == ':') rec.name.erase(0, 1);
    rec.uuid             = oz_link::nodeIdentity(thisNode);
    rec.uuidA            = uuidOfSource(thisNode, aSolverA);
    rec.uuidB            = uuidOfSource(thisNode, aSolverB);
    // the clamps of the attributes are oz_link_rules::resolve (OzLinkRules.h), the rule OzSim.dll exports (oz_law_link_fields)
    oz_link_rules::LinkRaw raw;
    raw.enable                  = data.inputValue(aEnable).asBool();
    raw.contact_weight          = data.inputValue(aContactWeight).asDouble();
    raw.activation_frame        = data.inputValue(aActivationFrame).asDouble();
    raw.ramp_frames             = data.inputValue(aRampFrames).asInt();
    raw.contact_runup           = data.inputValue(aContactRunup).asInt();
    raw.start_frame_a_connected = MPlug(thisMObject(), aStartFrameA).isDestination();
    raw.start_frame_b_connected = MPlug(thisMObject(), aStartFrameB).isDestination();
    if (raw.start_frame_a_connected) raw.start_frame_a = data.inputValue(aStartFrameA).asDouble();
    if (raw.start_frame_b_connected) raw.start_frame_b = data.inputValue(aStartFrameB).asDouble();
    raw.yield_a                 = data.inputValue(aYieldA).asDouble();
    raw.yield_b                 = data.inputValue(aYieldB).asDouble();
    raw.stiffness_scale         = data.inputValue(aStiffnessScale).asDouble();
    raw.max_contact_length      = data.inputValue(aMaxContactLength).asDouble();
    raw.arm_depth               = data.inputValue(aArmDepth).asDouble();
    raw.extrapolate             = data.inputValue(aExtrapolate).asBool();
    raw.collider_mode           = (int)data.inputValue(aColliderMode).asShort();
    raw.relaxation              = data.inputValue(aRelaxation).asDouble();
    const oz_link_rules::LinkFields lf = oz_link_rules::resolve(raw);
    rec.enable           = lf.enable;
    rec.contactWeight    = lf.contact_weight;
    rec.activationFrame  = lf.activation_frame;
    rec.rampFrames       = lf.ramp_frames;
    rec.contactRunup     = lf.contact_runup;
    rec.startFrameA      = lf.start_frame_a;
    rec.startFrameB      = lf.start_frame_b;
    rec.yieldA           = lf.yield_a;
    rec.yieldB           = lf.yield_b;
    rec.stiffnessScale   = lf.stiffness_scale;
    rec.maxContactLength = lf.max_contact_length;
    rec.armDepth         = lf.arm_depth;
    rec.extrapolate      = lf.extrapolate;
    rec.colliderMode     = lf.collider_mode;
    rec.relaxation       = lf.relaxation;
    rec.setsA            = data.inputValue(aSetsA).asString().asChar();
    rec.setsB            = data.inputValue(aSetsB).asString().asChar();

    if (wantInfo)
    {
        auto num = [](double v) { char b[48]; std::snprintf(b, sizeof(b), "%.9g", v); return std::string(b); };
        std::string out = "name=" + rec.name + "\nuuid=" + rec.uuid + "\nuuidA=" + rec.uuidA + "\nuuidB=" + rec.uuidB
            + "\nenable=" + (rec.enable ? "1" : "0") + "\ncontactWeight=" + num(rec.contactWeight)
            + "\nactivationFrame=" + num(rec.activationFrame) + "\nrampFrames=" + std::to_string(rec.rampFrames)
            + "\nyieldA=" + num(rec.yieldA) + "\nyieldB=" + num(rec.yieldB) + "\nstiffnessScale=" + num(rec.stiffnessScale)
            + "\nmaxContactLength=" + num(rec.maxContactLength) + "\nextrapolate=" + (rec.extrapolate ? "1" : "0")
            + "\ncolliderMode=" + std::to_string(rec.colliderMode)
            + "\nrelaxation=" + num(rec.relaxation) + "\nsetsA=" + rec.setsA + "\nsetsB=" + rec.setsB + "\n";
        data.outputValue(aOutInfo).setString(MString(out.c_str()));
        data.setClean(plug);
        return MS::kSuccess;
    }

    MFnPluginData fnOut;
    MObject outObj = fnOut.create(LinkData::kTypeId, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    LinkData* out = static_cast<LinkData*>(fnOut.data(&status));
    CHECK_MSTATUS_AND_RETURN_IT(status);
    out->record = std::move(rec);

    data.outputValue(aOutLink).setMPxData(out);
    data.setClean(plug);
    return MS::kSuccess;
}

MStatus TSolverLinkNode::initialize()
{
    MFnNumericAttribute fnNum;
    MFnTypedAttribute   fnTyped;
    MFnMessageAttribute fnMsg;
    MFnStringData       fnStr;
    MStatus             status;

    // Solver identity by connection: sofaSolverShape.message -> solverA / solverB
    aSolverA = fnMsg.create("solverA", "sla", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSolverA));
    aSolverB = fnMsg.create("solverB", "slb", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSolverB));

    aEnable = fnNum.create("enable", "en", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aEnable));

    aContactWeight = fnNum.create("contactWeight", "cw", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactWeight));

    aActivationFrame = fnNum.create("activationFrame", "af", MFnNumericData::kDouble, -1e9, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aActivationFrame));

    aRampFrames = fnNum.create("rampFrames", "rf", MFnNumericData::kInt, 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRampFrames));

    // frames: contact stiffness ramp from the first frame the link acts (both solvers past their first step, past activationFrame)
    aContactRunup = fnNum.create("contactRunup", "crn", MFnNumericData::kInt, 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactRunup));

    // start frames of the two solvers (tSolverTransform.startFrame, connected by fem -link): origin of the contact runup
    aStartFrameA = fnNum.create("startFrameA", "sfa", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStartFrameA));
    aStartFrameB = fnNum.create("startFrameB", "sfb", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStartFrameB));

    aYieldA = fnNum.create("yieldA", "ya", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aYieldA));

    aYieldB = fnNum.create("yieldB", "yb", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aYieldB));

    aStiffnessScale = fnNum.create("stiffnessScale", "ss", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStiffnessScale));

    // meters of the solver transform, 0 = the maxContactLength of the solver
    aMaxContactLength = fnNum.create("maxContactLength", "mcl", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaxContactLength));

    // meters of the solver transform: at the activation, a point inside the other creature by more than this ignores it until
    // it leaves it (armed later); a shallower one gets a contact at once
    aArmDepth = fnNum.create("armDepth", "ard", MFnNumericData::kDouble, 0.01, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aArmDepth));

    aExtrapolate = fnNum.create("extrapolate", "extr", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aExtrapolate));

    // structural (changes the colliders built for the link): not keyable, applied at the next rebuild / restart
    {
        MFnEnumAttribute fnEnum;
        aColliderMode = fnEnum.create("colliderMode", "clm", 1, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnEnum.addField("perBody", 0);
        fnEnum.addField("perLink", 1);
        fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aColliderMode));
    }

    // where a vertex of the other surface turned back, it is seen at x(N-1) - relaxation (x(N-1) - x(N-2)): damps the
    // frame-to-frame alternation of two bodies resting on each other (both solvers push the whole overlap away at once);
    // 0 = the raw lagged coupling
    aRelaxation = fnNum.create("relaxation", "rlx", MFnNumericData::kDouble, 0.5, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRelaxation));

    {
        const MObject empty = fnStr.create("");
        aSetsA = fnTyped.create("setsA", "sta", MFnData::kString, empty, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSetsA));
        aSetsB = fnTyped.create("setsB", "stb", MFnData::kString, empty, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSetsB));
        // bookkeeping of fem -link: not an input of the output
        aSyncConnections = fnTyped.create("syncConnections", "syc", MFnData::kString, empty, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true); fnTyped.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSyncConnections));
    }

    aOutLink = fnTyped.create("oLink", "oLk", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutLink));

    {
        const MObject empty = fnStr.create("");
        aOutInfo = fnTyped.create("oLinkInfo", "oLki", MFnData::kString, empty, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutInfo));
    }

    const MObject inputs[] = {
        aSolverA, aSolverB, aEnable, aContactWeight, aActivationFrame, aRampFrames, aContactRunup, aStartFrameA, aStartFrameB,
        aYieldA, aYieldB,
        aStiffnessScale, aMaxContactLength, aArmDepth, aExtrapolate, aColliderMode, aRelaxation, aSetsA, aSetsB
    };
    for (const MObject& a : inputs)
    {
        CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(a, aOutLink));
        CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(a, aOutInfo));
    }
    return MS::kSuccess;
}
