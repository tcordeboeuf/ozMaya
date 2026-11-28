#include "LinkData.h"

#include <maya/MFnDependencyNode.h>
#include <maya/MUuid.h>

std::string oz_link::nodeIdentity(const MObject& node)
{
    if (node.isNull()) return std::string();
    const MFnDependencyNode fn(node);
    std::string id = fn.uuid().asString().asChar();
    if (fn.isFromReferencedFile()) id += std::string("@") + fn.absoluteName().asChar();
    return id;
}

MTypeId LinkData::kTypeId   = MTypeId(0x00127725);
MString LinkData::kTypeName = "LinkData";

void* LinkData::creator() { return new LinkData(); }

MTypeId LinkData::typeId() const { return kTypeId; }
MString LinkData::name()   const { return kTypeName; }

void LinkData::copy(const MPxData& other)
{
    if (other.typeId() == kTypeId)
        record = static_cast<const LinkData&>(other).record;
}

// ASCII / binary serialization: unused (transient data, not stored)
MStatus LinkData::readASCII(const MArgList&, unsigned int&)  { return MS::kSuccess; }
MStatus LinkData::readBinary(std::istream&, unsigned int)    { return MS::kSuccess; }
MStatus LinkData::writeASCII(std::ostream&)                  { return MS::kSuccess; }
MStatus LinkData::writeBinary(std::ostream&)                 { return MS::kSuccess; }
