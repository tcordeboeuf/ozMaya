#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MDataBlock.h>
#include <maya/MMessage.h>

// tAttributeOverride (docs/theory/overrides_and_probes.rst): a weight (animated 0..1) that
// moves float attributes of the bodies of a tSet from their own value to a fixed one, v = lerp(v, value, weight).
// The set cites the node by name in its overrideRule ("@contract"); the node publishes its weight and entries on
// oOverride (DriverData) -> sofaSolverShape.iOverrides[k].
//
// The entries are REAL dynamic attributes (addAttr, double, keyable, channel box) named "<nodeType>_<longName>"
// (tFiber_excitation: OzOverrideAttrs.h lists the valid names). Maya cannot declare attributeAffects for a dynamic
// attribute: setDependentsDirty dirties the outputs when one of them changes (animation included). A dynamic attribute
// whose name is not in the table is ignored.
class TAttributeOverrideNode : public MPxNode
{
public:
    TAttributeOverrideNode() = default;
    ~TAttributeOverrideNode() override;

    // Deleting the node removes its element of the tOverrideController (OzOverrideController.h)
    void postConstructor() override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;

    static MObject aWeight;          // weight / wgt        keyable [0, 1]
    static MObject aOutOverride;     // oOverride / oOv     DriverData, hidden, not storable, not writable
    static MObject aOutInfo;         // oOverrideInfo / oOvi text dump of the same record (tests), hidden, not storable

private:
    MCallbackId m_deleteCb = 0;
};
