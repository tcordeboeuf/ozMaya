#include "TRivetToBoneNode.h"
#include "OzBoneAnchor.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnUnitAttribute.h>
#include <maya/MFnMatrixAttribute.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MFnMesh.h>
#include <maya/MFnGeometryData.h>
#include <maya/MFnNurbsCurve.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MItGeometry.h>
#include <maya/MMatrix.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MVector.h>
#include <maya/MGlobal.h>
#include <maya/MDGContext.h>
#include <maya/MDGContextGuard.h>
#include <maya/MTime.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>

#include <cmath>
#include <vector>

MTypeId TRivetToBoneNode::typeId   = MTypeId(0x0012770D);
MString TRivetToBoneNode::typeName = "tRivetToBone";

MObject TRivetToBoneNode::aRivetMesh;
MObject TRivetToBoneNode::aCvIndices;
MObject TRivetToBoneNode::aBindTriangles;
MObject TRivetToBoneNode::aBindBary;
MObject TRivetToBoneNode::aBindOffset;
MObject TRivetToBoneNode::aTime;
MObject TRivetToBoneNode::aStartFrame;
MObject TRivetToBoneNode::aCvTweak;
MObject TRivetToBoneNode::aOutSegments;
MObject TRivetToBoneNode::aAnchorTriangle;
MObject TRivetToBoneNode::aAnchorTriVerts;
MObject TRivetToBoneNode::aAnchorBary;
MObject TRivetToBoneNode::aOutAnchorMatrix;
MObject TRivetToBoneNode::aHandleMatrix;
MObject TRivetToBoneNode::aBindVertices;

void* TRivetToBoneNode::creator() { return new TRivetToBoneNode(); }

using oz_bone_anchor::readWorldPoints;
using oz_bone_anchor::flattenPoints;


static bool isIdentityMatrix(const MMatrix& m)
{
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (std::fabs(m[r][c] - (r == c ? 1.0 : 0.0)) > 1e-12) return false;
    return true;
}

void TRivetToBoneNode::invalidateCache()
{
    m_cacheValid = false;
    m_fbValid    = false;
    m_binds.clear();
}

MStatus TRivetToBoneNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // The start-frame bone cache depends on these only (rivetMesh is dirtied on every frame, so it cannot be used)
    if (plug == aStartFrame || plug == aCvIndices || plug == aAnchorTriangle || plug == aAnchorTriVerts || plug == aAnchorBary
        || plug == aBindVertices)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        invalidateCache();
        m_legacyAnchor.valid = false;   // kept across the rest-mode invalidation: it is the bone at startFrame
    }
    return MPxDeformerNode::setDependentsDirty(plug, plugArray);
}

void TRivetToBoneNode::onRivetMeshChanged(const MPlug& plug)
{
    if (plug != aRivetMesh) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    invalidateCache();
    m_surface.valid = false;
    m_legacyAnchor.valid = false;
}

MStatus TRivetToBoneNode::connectionMade(const MPlug& plug, const MPlug& otherPlug, bool asSrc)
{
    onRivetMeshChanged(plug);
    return MPxDeformerNode::connectionMade(plug, otherPlug, asSrc);
}

MStatus TRivetToBoneNode::connectionBroken(const MPlug& plug, const MPlug& otherPlug, bool asSrc)
{
    onRivetMeshChanged(plug);
    return MPxDeformerNode::connectionBroken(plug, otherPlug, asSrc);
}

// Fills the per-evaluation state. Must be called with m_mutex held. Returns false when there is nothing to rivet.
bool TRivetToBoneNode::inputCentroid(MDataBlock& data, const Prep& pr, MPoint& out)
{
    MArrayDataHandle hIn = data.inputArrayValue(input);
    if (hIn.jumpToElement(0) != MS::kSuccess) return false;
    MDataHandle hGeom = hIn.inputValue().child(inputGeom);
    MMatrix localToWorld;
    {
        MObject         geo = hGeom.data();
        MFnGeometryData fnGeo(geo);
        if (fnGeo.matrixIsNotIdentity()) fnGeo.getMatrix(localToWorld);
    }
    MPointArray cvs;
    for (MItGeometry it(hGeom, false); !it.isDone(); it.next())
        cvs.append(it.position());

    MVector sum(0.0, 0.0, 0.0);
    int     n = 0;
    for (unsigned int k = 0; k < pr.cv.length(); ++k)
    {
        const int cv = pr.cv[k];
        if (cv < 0 || (unsigned)cv >= cvs.length()) continue;
        const MPoint p = (pr.mode == kLegacy ? cvs[cv] : cvs[cv] + pr.tweak[k]) * localToWorld;
        sum += MVector(p);
        ++n;
    }
    if (n == 0) return false;
    out = MPoint(0.0, 0.0, 0.0) + sum / (double)n;
    return true;
}

