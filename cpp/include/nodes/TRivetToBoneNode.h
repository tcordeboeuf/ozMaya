#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MIntArray.h>
#include <maya/MDoubleArray.h>
#include <maya/MPointArray.h>
#include <maya/MPoint.h>
#include <maya/MVector.h>
#include <maya/MMatrix.h>
#include <maya/MDagPath.h>

#include "OzMeshSurface.h"

#include <mutex>
#include <vector>

// tRivetToBone: curve deformer that pins chosen CVs to an animated bone mesh.
//
// Two behaviours:
//  - `time` NOT connected (old scenes): each CV is bound at creation to a triangle of the bone (barycentric point +
//    offset expressed in the triangle frame) and follows it on every frame (stored bind attributes).
//  - `time` connected: the CV is free (pass-through) while time <= startFrame. After startFrame the bind is
//    recomputed on the fly against the bone evaluated at startFrame (evaluation in context) and applied to the
//    current bone, so the CV the user left at rest is exactly the one that starts the simulation. With bindVertices
//    (fem -rivetUpdate), the CV is bound to the frame of its linked bone vertex instead of its closest bone point.
//  - `rivetMesh` NOT connected (rivet created unlinked, `fem -rivetCurveEnds` without mesh): the CV is free, the
//    handle moves it in world axes around the rivetted CVs until `fem -rivetLink` gives it a bone.
// No physics, no link with the solver. oSegments feeds the viewport (CV -> anchor point, world cm).
class TRivetToBoneNode : public MPxDeformerNode
{
public:
    TRivetToBoneNode() { ++s_instances; }
    ~TRivetToBoneNode() override { --s_instances; }

    // Live node objects (deleted nodes kept by the undo queue included): 0 lets the tSolverDraw skip its search for the
    // rivets without a locator at each viewport refresh
    static int instanceCount() { return s_instances; }

    MStatus deform(MDataBlock& data, MItGeometry& iter,
                   const MMatrix& localToWorld, unsigned int multiIndex) override;
    MStatus compute(const MPlug& plug, MDataBlock& data) override;
    // compute reads the bone at other frames (MDGContext) through plugs outside its datablock: never in parallel
    SchedulingType schedulingType() const override { return kUntrusted; }
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;
    MStatus connectionMade(const MPlug& plug, const MPlug& otherPlug, bool asSrc) override;
    MStatus connectionBroken(const MPlug& plug, const MPlug& otherPlug, bool asSrc) override;

    static void*    creator();
    static MStatus  initialize();

    // Bind the given CVs of a curve (current world positions) to the closest triangle of a mesh.
    // Fills bindTriangles (3 vertex ids per CV), bindBary (3 per CV) and bindOffset (3 per CV, triangle frame).
    // Optionally also fills the handle anchor (outAnchorVerts = 3 vertex ids of the anchor triangle, outAnchorBary = 3
    // doubles): closest bone point to the centroid of the bound CVs, or the bone vertex `anchorVertex` (>= 0) when given.
    // The bone is triangulated by the neutral surface law at its current world positions (oz_bone_anchor::boneTriangles); only the
    // vertex ids are stored, so the bind does not depend on a triangulation later.
    static MStatus  bindCVs(const MDagPath& curvePath, const MDagPath& meshPath, const MIntArray& cvIndices,
                            MIntArray& outTriangles, MDoubleArray& outBary, MDoubleArray& outOffset,
                            int* outAnchorVerts = nullptr, double* outAnchorBary = nullptr, int anchorVertex = -1);

    static MTypeId  typeId;
    static MString  typeName;

    static MObject  aRivetMesh;       // rivetMesh / rM    mesh (boneShape.worldMesh[0])
    static MObject  aCvIndices;       // cvIndices / cvI   intArray
    static MObject  aBindTriangles;   // bindTriangles / bTri  intArray, 3 per CV
    static MObject  aBindBary;        // bindBary / bBar   doubleArray, 3 per CV
    static MObject  aBindOffset;      // bindOffset / bOff doubleArray, 3 per CV (e1, e2, n components)
    static MObject  aTime;            // time / tm         time1.outTime (not connected = historic behaviour)
    static MObject  aStartFrame;      // startFrame / sf   int, tSolverTransform.startFrame
    static MObject  aCvTweak;         // cvTweak / cvT    double3 array (index = CV), <- curveShape.controlPoints[i]
    static MObject  aOutSegments;     // oSegments / oSg   doubleArray, 6 per rivetted CV: CV, anchor (world cm)
    static MObject  aAnchorTriangle;  // anchorTriangle / aTr  int, LEGACY: triangle index of a triangulation of the bone (-1 = none)
    static MObject  aAnchorTriVerts;  // anchorTriangleVertices / aTv  int3, the three bone vertices of the anchor triangle (-1 = none)
    static MObject  aAnchorBary;      // anchorBary / aBr  double3, barycentric coordinates in that triangle
    static MObject  aOutAnchorMatrix; // oAnchorMatrix / oAm  matrix, anchor frame on the current bone pose (world cm)
    static MObject  aHandleMatrix;    // iHandleMatrix / iHm  matrix, local matrix of the locator (handle) transform
    static MObject  aBindVertices;    // bindVertices / bVtx intArray, per CV slot: bone vertex the CV is linked to
                                      // (-1 or missing = closest bone point, recomputed while the CV moves at rest)

private:
    // Bind of one CV: closest triangle of the bone, barycentric point and offset in the triangle frame
    struct Bind
    {
        bool   valid = false;
        int    tri[3] = {0, 0, 0};
        double bary[3] = {1.0, 0.0, 0.0};
        double off[3] = {0.0, 0.0, 0.0};
        MPoint key;                // input CV (world) this bind was computed for
    };

