#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

// Cloth properties (cloth). Pure DG node, same role as tTissue but for a surface mesh
// simulated directly on its vertices (no tets): tGeo.oGeo -> tCloth.iGeo -> tMaterial.iGeo.
// Marks the payload as GeoKind::Cloth. Attribute names, short names and defaults follow the reference.
class TClothNode : public MPxNode
{
public:
    TClothNode() = default;
    ~TClothNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    static MObject  aInGeo;                   // iGeo / iGo
    static MObject  aEnable;                  // enable / enb
    static MObject  aAllowOverride;           // allowOverride / aOv  bool, default true (tAttributeOverride may drive this node)
    static MObject  aMaterial;                // material / mT      enum BaraffWitkinOz
    static MObject  aBendRestAngle;           // bendRestAngle / bRA enum mesh:zero
    static MObject  aRestScaleEnvelope;       // restScaleEnvelope / rSE  keyable
    static MObject  aGlueEnvelope;            // glueEnvelope / gEn    keyable, multiplies the glue of the material layers
    static MObject  aPressureEnvelope;        // pressureEnvelope / pE    keyable
    static MObject  aSurfaceTensionEnvelope;  // surfaceTensionEnvelope / sTE keyable
    static MObject  aInertialDamping;         // inertialDamping / iD  keyable 0..1
    static MObject  aCollisions;              // collisions / eC       keyable
    static MObject  aSelfCollisions;          // selfCollisions / eSC  keyable
    static MObject  aCollisionSets;           // collisionSets / cSet  string
    static MObject  aHardContact;             // hardContact / hC      keyable
    static MObject  aContactStiffness;        // contactStiffness / cSt keyable
    static MObject  aContactStiffnessExp;     // contactStiffnessExp / csE  enum 10^0..10^12 default 10^5
    static MObject  aContactSliding;          // contactSliding / cSl  keyable

    static MObject  aFields;                  // fields / fds  message array <- tFieldAdaptor.outField (live, no rebuild)

    static MObject  aOutGeo;                  // oGeo / oGo
};
