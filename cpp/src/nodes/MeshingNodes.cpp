#include "OzUserTetsRules.h"
#include "MeshingNodes.h"
#include "FEMLog.h"
#include "dll_loader/FEMGeomLoader.h"

#include <maya/MArrayDataHandle.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MFloatArray.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnMesh.h>
#include "OzMeshSurface.h"
#include <maya/MFnMeshData.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MGlobal.h>
#include <maya/MIntArray.h>
#include <maya/MPlug.h>
#include <maya/MPointArray.h>

#include <algorithm>
#include <cmath>

MTypeId TPolyCombineNode::typeId       = MTypeId(0x00127740);
MString TPolyCombineNode::typeName     = "tPolyCombine";
MTypeId TIsoMeshNode::typeId           = MTypeId(0x00127741);
MString TIsoMeshNode::typeName         = "tIsoMesh";
MTypeId TDelaunayTetMeshNode::typeId   = MTypeId(0x00127742);
MString TDelaunayTetMeshNode::typeName = "tDelaunayTetMesh";

MObject TPolyCombineNode::aInputPoly;
MObject TPolyCombineNode::aOutput;

MObject TIsoMeshNode::aRecompute;
MObject TIsoMeshNode::aInputGeometry;
MObject TIsoMeshNode::aIsosurfaceValue;
MObject TIsoMeshNode::aTriangleSize;
MObject TIsoMeshNode::aResolution;
MObject TIsoMeshNode::aPrecision;
MObject TIsoMeshNode::aProduceManifoldMesh;
MObject TIsoMeshNode::aLimitMaxIterations;
MObject TIsoMeshNode::aMaxIterations;
MObject TIsoMeshNode::aLimitMaxTime;
MObject TIsoMeshNode::aMaxTimeSeconds;
MObject TIsoMeshNode::aInMesh;
MObject TIsoMeshNode::aOutMesh;

MObject TDelaunayTetMeshNode::aRecompute;
MObject TDelaunayTetMeshNode::aRefinementQuality;
MObject TDelaunayTetMeshNode::aLimitMaxTime;
MObject TDelaunayTetMeshNode::aMaxTimeSeconds;
MObject TDelaunayTetMeshNode::aInMesh;
MObject TDelaunayTetMeshNode::aOutMesh;

namespace
{
    // Reference tet mesh encoding: tet (v0, v1, v2, v3)
    // of positive volume = faces (v2,v1,v0) (v3,v2,v0) (v1,v3,v0) (v2,v3,v1), all wound outward
    const int kTetFaces[4][3] = { { 2, 1, 0 }, { 3, 2, 0 }, { 1, 3, 0 }, { 2, 3, 1 } };

    // World points of mesh data: worldMesh data carries its world matrix, applied by kWorld (kObject
    // would give the object space points); data without matrix (outMesh, DG nodes) is read as is.
    void world_points(MFnMesh& fn, MPointArray& pts)
    {
        if (fn.getPoints(pts, MSpace::kWorld) != MS::kSuccess)
            fn.getPoints(pts, MSpace::kObject);
    }

    // Points and Maya triangulation of a mesh data object (worldMesh data is in world space)
    bool mesh_triangles(const MObject& meshData, std::vector<float>& pos, std::vector<int>& tris)
    {
        if (meshData.isNull() || !meshData.hasFn(MFn::kMesh)) return false;
        MFnMesh fn(meshData);
        MPointArray pts;
        world_points(fn, pts);
        pos.resize(pts.length() * 3);
        for (unsigned int i = 0; i < pts.length(); ++i)
        {
            pos[i * 3]     = (float)pts[i].x;
            pos[i * 3 + 1] = (float)pts[i].y;
            pos[i * 3 + 2] = (float)pts[i].z;
        }
        tris.clear();
        oz_mesh_surface::triangles(fn, pos.data(), pts.length(), nullptr, tris);
        return !pos.empty() && !tris.empty();
    }

