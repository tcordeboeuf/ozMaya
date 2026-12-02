#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPlugArray.h>
#include <maya/MMessage.h>
#include <maya/MNodeMessage.h>
#include <maya/MIntArray.h>
#include <maya/MDoubleArray.h>
#include <maya/MTime.h>
#include <maya/MFnMesh.h>
#include "OzMeshSurface.h"

#include <string>
#include <vector>

struct OzFatProjectContext;
namespace oz_geom_loader { struct FatProjectApi; }

// tFatProject: deformer at the head of the fat INNER's stack (2026-10-18). Reads the outer Orig through input[0], projects it onto
// the target meshes at rest (OzFatProject.dll) and writes the fat inner on outputGeometry[0] (-> inner stack) and on
// oMesh (-> inner Orig.inMesh, the rest geometry read by tGeo / tTets), world cm: the inner transform is the identity. The per-vertex maps (depthMap, tensionMap, offsetMap,
// relaxMap) are paintable doubleArrays of the generated inner (docs/theory/fat.rst). No animated
// input: target rest meshes and captured matrices only.
// See docs/theory/fat.rst.
class TFatProjectNode : public MPxDeformerNode
{
public:
    TFatProjectNode() = default;
    ~TFatProjectNode() override;

    void postConstructor() override;

    MStatus deform(MDataBlock& data, MItGeometry& iter,
                   const MMatrix& localToWorld, unsigned int multiIndex) override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    // Painted maps (Artisan) must dirty the projection outputs
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Targets (muscles, bones): rest mesh + captured world matrix
    static MObject  aTarget;                 // iTarget[] / itg
    static MObject  aTargetMesh;             //   iTargetMesh / itm
    static MObject  aTargetRestMatrix;       //   targetRestMatrix / trm
    static MObject  aTargetEnable;           //   targetEnable / ten
    static MObject  aOuterRestMatrix;        // outerRestMatrix / orm  captured world matrix of the outer

    // Recompute: off = the inner stays on the last projection (frozenMesh, saved with the scene). Outside
    // the solver start frame (simulation running) a change is held and applied back at the start frame.
    static MObject  aRecompute;              // recompute / rcp
    static MObject  aStartFrame;             // startFrame / stf  <- tSolverTransform.startFrame
    static MObject  aFrozenMesh;             // frozenMesh / frm  last projection (hidden, stored)
    // outputs of the last projection, saved with frozenMesh (served while frozen, also in a new session)
    static MObject  aFrozenHitTarget;        // frozenHitTarget / fzht
    static MObject  aFrozenHitKind;          // frozenHitKind / fzhk
    static MObject  aFrozenThickness;        // frozenThickness / fzth
    static MObject  aFrozenTargetHits;       // frozenTargetHits / fztg
    static MObject  aFrozenCounts;           // frozenCounts / fzcn  {miss, flip, overlap}

    // Settings (cm)
    static MObject  aProjectionMode;         // projectionMode / pjm  closest / ray
    static MObject  aMaxDistance;            // maxDistance / mxd  0 = auto
    static MObject  aMinThickness;           // minThickness / mth
    // Targets farther than this from the outer bounding box are left out (cm; 0 = auto: maxDistance, else 2 x the
    // last resolved max distance, at least 5 % of the outer diagonal; 25 % before the first projection)
    static MObject  aSearchRadius;           // searchRadius / srd
    static MObject  aNormalSmoothIterations; // normalSmoothIterations / nsi
    static MObject  aSmoothIterations;       // smoothIterations / smi

    // Paintable per-vertex maps of the generated inner (empty = 0 / 0 / 1 / 1), one value per projected vertex. With a tRetopo after
    // the node, the maps are painted on the tRetopo (light mesh) and drive these (docs/theory/fat.rst "Retopo").
    static MObject  aDepthMap;               // depthMap / dpm
    static MObject  aTensionMap;             // tensionMap / tnm
    static MObject  aOffsetMap;              // offsetMap / ofm
    static MObject  aRelaxMap;               // relaxMap / rlm  multiplier of the relax step (0 = raw projection)
    // The envelopes are the only amounts of the maps (docs/theory/fat.rst "Maps"): effect = envelope x map, a map is 1 where unpainted
    // (painted 0 where the effect is not wanted, clamped to [0, 1]); envelope 0 (default) = no effect. Depth, tension, relax: a weight
    // clamped to 1 (an envelope above 1 saturates the partly painted zones); offset: cm above the targets.
    static MObject  aDepthEnvelope;          // depthEnvelope / dpe
    static MObject  aTensionEnvelope;        // tensionEnvelope / tne
    static MObject  aOffsetEnvelope;         // offsetEnvelope / ofe
    static MObject  aRelaxEnvelope;          // relaxEnvelope / rle

