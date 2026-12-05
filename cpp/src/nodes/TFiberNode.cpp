#include "TFiberNode.h"
#include "OzPayloadChain.h"
#include "GeoData.h"
#include "LineOfActionData.h"
#include "FEMLog.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MItGeometry.h>
#include <maya/MMatrix.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MDoubleArray.h>
#include <maya/MPlug.h>
#include <maya/MGlobal.h>
#include <cstring>
#include <vector>

MTypeId TFiberNode::typeId   = MTypeId(0x00127714);
MString TFiberNode::typeName = "tFiber";

MObject TFiberNode::aInGeo;
MObject TFiberNode::aStrength;
MObject TFiberNode::aAllowOverride;
MObject TFiberNode::aStrengthExp;
MObject TFiberNode::aContractionLimit;
MObject TFiberNode::aExcitation;
MObject TFiberNode::aRestExcitation;
MObject TFiberNode::aEndPoints;
MObject TFiberNode::aEnableMuscleGrowth;
MObject TFiberNode::aMuscleGrowthScale;
MObject TFiberNode::aUseLoaForMuscleGrowth;
MObject TFiberNode::aInLineOfAction;
MObject TFiberNode::aOutGeo;

void* TFiberNode::creator() { return new TFiberNode(); }

void TFiberNode::postConstructor()
{
    MPxDeformerNode::postConstructor();
    m_deleteGuard = oz_payload_chain::installDeleteGuard(thisMObject());
}

TFiberNode::~TFiberNode()
{
    if (m_deleteGuard) MMessage::removeCallback(m_deleteGuard);
}

MStatus TFiberNode::deform(MDataBlock&, MItGeometry&, const MMatrix&, unsigned int)
{
    // Passthrough: the fiber only contributes to the payload chain
    return MS::kSuccess;
}

MStatus TFiberNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // Paint (Artisan) on weightList or endPoints must dirty oGeo
    if (plug == weightList || plug.parent() == weightList || plug == aEndPoints)
    {
        MPlug outPlug(thisMObject(), aOutGeo);
        plugArray.append(outPlug);
    }
    return MPxDeformerNode::setDependentsDirty(plug, plugArray);
}

