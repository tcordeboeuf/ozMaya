#include "TMaterialNode.h"
#include "OzPayloadChain.h"
#include "GeoData.h"
#include "PartMapping.h"
#include "FEMLog.h"
#include "OzMaterialCompose.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnPluginData.h>
#include <maya/MPlug.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MItGeometry.h>
#include <maya/MMatrix.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MPlug.h>
#include <cmath>
#include <vector>
#include <maya/MGlobal.h>
#include <maya/MFnDependencyNode.h>

#include <maya/MDagPath.h>
#include <maya/MFnGeometryFilter.h>
#include <maya/MPlugArray.h>

namespace
{
    // Names a payload after the transform of the mesh deformed by this tMaterial. Maya resolves the output shape through every
    // deformer stacked after it (tAttachment, tEmbedder, in any order), so no hand-made graph walk. Only transform_name is set: the
    // shape name of a body follows the Orig shape tGeo reads. Used when the incoming payload carries no name at all.
    void nameAfterDeformedMesh(const MObject& self, GeoPayload& pl)
    {
        MFnGeometryFilter filter(self);
        MDagPath path;
        if (filter.getPathAtIndex(0, path) != MS::kSuccess) return;
        path.pop();   // shape -> its transform
        if (path.length() > 0) pl.transform_name = MFnDependencyNode(path.node()).name().asChar();
    }
}

MTypeId TMaterialNode::typeId   = MTypeId(0x00127706);
MString TMaterialNode::typeName = "tMaterial";

MObject TMaterialNode::aInGeo;
MObject TMaterialNode::aYoungsModulus;
MObject TMaterialNode::aYoungsModulusExp;
MObject TMaterialNode::aPoissonRatio;
MObject TMaterialNode::aMassDensity;
MObject TMaterialNode::aTensileStiffness;
MObject TMaterialNode::aTensileStiffnessExp;
MObject TMaterialNode::aShearStiffness;
MObject TMaterialNode::aShearStiffnessExp;
MObject TMaterialNode::aBendStiffness;
MObject TMaterialNode::aBendStiffnessExp;
MObject TMaterialNode::aClothMassDensity;
MObject TMaterialNode::aRestScale;
MObject TMaterialNode::aGlue;
MObject TMaterialNode::aGlueExp;
MObject TMaterialNode::aGlueShear;
MObject TMaterialNode::aGlueCreep;
MObject TMaterialNode::aPressure;
MObject TMaterialNode::aSurfaceTension;
MObject TMaterialNode::aVolumeConservation;
MObject TMaterialNode::aVolumeConservationExp;
MObject TMaterialNode::aCurvatureStiffness;
MObject TMaterialNode::aCurvatureStiffnessExp;
MObject TMaterialNode::aOutGeo;

void* TMaterialNode::creator() { return new TMaterialNode(); }

void TMaterialNode::postConstructor()
{
    MPxDeformerNode::postConstructor();
    m_deleteGuard = oz_payload_chain::installDeleteGuard(thisMObject());
}

TMaterialNode::~TMaterialNode()
{
    if (m_deleteGuard) MMessage::removeCallback(m_deleteGuard);
}

MStatus TMaterialNode::deform(MDataBlock&, MItGeometry&, const MMatrix&, unsigned int)
{
    return MS::kSuccess;
}

MStatus TMaterialNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // Paint (Artisan) on weightList must dirty oGeo
    if (plug == weightList || plug.parent() == weightList)
    {
        MPlug outPlug(thisMObject(), aOutGeo);
        plugArray.append(outPlug);
    }
    return MPxDeformerNode::setDependentsDirty(plug, plugArray);
}

MString TMaterialNode::bodyKind(const MObject& node)
{
    MObject cur = node;
    for (int guard = 0; guard < 64 && !cur.isNull(); ++guard)
    {
        MFnDependencyNode fn(cur);
        MPlug in = fn.findPlug("iGeo", false);
        if (in.isNull()) return MString();
        MPlugArray src;
        in.connectedTo(src, true, false);
        if (src.length() == 0) return MString();
        cur = src[0].node();
        const MString t = MFnDependencyNode(cur).typeName();
        if (t == "tTissue") return "tissue";
        if (t == "tCloth")  return "cloth";
        if (t != "tMaterial" && t != "tTets" && t != "tFiber" && t != "tRestShape" && t != "tCollisionMap") return MString();
    }
    return MString();
}

void TMaterialNode::applyBodyKind(const MObject& node)
{
    const MString kind = bodyKind(node);
    const MObject tissueOnly[] = {aYoungsModulus, aYoungsModulusExp, aPoissonRatio, aVolumeConservation,
                                  aVolumeConservationExp, aCurvatureStiffness, aCurvatureStiffnessExp, aMassDensity};
    const MObject clothOnly[]  = {aTensileStiffness, aTensileStiffnessExp, aShearStiffness, aShearStiffnessExp,
                                  aBendStiffness, aBendStiffnessExp, aClothMassDensity};
    for (const MObject& a : tissueOnly) MPlug(node, a).setChannelBox(kind != "cloth");
    for (const MObject& a : clothOnly)  MPlug(node, a).setChannelBox(kind != "tissue");
}