    MObject triangle_mesh_data(const float* pos, int nPos3, const int* tris, int nTris3)
    {
        MFnMeshData fnData;
        MObject obj = fnData.create();
        MPointArray pts((unsigned int)(nPos3 / 3));
        for (unsigned int i = 0; i < pts.length(); ++i)
            pts[i] = MPoint(pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]);
        MIntArray counts((unsigned int)(nTris3 / 3), 3);
        MIntArray connects((unsigned int)nTris3);
        for (int i = 0; i < nTris3; ++i) connects[(unsigned int)i] = tris[i];
        MFnMesh().create((int)pts.length(), (int)counts.length(), pts, counts, connects, obj);
        return obj;
    }

    MObject empty_mesh_data()
    {
        MFnMeshData fnData;
        MObject obj = fnData.create();
        MFnMesh().create(0, 0, MPointArray(), MIntArray(), MIntArray(), obj);
        return obj;
    }

    MObject copy_mesh_data(const MObject& src)
    {
        MFnMeshData fnData;
        MObject obj = fnData.create();
        MFnMesh().copy(src, obj);
        return obj;
    }

    MObject add_mesh_attribute(const char* name, const char* shortName, bool output)
    {
        MFnTypedAttribute fn;
        MObject a = fn.create(name, shortName, MFnData::kMesh, MObject::kNullObj);
        fn.setStorable(false);
        if (output) fn.setWritable(false);
        return a;
    }

    MObject add_bool(const char* name, const char* shortName, bool value)
    {
        MFnNumericAttribute fn;
        MObject a = fn.create(name, shortName, MFnNumericData::kBoolean, value);
        fn.setStorable(true);
        fn.setKeyable(false);
        fn.setChannelBox(true);
        return a;
    }

    // --- Reference parameter laws, measured ---

    // tIsoMesh.triangleSize is relative to the longest side L of the input bounding box (world):
    // maximal triangle circumradius = 1.25 * L * triangleSize / 32
    double iso_radial_bound(double triangleSize, double longestSide)
    {
        return std::max(1e-6, 0.0390625 * triangleSize * longestSide);
    }

    // tIsoMesh automatic isosurface value (non finite attribute): 0.05 L
    double iso_auto_value(double longestSide)
    {
        return 0.05 * longestSide;
    }

    // tDelaunayTetMesh.refinementQuality q in [0, 1] -> Vega TetMesher radius-edge bound 1 / sqrt(q);
    // 0 = plain constrained Delaunay (no refinement)
    double delaunay_ratio(double quality)
    {
        return quality > 0.0 ? 1.0 / std::sqrt(std::min(1.0, quality)) : 0.0;
    }
}

double meshing::longest_side(const std::vector<float>& pos)
{
    if (pos.size() < 3) return 0.0;
    float lo[3] = { pos[0], pos[1], pos[2] }, hi[3] = { pos[0], pos[1], pos[2] };
    for (size_t i = 0; i < pos.size(); i += 3)
        for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], pos[i + k]); hi[k] = std::max(hi[k], pos[i + k]); }
    return std::max({ hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2] });
}

double meshing::iso_auto_value_of(const MObject& meshData)
{
    std::vector<float> pos;
    std::vector<int> tris;
    return mesh_triangles(meshData, pos, tris) ? iso_auto_value(longest_side(pos)) : 0.0;
}

// ---------------------------------------------------------------------------
// Tet mesh format
// ---------------------------------------------------------------------------

MObject meshing::tet_mesh_data(const float* verts, int nVerts3, const int* tets, int nTets4, MStatus* status)
{
    std::vector<int> tris;
    tris.reserve((size_t)nTets4 * 3);
    for (int t = 0; t < nTets4 / 4; ++t)
        for (const auto& f : kTetFaces)
            tris.insert(tris.end(), { tets[t * 4 + f[0]], tets[t * 4 + f[1]], tets[t * 4 + f[2]] });
    if (status) *status = MS::kSuccess;
    return triangle_mesh_data(verts, nVerts3, tris.data(), (int)tris.size());
}