    enum Mode { kLegacy = 0, kRest = 1, kFollow = 2, kFree = 3 };   // kFree: no bone connected yet

    // Everything needed to rivet the CVs for one evaluation
    struct Prep
    {
        Mode               mode = kLegacy;
        MPointArray        cur;          // current bone vertices, world
        std::vector<double> curFlat;     // the same as flat xyz for OzSim.dll (oz_anchor_*)
        MIntArray          cv;           // rivetted CV indices
        MIntArray          legacyTri;
        MDoubleArray       legacyBary, legacyOff;
        std::vector<int>   slotOfCv;     // CV index -> slot (-1 = not rivetted)
        std::vector<MVector> tweak;      // per slot: shape tweak (object space), added by the shape AFTER this node
        std::vector<int>   vtx;          // per slot: linked bone vertex (-1 = closest point)
        std::vector<int>   vtxTri;       // per slot: triangle of the bone triangulation holding that vertex
        std::vector<int>   vtxCorner;    // per slot: corner (0..2) of the vertex in that triangle
        std::vector<int32_t> tris;       // neutral triangulation of the bone at the reference positions of the search (see surface)
        bool               hasAnchor = false;   // handle anchor frame resolved on the current bone
        MMatrix            anchorFrame;         // A: anchor frame (world cm, rows = e1, e2, n of the bone triangle; origin = rivetted CVs)
        bool               handleActive = false;   // iHandleMatrix is not the identity (and A is valid)
        MMatrix            handleXf;               // A^-1 * H * A (row vectors): P' = P * handleXf
    };

    // readHandle=false for oAnchorMatrix: iHandleMatrix must never be read there (it is not a declared dependency)
    bool prepare(MDataBlock& data, Prep& pr, bool readHandle);
    // Triangulates the bone at the reference positions `ref` of the search (bone at startFrame in follow mode, current bone
    // otherwise) into pr.tris, then finds the triangle of each linked vertex. False when the bone has no triangle.
    bool surface(MDataBlock& data, Prep& pr, const MObject& meshObj, const std::vector<double>& ref);
    // Vertices of a legacy anchor index, read in the neutral triangulation of the bone at startFrame (cached)
    bool legacyAnchorVertices(MDataBlock& data, int tri, int32_t verts[3]);
    // Resolves the anchor frame (stored vertices, legacy index, or closest bone point to the input CV centroid)
    void resolveAnchor(MDataBlock& data, Prep& pr, const std::vector<double>& ref);
    // Centroid (world) of the input CVs of the rivet (before this node, plus tweak)
    bool inputCentroid(MDataBlock& data, const Prep& pr, MPoint& out);
    // Moves the origin of pr.anchorFrame onto the rivetted CVs (centroid of their rivetted positions, handle excluded):
    // the locator sits on the curve point and follows the bone like the CV, the orientation stays the bone triangle frame
    void anchorOnCvs(MDataBlock& data, Prep& pr);
    // Rivetted world position and anchor of one CV, from its input world position
    bool solveCv(const Prep& pr, int slot, const MPoint& cvWorld, MPoint& outWorld, MPoint& anchor, bool needAnchor = true);
    void invalidateCache();
    // Bone (re)connected or disconnected: caches and triangulation dropped (a new bone may have the same counts)
    void onRivetMeshChanged(const MPlug& plug);

    std::mutex          m_mutex;
    bool                m_dllWarned = false;    // OzSim.dll missing: warned once per node
    bool                m_cacheValid = false;   // start-frame bone cache (follow mode)
    int                 m_cacheStart = 0;
    MPointArray         m_startPts;             // bone vertices at startFrame, world
    std::vector<double> m_startFlat;            // the same as flat xyz for OzSim.dll
    std::vector<Bind>   m_binds;                // per slot, recomputed when the input CV moves
    struct LegacyAnchor
    {
        bool    valid = false;
        int     tri = -1, start = 0;
        int32_t verts[3] = {-1, -1, -1};
    } m_legacyAnchor;
    oz_mesh_surface::Cache m_surface;           // triangulation of the bone, kept while polygons and positions do not change
    bool                m_fbValid = false;      // fallback anchor cache (follow mode, anchorTriangle unset)
    MPoint              m_fbKey;                // centroid the fallback was computed for
    int                 m_fbTri = -1;
    double              m_fbBary[3] = {1.0, 0.0, 0.0};

private:
    inline static int   s_instances = 0;        // nodes are created and destroyed on the main thread
};