// FNV-1a over the raw bytes of the map
static uint64_t hashFloats(const std::vector<float>& v)
{
    uint64_t h = 1469598103934665603ull;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(v.data());
    for (size_t i = 0; i < v.size() * sizeof(float); ++i)
    {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

MStatus TFiberNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug == outputGeom || (plug.isElement() && plug.array() == outputGeom))
        return MPxDeformerNode::compute(plug, data);

    if (plug != aOutGeo)
        return MS::kUnknownParameter;

    MStatus pdStatus;
    MFnPluginData fnOutData;
    MObject outObj = fnOutData.create(GeoData::kTypeId, &pdStatus);
    CHECK_MSTATUS_AND_RETURN_IT(pdStatus);
    GeoData* outGd = static_cast<GeoData*>(fnOutData.data());

    MDataHandle inH   = data.inputValue(aInGeo);
    MObject     inObj = inH.data();
    if (!inObj.isNull() && inObj.apiType() == MFn::kPluginData)
    {
        MFnPluginData fnIn(inObj);
        GeoData* inGd = static_cast<GeoData*>(fnIn.data());
        if (inGd) outGd->payload = inGd->payload;
    }

    GeoPayload& pl = outGd->payload;
    const int nVerts = (int)pl.positions.size() / 3;

    FiberLayer layer;
    layer.node_name         = MFnDependencyNode(thisMObject()).name().asChar();
    layer.allow_override    = data.inputValue(aAllowOverride).asBool();
    layer.strength          = (float)data.inputValue(aStrength).asDouble();
    layer.strength_exp      = (int)data.inputValue(aStrengthExp).asShort();
    layer.contraction_limit = (float)data.inputValue(aContractionLimit).asDouble();
    layer.excitation        = (float)data.inputValue(aExcitation).asDouble();
    layer.rest_excitation   = (float)data.inputValue(aRestExcitation).asDouble();
    layer.envelope          = data.inputValue(MPxDeformerNode::envelope).asFloat();
    layer.enable_muscle_growth      = data.inputValue(aEnableMuscleGrowth).asBool();
    layer.muscle_growth_scale       = (float)data.inputValue(aMuscleGrowthScale).asDouble();
    layer.use_loa_for_muscle_growth = data.inputValue(aUseLoaForMuscleGrowth).asBool();

    // Line of action (optional): raw signal and max excitation, read per frame (not part of the signature).
    // A disconnected (or deleted) line of action leaves its last data on the plug: only a connected one drives the fiber.
    if (MPlug(thisMObject(), aInLineOfAction).isDestination())
    {
        MObject loaObj = data.inputValue(aInLineOfAction).data();
        if (!loaObj.isNull() && loaObj.apiType() == MFn::kPluginData)
        {
            MFnPluginData fnLoa(loaObj);
            const LineOfActionData* loa = static_cast<const LineOfActionData*>(fnLoa.data());
            if (loa && loa->valid)
            {
                layer.has_loa            = true;
                layer.loa_raw            = loa->raw;
                layer.loa_max_excitation = loa->max_excitation;
                layer.loa_mode           = loa->mode;
                layer.loa_pos_excitation = loa->pos_excitation;
                layer.loa_dyn_raw        = loa->dyn_raw;
                layer.loa_output_min     = loa->output_min;
                layer.loa_output_max     = loa->output_max;
                layer.loa_substep        = loa->substep;
                if (loa->substep)
                {
                    layer.loa_prev_raw            = loa->hermite[0];
                    layer.loa_prev_pos_excitation = loa->hermite[1];
                    layer.loa_prev_dyn_raw        = loa->hermite[2];
                    layer.loa_tan0_raw            = loa->hermite[3];
                    layer.loa_tan0_pos_excitation = loa->hermite[4];
                    layer.loa_tan0_dyn_raw        = loa->hermite[5];
                    layer.loa_tan1_raw            = loa->hermite[6];
                    layer.loa_tan1_pos_excitation = loa->hermite[7];
                    layer.loa_tan1_dyn_raw        = loa->hermite[8];
                }
            }
        }
    }

    // endPoints map: one value per Maya vertex, else dropped (the DLL disables the fiber)
    {
        MObject epObj = data.inputValue(aEndPoints).data();
        MFnDoubleArrayData fnEp(epObj);
        const unsigned int nEp = fnEp.length();
        if (nEp > 0 && nVerts > 0 && (int)nEp == nVerts)
        {
            layer.end_points.resize(nEp);
            for (unsigned int i = 0; i < nEp; ++i) layer.end_points[i] = (float)fnEp[i];
        }
        else if (nEp > 0 && nVerts > 0)
        {
            MGlobal::displayWarning(MString("tFiber ") + layer.node_name.c_str() + ": endPoints size ("
                                    + (int)nEp + ") does not match the vertex count (" + nVerts + "), map ignored");
        }

        // Reference rule (measured): <= 0.1 is an "in" point, >= 0.9 an "out" point. Warn once per map change.
        if (!layer.end_points.empty())
        {
            const uint64_t h = hashFloats(layer.end_points);
            if (!m_hasCheckedEndPoints || h != m_checkedEndPointsHash)
            {
                m_hasCheckedEndPoints  = true;
                m_checkedEndPointsHash = h;
                bool hasIn = false, hasOut = false;
                for (float v : layer.end_points)
                {
                    if (v <= 0.1f) hasIn = true;
                    else if (v >= 0.9f) hasOut = true;
                }
                if (!hasIn || !hasOut)
                    MGlobal::displayWarning(MString("tFiber ") + layer.node_name.c_str()
                        + " disabled: endPoints need at least one value <= 0.1 and one >= 0.9");
            }
        }
    }

    // Painted map weightList[0] by logical index (unstored elements keep the default 1.0).
    // Empty map = unpainted = uniform 1.
    {
        MArrayDataHandle wlH = data.inputArrayValue(weightList);
        if (nVerts > 0 && wlH.jumpToElement(0) == MS::kSuccess)
        {
            MArrayDataHandle wH = wlH.inputValue().child(weights);
            const unsigned int nElem = wH.elementCount();
            if (nElem > 0)
            {
                layer.weights.assign(nVerts, 1.f);
                for (unsigned int e = 0; e < nElem; ++e, wH.next())
                {
                    const unsigned int idx = wH.elementIndex();
                    if ((int)idx < nVerts) layer.weights[idx] = wH.inputValue().asFloat();
                }
            }
        }
    }

    pl.fiber_layers.push_back(std::move(layer));

    MDataHandle outH = data.outputValue(aOutGeo);
    outH.setMPxData(outGd);
    data.setClean(aOutGeo);

    return MS::kSuccess;
}

