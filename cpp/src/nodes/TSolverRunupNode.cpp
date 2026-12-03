#include "TSolverRunupNode.h"
#include "OzStrokeText.h"
#include "OzSimFrameRules.h"

#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MPlug.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MVector.h>
#include <maya/MDagPath.h>
#include <maya/MUIDrawManager.h>
#include <maya/MFrameContext.h>
#include <maya/MHWGeometryUtilities.h>

#include <algorithm>
#include <cstdio>

MTypeId TSolverRunupNode::typeId               = MTypeId(0x00127716);
MString TSolverRunupNode::typeName             = "tSolverRunup";
MString TSolverRunupNode::drawDbClassification = "drawdb/geometry/tSolverRunup";

MObject TSolverRunupNode::aRunupWeight;
MObject TSolverRunupNode::aAffectInertialDamping;
MObject TSolverRunupNode::aAffectSolverGravity;
MObject TSolverRunupNode::aAffectRestShapeEnvelope;
MObject TSolverRunupNode::aAffectRestScaleEnvelope;
MObject TSolverRunupNode::aAffectPressureEnvelope;
MObject TSolverRunupNode::aAffectSurfaceTensionEnvelope;
MObject TSolverRunupNode::aAffectFiberExcitation;
MObject TSolverRunupNode::aAffectIntegratorHistory;
MObject TSolverRunupNode::aRunupInertialLaw;
MObject TSolverRunupNode::aSolverTeleport;
MObject TSolverRunupNode::aEnableDampingProbes;
MObject TSolverRunupNode::aInertialDampingMultiplier;
MObject TSolverRunupNode::aSolverGravityMultiplier;
MObject TSolverRunupNode::aRestShapeEnvelopeMultiplier;
MObject TSolverRunupNode::aRestScaleEnvelopeMultiplier;
MObject TSolverRunupNode::aPressureEnvelopeMultiplier;
MObject TSolverRunupNode::aSurfaceTensionEnvelopeMultiplier;
MObject TSolverRunupNode::aFiberExcitationMultiplier;
MObject TSolverRunupNode::aIntegratorHistoryMultiplier;
MObject TSolverRunupNode::aInertialDampingRemapMin;
MObject TSolverRunupNode::aInertialDampingRemapMax;
MObject TSolverRunupNode::aSize;
MObject TSolverRunupNode::aColor;
MObject TSolverRunupNode::aOutRunup;
MObject TSolverRunupNode::aOutInertialDampingWeight;
MObject TSolverRunupNode::aOutSolverGravityWeight;
MObject TSolverRunupNode::aOutRestShapeEnvelopeWeight;
MObject TSolverRunupNode::aOutRestScaleEnvelopeWeight;
MObject TSolverRunupNode::aOutPressureEnvelopeWeight;
MObject TSolverRunupNode::aOutSurfaceTensionEnvelopeWeight;
MObject TSolverRunupNode::aOutFiberExcitationWeight;
MObject TSolverRunupNode::aOutIntegratorHistoryWeight;
MObject TSolverRunupNode::aOutInertialDampingRemapMin;
MObject TSolverRunupNode::aOutInertialDampingRemapMax;
MObject TSolverRunupNode::aOutRunupInertialLaw;
MObject TSolverRunupNode::aOutSolverTeleport;
MObject TSolverRunupNode::aOutEnableDampingProbes;
MObject TSolverRunupNode::aAffectGlueEnvelope;
MObject TSolverRunupNode::aGlueEnvelopeMultiplier;
MObject TSolverRunupNode::aOutGlueEnvelopeWeight;
MObject TSolverRunupNode::aAffectNumericalDamping;
MObject TSolverRunupNode::aNumericalDampingMultiplier;
MObject TSolverRunupNode::aOutNumericalDampingWeight;
MObject TSolverRunupNode::aAffectFieldEnvelope;
MObject TSolverRunupNode::aFieldEnvelopeMultiplier;
MObject TSolverRunupNode::aOutFieldEnvelopeWeight;

