#include "SolverOutputData.h"

MTypeId SolverOutputData::kTypeId   = MTypeId(0x00127712);
MString SolverOutputData::kTypeName = "sSolverOutputData";

void* SolverOutputData::creator() { return new SolverOutputData(); }

MTypeId SolverOutputData::typeId() const { return kTypeId; }
MString SolverOutputData::name()   const { return kTypeName; }

void SolverOutputData::copy(const MPxData& other)
{
    if (other.typeId() == kTypeId)
        output = static_cast<const SolverOutputData&>(other).output;
}

// Transient data, not saved in the Maya scene
MStatus SolverOutputData::readASCII(const MArgList&, unsigned int&)  { return MS::kSuccess; }
MStatus SolverOutputData::readBinary(std::istream&, unsigned int)    { return MS::kSuccess; }
MStatus SolverOutputData::writeASCII(std::ostream&)                  { return MS::kSuccess; }
MStatus SolverOutputData::writeBinary(std::ostream&)                 { return MS::kSuccess; }
