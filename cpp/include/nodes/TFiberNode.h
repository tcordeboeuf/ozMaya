#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPlugArray.h>
#include <maya/MMessage.h>

#include <cstdint>

// tFiber: one muscle fiber layer of a tissue. Deformer on the mesh (to paint weights and
// endPoints), passthrough on the geometry, appends a FiberLayer to the GeoData payload chain.
class TFiberNode : public MPxDeformerNode
{
public:
    TFiberNode() = default;
    ~TFiberNode() override;
    void postConstructor() override;   // delete guard of the payload chain (OzPayloadChain.h)

    MStatus deform(MDataBlock& data, MItGeometry& iter,
                   const MMatrix& localToWorld, unsigned int multiIndex) override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    // Painted weights / endPoints (Artisan) must dirty oGeo
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs — long / short names identical to the reference fiber
    static MObject  aInGeo;                // iGeo / iGo
    static MObject  aStrength;             // strength / stR   keyable, >= 0, default 12
    static MObject  aAllowOverride;        // allowOverride / aOv  bool, default true (tAttributeOverride may drive this node)
    static MObject  aStrengthExp;          // strengthExp / stE  enum 10^0..10^12, default 10^3
    static MObject  aContractionLimit;     // contractionLimit / clim  [0, 1], default 0
    static MObject  aExcitation;           // excitation / eX  keyable [0, 1], default 0
    static MObject  aRestExcitation;       // restExcitation / rEx  [0, 1], default 0, not keyable (pre-contracted rest n)
    static MObject  aEndPoints;           // endPoints / epts  paintable doubleArray
    static MObject  aEnableMuscleGrowth;   // enableMuscleGrowth / eMg  carried only, no effect on the solve
    static MObject  aMuscleGrowthScale;    // muscleGrowthScale / mG  carried only, no effect on the solve
    static MObject  aUseLoaForMuscleGrowth; // useLoaForMuscleGrowth / uLF  carried only, no effect on the solve

    static MObject  aInLineOfAction;       // iLineOfActionData / iLoAd  from tLineOfAction (optional)

    // Output
    static MObject  aOutGeo;               // oGeo / oGo

private:
    // Hash of the last endPoints map that was checked (warning emitted once per change)
    uint64_t m_checkedEndPointsHash = 0;
    bool     m_hasCheckedEndPoints  = false;
    MCallbackId m_deleteGuard = 0;
};
