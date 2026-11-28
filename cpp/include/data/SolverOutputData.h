#pragma once

#include <maya/MPxData.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <vector>
#include <string>

#include "OzSimOutput.h"

// MPxData carrying a SolverOutput in the Maya DG.
class SolverOutputData : public MPxData
{
public:
    SolverOutputData() = default;
    ~SolverOutputData() override = default;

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

    SolverOutput output;
};
