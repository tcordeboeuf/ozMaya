#pragma once

#include <maya/MPxLocatorNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MEventMessage.h>
#include <maya/MNodeMessage.h>

#include <cstdint>
#include <memory>
#include <vector>
#include <string>
#include "GeoPayload.h"
#include "SolverFrame.h"
#include "OzSetApply.h"
#include "LinkData.h"
#include <deque>

#include "OzSubtissueLayout.h"
#include "IOzSim.h"
#include "OzSimBuilder.h"

// Locator child of the sofaSolverTransform.
// Host of the OzSim handle of its solver (m_sim, one per solver shape): fills the flat views of the Maya inputs, calls
// oz_sim_evaluate / oz_sim_step, and turns the results into oSolved / oDraw:
//   frame < start frame  → oSolved.valid=false
//   frame == start frame → rest (deferred build: the scene is built at the first step)
//   frame > start frame  → step of the handle, fills oSolved
// Emits oSolved (SolverOutputData), consumed by the tEmbedders.
//
// Solver parameters (dt, gravity, collision, solverType, linearSolver, substeps)
// are direct attributes of this node, editable in the shape AE.
class SofaSolverShapeNode : public MPxLocatorNode
{
public:
    SofaSolverShapeNode() = default;
    ~SofaSolverShapeNode() override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;
    // Every solver shape owns its OzSim handle (and through it its SOFA scene), but the node itself is not audited for a parallel evaluation yet
    // (shared caches, MGlobal messages): two solver shapes never compute together (kSerial only serialises connected nodes)
    SchedulingType schedulingType() const override { return kGloballySerial; }
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;

    void draw(M3dView& view, const MDagPath& path,
              M3dView::DisplayStyle style,
              M3dView::DisplayStatus status) override;

    void postConstructor() override;

    static void*    creator();
    static MStatus  initialize();
    static void     selectionChangedCB(void* clientData);
    static void     timeChangedCB(void* clientData);
    static void     aboutToDeleteCB(MObject& node, MDGModifier& modifier, void* clientData);

    static MTypeId  typeId;
    static MString  typeName;
    static MString  drawDbClassification;   // VP2 draw: solver axes + P marker (SofaSolverShapeOverride)

    // Input from the sofaSolverTransform (sofa_frame + world_scale)
    static MObject  aInSolverParams;
    // worldMatrix of the tSolverTransform (cm): the scene is simulated in this frame (identity when unconnected)
    static MObject  aInSolverMatrix;

    // Solver parameters (direct attributes, editable in the AE + channelBox)
    static MObject  aSubsteps;
    static MObject  aGravity;

    // New reference-like attributes
    static MObject  aFramesPerSecond;
    static MObject  aIntegrator;
    static MObject  aSolverKind;
    static MObject  aMaxNewtonIterations;
    static MObject  aSolverToleranceFactor;
    static MObject  aLogSteps;   ///< print the time and the iterations of every substep in the Script Editor
    static MObject  aStiffnessDamping;
    static MObject  aMassDamping;
    static MObject  aCollisionDetection;
    static MObject  aCollisionSubdivision;
    static MObject  aCollisionPointSpacing;
    static MObject  aMaxContactLength;
    static MObject  aNumericalDamping;   ///< free-body predictor of the Newton: 0.1 default, 1 = Newton from x_n (live, keyable)
    static MObject  aInertialDampSubstep;   ///< clamp of the Hermite bone interpolation of the substeps: 3 default, min 1 (live, keyable)

