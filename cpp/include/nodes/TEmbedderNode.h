#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <embedder/embedder.h>
#include <map>

// Deformer that puts the simulated tissues back on their meshes (one input geometry per tissue slot).
// Reads the tissue outputs from SolverOutputData (sofaSolverShape.oSolved), resolves the tissue of each slot (tissueOzId,
// else tissueIndex) and hands it to the neutral embedder of embedder.dll (oz_embed_*: identity, fTetWild wrap or
// barycentric, bound once per topology), then writes the world points back in object space.
class TEmbedderNode : public MPxDeformerNode
{
public:
    TEmbedderNode() = default;
    ~TEmbedderNode() override;

    MStatus deform(MDataBlock& data, MItGeometry& iter,
                   const MMatrix& localToWorld, unsigned int multiIndex) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    static MObject  aInSolved;      // SolverOutputData from sofaSolverShape.oSolved
    static MObject  aTissueIndex;   // int array — tissueIndex[multiIndex] = rank in out.tissues[] (fallback of tissueOzId)
    static MObject  aTissueOzId;    // string array — tissueOzId[multiIndex] <- tGeo.ozId: the slot takes the tissue of that id
    static MObject  aSimStatus;     // string diagnostic (kept for scene compatibility)

private:
    // Bind PER GEOMETRY (embedder.dll handle): one tEmbedder drives every tissue mesh (input[multiIndex]).
    // A node-wide bind made each deform() call see the previous mesh and rebind,
    // i.e. every mesh was re-bound at every frame.
    std::map<unsigned int, OzEmbedHandle> m_bind;
};