MStatus TMaterialNode::connectionMade(const MPlug& plug, const MPlug& otherPlug, bool asSrc)
{
    if (!asSrc && plug == aInGeo)
        applyBodyKind(thisMObject());
    return MPxDeformerNode::connectionMade(plug, otherPlug, asSrc);
}

MStatus TMaterialNode::compute(const MPlug& plug, MDataBlock& data)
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
    // No name at all: iGeo cut from its chain (its tTets deleted: the plug keeps the last payload of the deleted node, named
    // only by node_name). Named after the transform of the deformed mesh so that the messages ("has no tets") name the body,
    // not the tTets
    if (pl.name.empty() && pl.transform_name.empty())
        nameAfterDeformedMesh(thisMObject(), pl);

    MaterialLayer layer;
    layer.young_modulus     = data.inputValue(aYoungsModulus).asFloat();
    layer.young_modulus_exp = (int)data.inputValue(aYoungsModulusExp).asShort();
    layer.poisson_ratio     = data.inputValue(aPoissonRatio).asFloat();
    layer.density           = data.inputValue(aMassDensity).asFloat();
    layer.tensile_stiffness     = data.inputValue(aTensileStiffness).asFloat();
    layer.tensile_stiffness_exp = (int)data.inputValue(aTensileStiffnessExp).asShort();
    layer.shear_stiffness       = data.inputValue(aShearStiffness).asFloat();
    layer.shear_stiffness_exp   = (int)data.inputValue(aShearStiffnessExp).asShort();
    layer.bend_stiffness        = data.inputValue(aBendStiffness).asFloat();
    layer.bend_stiffness_exp    = (int)data.inputValue(aBendStiffnessExp).asShort();
    layer.cloth_mass_density    = data.inputValue(aClothMassDensity).asFloat();
    layer.rest_scale        = data.inputValue(aRestScale).asFloat();
    layer.pressure          = data.inputValue(aPressure).asFloat();
    layer.surface_tension   = data.inputValue(aSurfaceTension).asFloat();
    // keyed / connected (keyable since the keyable audit): the solver builds the live paths for them
    {
        const MObject self = thisMObject();
        layer.live = MPlug(self, aRestScale).isDestination() || MPlug(self, aPressure).isDestination()
                     || MPlug(self, aSurfaceTension).isDestination();
    }
    layer.volume_conservation     = data.inputValue(aVolumeConservation).asFloat();
    layer.volume_conservation_exp = (int)data.inputValue(aVolumeConservationExp).asShort();
    layer.curvature_stiffness     = data.inputValue(aCurvatureStiffness).asFloat();
    layer.curvature_stiffness_exp = (int)data.inputValue(aCurvatureStiffnessExp).asShort();
    // contact glue (live in the solver: never part of the scene signature)
    layer.glue                    = data.inputValue(aGlue).asFloat();
    layer.glue_exp                = (int)data.inputValue(aGlueExp).asShort();
    layer.glue_shear              = data.inputValue(aGlueShear).asFloat();
    layer.glue_creep              = data.inputValue(aGlueCreep).asFloat();

    // Base layer: weights and envelope ignored. Next layers: envelope and painted map of every geometry, mapped to the body
    // parts (unstored elements keep the default 1.0). No geometry painted = uniform 1 (empty weights); an unpainted part of a
    // painted body reads 1.
    if (!pl.material_layers.empty())
    {
        layer.envelope = data.inputValue(MPxDeformerNode::envelope).asFloat();
        if (!part_mapping::read_weights(data, weightList, weights, pl, 1.f, layer.weights))
            layer.weights.clear();
    }
    // The composition (layer stack + uniform legacy scalars) is Maya-free: OzMaterialCompose.h
    oz_material::compose_layer(pl, std::move(layer));

    MDataHandle outH = data.outputValue(aOutGeo);
    outH.setMPxData(outGd);
    data.setClean(aOutGeo);

    return MS::kSuccess;
}

