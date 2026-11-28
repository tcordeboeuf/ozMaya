#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <string>

// tSplit (docs/theory/fat.rst): deformer of a SOURCE mesh of a multi-mesh body (fat inner /
// outer, fem -tissue -parts). Copies the range [offset, offset + count) of the deformed combined sim mesh (iSimMesh =
// sim shape worldMesh, after its tEmbedder) onto its mesh, world -> object space. The range comes from the tPart
// (iPartInfo) and partIndex. A vertex count that is not count, or a missing sim mesh, leaves the mesh as it is.
class TSplitNode : public MPxDeformerNode
{
public:
    TSplitNode() = default;
    ~TSplitNode() override = default;

    MStatus deform(MDataBlock& data, MItGeometry& iter,
                   const MMatrix& localToWorld, unsigned int multiIndex) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    static MObject  aSimMesh;     // iSimMesh / ism - sim mesh (world space)
    static MObject  aPartInfo;    // iPartInfo / ipi - tPart.oPartInfo
    static MObject  aPartIndex;   // partIndex / pix - which part of the tPart is this mesh

private:
    std::string m_warning;
};