void TRivetToBoneNode::resolveAnchor(MDataBlock& data, Prep& pr, const std::vector<double>& ref)
{
    pr.hasAnchor = false;
    const int nT = (int)pr.tris.size() / 3;
    const int nV = (int)pr.cur.length();

    int32_t v[3] = {-1, -1, -1};
    double  bary[3] = {1.0, 0.0, 0.0};
    const int3& sv = data.inputValue(aAnchorTriVerts).asInt3();
    int tri = data.inputValue(aAnchorTriangle).asInt();
    if (sv[0] >= 0 && sv[1] >= 0 && sv[2] >= 0)
    {
        // Stored vertices: no triangulation involved
        for (int i = 0; i < 3; ++i) v[i] = sv[i];
        const double3& b = data.inputValue(aAnchorBary).asDouble3();
        bary[0] = b[0]; bary[1] = b[1]; bary[2] = b[2];
    }
    else
    {
        if (nT < 1) return;
        if (tri >= 0)
        {
            // Legacy index: read once in the neutral triangulation of the bone at startFrame (whatever the mode), never in the
            // triangulation of the current frame, which follows the positions
            if (!legacyAnchorVertices(data, tri, v)) return;
            const double3& b = data.inputValue(aAnchorBary).asDouble3();
            bary[0] = b[0]; bary[1] = b[1]; bary[2] = b[2];
        }
        else
        {
            // Not stored (old rivets): closest bone point (bone at startFrame) to the centroid of the input CVs
            MPoint centroid;
            if (!inputCentroid(data, pr, centroid)) return;
            if (pr.mode == kFollow && m_fbValid && (m_fbKey - centroid).length() < 1e-9)
            {
                tri = m_fbTri;
                for (int i = 0; i < 3; ++i) bary[i] = m_fbBary[i];
            }
            else
            {
                int32_t vv[3];
                if (!oz_bone_anchor::closest(ref, pr.tris, centroid, vv, bary, &tri)) return;
                if (pr.mode == kFollow)
                {
                    m_fbValid = true;
                    m_fbKey   = centroid;
                    m_fbTri   = tri;
                    for (int i = 0; i < 3; ++i) m_fbBary[i] = bary[i];
                }
            }
            if (tri < 0 || tri >= nT) return;
            for (int i = 0; i < 3; ++i) v[i] = pr.tris[3 * (size_t)tri + i];
        }
    }

    if (v[0] < 0 || v[1] < 0 || v[2] < 0 || v[0] >= nV || v[1] >= nV || v[2] >= nV) return;
    pr.hasAnchor = oz_bone_anchor::anchorFrame(pr.curFlat, v, bary, pr.anchorFrame);
}

// Vertices of a legacy anchor index: the index read in the neutral triangulation of the bone evaluated at startFrame. Kept until
// invalidateCache() (start frame, bone connection or anchor attributes changed).
bool TRivetToBoneNode::legacyAnchorVertices(MDataBlock& data, int tri, int32_t verts[3])
{
    const int start = data.inputValue(aStartFrame).asInt();
    if (!m_legacyAnchor.valid || m_legacyAnchor.tri != tri || m_legacyAnchor.start != start)
    {
        m_legacyAnchor.valid = false;
        const MDGContext      ctx(MTime((double)start, MTime::uiUnit()));
        const MDGContextGuard guard(ctx);
        const MObject startObj = MPlug(thisMObject(), aRivetMesh).asMObject();
        MPointArray   pts;
        if (startObj.isNull() || !readWorldPoints(startObj, pts)) return false;
        std::vector<double> flat;
        flattenPoints(pts, flat);
        std::vector<int32_t> tris;
        if (!oz_bone_anchor::boneTriangles(MFnMesh(startObj), flat, nullptr, tris) || tri >= (int)(tris.size() / 3)) return false;
        for (int i = 0; i < 3; ++i) m_legacyAnchor.verts[i] = tris[3 * (size_t)tri + i];
        m_legacyAnchor.tri   = tri;
        m_legacyAnchor.start = start;
        m_legacyAnchor.valid = true;
    }
    for (int i = 0; i < 3; ++i) verts[i] = m_legacyAnchor.verts[i];
    return true;
}