bool meshing::read_tet_mesh(const MObject& meshData, std::vector<float>& verts, std::vector<int>& tets, MString& error)
{
    if (meshData.isNull() || !meshData.hasFn(MFn::kMesh))
    {
        error = "not a mesh";
        return false;
    }
    MFnMesh fn(meshData);
    MIntArray counts, connects;
    fn.getVertices(counts, connects);
    // Tet encoding (oz_user_tets::decode): 4 consecutive triangles per tet
    std::vector<int> faceCounts((size_t)counts.length()), faceVerts((size_t)connects.length());
    for (unsigned int i = 0; i < counts.length(); ++i) faceCounts[i] = counts[i];
    for (unsigned int i = 0; i < connects.length(); ++i) faceVerts[i] = connects[i];
    std::string why;
    if (!oz_user_tets::decode(faceCounts.data(), (int)faceCounts.size(), faceVerts.data(), tets, why))
    {
        error = why.c_str();
        return false;
    }
    MPointArray pts;
    world_points(fn, pts);
    verts.resize(pts.length() * 3);
    for (unsigned int i = 0; i < pts.length(); ++i)
    {
        verts[i * 3]     = (float)pts[i].x;
        verts[i * 3 + 1] = (float)pts[i].y;
        verts[i * 3 + 2] = (float)pts[i].z;
    }
    return true;
}

// ---------------------------------------------------------------------------
// tPolyCombine
// ---------------------------------------------------------------------------

void* TPolyCombineNode::creator() { return new TPolyCombineNode(); }

MStatus TPolyCombineNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutput)
        return MS::kUnknownParameter;

    MPointArray pts;
    MIntArray counts, connects, uvCounts, uvIds;
    MFloatArray us, vs;
    bool withUVs = true;

    MArrayDataHandle arr = data.inputArrayValue(aInputPoly);
    for (unsigned int e = 0; e < arr.elementCount(); ++e, arr.next())
    {
        const MObject mesh = arr.inputValue().asMesh();
        if (mesh.isNull()) continue;
        MFnMesh fn(mesh);
        const int vOffset = (int)pts.length();
        const int uvOffset = (int)us.length();

        MPointArray p;
        world_points(fn, p);
        for (unsigned int i = 0; i < p.length(); ++i) pts.append(p[i]);

        MIntArray c, v;
        fn.getVertices(c, v);
        for (unsigned int i = 0; i < c.length(); ++i) counts.append(c[i]);
        for (unsigned int i = 0; i < v.length(); ++i) connects.append(v[i] + vOffset);

        // UVs of the current UV set, kept only when every input has some
        if (withUVs && fn.numUVs() > 0)
        {
            MFloatArray u, w;
            fn.getUVs(u, w);
            for (unsigned int i = 0; i < u.length(); ++i) { us.append(u[i]); vs.append(w[i]); }
            MIntArray uc, ui;
            fn.getAssignedUVs(uc, ui);
            for (unsigned int i = 0; i < uc.length(); ++i) uvCounts.append(uc[i]);
            for (unsigned int i = 0; i < ui.length(); ++i) uvIds.append(ui[i] + uvOffset);
        }
        else
            withUVs = false;
    }

    MFnMeshData fnData;
    MObject out = fnData.create();
    MFnMesh fnOut;
    fnOut.create((int)pts.length(), (int)counts.length(), pts, counts, connects, out);
    if (withUVs && us.length() > 0 && uvCounts.length() == counts.length())
    {
        fnOut.setUVs(us, vs);
        fnOut.assignUVs(uvCounts, uvIds);
    }
    data.outputValue(aOutput).set(out);
    data.setClean(plug);
    return MS::kSuccess;
}

MStatus TPolyCombineNode::initialize()
{
    MFnTypedAttribute fn;
    aInputPoly = fn.create("inputPoly", "ip", MFnData::kMesh, MObject::kNullObj);
    fn.setArray(true);
    fn.setStorable(false);
    fn.setDisconnectBehavior(MFnAttribute::kDelete);
    aOutput = add_mesh_attribute("output", "out", true);
    addAttribute(aInputPoly);
    addAttribute(aOutput);
    attributeAffects(aInputPoly, aOutput);
    return MS::kSuccess;
}

// ---------------------------------------------------------------------------
// tIsoMesh
// ---------------------------------------------------------------------------

void* TIsoMeshNode::creator() { return new TIsoMeshNode(); }

