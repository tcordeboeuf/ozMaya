#include "TTissueNode.h"
#include "GeoData.h"
#include "FEMLog.h"
#include "CollisionSets.h"
#include "TFieldAdaptorNode.h"
#include <maya/MFnMessageAttribute.h>

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnStringData.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MGlobal.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MUuid.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>

MTypeId TTissueNode::typeId   = MTypeId(0x00127703);
MString TTissueNode::typeName = "tTissue";

MObject TTissueNode::aInGeo;
MObject TTissueNode::aEnable;
MObject TTissueNode::aAllowOverride;
MObject TTissueNode::aMaterial;
MObject TTissueNode::aCompressionResistance;
MObject TTissueNode::aInertialDamping;
MObject TTissueNode::aRestScaleEnvelope;
MObject TTissueNode::aGlueEnvelope;
MObject TTissueNode::aPressureEnvelope;
MObject TTissueNode::aCollisions;
MObject TTissueNode::aCollisionSets;
MObject TTissueNode::aCollisionVolume;
MObject TTissueNode::aSelfCollisions;
MObject TTissueNode::aContactStiffness;
MObject TTissueNode::aContactStiffnessExp;
MObject TTissueNode::aContactSliding;
MObject TTissueNode::aSurfaceTensionEnvelope;
MObject TTissueNode::aTransverseAnisotropy;
MObject TTissueNode::aCurvatureStiffnessMode;
MObject TTissueNode::aFields;
MObject TTissueNode::aParentTissue;
MObject TTissueNode::aChildTissue;
MObject TTissueNode::aOutGeo;

void* TTissueNode::creator() { return new TTissueNode(); }

MStatus TTissueNode::compute(const MPlug& plug, MDataBlock& data)
{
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
        MFnPluginData fnInData(inObj);
        GeoData* inGd = static_cast<GeoData*>(fnInData.data());
        if (inGd) outGd->payload = inGd->payload;
    }

    // tGeo disables an incomplete fat body (tissue_enable false upstream)
    outGd->payload.tissue_enable              = data.inputValue(aEnable).asBool() && outGd->payload.tissue_enable;
    outGd->payload.allow_override             = data.inputValue(aAllowOverride).asBool();
    outGd->payload.material_model             = (int)data.inputValue(aMaterial).asShort();
    outGd->payload.compression_resistance     = data.inputValue(aCompressionResistance).asFloat();
    outGd->payload.inertial_damping           = data.inputValue(aInertialDamping).asFloat();
    outGd->payload.rest_scale_envelope        = data.inputValue(aRestScaleEnvelope).asFloat();
    outGd->payload.pressure_envelope          = data.inputValue(aPressureEnvelope).asFloat();
    outGd->payload.tissue_glue_envelope       = data.inputValue(aGlueEnvelope).asFloat();   // live
    outGd->payload.tissue_collisions          = data.inputValue(aCollisions).asBool();
    {
        const MString sets = data.inputValue(aCollisionSets).asString();
        if (!collision_sets::parse(sets.asChar(), outGd->payload.collision_sets))
            MGlobal::displayWarning(MString("tTissue: invalid collisionSets \"") + sets + "\", the set is cleared (no collision with other bodies). Example of valid input \"0 2 5 10\".");
    }
    outGd->payload.tissue_collision_volume    = data.inputValue(aCollisionVolume).asBool();
    outGd->payload.self_collision             = data.inputValue(aSelfCollisions).asBool();
    outGd->payload.tissue_contact_stiffness   = data.inputValue(aContactStiffness).asFloat();
    outGd->payload.tissue_contact_stiffness_exp = (int)data.inputValue(aContactStiffnessExp).asShort();
    outGd->payload.tissue_contact_sliding     = data.inputValue(aContactSliding).asBool();
    outGd->payload.surface_tension_envelope   = data.inputValue(aSurfaceTensionEnvelope).asFloat();
    outGd->payload.curvature_stiffness_mode   = (int)data.inputValue(aCurvatureStiffnessMode).asShort();
    outGd->payload.transverse_anisotropy      = (float)data.inputValue(aTransverseAnisotropy).asDouble();

    TFieldAdaptorNode::collectAdaptorNames(thisMObject(), aFields, outGd->payload.field_adaptors);

    // Subtissue: uuid of this tissue and of the tTissue wired to iParentTissue (stable across rename / save)
    {
        const MObject self = thisMObject();
        outGd->payload.tissue_uuid = MFnDependencyNode(self).uuid().asString().asChar();
        outGd->payload.parent_tissue_uuid.clear();
        MPlugArray srcs;
        MPlug(self, aParentTissue).connectedTo(srcs, true, false);
        for (unsigned int i = 0; i < srcs.length(); ++i)
        {
            MFnDependencyNode fnP(srcs[i].node());
            if (fnP.typeId() != typeId) continue;
            outGd->payload.parent_tissue_uuid = fnP.uuid().asString().asChar();
            break;
        }
    }

    MDataHandle outH = data.outputValue(aOutGeo);
    outH.setMPxData(outGd);
    data.setClean(aOutGeo);

    return MS::kSuccess;
}