// Neutral triangulation of the bone at the reference positions of the search, then the triangle of each linked vertex
bool TRivetToBoneNode::surface(MDataBlock& data, Prep& pr, const MObject& meshObj, const std::vector<double>& ref)
{
    const MFnMesh fnMesh(meshObj);
    if (!oz_bone_anchor::boneTriangles(fnMesh, ref, &m_surface, pr.tris)) return false;

    // Linked bone vertices (fem -rivetUpdate): a triangle holding each one gives its frame
    const unsigned int nCv = pr.cv.length();
    pr.vtx.assign(nCv, -1);
    pr.vtxTri.assign(nCv, -1);
    pr.vtxCorner.assign(nCv, 0);
    MFnIntArrayData fnBv(data.inputValue(aBindVertices).data());
    const MIntArray bv = fnBv.array();
    const int nT = (int)pr.tris.size() / 3;
    for (unsigned int k = 0; k < nCv && k < bv.length(); ++k)
    {
        const int v = bv[k];
        if (v < 0 || v >= (int)pr.cur.length()) continue;
        for (int t = 0; t < nT && pr.vtxTri[k] < 0; ++t)
            for (int c = 0; c < 3; ++c)
                if (pr.tris[3 * (size_t)t + c] == v) { pr.vtx[k] = v; pr.vtxTri[k] = t; pr.vtxCorner[k] = c; break; }
    }
    return true;
}

