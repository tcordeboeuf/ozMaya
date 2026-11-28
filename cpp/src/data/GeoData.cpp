#include "GeoData.h"

MTypeId GeoData::kTypeId   = MTypeId(0x00127711);
MString GeoData::kTypeName = "sGeoData";

void* GeoData::creator() { return new GeoData(); }

MTypeId GeoData::typeId() const { return kTypeId; }
MString GeoData::name()   const { return kTypeName; }

void GeoData::copy(const MPxData& other)
{
    if (other.typeId() == kTypeId)
        payload = static_cast<const GeoData&>(other).payload;
}

// ASCII/binary serialization: unused (transient data, not saved)
MStatus GeoData::readASCII(const MArgList&, unsigned int&)  { return MS::kSuccess; }
MStatus GeoData::readBinary(std::istream&, unsigned int)    { return MS::kSuccess; }
MStatus GeoData::writeASCII(std::ostream&)                  { return MS::kSuccess; }
MStatus GeoData::writeBinary(std::ostream&)                 { return MS::kSuccess; }
