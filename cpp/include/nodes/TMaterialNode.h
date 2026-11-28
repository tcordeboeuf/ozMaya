#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPlugArray.h>
#include <maya/MMessage.h>

class TMaterialNode : public MPxDeformerNode
{
public:
    TMaterialNode() = default;
    ~TMaterialNode() override;
    void postConstructor() override;   // delete guard of the payload chain (OzPayloadChain.h)

    MStatus deform(MDataBlock& data, MItGeometry& iter,
                   const MMatrix& localToWorld, unsigned int multiIndex) override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    // Painted weights (Artisan) must dirty oGeo
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;

    // iGeo connected: the channel box shows only the attributes of the body kind (reference material look)
    MStatus connectionMade(const MPlug& plug, const MPlug& otherPlug, bool asSrc) override;

    // Body kind of a tMaterial: walks the iGeo chain upstream to its tTissue / tCloth. "tissue", "cloth" or "" (unknown)
    static MString bodyKind(const MObject& node);
    // channelBox flag of the tissue-only and cloth-only attributes from the body kind (unknown: both shown)
    static void applyBodyKind(const MObject& node);

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs — shortNames align with the reference material
    static MObject  aInGeo;              // iGeo   / iGo
    static MObject  aYoungsModulus;      // youngsModulus / ym
    static MObject  aYoungsModulusExp;   // youngsModulusExp / yMe  enum 10^0..10^12 default 10^3
    static MObject  aPoissonRatio;       // poissonsRatio / pR
    static MObject  aMassDensity;        // massDensity / mDn
    // Cloth set (used instead of the tissue ones when the payload is a cloth; reference order: after massDensity)
    static MObject  aTensileStiffness;     // tensileStiffness / tSt  >= 0, default 5
    static MObject  aTensileStiffnessExp;  // tensileStiffnessExp / tse  enum 10^0..10^12 default 10^3
    static MObject  aShearStiffness;       // shearStiffness / sSt  >= 0, default 5
    static MObject  aShearStiffnessExp;    // shearStiffnessExp / sse  enum 10^0..10^12 default 10^2
    static MObject  aBendStiffness;        // bendStiffness / bSt  >= 0, default 1
    static MObject  aBendStiffnessExp;     // bendStiffnessExp / bSe  enum 10^-10..10^10 (value = exponent) default 10^-5
    static MObject  aClothMassDensity;     // clothMassDensity / cmD  kg/m^2, default 0.1
    static MObject  aRestScale;          // restScale / rSt  — stub
    static MObject  aGlue;               // glue / glu  — contact glue [Pa] mantissa (live)
    static MObject  aGlueExp;            // glueExp / gluE  enum 10^0..10^12 default 10^3
    static MObject  aGlueShear;          // glueShear / gluS  creep threshold over the capacity
    static MObject  aGlueCreep;          // glueCreep / gluC  creep speed at 100% overload [m/s of the solver]
    static MObject  aPressure;           // pressure / prs   — stub
    static MObject  aSurfaceTension;     // surfaceTension / sTn
    static MObject  aVolumeConservation;     // volumeConservation / vCs
    static MObject  aVolumeConservationExp;  // volumeConservationExp / vCe  enum 10^0..10^12 default 10^6
    static MObject  aCurvatureStiffness;     // curvatureStiffness / biSt
    static MObject  aCurvatureStiffnessExp;  // curvatureStiffnessExp / biSe  enum 10^-10..10^10 (value = exponent) default 10^0

    // Output — shortName align with the reference
    static MObject  aOutGeo;             // oGeo / oGo

private:
    MCallbackId m_deleteGuard = 0;
};