// The runup values of one kind: its affect flag, its multiplier, its output weight and its draw label
struct RunupChannel { const MObject* affect; const MObject* multiplier; const MObject* out; const char* label; };
static const RunupChannel kChannels[] = {
    {&TSolverRunupNode::aAffectInertialDamping,        &TSolverRunupNode::aInertialDampingMultiplier,        &TSolverRunupNode::aOutInertialDampingWeight,        "inertia"},
    {&TSolverRunupNode::aAffectSolverGravity,          &TSolverRunupNode::aSolverGravityMultiplier,          &TSolverRunupNode::aOutSolverGravityWeight,          "gravity"},
    {&TSolverRunupNode::aAffectRestShapeEnvelope,      &TSolverRunupNode::aRestShapeEnvelopeMultiplier,      &TSolverRunupNode::aOutRestShapeEnvelopeWeight,      "restShape"},
    {&TSolverRunupNode::aAffectRestScaleEnvelope,      &TSolverRunupNode::aRestScaleEnvelopeMultiplier,      &TSolverRunupNode::aOutRestScaleEnvelopeWeight,      "restScale"},
    {&TSolverRunupNode::aAffectPressureEnvelope,       &TSolverRunupNode::aPressureEnvelopeMultiplier,       &TSolverRunupNode::aOutPressureEnvelopeWeight,       "pressure"},
    {&TSolverRunupNode::aAffectSurfaceTensionEnvelope, &TSolverRunupNode::aSurfaceTensionEnvelopeMultiplier, &TSolverRunupNode::aOutSurfaceTensionEnvelopeWeight, "tension"},
    {&TSolverRunupNode::aAffectFiberExcitation,        &TSolverRunupNode::aFiberExcitationMultiplier,        &TSolverRunupNode::aOutFiberExcitationWeight,        "fibers"},
    // BDF2 / TR-BDF2 blended with backward Euler (sofaSolverShape.iIntegratorHistoryWeight): at 0 the previous steps have no
    // weight, a teleport of the rig at the runup start leaves no offset (reference solver regression); no effect on BE / QuasiStatic
    {&TSolverRunupNode::aAffectIntegratorHistory,      &TSolverRunupNode::aIntegratorHistoryMultiplier,      &TSolverRunupNode::aOutIntegratorHistoryWeight,      "history"},
};

// The glue channel is the LAST child of oRunup / iRunup (struct evolution: appended at the end), after the plain values
static const RunupChannel kGlueChannel = {&TSolverRunupNode::aAffectGlueEnvelope, &TSolverRunupNode::aGlueEnvelopeMultiplier, &TSolverRunupNode::aOutGlueEnvelopeWeight, "glue"};
// The numerical damping channel follows it (last child): weight 0 = numericalDamping 1 (Newton from x_n), 1 = the attribute
static const RunupChannel kNumericalDampingChannel = {&TSolverRunupNode::aAffectNumericalDamping, &TSolverRunupNode::aNumericalDampingMultiplier,
                                                      &TSolverRunupNode::aOutNumericalDampingWeight, "numerical"};
// The field channel is the last child: the force of every field (fem -field, tFieldAdaptor) times the weight
static const RunupChannel kFieldChannel = {&TSolverRunupNode::aAffectFieldEnvelope, &TSolverRunupNode::aFieldEnvelopeMultiplier,
                                           &TSolverRunupNode::aOutFieldEnvelopeWeight, "fields"};

static double clamp01(double v) { return std::min(1.0, std::max(0.0, v)); }

// weight of a value = affect ? runupWeight : its multiplier (both default 1: no effect)
static double channelWeight(MDataBlock& data, const RunupChannel& c, double runup)
{
    return oz_frame::runupChannelWeight(data.inputValue(*c.affect).asBool(), runup, data.inputValue(*c.multiplier).asDouble());
}

void* TSolverRunupNode::creator() { return new TSolverRunupNode(); }

