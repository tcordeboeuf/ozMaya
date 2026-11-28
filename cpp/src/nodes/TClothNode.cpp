#include "TClothNode.h"
#include "GeoData.h"
#include "FEMLog.h"
#include "CollisionSets.h"
#include "TFieldAdaptorNode.h"
#include <maya/MFnMessageAttribute.h>

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnStringData.h>
#include <maya/MFnPluginData.h>
#include <maya/MGlobal.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>

MTypeId TClothNode::typeId   = MTypeId(0x00127701);
MString TClothNode::typeName = "tCloth";

MObject TClothNode::aInGeo;
MObject TClothNode::aEnable;
MObject TClothNode::aAllowOverride;
MObject TClothNode::aMaterial;
MObject TClothNode::aBendRestAngle;
MObject TClothNode::aRestScaleEnvelope;
MObject TClothNode::aGlueEnvelope;
MObject TClothNode::aPressureEnvelope;
MObject TClothNode::aSurfaceTensionEnvelope;
MObject TClothNode::aInertialDamping;
MObject TClothNode::aCollisions;
MObject TClothNode::aSelfCollisions;
MObject TClothNode::aCollisionSets;
MObject TClothNode::aHardContact;
MObject TClothNode::aContactStiffness;
MObject TClothNode::aContactStiffnessExp;
MObject TClothNode::aContactSliding;
MObject TClothNode::aFields;
MObject TClothNode::aOutGeo;

void* TClothNode::creator() { return new TClothNode(); }

MStatus TClothNode::compute(const MPlug& plug, MDataBlock& data)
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

    GeoPayload& pl = outGd->payload;
    pl.kind                     = GeoKind::Cloth;
    pl.tissue_enable            = data.inputValue(aEnable).asBool();
    pl.allow_override           = data.inputValue(aAllowOverride).asBool();
    pl.cloth_material           = (int)data.inputValue(aMaterial).asShort();
    pl.cloth_bend_rest_angle    = (int)data.inputValue(aBendRestAngle).asShort();
    pl.rest_scale_envelope      = (float)data.inputValue(aRestScaleEnvelope).asDouble();
    pl.pressure_envelope        = (float)data.inputValue(aPressureEnvelope).asDouble();
    pl.tissue_glue_envelope     = (float)data.inputValue(aGlueEnvelope).asDouble();   // live
    pl.surface_tension_envelope = (float)data.inputValue(aSurfaceTensionEnvelope).asDouble();
    pl.inertial_damping         = (float)data.inputValue(aInertialDamping).asDouble();
    pl.tissue_collisions        = data.inputValue(aCollisions).asBool();
    pl.self_collision           = data.inputValue(aSelfCollisions).asBool();
    {
        const MString sets = data.inputValue(aCollisionSets).asString();
        if (!collision_sets::parse(sets.asChar(), pl.collision_sets))
            MGlobal::displayWarning(MString("tCloth: invalid collisionSets \"") + sets + "\", the set is cleared (no collision with other bodies). Example of valid input \"0 2 5 10\".");
    }
    pl.cloth_hard_contact       = data.inputValue(aHardContact).asBool();
    pl.tissue_contact_stiffness = (float)data.inputValue(aContactStiffness).asDouble();
    pl.tissue_contact_stiffness_exp = (int)data.inputValue(aContactStiffnessExp).asShort();
    pl.tissue_contact_sliding   = data.inputValue(aContactSliding).asBool();

    TFieldAdaptorNode::collectAdaptorNames(thisMObject(), aFields, pl.field_adaptors);

    MDataHandle outH = data.outputValue(aOutGeo);
    outH.setMPxData(outGd);
    data.setClean(aOutGeo);

    return MS::kSuccess;
}

MStatus TClothNode::initialize()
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
    fnEnum.addField("BaraffWitkinOz", 0);
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaterial));

    // bendRestAngle: mesh = rest curvature of the input mesh, zero = flat rest
    aBendRestAngle = fnEnum.create("bendRestAngle", "bRA", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("mesh", 0);
    fnEnum.addField("zero", 1);
    fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBendRestAngle));

    // Envelopes: no bounds (the reference accepts < 0 and > 1)
    aRestScaleEnvelope = fnNum.create("restScaleEnvelope", "rSE", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRestScaleEnvelope));

    aPressureEnvelope = fnNum.create("pressureEnvelope", "pE", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPressureEnvelope));

    aGlueEnvelope = fnNum.create("glueEnvelope", "gEn", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setSoftMax(2.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlueEnvelope));

    aSurfaceTensionEnvelope = fnNum.create("surfaceTensionEnvelope", "sTE", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSurfaceTensionEnvelope));

    aInertialDamping = fnNum.create("inertialDamping", "iD", MFnNumericData::kDouble, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInertialDamping));

    aCollisions = fnNum.create("collisions", "eC", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisions));

    // no cloth self-collision (neither does the reference): channel box only (keyable audit)
    aSelfCollisions = fnNum.create("selfCollisions", "eSC", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSelfCollisions));

    MFnStringData fnStr;
    MObject defaultSets = fnStr.create("0");
    aCollisionSets = fnTyped.create("collisionSets", "cSet", MFnData::kString, defaultSets, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(true); fnTyped.setKeyable(false); fnTyped.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisionSets));

    // The reference cloth hardContact is keyable but hidden and has no effect (measured, keyable audit): hidden here too
    aHardContact = fnNum.create("hardContact", "hC", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aHardContact));

    aContactStiffness = fnNum.create("contactStiffness", "cSt", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactStiffness));

    // contactStiffnessExp: enum 10^0..10^12, the field value is the exponent, default 5
    aContactStiffnessExp = fnEnum.create("contactStiffnessExp", "csE", 5, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)
    {
        MString label = "10^"; label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(true);   // live like contactStiffness (reference C)
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactStiffnessExp));

    aContactSliding = fnNum.create("contactSliding", "cSl", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactSliding));

    {
        MFnMessageAttribute fnMsg;
        aFields = fnMsg.create("fields", "fds", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnMsg.setArray(true); fnMsg.setIndexMatters(false); fnMsg.setStorable(true);
        fnMsg.setKeyable(false); fnMsg.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aFields));
    }

    aOutGeo = fnTyped.create("oGeo", "oGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutGeo));

    MObject inputs[] = {aInGeo, aEnable, aAllowOverride, aMaterial, aBendRestAngle, aRestScaleEnvelope, aPressureEnvelope, aGlueEnvelope,
                        aSurfaceTensionEnvelope, aInertialDamping, aCollisions, aSelfCollisions,
                        aCollisionSets, aHardContact, aContactStiffness, aContactStiffnessExp,
                        aContactSliding};
    for (auto& in : inputs)
        attributeAffects(in, aOutGeo);
    attributeAffects(aFields, aOutGeo);

    return MS::kSuccess;
}