bool TRivetToBoneNode::prepare(MDataBlock& data, Prep& pr, bool readHandle)
{
    MFnIntArrayData fnCv(data.inputValue(aCvIndices).data());
    pr.cv = fnCv.array();
    const unsigned int nCv = pr.cv.length();
    if (nCv == 0) return false;

    if (!oz_bone_anchor::available() && !m_dllWarned)
    {
        m_dllWarned = true;
        MGlobal::displayWarning(MString("tRivetToBone ") + name() + ": OzSim.dll 0.29 is required (not loaded), the rivets stay free");
    }

    MObject meshObj = data.inputValue(aRivetMesh).asMesh();
    const bool linked = !meshObj.isNull();
    if (linked && (!readWorldPoints(meshObj, pr.cur) || pr.cur.length() == 0)) return false;
    if (linked) flattenPoints(pr.cur, pr.curFlat);

    // CV index -> slot (-1 = not rivetted)
    for (unsigned int k = 0; k < nCv; ++k)
    {
        const int cv = pr.cv[k];
        if (cv < 0) continue;
        if ((size_t)cv >= pr.slotOfCv.size()) pr.slotOfCv.resize((size_t)cv + 1, -1);
        pr.slotOfCv[cv] = (int)k;
    }

    // Tweaks of the rivetted CVs: moving a CV of a deformed curve writes shape.controlPoints, which the shape adds after
    // this node. The effective rest CV is in + tweak, and the rivetted result is output without it (re-added by the shape).
    pr.tweak.assign(nCv, MVector::zero);
    {
        MArrayDataHandle hT = data.inputArrayValue(aCvTweak);
        for (unsigned int k = 0; k < nCv; ++k)
        {
            if (pr.cv[k] < 0 || hT.jumpToElement((unsigned)pr.cv[k]) != MS::kSuccess) continue;
            const double3& v = hT.inputValue().asDouble3();
            pr.tweak[k] = MVector(v[0], v[1], v[2]);
        }
    }

    if (!linked)
    {
        // Unlinked rivet: free CV, anchor = world axes on the rivetted CVs (the handle moves them like a cluster)
        pr.mode = kFree;
        MPoint centroid;
        if (!inputCentroid(data, pr, centroid)) return true;
        pr.hasAnchor = true;
        pr.anchorFrame = MMatrix::identity;
        pr.anchorFrame.matrix[3][0] = centroid.x;
        pr.anchorFrame.matrix[3][1] = centroid.y;
        pr.anchorFrame.matrix[3][2] = centroid.z;
        if (!readHandle) return true;
        const MMatrix H = data.inputValue(aHandleMatrix).asMatrix();
        if (isIdentityMatrix(H)) return true;
        pr.handleActive = true;
        pr.handleXf     = pr.anchorFrame.inverse() * H * pr.anchorFrame;
        return true;
    }

    // Handle: A^-1 * H * A is applied after the rivetting (identity handle = nothing changes). A is the same frame for the
    // locator (oAnchorMatrix) and the deformation: bone triangle orientation, origin on the rivetted CVs.
    auto finish = [&](const std::vector<double>& ref) -> bool
    {
        if (!surface(data, pr, meshObj, ref)) return pr.mode == kLegacy;
        if (!readHandle)
        {
            resolveAnchor(data, pr, ref);   // oAnchorMatrix: the anchor only, never the handle
            if (pr.hasAnchor) anchorOnCvs(data, pr);
            return true;
        }
        const MMatrix H = data.inputValue(aHandleMatrix).asMatrix();
        if (isIdentityMatrix(H)) return true;   // untouched handle: the anchor is not even needed
        resolveAnchor(data, pr, ref);
        if (pr.hasAnchor) anchorOnCvs(data, pr);
        if (pr.hasAnchor)
        {
            pr.handleActive = true;
            pr.handleXf     = pr.anchorFrame.inverse() * H * pr.anchorFrame;
        }
        return true;
    };

    MPlug timePlug(thisMObject(), aTime);
    if (!timePlug.isConnected())
    {
        // Historic behaviour: stored bind applied on every frame
        MFnIntArrayData    fnTri (data.inputValue(aBindTriangles).data());
        MFnDoubleArrayData fnBary(data.inputValue(aBindBary).data());
        MFnDoubleArrayData fnOff (data.inputValue(aBindOffset).data());
        if (fnTri.length() < 3 * nCv || fnBary.length() < 3 * nCv || fnOff.length() < 3 * nCv) return false;
        pr.mode       = kLegacy;
        pr.legacyTri  = fnTri.array();
        pr.legacyBary = fnBary.array();
        pr.legacyOff  = fnOff.array();
        return finish(pr.curFlat);
    }

    const double time  = data.inputValue(aTime).asTime().as(MTime::uiUnit());
    const int    start = data.inputValue(aStartFrame).asInt();

    if (time <= (double)start + 1e-4)
    {
        // At rest: the CV is free; the cache is dropped so that the bone is re-read when the animation starts
        invalidateCache();
        pr.mode = kRest;
        return finish(pr.curFlat);
    }

    pr.mode = kFollow;
    if (!m_cacheValid || m_cacheStart != start || m_startPts.length() != pr.cur.length())
    {
        // Bone at startFrame: evaluate rivetMesh in a time context (one bone evaluation per cache fill)
        MPointArray pts;
        bool ok = false;
        {
            MDGContext      ctx(MTime((double)start, MTime::uiUnit()));
            MDGContextGuard guard(ctx);
            MPlug           meshPlug(thisMObject(), aRivetMesh);
            MObject         startObj = meshPlug.asMObject();
            if (!startObj.isNull()) ok = readWorldPoints(startObj, pts);
        }
        // Start bone unavailable: fall back to the current bone (the CV then stays where it is)
        if (!ok || pts.length() != pr.cur.length()) pts = pr.cur;
        m_startPts   = pts;
        flattenPoints(m_startPts, m_startFlat);
        m_cacheStart = start;
        m_cacheValid = true;
        m_binds.assign(nCv, Bind());
        m_fbValid    = false;
    }
    if (m_binds.size() != nCv) m_binds.assign(nCv, Bind());
    return finish(m_startFlat);
}

