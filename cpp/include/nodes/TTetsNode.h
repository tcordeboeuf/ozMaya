#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <string>
#include <vector>

#include "GeoPayload.h"
#include "FEMGeom.h"

// MPxDeformerNode :
//   input[0].inputGeometry  <- surfaceMesh.outMesh   (tissue surface mesh)
//   outputGeometry[0]       -> tMaterial.input[0].inputGeometry (passthrough)
//
//   iGeo   <- tTissue.oGeo   (accumulated GeoPayload)
//   oGeo   -> tMaterial.iGeo (enriched GeoPayload: tet_vertices + tetrahedra)
//
// Artisan weights: spatial control for surfaceRefinement.
// surfaceTetSize = tetSize / 2^ceil(paintedWeight * surfaceRefinement)
class TTetsNode : public MPxDeformerNode
{
public:
    TTetsNode() = default;
    ~TTetsNode() override = default;

    MStatus deform(MDataBlock& data, MItGeometry& iter,
                   const MMatrix& localToWorld, unsigned int multiIndex) override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs — shortNames aligned with the reference tet
    static MObject  aInGeo;                  // iGeo / iGo
    static MObject  aTetSize;                // tetSize / tetSz  float dv 0
    static MObject  aSurfaceRefinement;      // surfaceRefinement / sRfn  float dv 1 min 0
    static MObject  aRefinementPropagation;  // refinementPropagation / rPrp  float 0..1 dv 0
    static MObject  aMaxResolution;          // maxResolution / mxRs  int dv 150
    static MObject  aTetType;                // tetType / tetTy  enum  0=fTetWild 1=Quartet(default) 2=BCC (reference lattice)
    static MObject  aFillInterior;           // fillInterior / fInt  enum  0=Surface Only 1=Filled Cavities(default) 2=Empty Cavities

    // Fat regions (tFat through cuts, docs/theory/fat.rst): region[r] gives region r of the fat its
    // own lattice settings. As soon as one element is enabled, every region is meshed separately on its own part of the
    // surface (region[r] settings, the node settings for the others); otherwise one lattice is split by region.
    static MObject  aRegion;                       // region[] / rg   compound array (logical index = region)
    static MObject  aRegionEnable;                 // regionEnable / rgEn
    static MObject  aRegionTetSize;                // regionTetSize / rgTs  (<= 0: tetSize of the node)
    static MObject  aRegionSurfaceRefinement;      // regionSurfaceRefinement / rgSr
    static MObject  aRegionRefinementPropagation;  // regionRefinementPropagation / rgRp
    static MObject  aRegionMaxResolution;          // regionMaxResolution / rgMr

    // Tissue cut (docs/theory/cuts.rst, fem -cut on a tissue): cut[k] = closed edge loops of the deformed mesh
    // that split the tissue in pieces. Every loop is filled by a membrane, every region is meshed by its own lattice (its
    // part of the surface closed by the membranes, region[r] settings), the membrane points are the two lips (contacts,
    // seam). A fat body keeps tFat.cut[].
    static MObject  aCut;                    // cut[] / cut   compound array
    static MObject  aCutEdges;               // cutEdges / ced  int array: edge ids of the deformed mesh
    static MObject  aCutEnable;              // cutEnable / cen
    static MObject  aSeamMode;               // seamMode / smo  off / fixed / sliding (live)
    static MObject  aSeamWeight;             // seamWeight / swt (live)
    static MObject  aCutPlane;               // cutPlane / cpl  message <- the tCutPlane that wrote the edges (never evaluated)
    static MObject  aCutCollisions;          // cutCollisions / ccl  the two lips collide (live)
    static MObject  aSeamStiffness;          // seamStiffness / sst  x 10^seamStiffnessExp (live)
    static MObject  aSeamStiffnessExp;       // seamStiffnessExp / sse
    static MObject  aSeamDamping;            // seamDamping / sdp [s] (live)

    // User tet mesh (iTet): a mesh in the tet encoding (4 triangles per tet).
    // When connected and valid it replaces the generated tets (payload tet_type 3 = user).
    static MObject  aInUserTet;              // iTet / iT