MStatus TSolverRunupNode::compute(const MPlug& plug, MDataBlock& data)
{
    MPlug p = plug.isChild() ? plug.parent() : plug;
    if (p != aOutRunup)
        return MS::kUnknownParameter;

    const double runup = clamp01(data.inputValue(aRunupWeight).asDouble());
    MDataHandle out = data.outputValue(aOutRunup);
    for (const RunupChannel& c : kChannels)
        out.child(*c.out).setDouble(channelWeight(data, c, runup));
    out.child(aOutInertialDampingRemapMin).setDouble(clamp01(data.inputValue(aInertialDampingRemapMin).asDouble()));
    out.child(aOutInertialDampingRemapMax).setDouble(clamp01(data.inputValue(aInertialDampingRemapMax).asDouble()));
    out.child(aOutRunupInertialLaw).setShort(data.inputValue(aRunupInertialLaw).asShort());
    out.child(aOutSolverTeleport).setBool(data.inputValue(aSolverTeleport).asBool());
    out.child(aOutEnableDampingProbes).setBool(data.inputValue(aEnableDampingProbes).asBool());
    out.child(*kGlueChannel.out).setDouble(channelWeight(data, kGlueChannel, runup));
    out.child(*kNumericalDampingChannel.out).setDouble(channelWeight(data, kNumericalDampingChannel, runup));
    out.child(*kFieldChannel.out).setDouble(channelWeight(data, kFieldChannel, runup));
    out.setClean();
    data.setClean(aOutRunup);
    return MS::kSuccess;
}

