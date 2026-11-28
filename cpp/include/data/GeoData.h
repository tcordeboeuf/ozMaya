#pragma once

#include <maya/MPxData.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include "GeoPayload.h"

// MPxData carrying a GeoPayload in the Maya DG.
// The C++ nodes reading/writing this type must link against the same .mll.
class GeoData : public MPxData
{
public:
    GeoData() = default;
    ~GeoData() override = default;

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

    GeoPayload payload;
};
