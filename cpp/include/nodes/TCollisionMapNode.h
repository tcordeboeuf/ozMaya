#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPlugArray.h>
#include <maya/MMessage.h>

// tCollisionMap: painted map that cuts the contacts of a tissue. Deformer on the mesh (paint map, created at 0 =
// collides, painted 1 = the vertex takes no part in any contact: neither pushed nor target, tissue / tissue, self,
// bone -> tissue and tissue -> bone), pass-through on the geometry. Appends its map to GeoPayload::collision_off
// (max of the maps of the chain, threshold 0.5 applied by contactSurfaceSides). Built into the contact tables:
// repainting rebuilds the scene. Not for a cloth.
class TCollisionMapNode : public MPxDeformerNode
{
public:
    TCollisionMapNode() = default;
    ~TCollisionMapNode() override;
    void postConstructor() override;   // delete guard of the payload chain (OzPayloadChain.h)

    MStatus deform(MDataBlock& data, MItGeometry& iter,
                   const MMatrix& localToWorld, unsigned int multiIndex) override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    // Painted weights (Artisan) must dirty oGeo
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    static MObject  aInGeo;   // iGeo / iGo
    static MObject  aOutGeo;  // oGeo / oGo

private:
    MCallbackId m_deleteGuard = 0;
};
