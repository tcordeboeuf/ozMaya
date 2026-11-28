#include "TCollisionMapNode.h"
#include "OzPayloadChain.h"
#include "GeoData.h"
#include "PartMapping.h"
#include "FEMLog.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnPluginData.h>
#include <maya/MPlug.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MItGeometry.h>
#include <maya/MMatrix.h>
#include <maya/MGlobal.h>

#include <algorithm>
#include <vector>

MTypeId TCollisionMapNode::typeId   = MTypeId(0x0012771D);
MString TCollisionMapNode::typeName = "tCollisionMap";

MObject TCollisionMapNode::aInGeo;
MObject TCollisionMapNode::aOutGeo;

void* TCollisionMapNode::creator() { return new TCollisionMapNode(); }

void TCollisionMapNode::postConstructor()
{
    MPxDeformerNode::postConstructor();
    m_deleteGuard = oz_payload_chain::installDeleteGuard(thisMObject());
}

TCollisionMapNode::~TCollisionMapNode()
{
    if (m_deleteGuard) MMessage::removeCallback(m_deleteGuard);
}

MStatus TCollisionMapNode::deform(MDataBlock&, MItGeometry&, const MMatrix&, unsigned int)
{
    // Pass-through: the map only contributes to the payload chain
    return MS::kSuccess;
}

MStatus TCollisionMapNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // Paint (Artisan) on weightList must dirty oGeo
    if (plug == weightList || plug.parent() == weightList)
    {
        MPlug outPlug(thisMObject(), aOutGeo);
        plugArray.append(outPlug);
    }
    return MPxDeformerNode::setDependentsDirty(plug, plugArray);
}

MStatus TCollisionMapNode::compute(const MPlug& plug, MDataBlock& data)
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
    const size_t nV = pl.positions.size() / 3;

    if (pl.kind == GeoKind::Cloth)
    {
        MGlobal::displayWarning(MString("[fem] ") + MFnDependencyNode(thisMObject()).name()
                                + ": a collision map does not apply to a cloth, ignored");
    }
    else if (nV > 0)
    {
        // Painted map of every geometry, mapped to the body parts. Created at 0 (collides): an unpainted geometry
        // reads 0; elements left unstored by Artisan on a painted geometry read the Maya default 1.
        std::vector<float> w;
        if (part_mapping::read_weights(data, weightList, weights, pl, 0.f, w) && w.size() == nV)
        {
            const float env = data.inputValue(MPxDeformerNode::envelope).asFloat();
            if (pl.collision_off.size() != nV) pl.collision_off.assign(nV, 0.f);
            for (size_t v = 0; v < nV; ++v)
                pl.collision_off[v] = std::max(pl.collision_off[v], w[v] * env);
        }
    }

    MDataHandle outH = data.outputValue(aOutGeo);
    outH.setMPxData(outGd);
    data.setClean(aOutGeo);

    return MS::kSuccess;
}

MStatus TCollisionMapNode::initialize()
{
    MFnTypedAttribute fnTyped;
    MStatus           status;

    aInGeo = fnTyped.create("iGeo", "iGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInGeo));

    aOutGeo = fnTyped.create("oGeo", "oGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutGeo));

    MObject inputs[] = {aInGeo, MPxDeformerNode::envelope, weightList};
    for (auto& in : inputs)
        attributeAffects(in, aOutGeo);

    return MS::kSuccess;
}
