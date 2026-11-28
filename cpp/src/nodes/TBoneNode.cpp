#include "TBoneNode.h"
#include "GeoData.h"
#include "GeoPayload.h"
#include "FEMLog.h"
#include "CollisionSets.h"
#include "OzMeshSurface.h"
#include <maya/MPlug.h>

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnStringData.h>
#include <maya/MFnMesh.h>
#include <maya/MFnData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnDagNode.h>
#include <maya/MDagPath.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MPointArray.h>
#include <maya/MFloatVectorArray.h>
#include <maya/MGlobal.h>

MTypeId TBoneNode::typeId   = MTypeId(0x0012770A);
MString TBoneNode::typeName = "tBone";

MObject TBoneNode::aInGeo;
MObject TBoneNode::aAnimatedMesh;
MObject TBoneNode::aEnable;
MObject TBoneNode::aAllowOverride;
MObject TBoneNode::aCollisions;
MObject TBoneNode::aCollisionSets;
MObject TBoneNode::aCollisionVolume;
MObject TBoneNode::aContactStiffness;
MObject TBoneNode::aContactStiffnessExp;
MObject TBoneNode::aContactSliding;
MObject TBoneNode::aGlue;
MObject TBoneNode::aGlueExp;
MObject TBoneNode::aGlueShear;
MObject TBoneNode::aGlueEnvelope;
MObject TBoneNode::aGlueCreep;
MObject TBoneNode::aOutGeo;

void* TBoneNode::creator() { return new TBoneNode(); }

MStatus TBoneNode::compute(const MPlug& plug, MDataBlock& data)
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

    outGd->payload.kind                     = GeoKind::Collider;
    outGd->payload.node_name                = MFnDependencyNode(thisMObject()).name().asChar();
    outGd->payload.bone_enable              = data.inputValue(aEnable).asBool();
    outGd->payload.allow_override           = data.inputValue(aAllowOverride).asBool();
    outGd->payload.bone_collisions          = data.inputValue(aCollisions).asBool();
    {
        const MString sets = data.inputValue(aCollisionSets).asString();
        if (!collision_sets::parse(sets.asChar(), outGd->payload.collision_sets))
            MGlobal::displayWarning(MString("tBone: invalid collisionSets \"") + sets + "\", the set is cleared (no collision with other bodies). Example of valid input \"0 2 5 10\".");
    }
    outGd->payload.bone_collision_volume    = data.inputValue(aCollisionVolume).asBool();
    outGd->payload.bone_contact_stiffness   = data.inputValue(aContactStiffness).asFloat();
    outGd->payload.bone_contact_stiffness_exp = (int)data.inputValue(aContactStiffnessExp).asShort();
    outGd->payload.bone_contact_sliding     = data.inputValue(aContactSliding).asBool();
    // contact glue (live, never part of the scene signature)
    outGd->payload.bone_glue                = data.inputValue(aGlue).asFloat();
    outGd->payload.bone_glue_exp            = (int)data.inputValue(aGlueExp).asShort();
    outGd->payload.bone_glue_shear          = data.inputValue(aGlueShear).asFloat();
    outGd->payload.bone_glue_creep          = data.inputValue(aGlueCreep).asFloat();
    // tissue_glue_envelope is ONE payload field shared by tTissue, tCloth and tBone (the glue envelope of the body)
    outGd->payload.tissue_glue_envelope     = data.inputValue(aGlueEnvelope).asFloat();

    // Read the animated positions from the worldMesh - only if an external source is connected
    MPlug animPlug(thisMObject(), aAnimatedMesh);

    // DAG path of the source shape for the live draw
    if (animPlug.isDestination())
    {
        MPlugArray srcs;
        animPlug.connectedTo(srcs, true, false);
        if (srcs.length() > 0)
        {
            MFnDagNode fnDag(srcs[0].node());
            MDagPath dp;
            fnDag.getPath(dp);
            outGd->payload.dag_path = dp.fullPathName().asChar();
        }
    }

    MDataHandle meshH  = data.inputValue(aAnimatedMesh);
    MObject     meshObj = meshH.asMesh();
    if (!meshObj.isNull() && animPlug.isDestination())
    {
        MFnMesh fnMesh(meshObj, &pdStatus);
        if (pdStatus == MS::kSuccess)
        {
            MPointArray pts;
            fnMesh.getPoints(pts, MSpace::kWorld);

            const size_t nExpected = outGd->payload.positions.size() / 3;
            if (pts.length() != (unsigned int)nExpected)
            {
                MGlobal::displayWarning(
                    MString("[tBone] topology mismatch: animatedMesh verts=")
                    + (int)pts.length() + " vs restPose verts=" + (int)nExpected
                    + " — animated_positions not filled"
                );
            }
            else
            {
                outGd->payload.animated_positions.resize(pts.length() * 3);
                for (unsigned int i = 0; i < pts.length(); ++i)
                {
                    outGd->payload.animated_positions[i * 3 + 0] = (float)pts[i].x;
                    outGd->payload.animated_positions[i * 3 + 1] = (float)pts[i].y;
                    outGd->payload.animated_positions[i * 3 + 2] = (float)pts[i].z;
                }

                // normals: the neutral surface law on the float world positions just stored
                outGd->payload.animated_normals.clear();
                oz_mesh_surface::normals(fnMesh, outGd->payload.animated_positions.data(), pts.length(), outGd->payload.animated_normals);
            }
        }
    }

    MDataHandle outH = data.outputValue(aOutGeo);
    outH.setMPxData(outGd);
    data.setClean(aOutGeo);

    return MS::kSuccess;
}

MStatus TBoneNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MFnEnumAttribute    fnEnum;
    MStatus             status;

    aInGeo = fnTyped.create("iGeo", "iGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInGeo));

    aAnimatedMesh = fnTyped.create("animatedMesh", "aM", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAnimatedMesh));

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

    aContactStiffness = fnNum.create("contactStiffness", "cSt",
                                      MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);   // live, reference C (keyable audit)
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactStiffness));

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
    fnNum.setStorable(true); fnNum.setKeyable(true);   // 0 = sticky contacts, live (reference C)
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aContactSliding));

    // glue — adhesive contacts [Pa] (mantissa, final = glue * 10^glueExp), live
    aGlue = fnNum.create("glue", "glu", MFnNumericData::kFloat, 0.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(10.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlue));

    aGlueExp = fnEnum.create("glueExp", "gluE", 3, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)
    {
        MString label = "10^"; label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlueExp));

    // glueShear — creep threshold over the capacity; glueCreep — creep speed at 100% overload, m/s of the solver (0 = no creep)
    aGlueShear = fnNum.create("glueShear", "gluS", MFnNumericData::kFloat, 0.5f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(2.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlueShear));

    aGlueCreep = fnNum.create("glueCreep", "gluC", MFnNumericData::kFloat, 0.01f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(1.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlueCreep));

    // glueEnvelope - keyable, multiplies glue (live, not part of the scene signature); the attribute a tAttributeOverride drives
    aGlueEnvelope = fnNum.create("glueEnvelope", "gEn", MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setSoftMax(2.f);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aGlueEnvelope));

    aOutGeo = fnTyped.create("oGeo", "oGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutGeo));

    MObject inputs[] = {aInGeo, aAnimatedMesh, aEnable, aAllowOverride, aCollisions, aCollisionSets, aCollisionVolume,
                        aContactStiffness, aContactStiffnessExp, aContactSliding,
                        aGlue, aGlueExp, aGlueShear, aGlueCreep, aGlueEnvelope};
    for (auto& in : inputs)
        attributeAffects(in, aOutGeo);

    return MS::kSuccess;
}
