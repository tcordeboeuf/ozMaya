#pragma once

#include <maya/MPxData.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include "GeoPayload.h"

// MPxData carrying the global solver parameters in the Maya DG.
class SolverParamData : public MPxData
{
public:
    SolverParamData() = default;
    ~SolverParamData() override = default;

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

    SolverParams params;
    // tSolverTransform.debugLevel (FEMLog::levelFor: 0 = inherit the process-wide level). Kept out of SolverParams: a host
    // log setting, never sent to OzSim.dll
    int          debugLevel = 0;
};
