#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <vector>

// Meshing nodes, clones of the reference's. Geometry in FEMGeom.dll
// (fem_iso_mesh, fem_delaunay_tet_mesh), the nodes only convert Maya meshes in and out.
//   tPolyCombine      inputPoly[] (meshes)  -> output (one combined mesh, live)
//   tIsoMesh          iMesh -> oMesh        isosurface remesher (VegaFEM)
//   tDelaunayTetMesh  iMesh -> oMesh        Delaunay tet mesh, 4 triangles per tet (VegaFEM)

class TPolyCombineNode : public MPxNode
{
public:
    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;

    static MObject aInputPoly;   // inputPoly[] / ip
    static MObject aOutput;      // output / out
};

class TIsoMeshNode : public MPxNode
{
public:
    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;

    static MObject aRecompute;
    static MObject aInputGeometry;       // enum Manifold / Polygon Soup
    static MObject aIsosurfaceValue;
    static MObject aTriangleSize;
    static MObject aResolution;
    static MObject aPrecision;           // enum double / exact (accepted, single implementation)
    static MObject aProduceManifoldMesh;
    static MObject aLimitMaxIterations;  // accepted, the remesher has a fixed iteration count
    static MObject aMaxIterations;
    static MObject aLimitMaxTime;        // accepted, no time limit in the remesher
    static MObject aMaxTimeSeconds;
    static MObject aInMesh;              // iMesh
    static MObject aOutMesh;             // oMesh

private:
    MObject m_cache;                     // last output, kept while recompute is off
};

class TDelaunayTetMeshNode : public MPxNode
{
public:
    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;

    static MObject aRecompute;
    static MObject aRefinementQuality;   // [0, 1], 1 = best tets
    static MObject aLimitMaxTime;        // accepted, the meshers have no time limit
    static MObject aMaxTimeSeconds;
    static MObject aInMesh;              // iMesh
    static MObject aOutMesh;             // oMesh: 4 consecutive triangles per tet

private:
    MObject m_cache;
};

namespace meshing
{
    // Maya mesh in the tet mesh format (reference Delaunay tet mesh / user tet mesh): the vertices are the
    // tet nodes and each tet is 4 consecutive triangles, wound outward.
    MObject tet_mesh_data(const float* verts, int nVerts3, const int* tets, int nTets4, MStatus* status = nullptr);

    // Reads a tet mesh in that format (reference decoding: v0 = f0[2], v1 = f0[1], v2 = f0[0], v3 = f1[0]).
    // False with a message when the mesh is not in that format.
    bool read_tet_mesh(const MObject& meshData, std::vector<float>& verts, std::vector<int>& tets, MString& error);

    double longest_side(const std::vector<float>& positions);   // of the bounding box
    double iso_auto_value_of(const MObject& meshData);           // automatic iso value (0.05 L)
}
