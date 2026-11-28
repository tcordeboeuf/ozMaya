#pragma once
// The triangles and the vertex normals a Maya node sends with a mesh, from the neutral surface laws (OzSurfaceRules.h) instead of
// MFnMesh::getTriangles / getVertexNormals: every host that calls oz_law_mesh_triangulate / oz_law_mesh_vertex_normals on the same
// polygons and the same float positions gets the same bits (docs/theory/ozsim.rst). The laws run on the float world positions the
// payload carries, so no transformation of the normals is left to the node.
#include "OzSurfaceRules.h"

#include <maya/MFnMesh.h>
#include <maya/MIntArray.h>

#include <cstring>
#include <vector>

namespace oz_mesh_surface {

// The polygons of a mesh (counts / connects, face order), the float world positions and the triangulation computed for them. The law
// depends on the positions (the diagonal of a quad, the ear clipping), so the triangulation is kept only while the polygons AND the
// positions are bit-identical to those it was computed from.
struct Cache
{
    std::vector<int>   counts, connects, tris, face_of;
    std::vector<float> positions;
    bool             valid = false;
};

inline void read_polygons(const MFnMesh& fn, std::vector<int>& counts, std::vector<int>& connects)
{
    MIntArray c, v;
    fn.getVertices(c, v);
    counts.assign((size_t)c.length(), 0);
    connects.assign((size_t)v.length(), 0);
    for (unsigned int i = 0; i < c.length(); ++i) counts[i] = c[i];
    for (unsigned int i = 0; i < v.length(); ++i) connects[i] = v[i];
}

inline std::vector<double> widen(const float* pos, size_t n_vertices)
{
    return std::vector<double>(pos, pos + 3 * n_vertices);
}

// Triangles (local indices) of the mesh at the float world positions `pos` (3 floats per vertex). `cache` null = not kept.
// `face_of` (optional) receives the face of each triangle.
inline void triangles(const MFnMesh& fn, const float* pos, size_t n_vertices, Cache* cache, std::vector<int>& tris,
                      std::vector<int>* face_of = nullptr)
{
    std::vector<int> counts, connects;
    read_polygons(fn, counts, connects);
    if (cache && cache->valid && cache->counts == counts && cache->connects == connects &&
        cache->positions.size() == 3 * n_vertices && std::memcmp(cache->positions.data(), pos, 3 * n_vertices * sizeof(float)) == 0)
    {
        tris = cache->tris;
        if (face_of) *face_of = cache->face_of;
        return;
    }
    tris.clear();
    std::vector<int> faces;
    const std::vector<double> pts = widen(pos, n_vertices);
    oz_surface::triangulate_mesh(pts.data(), counts.data(), counts.size(), connects.data(), tris, &faces);
    if (face_of) *face_of = faces;
    if (cache)
    {
        cache->counts = std::move(counts);
        cache->connects = std::move(connects);
        cache->positions.assign(pos, pos + 3 * n_vertices);
        cache->tris = tris;
        cache->face_of = std::move(faces);
        cache->valid = true;
    }
}

// The same for double positions: rounded to float first, like the float positions a host sends, so the result has the same bits
// as oz_law_mesh_triangulate on those floats.
inline void triangles(const MFnMesh& fn, const double* pos, size_t n_vertices, Cache* cache, std::vector<int>& tris,
                      std::vector<int>* face_of = nullptr)
{
    std::vector<float> f(3 * n_vertices);
    for (size_t i = 0; i < f.size(); ++i) f[i] = (float)pos[i];
    triangles(fn, f.data(), n_vertices, cache, tris, face_of);
}

// Number of triangles of the mesh (the law gives n - 2 per face, whatever the positions)
inline size_t triangle_count(const MFnMesh& fn)
{
    std::vector<int> counts, connects;
    read_polygons(fn, counts, connects);
    return oz_surface::triangle_count(counts.data(), counts.size());
}

// Vertex normals (3 floats per vertex, appended to `out`) of the mesh at the float world positions `pos`.
inline void normals(const MFnMesh& fn, const float* pos, size_t n_vertices, std::vector<float>& out)
{
    std::vector<int> counts, connects;
    read_polygons(fn, counts, connects);
    const std::vector<double> pts = widen(pos, n_vertices);
    const size_t at = out.size();
    out.resize(at + 3 * n_vertices);
    oz_surface::vertex_normals(pos, pts.data(), n_vertices, counts.data(), counts.size(), connects.data(), out.data() + at);
}

} // namespace oz_mesh_surface
