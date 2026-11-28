#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

// Injects the tissue properties into the GeoPayload.
// Pure MPxNode: no Maya geo, no Artisan.
// Placed in cascade before tTets : tGeo.oGeo -> tTissue.iGeo -> tTets.iGeo
class TTissueNode : public MPxNode
{
public:
    TTissueNode() = default;
    ~TTissueNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs — shortNames aligned with the reference
    static MObject  aInGeo;                   // iGeo / iGo
    static MObject  aEnable;                  // enable / en
    static MObject  aAllowOverride;           // allowOverride / aOv  bool, default true (tAttributeOverride may drive this node)
    static MObject  aMaterial;                // material / mat  enum: StVK NeoHookean Corotational Anisotropic
    static MObject  aCompressionResistance;   // compressionResistance / cR
    static MObject  aInertialDamping;         // inertialDamping / iDp
    static MObject  aRestScaleEnvelope;       // restScaleEnvelope / rSe  keyable
    static MObject  aGlueEnvelope;            // glueEnvelope / gEn   keyable, multiplies the glue of the material layers
    static MObject  aPressureEnvelope;        // pressureEnvelope / pEn   keyable
    static MObject  aCollisionSets;           // collisionSets / cSet  string
    static MObject  aCollisions;              // collisions / col
    static MObject  aCollisionVolume;         // collisionVolume / cVol  live, filters the creation of new contacts
    static MObject  aSelfCollisions;          // selfCollisions / sCol
    static MObject  aContactStiffness;        // contactStiffness / cSt
    static MObject  aContactStiffnessExp;     // contactStiffnessExp / cSe  enum 10^0..10^10 default 10^6
    static MObject  aContactSliding;          // contactSliding / cSl
    static MObject  aCurvatureStiffnessMode;  // curvatureStiffnessMode / csMode  enum Original=0 Approximate=1
    static MObject  aSurfaceTensionEnvelope; // surfaceTensionEnvelope / sTe — global multiplier for tMaterial.surfaceTension
    static MObject  aTransverseAnisotropy;   // transverseAnisotropy / taf — reference transverseAnisotropy (Anisotropic material + tFiber), 1 = isotropic, not keyable

    static MObject  aFields;                  // fields / fds  message array <- tFieldAdaptor.outField (live, no rebuild)

    // Subtissue wiring (messages, hidden): parent.oChildTissue -> child.iParentTissue
    static MObject  aParentTissue;            // iParentTissue / ipt
    static MObject  aChildTissue;             // oChildTissue / oct

    // Output
    static MObject  aOutGeo;                  // oGeo / oGo
};
