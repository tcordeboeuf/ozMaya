#include "DriverData.h"

MTypeId DriverData::kTypeId   = MTypeId(0x00127722);
MString DriverData::kTypeName = "DriverData";

void* DriverData::creator() { return new DriverData(); }

MTypeId DriverData::typeId() const { return kTypeId; }
MString DriverData::name()   const { return kTypeName; }

void DriverData::copy(const MPxData& other)
{
    if (other.typeId() == kTypeId)
    {
        const DriverData& o = static_cast<const DriverData&>(other);
        record = o.record;
        self   = o.self;
    }
}

// ASCII / binary serialization: unused (transient data, not stored)
MStatus DriverData::readASCII(const MArgList&, unsigned int&)  { return MS::kSuccess; }
MStatus DriverData::readBinary(std::istream&, unsigned int)    { return MS::kSuccess; }
MStatus DriverData::writeASCII(std::ostream&)                  { return MS::kSuccess; }
MStatus DriverData::writeBinary(std::ostream&)                 { return MS::kSuccess; }
