#pragma once
// A copy of a mesh with every face reversed (same vertex indices), shared by the nodes that flip the orientation of a surface
// (tFatProject: reverseNormals of the inner, tRetopo: reverseNormals of the light mesh).
#include <maya/MFnMesh.h>
#include <maya/MObject.h>
#include <maya/MIntArray.h>
#include <maya/MFloatArray.h>
#include <maya/MPointArray.h>
#include <maya/MStringArray.h>
#include <maya/MString.h>

namespace oz_mesh_reverse {

// Vertex order and UVs of every UV set: the first index of a face is kept, the others reversed [v0, v1, ..., vn-1] -> [v0, vn-1, ..., v1]
inline MIntArray reverse_faces(const MIntArray& faceCounts, const MIntArray& ids)
{
    MIntArray out(ids.length());
    unsigned int o = 0;
    for (unsigned int f = 0; f < faceCounts.length(); ++f)
    {
        const int n = faceCounts[f];
        if (n > 0) out[o] = ids[o];
        for (int k = 1; k < n; ++k) out[o + k] = ids[o + n - k];
        o += n;
    }
    return out;
}

// outData: new mesh data (MFnMeshData object). src is read in object space.
inline MStatus reversed_copy(MFnMesh& src, MObject& outData)
{
    MStatus status;
    MIntArray counts, connects;
    src.getVertices(counts, connects);
    MPointArray pts;
    src.getPoints(pts, MSpace::kObject);
    MFnMesh fn;
    fn.create(src.numVertices(), src.numPolygons(), pts, counts, reverse_faces(counts, connects), outData, &status);
    if (!status) return status;

    MStringArray uvSets;
    src.getUVSetNames(uvSets);
    for (unsigned int s = 0; s < uvSets.length(); ++s)
    {
        MString name = uvSets[s];
        MFloatArray u, v;
        src.getUVs(u, v, &name);
        if (s == 0)
        {
            MString current = fn.currentUVSetName();
            if (current != name) fn.renameUVSet(current, name);
        }
        else
            fn.createUVSetDataMesh(name);
        if (u.length() == 0) continue;
        fn.setUVs(u, v, &name);
        MIntArray uvCounts, uvIds;
        src.getAssignedUVs(uvCounts, uvIds, &name);
        fn.assignUVs(uvCounts, reverse_faces(uvCounts, uvIds), &name);
    }
    return MS::kSuccess;
}

}  // namespace oz_mesh_reverse