MStatus TIsoMeshNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutMesh)
        return MS::kUnknownParameter;

    if (!data.inputValue(aRecompute).asBool() && !m_cache.isNull())
    {
        data.outputValue(aOutMesh).set(copy_mesh_data(m_cache));
        data.setClean(plug);
        return MS::kSuccess;
    }

    std::vector<float> pos;
    std::vector<int> tris;
    MObject out;
    if (!mesh_triangles(data.inputValue(aInMesh).asMesh(), pos, tris) || !femgeom_loader::iso_mesh)
        out = empty_mesh_data();
    else
    {
        const double longest = meshing::longest_side(pos);
        const int resolution = std::max(2, data.inputValue(aResolution).asInt());
        const bool soup = data.inputValue(aInputGeometry).asShort() == 0;
        double iso = data.inputValue(aIsosurfaceValue).asDouble();
        if (!std::isfinite(iso))
            iso = iso_auto_value(longest);
        const int maxIt = data.inputValue(aLimitMaxIterations).asBool() ? data.inputValue(aMaxIterations).asInt() : -1;
        const double maxT = data.inputValue(aLimitMaxTime).asBool() ? data.inputValue(aMaxTimeSeconds).asDouble() : -1.0;

        FEMSurfaceResult res = {};
        char err[512] = {};
        const FEMResult rc = femgeom_loader::iso_mesh(
            pos.data(), (int)pos.size(), tris.data(), (int)tris.size(), soup ? 1 : 0, (float)iso,
            (float)iso_radial_bound(data.inputValue(aTriangleSize).asDouble(), longest), resolution,
            data.inputValue(aProduceManifoldMesh).asBool() ? 1 : 0, maxIt, (float)maxT, &res, err, sizeof(err));
        if (rc == FEM_OK)
        {
            out = triangle_mesh_data(res.vertices, res.n_vertices, res.triangles, res.n_triangles);
            femgeom_loader::free_surface_result(&res);
        }
        else
        {
            MGlobal::displayWarning(MString("[tIsoMesh] ") + err);
            out = empty_mesh_data();
        }
    }
    m_cache = copy_mesh_data(out);
    data.outputValue(aOutMesh).set(out);
    data.setClean(plug);
    return MS::kSuccess;
}

MStatus TIsoMeshNode::initialize()
{
    MFnNumericAttribute fnNum;
    MFnEnumAttribute fnEnum;

    // Names, short names and defaults of the reference iso mesher. recompute off: computed once, then kept until
    // recompute is turned on (the commands leave it off).
    aRecompute = add_bool("recompute", "rec", false);

    aInputGeometry = fnEnum.create("inputGeometry", "ige", 0);
    fnEnum.addField("PolygonSoup", 0);
    fnEnum.addField("Manifold", 1);
    fnEnum.setStorable(true);
    fnEnum.setChannelBox(true);

    // Offset of the surface in scene units; not finite = automatic (0.05 x longest bounding box side)
    aIsosurfaceValue = fnNum.create("isosurfaceValue", "iso", MFnNumericData::kDouble, 0.1);
    fnNum.setStorable(true);
    fnNum.setChannelBox(true);

    aTriangleSize = fnNum.create("triangleSize", "trs", MFnNumericData::kDouble, 2.0);
    fnNum.setMin(0.0);
    fnNum.setStorable(true);
    fnNum.setChannelBox(true);

    aResolution = fnNum.create("resolution", "res", MFnNumericData::kInt, 64);
    fnNum.setMin(2);
    fnNum.setStorable(true);
    fnNum.setChannelBox(true);

    // Accepted for reference compatibility: Vega's mesher uses exact predicates in both cases
    aPrecision = fnEnum.create("precision", "pre", 0);
    fnEnum.addField("Double", 0);
    fnEnum.addField("Exact", 1);
    fnEnum.setStorable(true);

    aProduceManifoldMesh = add_bool("produceManifoldMesh", "pmm", true);
    aLimitMaxIterations  = add_bool("limitMaxIterations", "lmi", true);
    aMaxIterations = fnNum.create("maxIterations", "lmI", MFnNumericData::kInt, 10000);
    fnNum.setMin(1);
    fnNum.setStorable(true);
    aLimitMaxTime = add_bool("limitMaxTime", "lmt", true);
    aMaxTimeSeconds = fnNum.create("maxTimeSeconds", "lmT", MFnNumericData::kDouble, 60.0);
    fnNum.setMin(0.0);
    fnNum.setStorable(true);

    aInMesh  = add_mesh_attribute("iMesh", "iMesh", false);
    aOutMesh = add_mesh_attribute("oMesh", "oMesh", true);

    const MObject inputs[] = { aRecompute, aInputGeometry, aIsosurfaceValue, aTriangleSize, aResolution, aPrecision,
                               aProduceManifoldMesh, aLimitMaxIterations, aMaxIterations, aLimitMaxTime,
                               aMaxTimeSeconds, aInMesh };
    for (const MObject& a : inputs) addAttribute(a);
    addAttribute(aOutMesh);
    for (const MObject& a : inputs) attributeAffects(a, aOutMesh);
    return MS::kSuccess;
}