    // Runup input: compound iRunup <- tSolverRunup.oRunup. One weight in [0, 1] per kind of value, computed by tSolverRunup
    // (affect ? runupWeight : multiplier); unconnected = 1 everywhere = no runup.
    // Inertial damping: the weight r goes through the runup law (FEMSolver q = r (1 - d) on a body with attachments,
    // reference q = 1 - r d with runupInertialLaw = 1); r = 1 is exactly the law without runup.
    // Rest shapes: the tRestShape exponents are multiplied by the weight (reference law); gravity, the tissue envelopes and the
    // fiber excitation are multiplied by theirs (live).
    static MObject  aInRunup;
    static MObject  aInertialDampingWeight;
    static MObject  aSolverGravityWeight;
    static MObject  aRestShapeEnvelopeWeight;
    static MObject  aRestScaleEnvelopeWeight;
    static MObject  aPressureEnvelopeWeight;
    static MObject  aSurfaceTensionEnvelopeWeight;
    static MObject  aFiberExcitationWeight;
    static MObject  aIntegratorHistoryWeight;  // BDF2 / TR-BDF2 blended with BE (1 = the scheme, 0 = BE: teleport at the runup start)
    static MObject  aInertialDampingRemapMin;  // inertialDamping of every body clamped to [min, max] (0 / 1: unchanged)
    static MObject  aInertialDampingRemapMax;
    static MObject  aRunupInertialLaw;         // 0 FEMSolver (default), 1 reference (comparisons only)
    static MObject  aEnableDampingProbes;      // tSolverRunup.enableDampingProbes (default on when no runup)
    static MObject  aGlueEnvelopeWeight;       // tSolverRunup.oGlueEnvelopeWeight: multiplies the contact glue of every body
    static MObject  aNumericalDampingWeight;   // tSolverRunup.oNumericalDampingWeight: numericalDamping goes from 1 (weight 0) to its value
    static MObject  aFieldEnvelopeWeight;      // tSolverRunup.oFieldEnvelopeWeight: multiplies every field force (last child of iRunup)
    static MObject  aSolverTeleport;           // first step (start frame -> start frame + 1) with 1 substep

    // Simulation cache: iCache <- tCache.oCache (0 / unconnected = no cache). The frames live in the tCache node.
    static MObject  aInCache;

    // Geometry input
    static MObject  aInGeo;            // GeoData[], one per tissue/bone (from tMaterial/tBone)
    static MObject  aInAttachment;     // GeoData[], one per attachment (from tAttachment)
    static MObject  aInSets;           // SetData[], one per tSet (tSet.oSet), iSets / iSt; NOT in the scene signature (live collisions)
    static MObject  aInOverrides;      // DriverData[], one per tAttributeOverride (oOverride), iOverrides / iOv; NOT in the scene signature (live values)
    static MObject  aInProbes;         // DriverData[], one per tDampingProbe (oProbe), iProbes / iPb; NOT in the scene signature (live values)
    static MObject  aInLinks;          // LinkData[], one per tSolverLink (oLink), iLinks / iLk; settings of the contacts with another solver; NOT in the scene signature

    // Outputs
    static MObject  aOutSolved;        // SolverOutputData → tEmbedder.iSolved
    static MObject  aOutDraw;          // DrawOutputData → tSolverDraw.iDraw

    // femExport: starts recording this solver's OzSim handle into pathUtf8 (the handle is reset, design D7) / stops it
    MStatus beginOzSimRecording(const std::string& pathUtf8, const std::string& hostInfo, std::string& error);
    MStatus endOzSimRecording(OzSimRecordStats& stats, std::string& error);

private:
    // One evaluation of the node (compute): the host sequence of IOzSim.h, defined in SofaSolverShapeCompute.cpp
    struct Evaluation;

