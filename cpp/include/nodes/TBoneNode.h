#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

// Passive collider: receives the rest-pose topology through GeoData (tGeo)
// and the animated Maya worldMesh. Produces a GeoData kind=Collider.
// Connects to sofaSolverShape.iGeo[n]. No simulation feedback.
class TBoneNode : public MPxNode
{
public:
    TBoneNode() = default;
    ~TBoneNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs — shortNames aligned with the reference bone
    static MObject  aInGeo;                   // iGeo / iGo
    static MObject  aAnimatedMesh;            // animatedMesh / aM
    static MObject  aEnable;                  // enable / en
    static MObject  aAllowOverride;           // allowOverride / aOv  bool, default true (tAttributeOverride may drive this node)
    static MObject  aCollisionSets;           // collisionSets / cSet  string
    static MObject  aCollisions;              // collisions / col
    static MObject  aCollisionVolume;         // collisionVolume / cVol  live, filters the creation of new contacts
    static MObject  aContactStiffness;        // contactStiffness / cSt
    static MObject  aContactStiffnessExp;     // contactStiffnessExp / cSe  enum 10^0..10^10 default 10^6
    static MObject  aContactSliding;          // contactSliding / cSl
    static MObject  aGlue;                    // glue / glu  contact glue [Pa] mantissa (live)
    static MObject  aGlueExp;                 // glueExp / gluE  enum 10^0..10^12 default 10^3
    static MObject  aGlueShear;               // glueShear / gluS
    static MObject  aGlueEnvelope;            // glueEnvelope / gEn  keyable, multiplies glue (live; drivable by a tAttributeOverride)
    static MObject  aGlueCreep;               // glueCreep / gluC  [m/s of the solver]

    // Output — shortName aligned with the reference
    static MObject  aOutGeo;                  // oGeo / oGo
};