MStatus TFiberNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MFnEnumAttribute    fnEnum;
    MStatus             status;

    // iGeo — shortName aligned with the reference (iGo)
    aInGeo = fnTyped.create("iGeo", "iGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInGeo));

    // strength — mantissa, S = strength * 10^strengthExp (Pa)
    // allowOverride: a tAttributeOverride cited by a tSet that holds this body can move the live floats of this node;
    // off keeps the node's own values. Not keyable, never part of the scene signature.
    aAllowOverride = fnNum.create("allowOverride", "aOv", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAllowOverride));

    aStrength = fnNum.create("strength", "stR", MFnNumericData::kDouble, 12.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStrength));

    // strengthExp — enum 10^0 .. 10^12, default index 3 (=10^3)
    aStrengthExp = fnEnum.create("strengthExp", "stE", 3, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)
    {
        MString label = "1e";
        label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStrengthExp));

    // contractionLimit — not keyable, visible in the AE / channel box
    aContractionLimit = fnNum.create("contractionLimit", "clim", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContractionLimit));

    // excitation — keyable activation in [0, 1]
    aExcitation = fnNum.create("excitation", "eX", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aExcitation));

    // restExcitation — pre-contracted rest: the mesh is the rest shape at a = n. Not keyable.
    aRestExcitation = fnNum.create("restExcitation", "rEx", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRestExcitation));

    // endPoints — paintable per-vertex doubleArray (0 = in, 1 = out, 0.5 = free)
    {
        MFnDoubleArrayData fnDefault;
        MObject defObj = fnDefault.create(MDoubleArray());
        aEndPoints = fnTyped.create("endPoints", "epts", MFnData::kDoubleArray, defObj, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true); fnTyped.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aEndPoints));
    }

    // Muscle growth (carried only)
    aEnableMuscleGrowth = fnNum.create("enableMuscleGrowth", "eMg", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aEnableMuscleGrowth));

    aMuscleGrowthScale = fnNum.create("muscleGrowthScale", "mG", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMuscleGrowthScale));

    aUseLoaForMuscleGrowth = fnNum.create("useLoaForMuscleGrowth", "uLF", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aUseLoaForMuscleGrowth));

    // iLineOfActionData — fed by tLineOfAction.oLineOfActionData
    aInLineOfAction = fnTyped.create("iLineOfActionData", "iLoAd", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInLineOfAction));

    // oGeo — shortName aligned with the reference (oGo)
    aOutGeo = fnTyped.create("oGeo", "oGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutGeo));

    MObject inputs[] = {aInGeo, MPxDeformerNode::envelope, weightList, aAllowOverride, aStrength, aStrengthExp,
                        aContractionLimit, aExcitation, aRestExcitation, aEndPoints,
                        aEnableMuscleGrowth, aMuscleGrowthScale, aUseLoaForMuscleGrowth, aInLineOfAction};
    for (auto& in : inputs)
        attributeAffects(in, aOutGeo);

    return MS::kSuccess;
}