void TRivetToBoneNode::anchorOnCvs(MDataBlock& data, Prep& pr)
{
    MArrayDataHandle hIn = data.inputArrayValue(input);
    if (hIn.jumpToElement(0) != MS::kSuccess) return;
    MDataHandle hGeom = hIn.inputValue().child(inputGeom);
    MMatrix localToWorld;
    {
        MObject         geo = hGeom.data();
        MFnGeometryData fnGeo(geo);
        if (fnGeo.matrixIsNotIdentity()) fnGeo.getMatrix(localToWorld);
    }
    MPointArray cvs;
    for (MItGeometry it(hGeom, false); !it.isDone(); it.next())
        cvs.append(it.position());

    MVector sum(0.0, 0.0, 0.0);
    int     n = 0;
    for (unsigned int k = 0; k < pr.cv.length(); ++k)
    {
        const int cv = pr.cv[k];
        if (cv < 0 || (unsigned)cv >= cvs.length()) continue;
        const MPoint cvWorld = (pr.mode == kLegacy ? cvs[cv] : cvs[cv] + pr.tweak[k]) * localToWorld;
        MPoint pWorld, anchor;
        if (!solveCv(pr, (int)k, cvWorld, pWorld, anchor, false)) continue;
        sum += MVector(pWorld);
        ++n;
    }
    if (n == 0) return;   // keep the bone point
    const MVector c = sum / (double)n;
    pr.anchorFrame.matrix[3][0] = c.x;
    pr.anchorFrame.matrix[3][1] = c.y;
    pr.anchorFrame.matrix[3][2] = c.z;
}

// Rivetted world position and anchor of one CV. cvWorld = input CV in world space.
bool TRivetToBoneNode::solveCv(const Prep& pr, int slot, const MPoint& cvWorld, MPoint& outWorld, MPoint& anchor,
                               bool needAnchor)
{
    if (pr.mode == kFree)
    {
        outWorld = cvWorld;
        anchor   = cvWorld;
        return true;
    }

    const unsigned int nV = pr.cur.length();

    // Apply a bind on the current bone
    auto apply = [&](const Bind& b) -> bool
    {
        OzAnchor a;
        for (int i = 0; i < 3; ++i) { a.tri[i] = b.tri[i]; a.bary[i] = b.bary[i]; a.offset[i] = b.off[i]; }
        a.reserved = 0;
        return oz_bone_anchor::rivetPoint(pr.curFlat, a, outWorld, &anchor);
    };

    if (pr.mode == kLegacy)
    {
        Bind b;
        for (int i = 0; i < 3; ++i)
        {
            b.tri[i]  = pr.legacyTri[3 * slot + i];
            b.bary[i] = pr.legacyBary[3 * slot + i];
            b.off[i]  = pr.legacyOff[3 * slot + i];
        }
        return apply(b);
    }

    if (pr.mode == kRest)
    {
        // Pass-through; the anchor is the closest point of the bone (the current bone is the bone at startFrame)
        if (!needAnchor) { outWorld = cvWorld; return true; }
        outWorld = cvWorld;
        if (pr.vtx[slot] >= 0) { anchor = pr.cur[pr.vtx[slot]]; return true; }
        int32_t tri[3];
        double  bw[3], an[3];
        if (!oz_bone_anchor::closest(pr.curFlat, pr.tris, cvWorld, tri, bw, nullptr, an)) return false;
        anchor   = MPoint(an[0], an[1], an[2]);
        outWorld = cvWorld;
        return true;
    }

    // kFollow: bind on the bone at startFrame (recomputed only when the input CV moved), apply on the current bone
    Bind& b = m_binds[slot];
    if (!b.valid || (b.key - cvWorld).length() > 1e-9)
    {
        b.valid = false;
        OzAnchor a;
        if (pr.vtxTri[slot] >= 0)
        {
            // Linked vertex: frame of a triangle holding it, origin on the vertex
            int32_t tri[3];
            double  bary[3];
            for (int i = 0; i < 3; ++i)
            {
                tri[i]  = pr.tris[3 * (size_t)pr.vtxTri[slot] + i];
                bary[i] = (i == pr.vtxCorner[slot]) ? 1.0 : 0.0;
            }
            if (!oz_bone_anchor::bindAt(m_startFlat, tri, bary, cvWorld, a)) return false;
        }
        else if (!oz_bone_anchor::bindClosest(m_startFlat, pr.tris, cvWorld, a)) return false;
        for (int i = 0; i < 3; ++i) { b.tri[i] = a.tri[i]; b.bary[i] = a.bary[i]; b.off[i] = a.offset[i]; }
        b.key    = cvWorld;
        b.valid  = true;
    }
    return apply(b);
}