    // Backend of the tet volume fractions (docs/theory/fat.rst): cpu (default, reference) / gpu
    // (OzWindingGPU.dll, CPU fallback with a warning) / auto. The tet mesh is the same on every backend; on the GPU a few
    // tets at the surface get another phi (chest: 0.4 %, <= 3 samples of 64).
    static MObject  aComputeBackend;         // computeBackend / cbk

    // Output — shortName aligned with the reference
    static MObject  aOutGeo;                 // oGeo / oGo
    static MObject  aOutTetMesh;             // oMesh / oMh — the tet mesh in the tet encoding (reference oMesh)

    // Paint weights of the whole body (payload-sized, every part), read in updateTetCache.
    // Default 0.0 — surfaceRefinement has no effect without explicit painting.
    std::vector<float> m_paintWeights;
    bool               m_gpuWarned = false;   // gpu backend unavailable: warned once
    bool               m_quartetWarned = false;   // Quartet ignores the painted refinement: warned once

    // Signature of the incoming payload (nVerts*10000 + nTris): skips the tet generation if the surface mesh
    // has not changed.
    int                m_inputSignature = -1;
    // Fat layer settings of the last build (tFat minCellsAcross, clip planes): a change rebuilds the tets
    std::string        m_fatSignature;
    // FNV hash of the rest positions the cached tets were built on (tissues and fat bodies).
    // A change rebuilds the tets out of the simulation only (time at the solver start frame, or no solver).
    uint64_t           m_restHash = 0;
    bool               m_restPending = false;   // change held while the simulation runs: warned once
    // Points of the deformed meshes (deformer input, world cm) that differ from the payload surface (component tweaks
    // below the tTets): tEmbedder binds them, the BCC lattice must cover them. A change rebuilds the tets.
    std::vector<float> m_coverPoints;

    // Cache of the computed tet payload.
    std::vector<float> m_cachedTetVerts;
    std::vector<int>   m_cachedTets;
    std::vector<int>   m_cachedTetSurfTris;
    std::vector<int>   m_cachedSurfaceIndices;
    std::vector<float> m_cachedTetFraction;   // per-tet embedded volume fraction (empty = unknown)
    // tissue cut: edges of the enabled cut[k] (2 payload vertex ids each), the cut index k of every edge, and the edges
    // signature of the last build (a change rebuilds the tets)
    std::vector<int>   m_cutEdgePairs;
    std::vector<int>   m_cutEdgeTags;
    std::string        m_cutSignature;
    // the sheet of the last tissue cut (membranes, world cm) and the cut index of every sheet point
    std::vector<float> m_cachedCutPositions;
    std::vector<int>   m_cachedCutTris;
    std::vector<int>   m_cachedCutTag;
    // fat cut (virtual nodes) or tissue cut (regions): embedding of the surface in the copies of its side, the two lips
    std::vector<int>   m_cachedSurfaceEmbedTet;
    std::vector<float> m_cachedSurfaceEmbedBary;
    std::vector<int>   m_cachedLipTet[2];
    std::vector<float> m_cachedLipBary[2];
    int                m_cachedNSurfaceVerts = 0;
    bool               m_tetCacheDirty = true;
    bool               m_cachedUserTets = false;  // cache built from iTet
    float              m_cachedTetVolume = 0.f;   // cm3, kept with the cache

private:
    // Reads iGeo into payload and rebuilds the tet cache when needed (user tet mesh or generation)
    void updateTetCache(MDataBlock& data, GeoPayload& payload);
    bool buildUserTets(MDataBlock& data, const GeoPayload& payload);
    // Reads the enabled cut[k] edges as vertex pairs of the payload (m_cutEdgePairs / m_cutEdgeTags)
    void readCutEdges(MDataBlock& data, const GeoPayload& payload);
    // Tissue cut: membranes + one lattice per region into res; false (error shown) when the cut is refused
    bool buildCutTets(MDataBlock& data, const GeoPayload& payload, const float* refinementMap, FEMTetResult& res);
};
