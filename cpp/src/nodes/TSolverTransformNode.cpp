#include "TSolverTransformNode.h"
#include <cmath>
#include "SolverParamData.h"
#include "SolverFrame.h"

#include <maya/MFnNumericAttribute.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MFnUnitAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnPluginData.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MTime.h>
#include <maya/MGlobal.h>
#include <maya/MPlug.h>

MTypeId TSolverTransformNode::typeId   = MTypeId(0x00127704);
MString TSolverTransformNode::typeName = "tSolverTransform";

MObject TSolverTransformNode::aInTime;
MObject TSolverTransformNode::aStartFrame;
MObject TSolverTransformNode::aWorldScale;
MObject TSolverTransformNode::aEnable;
MObject TSolverTransformNode::aSimOrder;
MObject TSolverTransformNode::aDebugLevel;
MObject TSolverTransformNode::aOutSolverParams;

void* TSolverTransformNode::creator() { return new TSolverTransformNode(); }

MStatus TSolverTransformNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutSolverParams)
        return MS::kUnknownParameter;

    MObject dataObj = MFnPluginData().create(SolverParamData::kTypeId);
    MFnPluginData fnData(dataObj);
    SolverParamData* spd = static_cast<SolverParamData*>(fnData.data());
    SolverParams& p = spd->params;

    MTime t = data.inputValue(aInTime).asTime();
    p.current_frame = (int)std::round(t.as(MTime::uiUnit()));
    p.start_frame   = data.inputValue(aStartFrame).asInt();
    p.enable        = data.inputValue(aEnable).asBool();
    // read with the other inputs but not in attributeAffects: a level change does not re-evaluate the solver, it applies from
    // the next evaluation of the solver params (next time change)
    spd->debugLevel = data.inputValue(aDebugLevel).asShort();

    {
        // Unit of the simulation: ws = 1 / (s_local * a), s_local = uniform scale of the local scale (parents are
        // handled by the shape from the world matrix). s_local == 1 gives the historical 1.f / a.
        const float a = data.inputValue(aWorldScale).asFloat();
        // Read through the `matrix` attribute: pulling the `scale` compound directly from this compute leaves the
        // transform matrix stale when scale is animated (worldMatrix keeps the previous value).
        const MMatrix& lm = data.inputValue(MPxTransform::matrix).asMatrix();
        const double sLocal = uniformScaleFromDet(lm.det3x3());
        p.unit_attr   = a;
        p.world_scale = (a > 0.f && sLocal > 0.0) ? solverUnitFactor(sLocal, a) : 0.01f;
    }

    MDataHandle outH = data.outputValue(aOutSolverParams);
    outH.setMPxData(spd);
    data.setClean(aOutSolverParams);
    return MS::kSuccess;
}

MStatus TSolverTransformNode::initialize()
{
    MFnUnitAttribute    fnUnit;
    MFnNumericAttribute fnNum;
    MFnTypedAttribute   fnTyped;
    MStatus             status;

    aInTime = fnUnit.create("iTime", "iT", MFnUnitAttribute::kTime, 0.0, &status);
    if (!status) { MGlobal::displayError("[tSolverTransform] create iTime failed"); return status; }
    fnUnit.setStorable(false); fnUnit.setKeyable(false);
    status = addAttribute(aInTime);
    if (!status) { MGlobal::displayError("[tSolverTransform] addAttribute iTime failed"); return status; }

    aStartFrame = fnNum.create("startFrame", "sF", MFnNumericData::kInt, 1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(false); fnNum.setStorable(true); fnNum.setChannelBox(true);   // reference: channel box (keyable audit)
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStartFrame));

    aWorldScale = fnNum.create("worldScale", "wsc", MFnNumericData::kFloat, 100.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.001f);
    // Hidden: the unit of the simulation comes from the scale of the transform (reference-like). Default 100 keeps old scenes
    // (scale 1) unchanged; `fem -solver` sets it to 1 together with scale 100.
    fnNum.setKeyable(false); fnNum.setStorable(true); fnNum.setChannelBox(false); fnNum.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aWorldScale));

    // Reference solver transform enable: off = no simulation and nothing upstream evaluated, the meshes stay at rest
    aEnable = fnNum.create("enable", "enb", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(false); fnNum.setStorable(true); fnNum.setChannelBox(true);   // reference: channel box, applied at once
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aEnable));

    // Order of the solvers (Solver Manager): sorts the list, travels with a referenced asset (a ref edit overrides it). Not part
    // of the simulation: every solver steps in its own scene, the DG orders a solver after the solvers it reads.
    aSimOrder = fnNum.create("simOrder", "sOr", MFnNumericData::kInt, 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setKeyable(false); fnNum.setStorable(true); fnNum.setChannelBox(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSimOrder));

    // FEM log level of this solver (the FEM_LOG lines of its evaluation: build, resume, [draw] lines, profile). inherit = the
    // process-wide level (fem -debugLevel, femGlobals.debugLevel), the default: older scenes are unchanged. Order = FEMLog::levelFor
    MFnEnumAttribute fnEnum;
    aDebugLevel = fnEnum.create("debugLevel", "dbL", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("inherit", 0);
    fnEnum.addField("full", 1);
    fnEnum.addField("silent", 2);
    fnEnum.addField("none", 3);
    fnEnum.setKeyable(false); fnEnum.setStorable(true); fnEnum.setChannelBox(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aDebugLevel));

    aOutSolverParams = fnTyped.create("oSolverParams", "osp", MFnData::kPlugin,
                                      MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutSolverParams));

    attributeAffects(aInTime,      aOutSolverParams);
    attributeAffects(aStartFrame,  aOutSolverParams);
    attributeAffects(aWorldScale,  aOutSolverParams);
    attributeAffects(aEnable,      aOutSolverParams);
    attributeAffects(MPxTransform::matrix, aOutSolverParams);

    return MS::kSuccess;
}