MStatus TRivetToBoneNode::deform(MDataBlock& data, MItGeometry& iter,
                                 const MMatrix& localToWorld, unsigned int multiIndex)
{
    const float env = data.inputValue(envelope).asFloat();
    if (env == 0.f) return MS::kSuccess;

    std::lock_guard<std::mutex> lock(m_mutex);
    Prep pr;
    if (!prepare(data, pr, true)) return MS::kSuccess;
    if ((pr.mode == kRest || pr.mode == kFree) && !pr.handleActive) return MS::kSuccess;   // free CV: the input passes through

    const MMatrix worldToLocal = localToWorld.inverse();
    for (; !iter.isDone(); iter.next())
    {
        const int idx = iter.index();
        if (idx < 0 || (size_t)idx >= pr.slotOfCv.size() || pr.slotOfCv[idx] < 0) continue;

        const int     slot = pr.slotOfCv[idx];
        const MVector tw   = pr.mode == kLegacy ? MVector::zero : pr.tweak[slot];
        const MPoint  orig = iter.position();
        MPoint pWorld, anchor;
        if (!solveCv(pr, slot, (orig + tw) * localToWorld, pWorld, anchor, false)) continue;
        if (pr.handleActive) pWorld = pWorld * pr.handleXf;   // P' = A H A^-1 P (world)

        // World -> curve object space, then blend with the effective CV (the shape re-adds the tweak afterwards)
        const MPoint pLocal = pWorld * worldToLocal;
        const float  w      = env * weightValue(data, multiIndex, idx);
        iter.setPosition(orig + (pLocal - (orig + tw)) * (double)w);
    }
    return MS::kSuccess;
}

MStatus TRivetToBoneNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug == aOutAnchorMatrix)
    {
        // Anchor frame on the current bone pose, world cm. Never reads iHandleMatrix (would be a cycle through the
        // locator offsetParentMatrix).
        MMatrix frame;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            Prep pr;
            if (prepare(data, pr, false) && pr.hasAnchor) frame = pr.anchorFrame;
        }
        data.outputValue(aOutAnchorMatrix).setMMatrix(frame);
        data.setClean(plug);
        return MS::kSuccess;
    }

    if (plug != aOutSegments)
        return MPxDeformerNode::compute(plug, data);

    // 6 doubles per rivetted CV: output CV, anchor point on the bone (world, cm)
    MDoubleArray seg;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        Prep pr;
        MArrayDataHandle hIn = data.inputArrayValue(input);
        if (prepare(data, pr, true) && hIn.jumpToElement(0) == MS::kSuccess)
        {
            // Input curve of the deformer (before this node) and its object -> world matrix
            MDataHandle hGeom = hIn.inputValue().child(inputGeom);
            MMatrix localToWorld;
            {
                MObject         geo = hGeom.data();
                MFnGeometryData fnGeo(geo);
                if (fnGeo.matrixIsNotIdentity()) fnGeo.getMatrix(localToWorld);
            }
            MPointArray cvs;
            for (MItGeometry it(hGeom, false); !it.isDone(); it.next())
                cvs.append(it.position());

            const float env = data.inputValue(envelope).asFloat();
            for (unsigned int k = 0; k < pr.cv.length(); ++k)
            {
                const int cv = pr.cv[k];
                if (cv < 0 || (unsigned)cv >= cvs.length()) continue;
                const MPoint cvWorld = (pr.mode == kLegacy ? cvs[cv] : cvs[cv] + pr.tweak[k]) * localToWorld;
                MPoint pWorld, anchor;
                if (!solveCv(pr, (int)k, cvWorld, pWorld, anchor)) continue;
                if (pr.handleActive) pWorld = pWorld * pr.handleXf;
                const float  w   = env * weightValue(data, 0, cv);
                const MPoint out = cvWorld + (pWorld - cvWorld) * (double)w;
                seg.append(out.x);    seg.append(out.y);    seg.append(out.z);
                seg.append(anchor.x); seg.append(anchor.y); seg.append(anchor.z);
            }
        }
    }

    MFnDoubleArrayData fnOut;
    data.outputValue(aOutSegments).set(fnOut.create(seg));
    data.setClean(plug);
    return MS::kSuccess;
}