    // Inner orientation: on (default) = faces reversed, normals towards the targets like the modelled inners (the
    // normals of the fat volume point out of it); off = the outer orientation
    static MObject  aReverseNormals;         // reverseNormals / rvn

    // Source = a modelled inner (fem -fatProjectInner): its hidden copy is projected instead of the outer, the
    // inner keeps its topology (paints), UVs and orientation; oMesh in the inner object space
    static MObject  aSource;                 // iSource / isr  <- <inner>_fatSource.outMesh (inner object space)
    static MObject  aSourceMatrix;           // sourceMatrix / srm  world matrix of the inner, captured at rest

    // The outer at rest in world cm (input[0] x outerRestMatrix), false when not connected
    bool outerRestPositions(std::vector<float>& out) const;

    // Compute backend of the Oz geometry DLLs (projection, map transfer, pull-back): cpu (default, bit-identical
    // reference) / gpu (the GPU variant when available, else the CPU with a warning) / auto (docs/theory/fat.rst)
    static MObject  aComputeBackend;         // computeBackend / cbk

    // Outputs
    static MObject  aOutMesh;                // oMesh / oMsh  fat inner (faces reversed with reverseNormals), outer topology
    static MObject  aOutProjected;           // oProjected / opj  the same projection in the orientation of the outer: the input of a tRetopo
    static MObject  aOutLiftLimit;           // oLiftLimit / oll  cm per vertex, thickness above minThickness: the lift limit of a tRetopo
    static MObject  aOutHitTarget;           // oHitTarget / oht  iTarget index per vertex, -1 off target
    static MObject  aOutHitKind;             // oHitKind / ohk  OzFatHitKind per vertex
    static MObject  aOutThickness;           // oThickness / oth  cm per vertex
    static MObject  aOutMissCount;           // oMissCount / omc  fill vertices
    static MObject  aOutFlipCount;           // oFlipCount / ofc  folded triangles left
    static MObject  aOutOverlapCount;        // oOverlapCount / ooc  outer vertices inside a target
    static MObject  aOutTargetHits;          // oTargetHits / oth2  ray / closest vertices per iTarget logical index

    // Channel box: the settings a mode does not use are hidden (recompute off: every setting; source mode: reverseNormals;
    // smoothIterations 0: smoothStrength). The Attribute Editor dims the same ones (AEtFatProjectTemplate.mel).
    void updateChannelBox();

private:
    MStatus computeProjection(MDataBlock& data);
    static void onTimeChange(MTime& time, void* clientData);
    static void onAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug& other, void* clientData);

    // Change held while the simulation runs, applied back at the start frame
    bool         m_pending = false;
    MCallbackId  m_timeCallback = 0;
    MCallbackId  m_attrCallback = 0;
    // Last warning emitted (each distinct warning once)
    std::string m_lastWarning;

    // Projection state kept between computes (OzFatProject context: targets, BVH, stage results), freed with the node
    // by the library that created it
    OzFatProjectContext* m_ctx = nullptr;
    const oz_geom_loader::FatProjectApi* m_ctxApi = nullptr;
    // Union of the targets (world cm), gathered again only when an iTarget input, the outer or the search radius changed
    bool               m_targetsDirty = true;
    oz_mesh_surface::Cache m_outerSurface;   // triangulation of the outer, kept while polygons and positions do not change
    std::vector<float> m_tPos;
    std::vector<int>   m_tTris, m_tMesh;
    int                m_nTargets = 0, m_nTargetsSkipped = 0;
    double             m_lastMaxDistance = 0.0;   // resolved by the last projection (auto search radius)
};