MStatus TSolverRunupNode::initialize()
{
    MFnNumericAttribute fnNum;
    MStatus             status;

    // Runup (reference solver runupWeight / affect*): keyable, never part of the scene signature
    aRunupWeight = fnNum.create("runupWeight", "ruw", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRunupWeight));

    auto addFlag = [&](MObject& attr, const char* longName, const char* shortName) -> MStatus
    {
        MStatus st;
        attr = fnNum.create(longName, shortName, MFnNumericData::kBoolean, false, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setKeyable(true); fnNum.setStorable(true);
        return addAttribute(attr);
    };
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectInertialDamping,        "affectInertialDamping",        "aid"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectSolverGravity,          "affectSolverGravity",          "asg"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectRestShapeEnvelope,      "affectRestShapeEnvelope",      "arse"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectRestScaleEnvelope,      "affectRestScaleEnvelope",      "arce"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectPressureEnvelope,       "affectPressureEnvelope",       "ape"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectSurfaceTensionEnvelope, "affectSurfaceTensionEnvelope", "aste"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectFiberExcitation,        "affectFiberExcitation",        "afe"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectIntegratorHistory,      "affectIntegratorHistory",      "aih"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectGlueEnvelope,           "affectGlueEnvelope",           "age"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectNumericalDamping,       "affectNumericalDamping",       "andp"));
    CHECK_MSTATUS_AND_RETURN_IT(addFlag(aAffectFieldEnvelope,          "affectFieldEnvelope",          "afen"));

    // hidden: law of the inertialDamping runup. 0 = FEMSolver (q = r (1 - d) on a body with attachments), 1 = Reference (d_eff = r d)
    {
        MFnEnumAttribute fnEnum;
        aRunupInertialLaw = fnEnum.create("runupInertialLaw", "ril", 0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnEnum.addField("FEMSolver", 0);
        fnEnum.addField("Reference", 1);
        fnEnum.setKeyable(false); fnEnum.setStorable(true); fnEnum.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRunupInertialLaw));
    }

    // solverTeleport: the first step (start frame -> start frame + 1) is solved with 1 substep, the next ones with
    // sofaSolverShape.substeps (one large backward step absorbs the jump of the rig from its rest pose to the start pose)
    aSolverTeleport = fnNum.create("solverTeleport", "stp", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSolverTeleport));

    // enableDampingProbes: off = every tDampingProbe contributes 0 (debug switch, the probes stay connected)
    aEnableDampingProbes = fnNum.create("enableDampingProbes", "edp", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aEnableDampingProbes));

    // Multipliers: used instead of runupWeight while the affect flag of the value is off (offset of one kind of value)
    auto addMultiplier = [&](MObject& attr, const char* longName, const char* shortName) -> MStatus
    {
        MStatus st;
        attr = fnNum.create(longName, shortName, MFnNumericData::kDouble, 1.0, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setMin(0.0); fnNum.setMax(1.0);
        fnNum.setKeyable(true); fnNum.setStorable(true);
        return addAttribute(attr);
    };
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aInertialDampingMultiplier,        "inertialDampingMultiplier",        "idm"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aSolverGravityMultiplier,          "solverGravityMultiplier",          "sgm"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aRestShapeEnvelopeMultiplier,      "restShapeEnvelopeMultiplier",      "rsem"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aRestScaleEnvelopeMultiplier,      "restScaleEnvelopeMultiplier",      "rcem"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aPressureEnvelopeMultiplier,       "pressureEnvelopeMultiplier",       "pem"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aSurfaceTensionEnvelopeMultiplier, "surfaceTensionEnvelopeMultiplier", "stem"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aFiberExcitationMultiplier,        "fiberExcitationMultiplier",        "fxem"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aIntegratorHistoryMultiplier,      "integratorHistoryMultiplier",      "ihm"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aGlueEnvelopeMultiplier,           "glueEnvelopeMultiplier",           "gem"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aNumericalDampingMultiplier,       "numericalDampingMultiplier",       "ndm"));
    CHECK_MSTATUS_AND_RETURN_IT(addMultiplier(aFieldEnvelopeMultiplier,          "fieldEnvelopeMultiplier",          "flem"));

    // inertialDamping remap of every body: d -> clamp(d, min, max), e.g. min 0.5 = every damping below 0.5 is 0.5
    {
        MStatus st;
        aInertialDampingRemapMin = fnNum.create("inertialDampingRemapMin", "idrn", MFnNumericData::kDouble, 0.0, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setMin(0.0); fnNum.setMax(1.0);
        fnNum.setKeyable(true); fnNum.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInertialDampingRemapMin));
        aInertialDampingRemapMax = fnNum.create("inertialDampingRemapMax", "idrx", MFnNumericData::kDouble, 1.0, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setMin(0.0); fnNum.setMax(1.0);
        fnNum.setKeyable(true); fnNum.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInertialDampingRemapMax));
    }

    aSize = fnNum.create("size", "sz", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setMin(0.0);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSize));

    aColor = fnNum.createColor("color", "col", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setDefault(1.0f, 0.8f, 0.1f);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aColor));

    // oRunup: children in the order and types of sofaSolverShape.iRunup (compound to compound connection)
    auto outChild = [&](MObject& attr, const char* longName, const char* shortName, MFnNumericData::Type type) -> MStatus
    {
        MStatus st;
        attr = fnNum.create(longName, shortName, type, 0, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setStorable(false); fnNum.setWritable(false); fnNum.setKeyable(false);
        return st;
    };
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutInertialDampingWeight,        "oInertialDampingWeight",        "oidw", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutSolverGravityWeight,          "oSolverGravityWeight",          "osgw", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutRestShapeEnvelopeWeight,      "oRestShapeEnvelopeWeight",      "orsw", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutRestScaleEnvelopeWeight,      "oRestScaleEnvelopeWeight",      "orcw", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutPressureEnvelopeWeight,       "oPressureEnvelopeWeight",       "opew", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutSurfaceTensionEnvelopeWeight, "oSurfaceTensionEnvelopeWeight", "ostw", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutFiberExcitationWeight,        "oFiberExcitationWeight",        "ofew", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutIntegratorHistoryWeight,      "oIntegratorHistoryWeight",      "oihw", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutInertialDampingRemapMin,      "oInertialDampingRemapMin",      "oidn", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutInertialDampingRemapMax,      "oInertialDampingRemapMax",      "oidx", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutRunupInertialLaw,             "oRunupInertialLaw",             "oril", MFnNumericData::kShort));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutSolverTeleport,               "oSolverTeleport",               "ostp", MFnNumericData::kBoolean));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutEnableDampingProbes,          "oEnableDampingProbes",          "oedp", MFnNumericData::kBoolean));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutGlueEnvelopeWeight,           "oGlueEnvelopeWeight",           "ogew", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutNumericalDampingWeight,       "oNumericalDampingWeight",       "ondw", MFnNumericData::kDouble));
    CHECK_MSTATUS_AND_RETURN_IT(outChild(aOutFieldEnvelopeWeight,          "oFieldEnvelopeWeight",          "oflw", MFnNumericData::kDouble));
    {
        MFnCompoundAttribute fnComp;
        aOutRunup = fnComp.create("oRunup", "oRu", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        for (const RunupChannel& c : kChannels)
            fnComp.addChild(*c.out);
        fnComp.addChild(aOutInertialDampingRemapMin);
        fnComp.addChild(aOutInertialDampingRemapMax);
        fnComp.addChild(aOutRunupInertialLaw);
        fnComp.addChild(aOutSolverTeleport);
        fnComp.addChild(aOutEnableDampingProbes);
        fnComp.addChild(aOutGlueEnvelopeWeight);
        fnComp.addChild(aOutNumericalDampingWeight);
        fnComp.addChild(aOutFieldEnvelopeWeight);
        fnComp.setStorable(false); fnComp.setWritable(false); fnComp.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutRunup));
    }

    for (const RunupChannel& c : kChannels)
    {
        attributeAffects(*c.affect, aOutRunup);
        attributeAffects(*c.multiplier, aOutRunup);
    }
    attributeAffects(*kGlueChannel.affect, aOutRunup);
    attributeAffects(*kGlueChannel.multiplier, aOutRunup);
    attributeAffects(*kNumericalDampingChannel.affect, aOutRunup);
    attributeAffects(*kNumericalDampingChannel.multiplier, aOutRunup);
    attributeAffects(*kFieldChannel.affect, aOutRunup);
    attributeAffects(*kFieldChannel.multiplier, aOutRunup);
    MObject inputs[] = {aRunupWeight, aRunupInertialLaw, aInertialDampingRemapMin, aInertialDampingRemapMax, aSolverTeleport, aEnableDampingProbes};
    for (auto& in : inputs)
        attributeAffects(in, aOutRunup);

    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Draw override: the word RUNUP lying flat on the ground under the end of the X axis of the solver (its units,
// OzStrokeText.h), selectable. The runup weight and the affected values are shown by the Maya HUD (python/oz_maya/ui/fem_hud.py)
// -----------------------------------------------------------------------

MHWRender::MPxDrawOverride* TSolverRunupOverride::creator(const MObject& obj)
{
    return new TSolverRunupOverride(obj);
}

TSolverRunupOverride::TSolverRunupOverride(const MObject& obj)
    : MPxDrawOverride(obj, nullptr, true)
{}

MHWRender::DrawAPI TSolverRunupOverride::supportedDrawAPIs() const
{
    return MHWRender::kOpenGL | MHWRender::kDirectX11 | MHWRender::kOpenGLCoreProfile;
}

MUserData* TSolverRunupOverride::prepareForDraw(const MDagPath& objPath, const MDagPath&,
                                                const MHWRender::MFrameContext&, MUserData* oldData)
{
    TSolverRunupData* dd = oldData ? static_cast<TSolverRunupData*>(oldData) : new TSolverRunupData();

    const MObject node = objPath.node();
    MFnDependencyNode fn(node);
    dd->size = (float)fn.findPlug(TSolverRunupNode::aSize, false).asDouble();

    MPlug pCol = fn.findPlug(TSolverRunupNode::aColor, false);
    dd->color = MColor(pCol.child(0).asFloat(), pCol.child(1).asFloat(), pCol.child(2).asFloat(), 1.f);
    const MHWRender::DisplayStatus status = MHWRender::MGeometryUtilities::displayStatus(objPath);
    if (status == MHWRender::kActive || status == MHWRender::kLead || status == MHWRender::kHilite)
        dd->color = MHWRender::MGeometryUtilities::wireframeColor(objPath);

    dd->handle = objPath.inclusiveMatrix();
    return dd;
}

void TSolverRunupOverride::addUIDrawables(const MDagPath&, MHWRender::MUIDrawManager& dm,
                                          const MHWRender::MFrameContext&, const MUserData* data)
{
    const TSolverRunupData* dd = static_cast<const TSolverRunupData*>(data);
    if (!dd) return;

    // RUNUP on the ground under the end of the X axis of the solver (its units: follows the scale)
    MPointArray lines;
    oz_stroke_text::appendRunupMarker(lines, dd->handle, (double)dd->size);

    dm.beginDrawable(MHWRender::MUIDrawManager::kSelectable);
    dm.setColor(dd->color);
    dm.setLineWidth(2.f);
    dm.mesh(MHWRender::MUIDrawManager::kLines, lines);
    dm.setLineWidth(1.f);
    dm.endDrawable();

}