MStatus TRivetToBoneNode::bindCVs(const MDagPath& curvePath, const MDagPath& meshPath, const MIntArray& cvIndices,
                                  MIntArray& outTriangles, MDoubleArray& outBary, MDoubleArray& outOffset,
                                  int* outAnchorVerts, double* outAnchorBary, int anchorVertex)
{
    MStatus st;
    if (!oz_bone_anchor::available())
    {
        MGlobal::displayError("[fem] tRivetToBone: OzSim.dll 0.29 is required (not loaded)");
        return MS::kFailure;
    }
    MFnMesh fnMesh(meshPath, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);
    MFnNurbsCurve fnCurve(curvePath, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);

    MPointArray pts;
    fnMesh.getPoints(pts, MSpace::kWorld);
    std::vector<double> flatPts;
    flattenPoints(pts, flatPts);
    std::vector<int32_t> flatTris;
    std::vector<int>     faceOf;
    if (pts.length() == 0 || !oz_bone_anchor::boneTriangles(fnMesh, flatPts, nullptr, flatTris, &faceOf))
        return MS::kFailure;

    // First triangle of each polygon in flatTris (the triangles of a face are consecutive)
    const int nPoly = fnMesh.numPolygons();
    std::vector<int> firstTri((size_t)nPoly + 1, 0);
    for (int f : faceOf) ++firstTri[(size_t)f + 1];
    for (int f = 0; f < nPoly; ++f) firstTri[(size_t)f + 1] += firstTri[(size_t)f];

    outTriangles.clear();
    outBary.clear();
    outOffset.clear();

    // Handle anchor: the bone vertex asked for, else the closest bone point to the centroid of the bound CVs (vertex ids of the
    // triangle of the same triangulation the search reads, stored as is)
    if (outAnchorVerts && outAnchorBary)
    {
        for (int i = 0; i < 3; ++i) outAnchorVerts[i] = -1;
        bool done = false;
        if (anchorVertex >= 0)
        {
            for (size_t t = 0; t < flatTris.size() / 3 && !done; ++t)
            {
                int c = -1;
                for (int i = 0; i < 3; ++i) if (flatTris[3 * t + i] == anchorVertex) c = i;
                if (c < 0) continue;
                for (int i = 0; i < 3; ++i) { outAnchorVerts[i] = flatTris[3 * t + i]; outAnchorBary[i] = (i == c) ? 1.0 : 0.0; }
                done = true;
            }
        }
        MVector sum(0.0, 0.0, 0.0);
        for (unsigned int k = 0; k < cvIndices.length() && !done; ++k)
        {
            MPoint cv;
            st = fnCurve.getCV(cvIndices[k], cv, MSpace::kWorld);
            CHECK_MSTATUS_AND_RETURN_IT(st);
            sum += MVector(cv);
        }
        if (cvIndices.length() > 0 && !done)
        {
            const MPoint centroid = MPoint(0.0, 0.0, 0.0) + sum / (double)cvIndices.length();
            int32_t vv[3];
            if (oz_bone_anchor::closest(flatPts, flatTris, centroid, vv, outAnchorBary))
                for (int i = 0; i < 3; ++i) outAnchorVerts[i] = vv[i];
        }
    }

    for (unsigned int k = 0; k < cvIndices.length(); ++k)
    {
        MPoint cv;
        st = fnCurve.getCV(cvIndices[k], cv, MSpace::kWorld);
        CHECK_MSTATUS_AND_RETURN_IT(st);

        // Face of the closest point, then the closest triangle of that face; a face without triangle (or without a usable
        // one) falls back to the closest triangle of the whole mesh
        MPoint closest;
        int face = -1;
        fnMesh.getClosestPoint(cv, closest, MSpace::kWorld, &face);
        if (face < 0 || face >= nPoly) face = 0;

        OzAnchor a;
        const int faceTris = firstTri[(size_t)face + 1] - firstTri[(size_t)face];
        bool bound = faceTris > 0
                  && oz_bone_anchor::bindClosest(flatPts, flatTris.data() + 3 * firstTri[(size_t)face], faceTris, cv, a);
        if (!bound) bound = oz_bone_anchor::bindClosest(flatPts, flatTris, cv, a);
        if (!bound)
        {
            if (!oz_bone_anchor::available())
                MGlobal::displayError("[fem] tRivetToBone: OzSim.dll 0.29 is required (not loaded)");
            else
                MGlobal::displayError(MString("[fem] tRivetToBone: degenerate bone triangle for CV ") + cvIndices[k]);
            return MS::kFailure;
        }
        const int i0 = a.tri[0], i1 = a.tri[1], i2 = a.tri[2];

        outTriangles.append(i0); outTriangles.append(i1); outTriangles.append(i2);
        outBary.append(a.bary[0]);   outBary.append(a.bary[1]);   outBary.append(a.bary[2]);
        outOffset.append(a.offset[0]); outOffset.append(a.offset[1]); outOffset.append(a.offset[2]);
    }
    return MS::kSuccess;
}

