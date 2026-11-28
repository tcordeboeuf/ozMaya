#include "OzBoneAnchor.h"

#include "dll_loader/OzSimLoader.h"

#include <maya/MFnMesh.h>
#include <maya/MFnGeometryData.h>

namespace oz_bone_anchor {

// World-space vertices of a mesh data object. The worldMesh data keeps the bone transform as a separate matrix
// (the points are in object space): apply it, otherwise a bone moved by its transform (not deformed) would leave
// the rivet behind.
bool readWorldPoints(const MObject& meshObj, MPointArray& pts)
{
    MFnMesh fnMesh(meshObj);
    if (fnMesh.getPoints(pts, MSpace::kObject) != MS::kSuccess) return false;
    MFnGeometryData fnGeo(meshObj);
    if (fnGeo.matrixIsNotIdentity())
    {
        MMatrix m;
        fnGeo.getMatrix(m);
        for (unsigned int i = 0; i < pts.length(); ++i) pts[i] *= m;
    }
    return true;
}

void flattenPoints(const MPointArray& pts, std::vector<double>& out)
{
    out.resize(3 * (size_t)pts.length());
    for (unsigned int i = 0; i < pts.length(); ++i)
    {
        out[3 * i] = pts[i].x; out[3 * i + 1] = pts[i].y; out[3 * i + 2] = pts[i].z;
    }
}

bool boneTriangles(const MFnMesh& fn, const std::vector<double>& worldPts, oz_mesh_surface::Cache* cache,
                   std::vector<int32_t>& tris, std::vector<int>* faceOf)
{
    tris.clear();
    if (worldPts.size() != 3 * (size_t)fn.numVertices()) return false;
    std::vector<int> t;
    oz_mesh_surface::triangles(fn, worldPts.data(), worldPts.size() / 3, cache, t, faceOf);
    tris.assign(t.begin(), t.end());
    return !tris.empty();
}

static bool ready() { return oz_sim_loader::is_loaded() && oz_sim_loader::anchor_frame_point; }

bool available() { return ready(); }

static int32_t nPts(const std::vector<double>& pts) { return (int32_t)(pts.size() / 3); }

bool closest(const std::vector<double>& pts, const int32_t* triVerts, int32_t nTris, const MPoint& p, int32_t tri[3],
             double bary[3], int32_t* triIndex, double* anchor)
{
    if (!ready()) return false;
    const double pp[3] = {p.x, p.y, p.z};
    return oz_sim_loader::anchor_closest(pts.data(), nPts(pts), triVerts, nTris, pp, tri, bary, anchor, triIndex) == OZ_SIM_OK;
}

bool bindClosest(const std::vector<double>& pts, const int32_t* triVerts, int32_t nTris, const MPoint& p, OzAnchor& out,
                 int32_t* triIndex)
{
    if (!ready()) return false;
    const double pp[3] = {p.x, p.y, p.z};
    return oz_sim_loader::anchor_bind(pts.data(), nPts(pts), triVerts, nTris, pp, &out, triIndex) == OZ_SIM_OK;
}

bool bindAt(const std::vector<double>& pts, const int32_t tri[3], const double bary[3], const MPoint& p, OzAnchor& out)
{
    if (!ready()) return false;
    const double pp[3] = {p.x, p.y, p.z};
    return oz_sim_loader::anchor_bind_at(pts.data(), nPts(pts), tri, bary, pp, &out) == OZ_SIM_OK;
}

bool rivetPoint(const std::vector<double>& pts, const OzAnchor& a, MPoint& out, MPoint* anchor)
{
    if (!ready()) return false;
    double o[3], an[3];
    if (oz_sim_loader::anchor_point(pts.data(), nPts(pts), &a, o, an) != OZ_SIM_OK) return false;
    out = MPoint(o[0], o[1], o[2]);
    if (anchor) *anchor = MPoint(an[0], an[1], an[2]);
    return true;
}

bool anchorFrame(const std::vector<double>& pts, const int32_t tri[3], const double bary[3], MMatrix& out)
{
    if (!ready()) return false;
    double m[4][4];
    if (oz_sim_loader::anchor_frame(pts.data(), nPts(pts), tri, bary, &m[0][0]) != OZ_SIM_OK) return false;
    out = MMatrix(m);
    return true;
}

bool probePoint(const std::vector<double>& pts, const OzAnchor& a, MMatrix& frame, MPoint& world)
{
    if (!ready()) return false;
    double m[4][4], p[3];
    if (oz_sim_loader::anchor_frame_point(pts.data(), nPts(pts), &a, &m[0][0], p) != OZ_SIM_OK) return false;
    frame = MMatrix(m);
    world = MPoint(p[0], p[1], p[2]);
    return true;
}

} // namespace oz_bone_anchor
