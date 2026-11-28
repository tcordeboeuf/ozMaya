#pragma once
// Bone-anchor helpers shared by tRivetToBone, tDampingProbe and the fem command: a point pinned to a bone mesh by a triangle,
// barycentric coordinates and an offset in the triangle frame. The law lives in OzSim.dll (oz_anchor_*, OzBoneAnchorKernel.h);
// this file reads the bone in Maya, converts it to flat arrays and forwards to the DLL. Every function returns false when
// OzSim.dll is not loaded or refuses the input.
#include <maya/MPoint.h>
#include <maya/MMatrix.h>
#include <maya/MPointArray.h>
#include <maya/MIntArray.h>
#include <maya/MObject.h>
#include <maya/MFnMesh.h>

#include <cstdint>
#include <vector>

#include "IOzSim.h"
#include "OzMeshSurface.h"

namespace oz_bone_anchor {

// True when OzSim.dll is loaded and exports the anchor entries (every function below returns false otherwise).
bool available();

// World-space vertices of a mesh data object (the worldMesh data keeps the bone transform as a separate matrix).
bool readWorldPoints(const MObject& meshObj, MPointArray& pts);

// Flat xyz doubles / int32 triplets for the DLL (the points are taken as Cartesian: w is ignored)
void flattenPoints(const MPointArray& pts, std::vector<double>& out);

// Triangulation of a bone mesh by the neutral surface law (OzSurfaceRules.h) at the world positions `worldPts` (flat xyz doubles,
// rounded to float like the positions a host sends): the ONLY triangulation a bind or a search on a bone reads. The law depends on the
// positions (diagonal of a quad), so a stored bind keeps its three vertex ids and the triangulation only serves a search.
// `faceOf` (optional) = the face of each triangle; `cache` (optional) = kept while polygons and positions are bit-identical.
bool boneTriangles(const MFnMesh& fn, const std::vector<double>& worldPts, oz_mesh_surface::Cache* cache,
                   std::vector<int32_t>& tris, std::vector<int>* faceOf = nullptr);

// Closest triangle of the bone to p (brute force, first minimum); anchor (may be null) = the barycentric point. No frame needed.
bool closest(const std::vector<double>& pts, const int32_t* triVerts, int32_t nTris, const MPoint& p, int32_t tri[3],
             double bary[3], int32_t* triIndex = nullptr, double* anchor = nullptr);
inline bool closest(const std::vector<double>& pts, const std::vector<int32_t>& triVerts, const MPoint& p, int32_t tri[3],
                    double bary[3], int32_t* triIndex = nullptr, double* anchor = nullptr)
{
    return closest(pts, triVerts.data(), (int32_t)(triVerts.size() / 3), p, tri, bary, triIndex, anchor);
}

// Bind of p on the closest triangle of the bone (offset in the triangle frame)
bool bindClosest(const std::vector<double>& pts, const int32_t* triVerts, int32_t nTris, const MPoint& p, OzAnchor& out,
                 int32_t* triIndex = nullptr);
inline bool bindClosest(const std::vector<double>& pts, const std::vector<int32_t>& triVerts, const MPoint& p, OzAnchor& out,
                        int32_t* triIndex = nullptr)
{
    return bindClosest(pts, triVerts.data(), (int32_t)(triVerts.size() / 3), p, out, triIndex);
}

// Bind of p on a given triangle at given barycentric coordinates
bool bindAt(const std::vector<double>& pts, const int32_t tri[3], const double bary[3], const MPoint& p, OzAnchor& out);

// Rivet law on the current bone: out = anchor + offset in the triangle frame; anchor (may be null) = the barycentric point
bool rivetPoint(const std::vector<double>& pts, const OzAnchor& a, MPoint& out, MPoint* anchor = nullptr);

// Anchor frame of a bone triangle: origin = barycentric point, rows = e1, e2, n (orthonormal, no scale)
bool anchorFrame(const std::vector<double>& pts, const int32_t tri[3], const double bary[3], MMatrix& out);

// Probe law: the anchor frame whose origin is moved to (offset, 1) * frame; world = that point
bool probePoint(const std::vector<double>& pts, const OzAnchor& a, MMatrix& frame, MPoint& world);

} // namespace oz_bone_anchor
