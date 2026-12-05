#include "LineOfActionData.h"

MTypeId LineOfActionData::kTypeId   = MTypeId(0x00127713);
MString LineOfActionData::kTypeName = "tLineOfActionData";

void* LineOfActionData::creator() { return new LineOfActionData(); }

MTypeId LineOfActionData::typeId() const { return kTypeId; }
MString LineOfActionData::name()   const { return kTypeName; }

void LineOfActionData::copy(const MPxData& other)
{
    if (other.typeId() != kTypeId) return;
    const LineOfActionData& o = static_cast<const LineOfActionData&>(other);
    valid          = o.valid;
    raw            = o.raw;
    max_excitation = o.max_excitation;
    length_m       = o.length_m;
    rest_length_m  = o.rest_length_m;
    mode           = o.mode;
    pos_excitation = o.pos_excitation;
    dyn_raw        = o.dyn_raw;
    output_min     = o.output_min;
    output_max     = o.output_max;
    substep        = o.substep;
    for (int i = 0; i < 9; ++i) hermite[i] = o.hermite[i];
}

MStatus LineOfActionData::readASCII(const MArgList&, unsigned int&)  { return MS::kSuccess; }
MStatus LineOfActionData::readBinary(std::istream&, unsigned int)    { return MS::kSuccess; }
MStatus LineOfActionData::writeASCII(std::ostream&)                  { return MS::kSuccess; }
MStatus LineOfActionData::writeBinary(std::ostream&)                 { return MS::kSuccess; }
