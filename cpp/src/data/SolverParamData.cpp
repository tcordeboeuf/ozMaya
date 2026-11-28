#include "SolverParamData.h"

MTypeId SolverParamData::kTypeId   = MTypeId(0x00127710);
MString SolverParamData::kTypeName = "sSolverParamData";

void* SolverParamData::creator() { return new SolverParamData(); }

MTypeId SolverParamData::typeId() const { return kTypeId; }
MString SolverParamData::name()   const { return kTypeName; }

void SolverParamData::copy(const MPxData& other)
{
    if (other.typeId() == kTypeId)
    {
        params     = static_cast<const SolverParamData&>(other).params;
        debugLevel = static_cast<const SolverParamData&>(other).debugLevel;
    }
}

MStatus SolverParamData::readASCII(const MArgList&, unsigned int&)  { return MS::kSuccess; }
MStatus SolverParamData::readBinary(std::istream&, unsigned int)    { return MS::kSuccess; }
MStatus SolverParamData::writeASCII(std::ostream&)                  { return MS::kSuccess; }
MStatus SolverParamData::writeBinary(std::ostream&)                 { return MS::kSuccess; }
