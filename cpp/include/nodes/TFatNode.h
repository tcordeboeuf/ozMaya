#pragma once

#include "OzMeshSurface.h"

#include <maya/MPxNode.h>
#include <maya/MNodeMessage.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <string>

// tFat — fat layer between an inner surface (fascia side) and an outer one (skin side), beyond the reference
// (docs/theory/fat.rst). The simulated body is a standard two-part tissue (tGeo part 0 = inner,
// part 1 = outer); tFat only carries the fat settings and the geometry derived from both rest meshes
// (thickness, closest outer point of every inner vertex, clip planes) to tGeo.iFatData.
class TFatNode : public MPxNode
{
public:
    TFatNode() = default;
    ~TFatNode() override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;
    void    postConstructor() override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs: rest meshes (Orig shapes) and their world matrices
    static MObject  aInInner;
    static MObject  aInInnerMatrix;
    static MObject  aInOuter;
    static MObject  aInOuterMatrix;
    static MObject  aInClip;            // iClip[]: world matrices of clip transforms (kept side = local +Y)

    // Settings
    static MObject  aMinCellsAcross;
    static MObject  aCollideInner;
    static MObject  aCollideOuter;
    // Cuts of the tets along folds (virtual nodes): cut[] {cutOuterEdges, cutInnerEdges, cutDepth, cutEnable}
    static MObject  aCut;
    static MObject  aCutOuterEdges;     // edge ids of the outer mesh (bottom of the fold)
    static MObject  aCutInnerEdges;     // optional edge ids of the inner mesh facing them
    static MObject  aCutDepth;          // [0, 1] fraction of the thickness cut from the outer side, 1 = through
    static MObject  aCutEnable;
    static MObject  aCutCollisions;     // the two lips of a cut collide (even without selfCollisions)
    // Seam of the lips of a cut: cut[].{seamMode, seamWeight, seamTopWeight, seamBottomWeight, seamOuterWeights}
    static MObject  aSeamMode;          // 0 off, 1 fixed (glued back), 2 sliding (lips slide on each other, normal held)
    static MObject  aSeamWeight;
    static MObject  aSeamTopWeight;     // weight at the outer side of the cut, linear to seamBottomWeight at the bottom
    static MObject  aSeamBottomWeight;
    static MObject  aSeamOuterWeights;  // optional per outer vertex weight along the cut (doubleArray, empty = 1)
    static MObject  aCutPlane;          // cutPlane / cpl  <- tCutPlane.message: the plane that writes this cut (message only)
    static MObject  aSeamStiffness;     // seam springs: stiffness x 10^seamStiffnessExp (N/m^3, law k w A of the attachments)
    static MObject  aSeamStiffnessExp;
    static MObject  aSeamDamping;       // [s], c = damping x k

    // Output: GeoData carrying the fat block only (merged by tGeo)
    static MObject  aOutFat;

private:
    // A tSet finds the transform of a tFat through iInnerMatrix, which no attribute of the set depends on: a connection
    // made or broken there by hand (Node Editor, connectAttr) dirties the sets the fat is a member of at the next idle
    // (fem -fatInner and the undo of fem dirty them themselves)
    static void onAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug& other, void*);

    oz_mesh_surface::Cache m_surface[2];   // triangulation of the inner / outer mesh, kept while the polygons do not change
    std::string m_borderSignature;      // topology + clips of the last border check (warn once per change)
    MCallbackId m_connCallback = 0;
};