MStatus TMaterialNode::initialize()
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

    // youngsModulus
    aYoungsModulus = fnNum.create("youngsModulus", "yM", MFnNumericData::kFloat, 12.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aYoungsModulus));

    // youngsModulusExp — enum 10^0 .. 10^12, default index 3 (=10^3)
    aYoungsModulusExp = fnEnum.create("youngsModulusExp", "yme", 3, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)
    {
        MString label = "1e";
        label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aYoungsModulusExp));

    // poissonsRatio
    aPoissonRatio = fnNum.create("poissonsRatio", "pR", MFnNumericData::kFloat, 0.4f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setMax(0.499f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPoissonRatio));

    // volumeConservation — complements poissonsRatio for volume preservation (reference): nu still sets lambda,
    // kappa/2 (J-1)^2 is added on top. Mantissa >= 0, soft max 10. Added right after poissonsRatio so the
    // channel box shows them together.
    aVolumeConservation = fnNum.create("volumeConservation", "iCN", MFnNumericData::kFloat, 0.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(10.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aVolumeConservation));

    // volumeConservationExp — enum 10^0 .. 10^12, default index 6 (=10^6)
    aVolumeConservationExp = fnEnum.create("volumeConservationExp", "iCNexp", 6, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)
    {
        MString label = "1e";
        label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aVolumeConservationExp));

    // curvatureStiffness — Reference bending-like penalty on the gradient of the polar rotation, E = cs/2 * int |grad theta|^2.
    // Mantissa >= 0, default 0 (off).
    aCurvatureStiffness = fnNum.create("curvatureStiffness", "biSt", MFnNumericData::kFloat, 0.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(10.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCurvatureStiffness));

    // curvatureStiffnessExp — enum 10^-10 .. 10^10 like the reference, the field value is the exponent, default 10^0
    aCurvatureStiffnessExp = fnEnum.create("curvatureStiffnessExp", "biSe", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = -10; i <= 10; ++i)
    {
        MString label = "1e";
        label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCurvatureStiffnessExp));

    // massDensity
    aMassDensity = fnNum.create("massDensity", "mD", MFnNumericData::kFloat, 1060.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMassDensity));

    // --- Cloth set (reference material cloth attributes, placed right after massDensity) ---
    aTensileStiffness = fnNum.create("tensileStiffness", "tSt", MFnNumericData::kFloat, 5.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(10.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTensileStiffness));

    aTensileStiffnessExp = fnEnum.create("tensileStiffnessExp", "tse", 3, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)
    {
        MString label = "1e";
        label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTensileStiffnessExp));

    aShearStiffness = fnNum.create("shearStiffness", "sSt", MFnNumericData::kFloat, 5.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(10.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShearStiffness));

    aShearStiffnessExp = fnEnum.create("shearStiffnessExp", "sse", 2, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)
    {
        MString label = "1e";
        label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShearStiffnessExp));

    aBendStiffness = fnNum.create("bendStiffness", "bSt", MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(10.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBendStiffness));

    // bendStiffnessExp — enum 10^-10 .. 10^10, the field value is the exponent, default 10^-5
    aBendStiffnessExp = fnEnum.create("bendStiffnessExp", "bSe", -5, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = -10; i <= 10; ++i)
    {
        MString label = "1e";
        label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBendStiffnessExp));

    aClothMassDensity = fnNum.create("clothMassDensity", "cmD", MFnNumericData::kFloat, 0.1f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aClothMassDensity));

    // restScale — scales the rest shape (reference semantics): >= 0, no hard max, soft max 2
    // keyable (keyable audit): live through sofa_set_material_live, the tTissue envelope still multiplies it
    aRestScale = fnNum.create("restScale", "rSt", MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(2.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRestScale));

    // pressure — N/m^2 on the surface, signed, positive compresses (no hard limits)
    aPressure = fnNum.create("pressure", "pW", MFnNumericData::kFloat, 0.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setSoftMin(-1000.f); fnNum.setSoftMax(1000.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPressure));

    // surfaceTension — N/m membrane tension on the surface, signed, positive shrinks
    aSurfaceTension = fnNum.create("surfaceTension", "sT", MFnNumericData::kFloat, 0.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setSoftMin(-10.f); fnNum.setSoftMax(10.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSurfaceTension));

    // glue — adhesive contacts [Pa] (mantissa, final = glue * 10^glueExp); mixed per vertex with the layers like the pressure
    aGlue = fnNum.create("glue", "glu", MFnNumericData::kFloat, 0.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(10.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlue));

    // glueExp — enum 10^0 .. 10^12, default 10^3
    aGlueExp = fnEnum.create("glueExp", "gluE", 3, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)
    {
        MString label = "1e";
        label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlueExp));

    // glueShear — creep threshold over the capacity of the glue
    aGlueShear = fnNum.create("glueShear", "gluS", MFnNumericData::kFloat, 0.5f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(2.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlueShear));

    // glueCreep — creep speed at 100% overload, m/s of the solver (0 = no creep)
    aGlueCreep = fnNum.create("glueCreep", "gluC", MFnNumericData::kFloat, 0.01f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(1.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlueCreep));

    // oGeo — shortName aligned with the reference (oGo)
    aOutGeo = fnTyped.create("oGeo", "oGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutGeo));

    MObject inputs[] = {aInGeo, MPxDeformerNode::envelope, weightList, aYoungsModulus, aYoungsModulusExp,
                        aPoissonRatio, aMassDensity, aRestScale, aPressure, aSurfaceTension,
                        aVolumeConservation, aVolumeConservationExp,
                        aCurvatureStiffness, aCurvatureStiffnessExp,
                        aTensileStiffness, aTensileStiffnessExp, aShearStiffness, aShearStiffnessExp,
                        aBendStiffness, aBendStiffnessExp, aClothMassDensity,
                        aGlue, aGlueExp, aGlueShear, aGlueCreep};
    for (auto& in : inputs)
        attributeAffects(in, aOutGeo);

    return MS::kSuccess;
}