MStatus TTissueNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MFnEnumAttribute    fnEnum;
    MStatus             status;

    aInGeo = fnTyped.create("iGeo", "iGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInGeo));

    aEnable = fnNum.create("enable", "enb", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aEnable));

    // allowOverride: a tAttributeOverride cited by a tSet that holds this body can move the live floats of this node;
    // off keeps the node's own values. Not keyable, never part of the scene signature.
    aAllowOverride = fnNum.create("allowOverride", "aOv", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAllowOverride));

    aMaterial = fnEnum.create("material", "mT", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("StVK",        0);
    fnEnum.addField("NeoHookean",        1);
    fnEnum.addField("Corotational",      2);
    fnEnum.addField("Anisotropic",       3);
    fnEnum.addField("StableNeoHookean",  4);
    fnEnum.addField("StableNeoHookeanLog", 5);   // only in a solver built with OZ_PIXAR_SNH, else falls back to 4 (warning)
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaterial));

    aCompressionResistance = fnNum.create("compressionResistance", "cR",
                                           MFnNumericData::kFloat, 20000.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCompressionResistance));

    aInertialDamping = fnNum.create("inertialDamping", "iD",
                                     MFnNumericData::kFloat, 0.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setMax(1.f);
    fnNum.setStorable(true); fnNum.setKeyable(true); fnNum.setChannelBox(true);   // animated per substep, never rebuilds
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInertialDamping));

    // restScaleEnvelope — keyable (unlike tMaterial.restScale). Reference: effective scale = restScale^envelope,
    // 0 = no effect, negative inverts the effect, > 1 exaggerates it (no hard limits)
    aRestScaleEnvelope = fnNum.create("restScaleEnvelope", "rSE",
                                       MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setSoftMin(-1.f); fnNum.setSoftMax(2.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRestScaleEnvelope));

    // pressureEnvelope — keyable, multiplies tMaterial.pressure (no hard limits, as the reference)
    aPressureEnvelope = fnNum.create("pressureEnvelope", "pE",
                                      MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setSoftMin(-1.f); fnNum.setSoftMax(2.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPressureEnvelope));

    // glueEnvelope — keyable, multiplies tMaterial.glue (live, not part of the scene signature)
    aGlueEnvelope = fnNum.create("glueEnvelope", "gEn", MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(2.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlueEnvelope));

    // surfaceTensionEnvelope — keyable, multiplies tMaterial.surfaceTension (no hard limits, as the reference)
    aSurfaceTensionEnvelope = fnNum.create("surfaceTensionEnvelope", "sTE", MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setSoftMin(-1.f); fnNum.setSoftMax(2.f);
    fnNum.setStorable(true); fnNum.setKeyable(true); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSurfaceTensionEnvelope));

    // transverseAnisotropy — stiffness ratio across/along the fibre of an Anisotropic material (needs a tFiber).
    // Not keyable (build parameter: part of the scene signature), min 0 (clamped to 1e-3 at build, the reference crashes at 0)
    aTransverseAnisotropy = fnNum.create("transverseAnisotropy", "taf", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTransverseAnisotropy));

    // curvatureStiffnessMode — Reference: Original (mesh-consistent) or Approximate (cheaper, needs retuning)
    aCurvatureStiffnessMode = fnEnum.create("curvatureStiffnessMode", "csMode", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("Original",    0);
    fnEnum.addField("Approximate", 1);
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCurvatureStiffnessMode));



    // keyable: read live, it filters the creation of new contacts (key it off on a bad frame)
    aCollisions = fnNum.create("collisions", "eC", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisions));

    {
        MFnStringData fnStr;
        MObject defaultSets = fnStr.create("0");
        aCollisionSets = fnTyped.create("collisionSets", "cSet", MFnData::kString, defaultSets, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true); fnTyped.setKeyable(false); fnTyped.setChannelBox(true);   // reference: channel box (live, C)
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisionSets));
    }

    // collisionVolume — live, filters the creation of new contacts (reference)
    aCollisionVolume = fnNum.create("collisionVolume", "cV", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisionVolume));

    // selfCollisions / contactStiffness(Exp) / contactSliding: keyable, live with the reference C semantics (keyable audit)
    aSelfCollisions = fnNum.create("selfCollisions", "eSC", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSelfCollisions));

    aContactStiffness = fnNum.create("contactStiffness", "cSt",
                                      MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactStiffness));

    // contactStiffnessExp — enum 10^0..10^12, default 6
    aContactStiffnessExp = fnEnum.create("contactStiffnessExp", "csE", 6, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)   // 10^0..10^12 like the reference (a converted rig may use 11 / 12)
    {
        MString label = "10^"; label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(true);   // live, reference C: applies to the contacts created from now on
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactStiffnessExp));

    aContactSliding = fnNum.create("contactSliding", "cSl", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);   // 0 = sticky contacts (docs/theory/contacts.rst)
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactSliding));

    {
        MFnMessageAttribute fnMsg;
        aFields = fnMsg.create("fields", "fds", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnMsg.setArray(true); fnMsg.setIndexMatters(false); fnMsg.setStorable(true);
        fnMsg.setKeyable(false); fnMsg.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aFields));
    }

    // Subtissue wiring: parent.oChildTissue -> child.iParentTissue (messages, hidden)
    {
        MFnMessageAttribute fnMsg;
        aParentTissue = fnMsg.create("iParentTissue", "ipt", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnMsg.setStorable(true); fnMsg.setKeyable(false); fnMsg.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aParentTissue));

        aChildTissue = fnMsg.create("oChildTissue", "oct", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnMsg.setStorable(true); fnMsg.setKeyable(false); fnMsg.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aChildTissue));
    }

    aOutGeo = fnTyped.create("oGeo", "oGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutGeo));

    MObject inputs[] = {aInGeo, aEnable, aAllowOverride, aMaterial, aCompressionResistance, aInertialDamping,
                        aRestScaleEnvelope, aPressureEnvelope, aGlueEnvelope, aCollisions, aCollisionSets, aCollisionVolume,
                        aSelfCollisions, aContactStiffness, aContactStiffnessExp, aContactSliding,
                        aSurfaceTensionEnvelope,
                        aCurvatureStiffnessMode, aTransverseAnisotropy};
    for (auto& in : inputs)
        attributeAffects(in, aOutGeo);
    attributeAffects(aFields, aOutGeo);
    attributeAffects(aParentTissue, aOutGeo);

    return MS::kSuccess;
}