MStatus TRivetToBoneNode::initialize()
{
    MFnTypedAttribute fnTyped;
    MStatus           status;

    aRivetMesh = fnTyped.create("rivetMesh", "rM", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRivetMesh));

    {
        MFnIntArrayData fnDef;
        aCvIndices = fnTyped.create("cvIndices", "cvI", MFnData::kIntArray, fnDef.create(MIntArray()), &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCvIndices));

        aBindTriangles = fnTyped.create("bindTriangles", "bTri", MFnData::kIntArray, fnDef.create(MIntArray()), &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBindTriangles));
    }
    {
        MFnDoubleArrayData fnDef;
        aBindBary = fnTyped.create("bindBary", "bBar", MFnData::kDoubleArray, fnDef.create(MDoubleArray()), &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBindBary));

        aBindOffset = fnTyped.create("bindOffset", "bOff", MFnData::kDoubleArray, fnDef.create(MDoubleArray()), &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBindOffset));
    }
    {
        MFnUnitAttribute fnUnit;
        aTime = fnUnit.create("time", "tm", MFnUnitAttribute::kTime, 0.0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnUnit.setStorable(false); fnUnit.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTime));

        MFnNumericAttribute fnNum;
        aCvTweak = fnNum.create("cvTweak", "cvT", MFnNumericData::k3Double, 0.0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setArray(true); fnNum.setStorable(false); fnNum.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCvTweak));

        aStartFrame = fnNum.create("startFrame", "sf", MFnNumericData::kInt, 1, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setStorable(true); fnNum.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStartFrame));
    }
    {
        MFnDoubleArrayData fnDef;
        aOutSegments = fnTyped.create("oSegments", "oSg", MFnData::kDoubleArray, fnDef.create(MDoubleArray()), &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(false); fnTyped.setWritable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutSegments));
    }

    {
        MFnNumericAttribute fnNum;
        aAnchorTriangle = fnNum.create("anchorTriangle", "aTr", MFnNumericData::kInt, -1, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setStorable(true); fnNum.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAnchorTriangle));

        aAnchorBary = fnNum.create("anchorBary", "aBr", MFnNumericData::k3Double, 0.0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setStorable(true); fnNum.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAnchorBary));

        aAnchorTriVerts = fnNum.create("anchorTriangleVertices", "aTv", MFnNumericData::k3Int, -1, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setDefault(-1, -1, -1);
        fnNum.setStorable(true); fnNum.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAnchorTriVerts));

        MFnMatrixAttribute fnMat;
        aOutAnchorMatrix = fnMat.create("oAnchorMatrix", "oAm", MFnMatrixAttribute::kDouble, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnMat.setStorable(false); fnMat.setWritable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutAnchorMatrix));

        aHandleMatrix = fnMat.create("iHandleMatrix", "iHm", MFnMatrixAttribute::kDouble, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnMat.setStorable(false); fnMat.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aHandleMatrix));
    }
    {
        MFnIntArrayData fnDef;
        aBindVertices = fnTyped.create("bindVertices", "bVtx", MFnData::kIntArray, fnDef.create(MIntArray()), &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aBindVertices));
    }

    MObject inputs[] = {aRivetMesh, aCvIndices, aBindTriangles, aBindBary, aBindOffset, aTime, aStartFrame, aCvTweak,
                        aAnchorTriangle, aAnchorTriVerts, aAnchorBary, aBindVertices};
    for (auto& in : inputs)
    {
        attributeAffects(in, outputGeom);
        attributeAffects(in, aOutSegments);
        attributeAffects(in, aOutAnchorMatrix);
    }
    attributeAffects(inputGeom, aOutSegments);
    attributeAffects(inputGeom, aOutAnchorMatrix);
    // The handle moves the CVs and their drawn segments only: NEVER oAnchorMatrix (it feeds the locator
    // offsetParentMatrix, which would make a cycle)
    attributeAffects(aHandleMatrix, outputGeom);
    attributeAffects(aHandleMatrix, aOutSegments);
    attributeAffects(envelope, aOutSegments);
    attributeAffects(weightList, aOutSegments);

    return MS::kSuccess;
}