    // Deferred build (docs/dev/performance.rst): nothing is built at the start frame (rest draw only); the
    // SOFA scene is built on the first step (start frame -> start frame + 1), before the first substep, from the values
    // captured at the start frame evaluation. Since OzSim 0.6 the handle owns the evaluation state machine (scene built,
    // last frame, armed build, pending-restart message, start state): compute reads it through oz_sim_get_info /
    // OzSimEvalResult.info / OzSimStepResult.info.
    // OzSim.dll state of this node (scene / structure signatures, SOFA scene, decisions): created at the first evaluation
    // that reaches it, freed by the destructor (oz_sim_destroy) or by oz_sim_shutdown at plugin unload
    OzSimHandle        m_sim{nullptr};
    // Flat C views handed to OzSim.dll (tables kept between evaluations: no reallocation in steady state)
    oz_sim_builder::SceneBuilder      m_sceneBuilder;
    // Per-frame input: live values filled once per evaluation (oz_sim_evaluate), then the step-only fields
    oz_sim_builder::FrameBuilder      m_frameBuilder;
    // Inputs of oz_sim_sets / oz_sim_overlay (views valid until the next fill)
    oz_sim_builder::SetsInputBuilder    m_setsBuilder;
    oz_sim_builder::OverlayInputBuilder m_overlayBuilder;
    // The own payloads of the REST publication of the links (oz_sim_links_publish REST), never the scene of this evaluation
    oz_sim_builder::SceneBuilder      m_drawSceneBuilder;
    bool                              m_inSim{false};      // inside oz_sim_step or oz_sim_links_publish (re-entrance guard of compute)
    // 0.22: the slim copies of the built bodies, the step buffer, the playback copies of a cached frame and the
    // solver frame of the last step are kept by the OzSim handle, which makes the tissue outputs (oz_sim_tissue_outputs)
    // 0.23: the subtissue layout of the built scene is the handle's (oz_sim_outputs_info, Evaluation::adoptBuiltLayout)
    std::vector<MCallbackId> m_callbacks;
    // 0.23: the topology part of the last tissue outputs (SolverOutput.topology) and its revision (OzSimOutputsInfo.topology_revision,
    // 0 = unknown: copied again at the next outputs); shared read-only with the SolverOutputData of every frame of that topology
    std::shared_ptr<const std::vector<TissueOutput>> m_outTopology;
    uint64_t                                         m_outTopologyRev = 0;
    // Creates the OzSim handle on first use; false when OzSim.dll is not loaded (or the handle cannot be created)
    bool ensureSim();
    // Marks dirty the DAG nodes connected to oDraw (the tSolverDraw)
    void dirtyConnectedDraws();

    // tCache (docs/theory/oz_files.rst): the cache handle (OzSim.dll, IOzCache.h) of the tCache node connected to
    // iCache, NULL if none
    OzCacheHandle connectedCache() const;

    // An input array element is live only while connected: a source deleted by hand (not fem -remove) leaves its
    // last data on the element, which must not be simulated anymore.
    bool liveElement(const MObject& arrayAttr, unsigned int logicalIndex) const;
    void collectPayloads(MDataBlock& data, std::vector<const GeoPayload*>& out);
    // Live iAttachment elements carrying a GeoData, ANY kind, in element order; elementCount = the raw elementCount()
    void collectAttachments(MDataBlock& data, std::vector<const GeoPayload*>& out, int& elementCount);
    void collectSetRecords(MDataBlock& data, std::vector<const SetRecord*>& out);
    void collectDrivers(MDataBlock& data, const MObject& attr, std::vector<oz_driver::Driver>& out);
    // One LinkPayload (copy) per connected tSolverLink, in plug order. The side of this solver in a link is resolved by
    // OzSim.dll (oz_sim_links_prepare) from the self identity the node gives.
    void collectLinks(MDataBlock& data, std::vector<LinkPayload>& out);
    // Solver links (docs/theory/solver_links.rst): the link machine (per-link state, snapshots of the other
    // solvers, arming, publication, diagnostics) lives in the OzSim handle (oz_sim_links_*, OzSimLinks.h). The node keeps the
    // colliders of the links for this evaluation as payloads (stable addresses), converted from the handle's views.
    std::deque<GeoPayload>           m_linkColliders;

    // Collision sets (OzSetApply): transform handles kept between computes
    oz_set_apply::ResolveCache m_setResolveCache;
};
