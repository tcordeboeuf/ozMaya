#pragma once

#include <maya/MPxData.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MObjectHandle.h>
#include "OzDriverRules.h"

// What a driver node publishes: tAttributeOverride.oOverride -> sofaSolverShape.iOverrides[k] (kind override) and
// tDampingProbe.oProbe -> iProbes[k] (kind probe). The tSet rules cite the drivers by name; the solver reads the weight
// and the entries here (docs/theory/overrides_and_probes.rst).
// Same pattern as SetData: pure transport, serialization is a no-op (transient data, never stored).
class DriverData : public MPxData
{
public:
    DriverData() = default;
    ~DriverData() override = default;

    MStatus         readASCII(const MArgList& args, unsigned int& lastParsedIndex) override;
    MStatus         readBinary(std::istream& in, unsigned int length) override;
    MStatus         writeASCII(std::ostream& out) override;
    MStatus         writeBinary(std::ostream& out) override;
    void            copy(const MPxData& other) override;
    MTypeId         typeId() const override;
    MString         name() const override;

    static void*    creator();

    static MTypeId  kTypeId;
    static MString  kTypeName;

    oz_driver::Driver record;   // record.name is stale after a rename: the solver reads the live name through `self`
    MObjectHandle     self;     // the driver node
};