// ---------------------------------------------------------------------------
// tDelaunayTetMesh
// ---------------------------------------------------------------------------

void* TDelaunayTetMeshNode::creator() { return new TDelaunayTetMeshNode(); }

MStatus TDelaunayTetMeshNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutMesh)
        return MS::kUnknownParameter;

    if (!data.inputValue(aRecompute).asBool() && !m_cache.isNull())
    {
        data.outputValue(aOutMesh).set(copy_mesh_data(m_cache));
        data.setClean(plug);
        return MS::kSuccess;
    }

    std::vector<float> pos;
    std::vector<int> tris;
    MObject out;
    if (!mesh_triangles(data.inputValue(aInMesh).asMesh(), pos, tris) || !femgeom_loader::delaunay_tet_mesh)
        out = empty_mesh_data();
    else
    {
        // The reference TetMesher call: bound 1 / sqrt(q), alpha 1, no dihedral refinement
        FEMTetResult res = {};
        char err[512] = {};
        const double maxT = data.inputValue(aLimitMaxTime).asBool() ? data.inputValue(aMaxTimeSeconds).asDouble() : -1.0;
        const FEMResult rc = femgeom_loader::delaunay_tet_mesh(
            pos.data(), (int)pos.size(), tris.data(), (int)tris.size(),
            (float)delaunay_ratio(data.inputValue(aRefinementQuality).asDouble()), 1.f, 0.f, (float)maxT,
            &res, err, sizeof(err));
        if (rc == FEM_OK)
        {
            out = meshing::tet_mesh_data(res.vertices, res.n_vertices, res.tetrahedra, res.n_tetrahedra);
            femgeom_loader::free_tet_result(&res);
        }
        else
        {
            MGlobal::displayWarning(MString("[tDelaunayTetMesh] ") + err);
            out = empty_mesh_data();
        }
    }
    m_cache = copy_mesh_data(out);
    data.outputValue(aOutMesh).set(out);
    data.setClean(plug);
    return MS::kSuccess;
}

MStatus TDelaunayTetMeshNode::initialize()
{
    MFnNumericAttribute fnNum;

    // Names and defaults of the reference Delaunay tet mesher (recompute off: computed once, see tIsoMesh)
    aRecompute = add_bool("recompute", "rec", false);
    aRefinementQuality = fnNum.create("refinementQuality", "rq", MFnNumericData::kDouble, 0.8);
    fnNum.setMin(0.0);
    fnNum.setMax(1.0);
    fnNum.setStorable(true);
    fnNum.setChannelBox(true);
    aLimitMaxTime = add_bool("limitMaxTime", "lmt", true);
    aMaxTimeSeconds = fnNum.create("maxTimeSeconds", "lmT", MFnNumericData::kDouble, 60.0);
    fnNum.setMin(0.0);
    fnNum.setStorable(true);
    aInMesh  = add_mesh_attribute("iMesh", "iMesh", false);
    aOutMesh = add_mesh_attribute("oMesh", "oMesh", true);

    const MObject inputs[] = { aRecompute, aRefinementQuality, aLimitMaxTime, aMaxTimeSeconds, aInMesh };
    for (const MObject& a : inputs) addAttribute(a);
    addAttribute(aOutMesh);
    for (const MObject& a : inputs) attributeAffects(a, aOutMesh);
    return MS::kSuccess;
}
