#include "SetData.h"

MTypeId SetData::kTypeId   = MTypeId(0x0012771C);
MString SetData::kTypeName = "tSetData";

void* SetData::creator() { return new SetData(); }

MTypeId SetData::typeId() const { return kTypeId; }
MString SetData::name()   const { return kTypeName; }

void SetData::copy(const MPxData& other)
{
    if (other.typeId() == kTypeId)
        record = static_cast<const SetData&>(other).record;
}

// ASCII / binary serialization: unused (transient data, not stored)
MStatus SetData::readASCII(const MArgList&, unsigned int&)  { return MS::kSuccess; }
MStatus SetData::readBinary(std::istream&, unsigned int)    { return MS::kSuccess; }
MStatus SetData::writeASCII(std::ostream&)                  { return MS::kSuccess; }
MStatus SetData::writeBinary(std::ostream&)                 { return MS::kSuccess; }
