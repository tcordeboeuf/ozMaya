// SofaSolverShapeNode::compute: one evaluation of the solver shape.
//
// An evaluation follows the host sequence of IOzSim.h (steps 1-10), one method of SofaSolverShapeNode::Evaluation per
// step, in this order:
//   readFrameInputs        plugs P1-P4 (solver params, solver matrix, frame parameters, runup)
//   hostReady              SOFA and OzSim handle ready, not re-entered
//   evaluateDisabled       "solver disabled" evaluation (oz_sim_evaluate without scene)
//   collectBodies          plug P5 (iGeo), subtissue resolution
//   readHandleState        1. oz_sim_get_info
//   prepareLinks           2. oz_sim_links_prepare (plug P6)
//   announceSets           3. oz_sim_sets (plug P7)
//   publishRestPose        4. REST publication of the links
//   announceOverlay        5. oz_sim_overlay (plugs P8)
//   readCacheInput         plug P9 (iCache), then collectAttachments: plug P10 (iAttachment, after the cache)
//   countSolvedVertices    6. solved vertices of the bodies (oz_sim_solved_vertices, 0.23; the "no tets" warning is the node's
//                          callback)
//   evaluate               7. oz_sim_evaluate
//   reportBuild            8. host messages of the build
//   resumeIfPending        9. oz_sim_evaluate_resume
//   adoptBuiltLayout       past the build point: the built subtissue layout of the handle (oz_sim_outputs_info, 0.23)
//   emit*                  10. outputs by result kind (REST, CACHED, REEMIT, STEP); the tissue outputs are made by OzSim.dll
//                          (oz_sim_tissue_outputs, 0.22) and copied into SolverOutputData: the node keeps no copy of the built scene
//                          (0.23: the topology part is copied only when its revision changes, then shared by the frames)
// The order of the plug reads and of the oz_sim_* calls is the order of the DG evaluation and of the .ozrec recording:
// never reorder.

#include "SofaSolverShapeNode.h"
#include "SolverParamData.h"
#include "SolverOutputData.h"
#include "DrawOutputData.h"
#include "GeoData.h"
#include "GeoPayload.h"
#include "dll_loader/SOFASolverLoader.h"
#include "dll_loader/OzSimLoader.h"
#include "FEMLog.h"
#include "OzSetApply.h"
#include "OzSolverDeps.h"
#include "SetData.h"
#include "DriverData.h"
#include "TFieldAdaptorNode.h"
#include "TCacheNode.h"
#include "OzSolvedPayload.h"
#include "OzSimFrameRules.h"
#include "OzSimDrawConvert.h"
#include "OzFieldRules.h"
#include "OzLinkRules.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <algorithm>

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnMatrixAttribute.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MMatrix.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnData.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/M3dView.h>
#include <maya/MFnField.h>
#include <maya/MDGContext.h>
#include <maya/MDGContextGuard.h>
#include <maya/MTime.h>
#include <maya/MPointArray.h>
#include <maya/MVectorArray.h>
#include <maya/MDoubleArray.h>
#include <maya/MPlugArray.h>
#include <maya/MDagPath.h>
#include <maya/MGlobal.h>
#include <maya/MPlug.h>
#include <maya/MSelectionList.h>
#include <maya/MUuid.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnDagNode.h>
#include <maya/MEventMessage.h>
#include <maya/MViewport2Renderer.h>

// FEM_SOFA_PROFILE memory marks: private bytes of the process (kernel32, without windows.h in this Maya unit; Linux: the
// resident anonymous memory, RssAnon of /proc/self/status)
#ifdef _WIN32
extern "C" __declspec(dllimport) int __stdcall K32GetProcessMemoryInfo(void* process, void* counters, unsigned long cb);
#else
#include <cstdlib>
#include <fstream>
#endif

namespace {
    double processPrivateMB()
    {
#ifndef _WIN32
        std::ifstream f("/proc/self/status");
        std::string line;
        while (std::getline(f, line))
            if (line.compare(0, 8, "RssAnon:") == 0) return std::atof(line.c_str() + 8) / 1024.0;
        return 0.0;
#else
        struct { unsigned long cb, pageFaults; size_t peakWs, ws, qpPeakPaged, qpPaged, qpPeakNonPaged, qpNonPaged, pagefile,
                 peakPagefile, privateUsage; } c{};
        c.cb = (unsigned long)sizeof(c);
        if (!K32GetProcessMemoryInfo((void*)(intptr_t)-1, &c, c.cb)) return 0.0;   // -1: GetCurrentProcess pseudo handle
        return (double)c.privateUsage / 1048576.0;
#endif
    }

    // Reference-solver subtissues (docs/theory/attachments.rst): tissues whose iParentTissue chain reaches an enabled body tissue
    // with an embedded mesh. A resolved child is not a body: no DOF, no contact, no slot in the position buffer. It is
    // routed to its root body as a SOFASubtissue descriptor. An unresolved child (parent missing / disabled, cycle, root
    // without ECM, no surface) is simulated as a standalone tissue, with a warning (SubtissueLayout).

    // Payloads whose vertices are written by sofa_step (OzSolvedPayload.h), with the node warning
    bool isSolvedPayload(const GeoPayload& g, const SubtissueLayout& sub)
    {
        return ::isSolvedPayload(g, sub, oz_set_apply::warnNoTets);
    }

    // ---- Maya fields (tFieldAdaptor) ----
    // Maya fields of one solved body, grouped by mode: [0] isNormal = 0 (volume / plain), [1] isNormal = 1 (surface).
    struct FieldBody
    {
        const GeoPayload* gp = nullptr;
        int               body = 0;   // index of gp in the payloads (= OzSimScene.bodies)
        std::vector<std::unique_ptr<MFnField>> fields[2];
    };

    // Host side of the Maya fields of oz_sim_step (OzSimFrame.field_forces, docs/theory/ozsim.rst):
    // one entry per OzSimFrame.field_pairs entry, same order. OzSim queries the points and computes the world positions,
    // velocities and masses; the host evaluates the fields; OzSim projects, weights and converts the sum.
    struct FieldHost
    {
        struct Pair { const FieldBody* body; int mode; };
        std::vector<Pair> pairs;
        MPointArray  points;       // Maya arrays reused across the pairs and the substeps
        MVectorArray velocities;
        MDoubleArray masses;
        MVectorArray one;
        std::string* error = nullptr;   // Evaluation::fieldError
    };

    // oz_sim_field_fn: raw world sum (cm, not weighted) of the forces of the pair's fields, evaluated in the DG context of
    // time_frames. Never throws: an exception (or a bad argument) returns 1 with its text in *FieldHost.error.
    int fieldForcesTrampoline(void* user, int pair, double timeFrames, double fieldDt, int nPoints, const double* positionsCm,
                              const double* velocitiesCm, const double* masses, double* forcesOut)
    {
        FieldHost& h = *static_cast<FieldHost*>(user);
        try
        {
            if (pair < 0 || pair >= (int)h.pairs.size() || nPoints <= 0 || !positionsCm || !velocitiesCm || !masses
                || !forcesOut)
                throw std::runtime_error("fields: invalid field callback arguments (pair " + std::to_string(pair) + ")");
            const FieldHost::Pair& pr = h.pairs[(size_t)pair];
            const unsigned int n = (unsigned int)nPoints;
            h.points.setLength(n);
            h.velocities.setLength(n);
            h.masses.setLength(n);
            for (unsigned int k = 0; k < n; ++k)
            {
                h.points.set(MPoint(positionsCm[3 * k], positionsCm[3 * k + 1], positionsCm[3 * k + 2]), k);
                h.velocities.set(MVector(velocitiesCm[3 * k], velocitiesCm[3 * k + 1], velocitiesCm[3 * k + 2]), k);
                h.masses[k] = masses[k];
            }
            for (size_t i = 0; i < 3 * (size_t)n; ++i) forcesOut[i] = 0.0;

            // Evaluation in the DG context of the substep time (only the field evaluation is under the guard)
            const MTime tSub(timeFrames, MTime::uiUnit());
            const MDGContext subContext(tSub);   // named: MDGContextGuard guard(MDGContext(t)) would parse as a function declaration
            MDGContextGuard guard(subContext);
            for (const auto& f : pr.body->fields[pr.mode])
            {
                // getForceAtPoint ADDS to a non-empty output array (measured: forces summed over the
                // substeps of a frame): start from an empty one for every field and substep
                h.one.clear();
                f->getForceAtPoint(h.points, h.velocities, h.masses, h.one, fieldDt);
                if (h.one.length() != n) continue;
                for (unsigned int k = 0; k < n; ++k)
                {
                    const MVector& o = h.one[k];
                    forcesOut[3 * k]     += o.x;
                    forcesOut[3 * k + 1] += o.y;
                    forcesOut[3 * k + 2] += o.z;
                }
            }
            return 0;
        }
        catch (const std::exception& e) { if (h.error) *h.error = e.what(); }
        catch (...)                     { if (h.error) *h.error = "unknown exception"; }
        return 1;
    }

    // Resolve the tFieldAdaptor nodes of the solved bodies (by uuid, stable across a rename; no listHistory). The source of adaptor.field must be
    // a field (a field transform is accepted: its field shape is used); anything else is ignored.
    void gatherFieldBodies(const std::vector<const GeoPayload*>& payloads, const SubtissueLayout& sub, std::vector<FieldBody>& out)
    {
        for (size_t pi = 0; pi < payloads.size(); ++pi)
        {
            const GeoPayload* gp = payloads[pi];
            const bool child = sub.isChild(gp->name);   // resolved subtissue: a field body of its own (child share of the parent nodes)
            if (!oz_fields::has_fields(isSolvedPayload(*gp, sub), child, gp->tissue_enable, gp->field_adaptors.size())) continue;
            FieldBody fb;
            fb.gp   = gp;
            fb.body = (int)pi;
            for (const std::string& an : gp->field_adaptors)
            {
                MSelectionList sl;
                MObject adaptor;
                // the payload holds the uuid of the adaptor (a name for a payload written before: kept as a fallback)
                const MUuid uuid(MString(an.c_str()));
                const MStatus added = uuid.valid() ? sl.add(uuid) : sl.add(MString(an.c_str()));
                if (added != MS::kSuccess || sl.length() == 0 || sl.getDependNode(0, adaptor) != MS::kSuccess)
                {
                    MGlobal::displayWarning(MString("[fem] ") + gp->name.c_str() + ": field adaptor " + an.c_str() + " not found, its field is ignored");
                    continue;
                }
                MFnDependencyNode fnA(adaptor);
                if (fnA.typeId() != TFieldAdaptorNode::typeId) continue;
                const bool isNormal = fnA.findPlug(TFieldAdaptorNode::aIsNormal, false).asBool();
                MPlugArray srcs;
                fnA.findPlug(TFieldAdaptorNode::aField, false).connectedTo(srcs, true, false);
                if (srcs.length() == 0) continue;
                MObject fieldObj = srcs[0].node();
                if (!fieldObj.hasFn(MFn::kField) && fieldObj.hasFn(MFn::kTransform))
                {
                    MFnDagNode fnT(fieldObj);
                    for (unsigned int c = 0; c < fnT.childCount(); ++c)
                    {
                        MObject ch = fnT.child(c);
                        if (ch.hasFn(MFn::kField)) { fieldObj = ch; break; }
                    }
                }
                if (!fieldObj.hasFn(MFn::kField)) continue;
                fb.fields[oz_fields::mode_of(isNormal)].push_back(std::make_unique<MFnField>(fieldObj));
            }
            if (oz_fields::keep(fb.fields[0].size(), fb.fields[1].size())) out.push_back(std::move(fb));
        }
    }
}

namespace {
    // The tSolverLink acts at `frame` (enable on and contactWeight > 0), read on the node in the DG context of that frame
    // (the link reads no solver output: no cycle). A link off now publishes only for the frame just before it turns on.
    bool linkOnAt(const std::string& node, int frame)
    {
        MSelectionList sl;
        MObject obj;
        if (sl.add(MString(node.c_str())) != MS::kSuccess || sl.getDependNode(0, obj) != MS::kSuccess) return false;
        const MFnDependencyNode fn(obj);
        const MDGContext ctx(MTime((double)frame, MTime::uiUnit()));
        MDGContextGuard guard(ctx);
        return fn.findPlug("enable", true).asBool() && fn.findPlug("contactWeight", true).asDouble() > 0.0;
    }

    // C callbacks of oz_sim_links_publish (OzSimLinks.h): same evaluations as the node did itself
    int linkOnAtCallback(void*, const char* linkNode, int frame) { return linkOnAt(linkNode, frame) ? 1 : 0; }
    void warnNoTetsCallback(void*, const char* name) { oz_set_apply::warnNoTets(name); }

    // m_inSim set for the duration of an OzSim call that can reach the DG (oz_sim_step, oz_sim_links_publish), exception included
    struct InSimFlag
    {
        bool& f;
        explicit InSimFlag(bool& b) : f(b) { f = true; }
        ~InSimFlag() { f = false; }
    };

    // FEM_SOFA_PROFILE: read once at the first evaluation
    bool profileEnabled()
    {
        static const bool kProfile = std::getenv("FEM_SOFA_PROFILE") != nullptr;
        return kProfile;
    }

    // FEM_SOFA_PROFILE: wall time of the compute sections, written to the FEM log after a step
    struct Profile
    {
        const bool kProfile = profileEnabled();
        std::chrono::steady_clock::time_point tLap = std::chrono::steady_clock::now();
        std::string prof;

        void lap(const char* name)
        {
            if (!kProfile) return;
            const auto now = std::chrono::steady_clock::now();
            prof += std::string(name) + "=" + std::to_string(std::chrono::duration<double, std::milli>(now - tLap).count())
                    + " (" + std::to_string((int)processPrivateMB()) + " MB) ";
            tLap = now;
        }

        // FEM_SOFA_PROFILE: heap held by the OzSim handle (total + the groups above 1 MB), one FEM_LOG line at the solver's level
        void logMem(OzSimHandle sim, int debugLevel)
        {
            if (!kProfile || !sim) return;
            OzSimMemoryStats ms{};
            ms.struct_size = (int)sizeof(ms);
            if (oz_sim_loader::memory_stats(sim, &ms) != OZ_SIM_OK) return;
            const double mb = 1024.0 * 1024.0;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.1f", (double)ms.total_bytes / mb);
            std::string line = std::string("[sofaSolverShape] mem: total ") + buf + " MB";
            for (int i = 0; i < ms.n_entries; ++i)
                if (ms.entries[i].bytes > 1024 * 1024)
                {
                    std::snprintf(buf, sizeof(buf), "%.1f", (double)ms.entries[i].bytes / mb);
                    line += std::string(", ") + ms.entries[i].name + " " + buf + " MB (" + std::to_string(ms.entries[i].count) + ")";
                }
            FEM_LOG_AT(FEMLog::levelFor(debugLevel), line);
        }
    };
}

// One evaluation of the node: state shared by the steps (the locals and lambda captures of the old compute)
struct SofaSolverShapeNode::Evaluation
{
    SofaSolverShapeNode& n;
    MDataBlock&          data;
    Profile              profile;

    SolverParams        solverParams;
    SolverFrame         frameNow;
    OzSimFrameParams    framePar{};
    bool                logSteps = false;
    int                 debugLevel = 0;   // tSolverTransform.debugLevel (FEMLog::levelFor), from the solver params
    std::string         fieldError;   // text of the Maya field callback of the step (FieldHost.error), shown when the step fails on it
    int                 currentFrame = 0;
    int                 startFrame   = 0;

    MObject             outObj;
    MFnPluginData       fnOutData;
    SolverOutputData*   sod = nullptr;

    std::vector<const GeoPayload*> payloadPtrs;
    SubtissueLayout             sub;
    OzSimInfo           pre{};
    OzSimInfo           info{};   // pre until oz_sim_evaluate, then the info of its result (of the resume)
    OzSimLinkPrepareResult pr{};
    size_t              nOwnPayloads = 0;
    oz_set_apply::ResolvedSets resolvedSets;
    int                 cacheRev = 0;
    OzCacheHandle       cache = nullptr;
    bool                cacheStoreState = false;
    bool                cacheStoreDraw  = false;
    bool                subIsBuilt = false;   // `sub` is the built layout of the handle (past the build point)
    std::vector<const GeoPayload*> attPtrs;
    int                 attElementCount = 0;
    OzSimEvalInput      evalIn{};
    MString             hostLabel;   // lives until the resume (evalIn.host_label points into it)
    std::chrono::steady_clock::time_point tBuild0;
    OzSimEvalResult     r{};

    Evaluation(SofaSolverShapeNode& node, MDataBlock& d) : n(node), data(d) {}

    // FEM_LOG line of this solver: at its own level (tSolverTransform.debugLevel), inherit = the process-wide level now
    void log(const std::string& line) const { FEM_LOG_AT(FEMLog::levelFor(debugLevel), line); }

    // Read sofa_frame + world_scale from sofaSolverTransform, the solver matrix and the raw per-frame values
    void readFrameInputs()
    {
        {
            MDataHandle spH = data.inputValue(aInSolverParams);
            MObject spObj   = spH.data();
            if (!spObj.isNull() && spObj.apiType() == MFn::kPluginData)
            {
                MFnPluginData fnData(spObj);
                SolverParamData* spd = static_cast<SolverParamData*>(fnData.data());
                if (spd)
                {
                    solverParams = spd->params;
                    debugLevel   = spd->debugLevel;
                }
            }
        }

        // Solver frame of this evaluation: worldMatrix of the tSolverTransform (identity when unconnected)
        frameNow = SolverFrame::from(data.inputValue(aInSolverMatrix).asMatrix());
        // Raw per-frame values, read in the historical order; the laws are oz_frame::resolve (OzSimFrameRules.h)
        framePar.current_frame       = solverParams.current_frame;
        framePar.start_frame         = solverParams.start_frame;
        framePar.enable              = solverParams.enable ? 1 : 0;
        framePar.unit_attr           = solverParams.unit_attr;
        framePar.substeps            = data.inputValue(aSubsteps).asInt();
        framePar.solver_teleport     = data.inputValue(aSolverTeleport).asBool() ? 1 : 0;
        framePar.frames_per_second   = data.inputValue(aFramesPerSecond).asFloat();
        // collisionDetection: global collision override read every frame (pushed to the DLL before each step), NOT
        // part of the scene signature. The contact components are built from the bodies whatever its value.
        framePar.collision_detection = data.inputValue(aCollisionDetection).asBool() ? 1 : 0;
        framePar.integrator          = data.inputValue(aIntegrator).asShort();
        framePar.solver_kind         = data.inputValue(aSolverKind).asShort();
        framePar.max_newton_iterations   = data.inputValue(aMaxNewtonIterations).asInt();
        framePar.solver_tolerance_factor = data.inputValue(aSolverToleranceFactor).asFloat();   // live, not in the signature
        framePar.log_steps           = data.inputValue(aLogSteps).asBool() ? 1 : 0;
        // logSteps: oz_sim_step sets the step report of SOFASolver.dll itself (timers only) and prints the lines; the node only
        // prints its own build line
        logSteps = framePar.log_steps != 0;
        framePar.stiffness_damping       = data.inputValue(aStiffnessDamping).asFloat();
        framePar.mass_damping            = data.inputValue(aMassDamping).asFloat();
        framePar.collision_subdivision   = data.inputValue(aCollisionSubdivision).asBool() ? 1 : 0;
        framePar.collision_point_spacing = data.inputValue(aCollisionPointSpacing).asFloat();
        framePar.max_contact_length      = data.inputValue(aMaxContactLength).asFloat();
        {
            const float3& grav = data.inputValue(aGravity).asFloat3();
            framePar.gravity[0] = grav[0];
            framePar.gravity[1] = grav[1];
            framePar.gravity[2] = grav[2];
        }
        // Runup (not part of the scene signature: never rebuilds): raw weights of tSolverRunup, clamped by resolve
        framePar.inertial_damping_weight         = data.inputValue(aInertialDampingWeight).asDouble();
        framePar.runup_inertial_law              = data.inputValue(aRunupInertialLaw).asShort();
        framePar.rest_shape_envelope_weight      = data.inputValue(aRestShapeEnvelopeWeight).asDouble();
        framePar.solver_gravity_weight           = data.inputValue(aSolverGravityWeight).asDouble();
        framePar.rest_scale_envelope_weight      = data.inputValue(aRestScaleEnvelopeWeight).asDouble();
        framePar.pressure_envelope_weight        = data.inputValue(aPressureEnvelopeWeight).asDouble();
        framePar.surface_tension_envelope_weight = data.inputValue(aSurfaceTensionEnvelopeWeight).asDouble();
        framePar.fiber_excitation_weight         = data.inputValue(aFiberExcitationWeight).asDouble();
        framePar.integrator_history_weight       = data.inputValue(aIntegratorHistoryWeight).asDouble();
        framePar.inertial_damping_remap_min      = data.inputValue(aInertialDampingRemapMin).asDouble();
        framePar.inertial_damping_remap_max      = data.inputValue(aInertialDampingRemapMax).asDouble();
        framePar.glue_envelope_weight            = data.inputValue(aGlueEnvelopeWeight).asDouble();
        framePar.numerical_damping               = data.inputValue(aNumericalDamping).asDouble();   // live, not in the signature
        framePar.inertial_damp_substep           = data.inputValue(aInertialDampSubstep).asDouble();   // live: Hermite clamp of the bones
        framePar.numerical_damping_weight        = data.inputValue(aNumericalDampingWeight).asDouble();
        framePar.field_envelope_weight           = data.inputValue(aFieldEnvelopeWeight).asDouble();   // live, multiplies the field forces
        // The damping probes switch is not a frame parameter (0.19): it goes to OzSimOverlayInput.enable_damping_probes

        const OzSimFrameDerived frameDer = oz_frame::resolve(framePar, frameNow.scale);
        // Simulation unit: ws = 1 / (s * a) with s the uniform scale of the world matrix (parents included). Unconnected or
        // scale 1 / a 100 (old scenes), and scale 100 / a 1 (fem -solver) both give exactly 1.f / 100.f.
        solverParams.world_scale       = frameDer.world_scale;
        solverParams.substeps          = frameDer.substeps;   // 1 on the solverTeleport step
        solverParams.frames_per_second = frameDer.fps;
        solverParams.dt                = frameDer.dt;         // (1/fps) / max(1, substeps)
        solverParams.collision     = frameDer.collision != 0;   // build-time meaning: create the contact components
        solverParams.integrator    = frameDer.integrator;
        solverParams.solver_type   = frameDer.solver_type;
        solverParams.solver_kind   = frameDer.solver_kind;
        solverParams.linear_solver = frameDer.linear_solver;
        solverParams.max_newton_iterations   = framePar.max_newton_iterations;
        solverParams.solver_tolerance_factor = framePar.solver_tolerance_factor;
        solverParams.stiffness_damping       = framePar.stiffness_damping;
        solverParams.mass_damping            = framePar.mass_damping;
        solverParams.collision_subdivision   = framePar.collision_subdivision != 0;
        solverParams.collision_point_spacing = framePar.collision_point_spacing;
        solverParams.max_contact_length      = framePar.max_contact_length;
        for (int k = 0; k < 3; ++k) solverParams.gravity[k] = framePar.gravity[k];

        // Runup: one weight per kind of value (affect ? runupWeight : multiplier, 1 = no effect), see OzSimFrameRules.h. The
        // start capture, the build and the step values are all derived by OzSim from framePar (oz_frame::resolve).

        currentFrame = solverParams.current_frame;
        startFrame   = solverParams.start_frame;
    }

    // Prepare the output
    void makeSolvedOutput()
    {
        outObj = MFnPluginData().create(SolverOutputData::kTypeId);
        fnOutData.setObject(outObj);
        sod = static_cast<SolverOutputData*>(fnOutData.data());
        sod->output.world_scale = solverParams.world_scale;
        sod->output.valid       = false;
    }

    void emitInvalid()
    {
        // Send invalid SolverOutputData
        data.outputValue(aOutSolved).setMPxData(sod);
        data.setClean(aOutSolved);
        // Send invalid DrawOutputData
        MObject drawObj = MFnPluginData().create(DrawOutputData::kTypeId);
        MFnPluginData fnDraw(drawObj);
        DrawOutputData* dod = static_cast<DrawOutputData*>(fnDraw.data());
        dod->edit().valid = false;
        data.outputValue(aOutDraw).setMPxData(dod);
        data.setClean(aOutDraw);
    }

    // False when SOFA, OzSim.dll or the handle is not usable for this evaluation (the caller emits the invalid outputs)
    bool hostReady()
    {
        if (!sofasolver_loader::is_ready || !sofasolver_loader::is_ready())
            return false;
        // OzSim.dll (scene signatures and build) missing: same as SOFA not ready
        if (!n.ensureSim())
            return false;
        // Re-entered while this node is inside OzSim (oz_sim_step: a Maya field evaluated by the substep hook depends on this
        // solver; oz_sim_links_publish: a link_on_at DG evaluation reaches this solver): the outer evaluation owns the payloads,
        // the link colliders and the OzSim inputs, nothing here may rebuild them
        if (n.m_inSim)
            return false;
        return true;
    }

    // tSolverTransform.enable off (reference solver): no simulation and no payload pulled (nothing upstream evaluated), the embedded
    // meshes stay at rest. The scene state is kept: once re-enabled, the signature check below rebuilds if needed.
    // OZ_SIM_EVAL_DISABLED, nothing changed (only the parameters of the frame are read)
    MStatus evaluateDisabled()
    {
        OzSimFrame paramsOnly{};
        paramsOnly.struct_size = (int)sizeof(OzSimFrame);
        paramsOnly.params      = framePar;
        OzSimEvalResult rd{};
        rd.struct_size = (int)sizeof(OzSimEvalResult);
        oz_sim_loader::evaluate(n.m_sim, nullptr, &paramsOnly, nullptr, &rd);
        emitInvalid(); return MS::kSuccess;
    }

    // Topology: payloads are only collected to compute the signature.
    // Static data (geo, materials, tets) does not change between frames.
    // The array is read once here to detect topology changes.
    // Pointers into the datablock (valid for this compute): the per-frame path only needs the
    // signature; the deep copies (all positions, tets, surfaces: ~11 ms per frame on the arm) are
    // made only for the rest draw and the build.
    // False when there is no body (the caller emits the invalid outputs)
    bool collectBodies()
    {
        n.collectPayloads(data, payloadPtrs);
        profile.lap("collect");

        if (payloadPtrs.empty()) return false;
        // Reference-solver subtissues: resolved children of this evaluation (empty = historical path). After the build block the
        // resolution of the built scene (the handle's, adoptBuiltLayout) takes over, so a pending rebuild keeps stepping a consistent
        // layout.
        resolveSubtissues(payloadPtrs, sub);
        return true;
    }

    // 1. State of the OzSim handle before this evaluation (scene built, last frame): nothing changes it until oz_sim_evaluate.
    // Read by the links, oz_sim_evaluate, the tCache auto reset and the resume pre-check; `info` is what the rest draw
    // reports (pre until oz_sim_evaluate, then its result).
    bool readHandleState()
    {
        pre.struct_size = (int)sizeof(OzSimInfo);
        if (oz_sim_loader::get_info(n.m_sim, &pre) != OZ_SIM_OK)
        {
            MGlobal::displayError("[sofaSolverShape] oz_sim_get_info rejected the solver handle");
            emitInvalid(); return false;
        }
        info = pre;
        return true;
    }

    // 2. Solver links (tSolverLink): the bodies of the other solvers become colliders of this one, from the snapshot they
    // published at frame N-1. Up to the start frame this solver publishes its rest pose (the start frame counts as
    // simulated: it is the initial state of the simulation); the simulated frames publish after the step.
    // The link machine lives in OzSim.dll (oz_sim_links_*); the host collects the LinkPayloads, gives the identities, converts
    // the colliders the handle returns into payloads and answers the callbacks.
    void prepareLinks()
    {
        n.m_linkColliders.clear();
        std::vector<LinkPayload> links;
        n.collectLinks(data, links);
        std::vector<OzSimLinkIn> linkIn;   // views on `links`
        linkIn.reserve(links.size());
        for (const LinkPayload& lp : links)
        {
            OzSimLinkIn li{};
            li.struct_size        = (int)sizeof(OzSimLinkIn);
            li.name               = lp.name.c_str();
            li.uuid               = lp.uuid.c_str();
            li.uuid_a             = lp.uuidA.c_str();
            li.uuid_b             = lp.uuidB.c_str();
            li.enable             = lp.enable ? 1 : 0;
            li.contact_weight     = lp.contactWeight;
            li.activation_frame   = lp.activationFrame;
            li.ramp_frames        = lp.rampFrames;
            li.contact_runup      = lp.contactRunup;
            li.start_frame_a      = lp.startFrameA;
            li.start_frame_b      = lp.startFrameB;
            li.yield_a            = lp.yieldA;
            li.yield_b            = lp.yieldB;
            li.stiffness_scale    = lp.stiffnessScale;
            li.arm_depth          = lp.armDepth;
            li.extrapolate        = lp.extrapolate ? 1 : 0;
            li.collider_mode      = lp.colliderMode;
            li.relaxation         = lp.relaxation;
            li.sets_a             = lp.setsA.c_str();
            li.sets_b             = lp.setsB.c_str();
            linkIn.push_back(li);
        }
        // identity and name are read by the handle only with links
        const std::string linkSelf  = links.empty() ? std::string() : oz_link::nodeIdentity(n.thisMObject());
        const MString     linkLabel = links.empty() ? MString() : MFnDependencyNode(n.thisMObject()).name();
        pr.struct_size = (int)sizeof(OzSimLinkPrepareResult);
        {
            OzSimLinkPrepareInput pin{};
            pin.struct_size   = (int)sizeof(OzSimLinkPrepareInput);
            pin.links         = linkIn.empty() ? nullptr : linkIn.data();
            pin.n_links       = linkIn.size();
            pin.self_identity = linkSelf.c_str();
            pin.host_label    = linkLabel.asChar();
            pin.current_frame = currentFrame;
            pin.start_frame   = startFrame;
            pin.frame_dt      = 1.0 / std::max(1e-6, (double)solverParams.frames_per_second);
            // the return is not tested: n_links == 0 (also after a refusal) = no link for this evaluation
            oz_sim_loader::links_prepare(n.m_sim, &pin, &pr);
        }
        // the colliders of the kept links as payloads (stable addresses), in the order the handle gives (collect order)
        for (size_t i = 0; i < pr.n_colliders; ++i)
        {
            const OzSimLinkCollider& c = pr.colliders[i];
            GeoPayload g;
            oz_link_rules::ColliderIn ci;
            ci.name      = c.name;
            ci.link_node = c.link_node;
            ci.rest      = c.rest.data;  ci.n_rest = (size_t)c.rest.n;
            ci.tris      = c.tris.data;  ci.n_tris = (size_t)c.tris.n;
            ci.curr      = c.curr.data;  ci.n_curr = (size_t)c.curr.n;
            ci.active    = c.active;
            ci.stiffness = c.stiffness;
            ci.sliding   = c.sliding;
            oz_link_rules::collider_payload(ci, g);
            n.m_linkColliders.push_back(std::move(g));
        }
        nOwnPayloads = payloadPtrs.size();
        for (const GeoPayload& g : n.m_linkColliders) payloadPtrs.push_back(&g);
        profile.lap("links");
    }

    // Publication of this solver's linked bodies to the other solvers (oz_sim_links_publish): `bodies` are views of the payloads
    // whose surfaces are published (REST), or NULL = the handle's (CACHED / STEP, 0.22: the topology and the tissue outputs of the
    // frame are OzSim.dll's); m_inSim is set for the whole call (the callbacks run inside, a nested compute of this shape leaves at once)
    void publishLinks(int mode, const OzSimScene* bodies)
    {
        OzSimLinkPublishInput pub{};
        pub.struct_size       = (int)sizeof(OzSimLinkPublishInput);
        pub.mode              = mode;
        pub.current_frame     = currentFrame;
        pub.world_scale       = solverParams.world_scale;
        pub.bodies            = bodies;
        pub.use_built_layout  = 0;
        pub.tissues           = nullptr;
        pub.n_tissues         = 0;
        pub.link_on_at        = linkOnAtCallback;
        pub.warn_no_tets      = warnNoTetsCallback;
        InSimFlag inSim(n.m_inSim);
        oz_sim_loader::links_publish(n.m_sim, &pub);
    }

    // 3. Collision sets (tSet masters connected to iSets): the rule replaces the collisionSets attribute.
    // Resolved here (Maya half), compiled and announced by OzSim.dll (oz_sim_sets) at every compute (live: a rule changes the
    // collisions without a rebuild; not part of the scene signature). Without sets: the legacy values, untouched.
    void announceSets()
    {
        {
            oz_set_apply::SolverSets setApply;
            std::vector<const SetRecord*> setRecords;
            n.collectSetRecords(data, setRecords);
            std::vector<const GeoPayload*> setBodies;   // resolved tissues and fats, cloths, bones: payload order
            if (!setRecords.empty())
                oz_set_apply::selectSetBodies(payloadPtrs, sub, setBodies);
            oz_set_apply::resolveSolverSets(setBodies, payloadPtrs, setRecords, n.m_setResolveCache, setApply, resolvedSets);
            oz_sim_loader::sets(n.m_sim, &n.m_setsBuilder.fill(resolvedSets, setBodies));
        }
        profile.lap("sets");
    }

    // 4. The sets for the link rules ("@name" tokens of setsA / setsB) are copied by oz_sim_sets itself (0.19; after links_prepare)
    // Rest pose of the own bodies (the link colliders are left out), before the overrides and oz_sim_evaluate
    void publishRestPose()
    {
        const std::vector<const GeoPayload*> own(payloadPtrs.begin(), payloadPtrs.begin() + nOwnPayloads);
        OzSimEvalContext restCtx;
        restCtx.current_frame = currentFrame;
        restCtx.start_frame   = startFrame;
        restCtx.scene_built   = pre.scene_built ? 1 : 0;
        const OzSimScene& restScene = n.m_drawSceneBuilder.fill(own, own.size(), std::vector<const GeoPayload*>(), 0,
                                                                oz_sim_builder::BuildInputBuilder::buildSettings(solverParams), restCtx);
        publishLinks(OZ_SIM_LINK_PUBLISH_REST, &restScene);
    }

    // 5. Attribute overrides (tAttributeOverride cited by the overrideRule of the sets, OzDriverRules)
    // The drivers of iOverrides[] then the probes of iProbes[] (tDampingProbe, dampingRule; tSolverRunup.enableDampingProbes
    // off = weight 0) go to OzSim.dll (oz_sim_overlay), which builds the overlay from the sets just announced, shows the
    // diagnostics of the rules and reads the live floats wherever they are used. Never part of the scene signature.
    void announceOverlay()
    {
        std::vector<oz_driver::Driver> drivers;
        n.collectDrivers(data, aInOverrides, drivers);
        std::vector<oz_driver::Driver> probes;
        n.collectDrivers(data, aInProbes, probes);
        const bool enableDampingProbes = data.inputValue(aEnableDampingProbes).asBool();
        oz_sim_loader::overlay(n.m_sim, &n.m_overlayBuilder.fill(drivers, probes, enableDampingProbes));
    }

    // Simulation cache (tCache, docs/theory/oz_files.rst)
    // iCache > 0: the frames of the connected tCache are played back without solving and every simulated frame is
    // recorded. Reading iCache evaluates tCache.oCache first (it reloads its cacheFile on scene open).
    // A cache recorded on other bodies (layout = solved bodies and vertex counts) is ignored, never applied.
    void readCacheInput()
    {
        cacheRev = data.inputValue(aInCache).asInt();
        cache = cacheRev > 0 ? n.connectedCache() : nullptr;
        cacheStoreState = (cacheRev & 1) != 0;
        cacheStoreDraw  = (cacheRev & 2) != 0;
    }

    // The iAttachment elements are read once here, before the no-tissue exit (its rest draw reads them from the scene): the
    // signature, the build and the rest draw use the same list.
    void collectAttachments()
    {
        n.collectAttachments(data, attPtrs, attElementCount);
    }

    // Scene of this evaluation (pure: no OzSim state changes; oz_sim_evaluate takes it)
    const OzSimScene& fillScene()
    {
        OzSimEvalContext evalCtx;
        evalCtx.current_frame = currentFrame;
        evalCtx.start_frame   = startFrame;
        evalCtx.scene_built   = pre.scene_built ? 1 : 0;
        return n.m_sceneBuilder.fill(payloadPtrs, nOwnPayloads, attPtrs, attElementCount,
                                     oz_sim_builder::BuildInputBuilder::buildSettings(solverParams), evalCtx);
    }

    // 6. Vertices written by the step, counted by OzSim.dll on the scene of this evaluation (0.23, the node's former loop over its
    // payloads, same subtissues and order). Emits the "no tets" warning of the node through its callback (the DLL relies on it).
    int countSolvedVertices()
    {
        int total = 0;
        oz_sim_loader::solved_vertices(&n.m_sceneBuilder.scene(), warnNoTetsCallback, nullptr, &total);
        return total;
    }

    // Draw in rest pose (before build or out of sequence), computed by OzSim.dll (oz_sim_draw_rest) from the scene of this
    // evaluation (m_sceneBuilder: the scene given to oz_sim_evaluate, or filled alone on the no-tissue path) with the
    // current DG positions; the DLL keeps the edge topologies, mean edge lengths and rest fiber fields cached. Its log
    // lines are written here, right after the call. `subIsBuilt`: `sub` is the built layout (past the build point).
    MStatus emitRestDraw()
    {
        data.outputValue(aOutSolved).setMPxData(sod);
        data.setClean(aOutSolved);

        OzSimDrawRestInput restIn{};
        restIn.struct_size      = (int)sizeof(OzSimDrawRestInput);
        restIn.current_frame    = solverParams.current_frame;
        restIn.use_built_layout = subIsBuilt ? 1 : 0;
        restIn.scene_built      = info.scene_built ? 1 : 0;
        restIn.last_frame       = info.last_frame;
        restIn.profile          = profile.kProfile ? 1 : 0;
        OzSimDrawView view{};
        view.struct_size = (int)sizeof(OzSimDrawView);
        if (oz_sim_loader::draw_rest(n.m_sim, &n.m_sceneBuilder.scene(), &restIn) != OZ_SIM_OK
            || oz_sim_loader::get_draw(n.m_sim, &view) != OZ_SIM_OK)
        {
            MGlobal::displayError("[sofaSolverShape] oz_sim_draw_rest rejected the rest draw");
            emitInvalid(); return MS::kFailure;
        }
        std::vector<std::string> drawLines;
        drawLines.reserve(view.n_log_lines);
        for (size_t i = 0; i < view.n_log_lines; ++i)
            drawLines.emplace_back(view.log_lines[i], view.log_line_lengths[i]);
        for (const std::string& line : drawLines) log(line);

        MObject drawObj = MFnPluginData().create(DrawOutputData::kTypeId);
        MFnPluginData fnDraw(drawObj);
        DrawOutputData* dod = static_cast<DrawOutputData*>(fnDraw.data());
        toDrawOutput(view, dod->edit());
        oz_sim_loader::draw_free(n.m_sim);   // the view is copied: free the handle's copy of the draw

        data.outputValue(aOutDraw).setMPxData(dod);
        data.setClean(aOutDraw);
        profile.lap("restDraw");
        if (profile.kProfile) log("[sofaSolverShape] compute ms (rest): " + profile.prof);
        profile.logMem(n.m_sim, debugLevel);
        return MS::kSuccess;
    }

    // The draw of an oz_sim_draw_step / draw_cached / draw_reemit call just made: its log lines written through FEM_LOG right
    // after the call (and kept in `lines`), the profile fragment copied out (the view dies with the next oz_sim_* call), the
    // view converted into `out`. False when the view cannot be read.
    bool takeDraw(DrawOutput& out, std::vector<std::string>& lines, std::string* profileOut)
    {
        OzSimDrawView view{};
        view.struct_size = (int)sizeof(OzSimDrawView);
        if (oz_sim_loader::get_draw(n.m_sim, &view) != OZ_SIM_OK) return false;
        lines.clear();
        lines.reserve(view.n_log_lines);
        for (size_t i = 0; i < view.n_log_lines; ++i)
            lines.emplace_back(view.log_lines[i], view.log_line_lengths[i]);
        for (const std::string& line : lines) log(line);
        if (profileOut && view.profile.ptr) profileOut->assign(view.profile.ptr, view.profile.len);
        toDrawOutput(view, out);
        // the view is copied: free the handle's copy of the draw (oz_sim_cache_record reads lastDraw, not this one)
        oz_sim_loader::draw_free(n.m_sim);
        return true;
    }

    // An invalid draw on oDraw (a refused oz_sim_draw_* call; the solved output is already set)
    MStatus emitInvalidDraw(const char* what)
    {
        MGlobal::displayError(MString("[sofaSolverShape] ") + what + " rejected the draw");
        MObject drawObj = MFnPluginData().create(DrawOutputData::kTypeId);
        DrawOutputData* dod = static_cast<DrawOutputData*>(MFnPluginData(drawObj).data());
        dod->edit().valid = false;
        data.outputValue(aOutDraw).setMPxData(dod);
        data.setClean(aOutDraw);
        return MS::kFailure;
    }

    // The tissue outputs of `mode` (OZ_SIM_OUTPUTS_*), made by OzSim.dll from what it kept of the built scene / the cached frame and
    // copied into sod->output: name, identity and positions every frame (output.tissues), the topology part only when the handle
    // gives another topology revision (0.23), shared read-only by the SolverOutputData of the frames (output.topology). False when
    // the handle refused them (its message is shown).
    bool takeTissueOutputs(int mode)
    {
        OzSimTissueOutputsInput in{};
        in.struct_size   = (int)sizeof(OzSimTissueOutputsInput);
        in.mode          = mode;
        in.current_frame = currentFrame;
        in.world_scale   = solverParams.world_scale;
        OzSimTissueOutputs out{};
        out.struct_size = (int)sizeof(OzSimTissueOutputs);
        if (oz_sim_loader::tissue_outputs(n.m_sim, &n.m_sceneBuilder.scene(), &in, &out) != OZ_SIM_OK)
        {
            MGlobal::displayError("[sofaSolverShape] oz_sim_tissue_outputs rejected the tissue outputs");
            return false;
        }
        OzSimOutputsInfo oi{};
        oi.struct_size = (int)sizeof(OzSimOutputsInfo);
        const bool haveRev = oz_sim_loader::outputs_info(n.m_sim, &oi) == OZ_SIM_OK && oi.topology_revision != 0;
        if (!haveRev || !n.m_outTopology || oi.topology_revision != n.m_outTopologyRev)
        {
            auto topo = std::make_shared<std::vector<TissueOutput>>();
            oz_sim_builder::tissueTopologyOf(out, *topo);
            n.m_outTopology    = std::move(topo);
            n.m_outTopologyRev = haveRev ? oi.topology_revision : 0;
        }
        oz_sim_builder::tissueFrameOf(out, sod->output.tissues);
        sod->output.topology = n.m_outTopology;
        if (mode == OZ_SIM_OUTPUTS_REEMIT)
        {
            // no draw follows that would free the DLL's copy: release it now that the node holds its own
            in.mode = OZ_SIM_OUTPUTS_RELEASE;
            oz_sim_loader::tissue_outputs(n.m_sim, &n.m_sceneBuilder.scene(), &in, &out);
        }
        return true;
    }

    // Invalid outputs after a refused oz_sim_tissue_outputs (never reached by the host sequence)
    MStatus emitInvalidOutputs()
    {
        sod->output.valid = false;
        sod->output.tissues.clear();
        sod->output.topology.reset();
        emitInvalid();
        return MS::kFailure;
    }

    // 7. Full signature (OzSim.dll, inside oz_sim_evaluate): payloads + attachments + rebuild-only solver parameters.
    // collisionSubdivision, collisionPointSpacing, solver (solverKind): a change forces a rebuild
    // (maxContactLength and integrator are live since the keyable audit).
    // (collisionDetection is live: pushed every frame, see sofa_set_solver_collision.)
    // The iAttachment elements were read above (attPtrs): the build below uses the same list.
    // False with `status` when the scene is rejected.
    bool evaluate(MStatus& status)
    {
        // Deferred build: a scene exists only once the simulation has started, so "built" means playing. OzSim compares the
        // signatures (the stored ones change only on OZ_SIM_SCENE_REBUILD) and oz_sim_evaluate performs the actions of the
        // change (pending-restart info, "go back to start frame" warning, release, bone history).

        // tCache (OzSim.dll, docs/theory/oz_files.rst): the handle, its revision and the name of this solver
        // go to oz_sim_evaluate, which runs the auto reset, the layout check, the cache facts, the resume state and the
        // upstream check itself (messages included)
        evalIn.struct_size   = (int)sizeof(OzSimEvalInput);
        evalIn.cache         = cache;
        evalIn.cache_token   = cacheRev;
        // Only read with a cache (upstream warning): the name is built only then; lives until the end of the evaluation
        hostLabel = cache ? MFnDependencyNode(n.thisMObject()).name() : MString();
        evalIn.host_label    = cache ? hostLabel.asChar() : nullptr;
        evalIn.draw_disabled = 0;   // the node draws: the OK build makes the draw lookups of the built scene

        // Frame of this evaluation (OzSimFrame stage 1, FrameBuilder::finishLive)
        // No live array: OzSim computes the live values of every body and attachment from the scene, the sets and the overlay it
        // holds (oz_sim_sets / oz_sim_overlay above).
        n.m_frameBuilder.clear();
        const OzSimFrame& simFrame = n.m_frameBuilder.finishLive(framePar, oz_sim_builder::frameMatricesOf(frameNow));

        // Evaluation state machine (OzSim.dll): scene change, start frame, cached frame gate, resume, deferred build,
        // sequence, same frame. What to do comes back in r.kind; the messages of the host stay here.
        // Start frame: rest draw only, never a build. Back at the start frame after playing, the simulation restarts: its
        // scene is freed (unless the tCache holds start + 1: the live scene then continues after the last simulated frame) and
        // the values the build needs are captured from this frame. Past the start frame, the scene is built on the first step
        // (start frame -> start frame + 1, or a resume) from the captured values and the live values of this evaluation; OzSim
        // prints the subtissue / fiber warnings and the create / build errors itself (log sink, same text and order).
        tBuild0 = std::chrono::steady_clock::now();
        r.struct_size = (int)sizeof(OzSimEvalResult);
        oz_sim_loader::evaluate(n.m_sim, &n.m_sceneBuilder.scene(), &simFrame, &evalIn, &r);
        if (r.reason == OZ_SIM_EVAL_REASON_SCENE)
        {
            MGlobal::displayError("[sofaSolverShape] oz_sim_evaluate rejected the scene");
            emitInvalid(); status = MS::kFailure; return false;
        }
        // (a release in the evaluate frees the handle's copy of the built scene: the node keeps none since 0.22)
        info = r.info;
        return true;
    }

    // 8. Built in this evaluation (first step): the node's lookups of the built scene
    void reportBuild()
    {
        const OzSimBuildResult& res = r.build;
        const int nTissues   = res.n_tissues;
        const int nColliders = res.n_colliders;
        const int nCloths    = res.n_cloths;

        // (the surface embedding for the link publication from the cache is captured by oz_sim_evaluate)
        MGlobal::displayInfo(MString("[sofaSolverShape] SOFA scene built OK — tissues=")
                             + nTissues + " colliders=" + nColliders
                             + (nCloths > 0 ? MString(" cloths=") + nCloths : MString())
                             + " ws=" + (double)r.start_world_scale + (r.start_world_scale == 0.01f ? " (0.01f exact)" : "")
                             + " frameIdentity=" + (r.start_frame_identity ? 1 : 0));

        // chain of solvers: a solver this one reads that is disabled or starts later leaves those bones at rest
        {
            const MString chainMsg = oz_solver_deps::chainWarnings(n.thisMObject());
            if (chainMsg.length() > 0)
                MGlobal::displayWarning(MString("[sofaSolverShape] ") + MFnDependencyNode(n.thisMObject()).name() + ": " + chainMsg);
        }

        // the slim copies of the built bodies, their vertex count (0.22) and the built subtissue layout (0.23, adoptBuiltLayout) are
        // kept by OzSim.dll
        // step history (start bone poses, start inertial damping / runup / rest shape mul): set by the OK build of OzSim
        const double buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tBuild0).count();
        log("[sofaSolverShape] deferred build on the first step (frame " + std::to_string(currentFrame) + "): "
            + std::to_string(buildMs) + " ms");
        if (logSteps)
        {
            char line[160];
            std::snprintf(line, sizeof line, "[Oz] solver built for frame %d in %.2f s", currentFrame, buildMs * 1e-3);
            MGlobal::displayInfo(line);
        }
        profile.lap("build");
        // built on the first step: step this frame now
    }

    // 9. Built in this evaluation with a resume to do: the restore runs after the post-build messages above (a refused
    // sofa_set_state logs its SOFASolver error after "[Oz] solver built"); its result replaces the evaluate's
    void resumeIfPending()
    {
        OzSimEvalResult rr{};
        rr.struct_size = (int)sizeof(OzSimEvalResult);
        oz_sim_loader::evaluate_resume(n.m_sim, &evalIn, &rr);
        r    = rr;
        info = r.info;
    }

    // Past the build point the scene is built: positions / outputs follow its subtissue layout, not a pending rebuild. The layout is
    // the one the handle resolved at the OK build (oz_sim_outputs_info, 0.23; the Maya fields of the step select their bodies with
    // it). Its warnings are not carried: they were shown by the build.
    void adoptBuiltLayout()
    {
        if (r.uses_built_layout)
        {
            OzSimOutputsInfo oi{};
            oi.struct_size = (int)sizeof(OzSimOutputsInfo);
            sub = SubtissueLayout();
            if (oz_sim_loader::outputs_info(n.m_sim, &oi) == OZ_SIM_OK)
                for (size_t i = 0; i < oi.n_built_children; ++i)
                {
                    const std::string child = oi.built_children[i];
                    sub.bodyOf[child]   = oi.built_child_bodies[i];
                    sub.parentOf[child] = oi.built_child_parents[i];
                    sub.order.push_back(child);
                }
            subIsBuilt = true;
        }
        if (r.resumed_now)
            log("[sofaSolverShape] resumed from the cached state of frame " + std::to_string(currentFrame - 1));
    }

    // 10. REST: rest draw, with the host warnings of the evaluation
    MStatus emitRestFrame()
    {
        // resume refused: same text as the node's own restore
        if (r.reason == OZ_SIM_EVAL_REASON_RESUME_FAILED)
        {
            const char* err = (r.resume_status == OZ_SIM_ERR_STATE && r.resume_error) ? r.resume_error
                            : r.resume_status == OZ_SIM_ERR_BUSY ? "the solver is stepping" : "corrupted solver state";
            MGlobal::displayWarning(MString("[sofaSolverShape] cannot resume from cached frame ") + (currentFrame - 1) + ": "
                                    + err);
        }
        // Sequential frame check: not built and not the first step (armed), or built and current not in {last, last + 1}
        if (r.warn_non_sequential)
            MGlobal::displayWarning(MString("[sofaSolverShape] Non-sequential frame — current=") + currentFrame
                                    + " last=" + r.non_sequential_last + r.non_sequential_hint);
        return emitRestDraw();
    }

    // 10. CACHED: cached frame, played back without touching the SOFA scene (the handle's last frame stays the live frame)
    MStatus emitCachedFrame()
    {
        // the frame, its upstream check (stale mark + warning) and useBuilt were made by OzSim.dll, which also makes the tissue
        // outputs of the frame (0.22: topology = the built bodies when they hold the cache layout, else its copies of the bodies of
        // the evaluation, kept until the structure changes; positions in world meters, identity frame)
        sod->output.valid = true;
        sod->output.tissues.clear();
        if (!takeTissueOutputs(OZ_SIM_OUTPUTS_CACHED)) return emitInvalidOutputs();
        // the CACHED publication: the handle's topology and outputs of the cached frame (bodies NULL)
        if (pr.n_links) publishLinks(OZ_SIM_LINK_PUBLISH_CACHED, nullptr);
        data.outputValue(aOutSolved).setMPxData(sod);
        data.setClean(aOutSolved);

        // Draw of the cached frame (OzSim.dll): tets / bones / fat / cuts of the topology on the cached positions, then the
        // attachments, contacts and fibers recorded with the frame (tCache.storeDraw), masked with the current bodies
        OzSimDrawCachedInput cachedIn{};
        cachedIn.struct_size      = (int)sizeof(OzSimDrawCachedInput);
        cachedIn.current_frame    = currentFrame;
        cachedIn.world_scale      = solverParams.world_scale;
        cachedIn.topology         = nullptr;   // 0.22: the handle's topology, layout and tissue outputs of the cached frame
        cachedIn.use_built_layout = 0;
        cachedIn.tissues          = nullptr;
        cachedIn.n_tissues        = 0;
        cachedIn.cached_blob      = r.n_cached_draw == 0 ? nullptr : r.cached_draw;
        cachedIn.n_cached_blob    = r.n_cached_draw;
        MObject drawObj = MFnPluginData().create(DrawOutputData::kTypeId);
        DrawOutputData* dod = static_cast<DrawOutputData*>(MFnPluginData(drawObj).data());
        std::vector<std::string> drawLines;
        if (oz_sim_loader::draw_cached(n.m_sim, &n.m_sceneBuilder.scene(), &cachedIn) != OZ_SIM_OK
            || !takeDraw(dod->edit(), drawLines, nullptr))
            return emitInvalidDraw("oz_sim_draw_cached");
        data.outputValue(aOutDraw).setMPxData(dod);
        data.setClean(aOutDraw);
        return MS::kSuccess;
    }

    // 10. REEMIT: same frame, already stepped: DG re-evaluation (e.g. animated tBone transform, viewport refresh after build)
    // Do not step again, re-emit the last valid result when the node still has it, else rest draw.
    // (oDraw is read first, then oSolved is written, then oDraw: the order is kept)
    MStatus emitReemit()
    {
        // the last step draw of the handle, masked with the current bodies; OZ_SIM_NO_DRAW: never stepped since the last
        // release (dead in practice): rest draw with the built layout
        const int reemit = oz_sim_loader::draw_reemit(n.m_sim, &n.m_sceneBuilder.scene());
        if (reemit == OZ_SIM_OK)
        {
            // Already stepped at least once: re-emit the last simulated result
            // (tissue outputs of the last step and draw from the last step draw, both kept by the handle).
            MObject drawObj = MFnPluginData().create(DrawOutputData::kTypeId);
            MFnPluginData fnDraw(drawObj);
            DrawOutputData* dod = static_cast<DrawOutputData*>(fnDraw.data());
            std::vector<std::string> drawLines;
            const bool drawOk = takeDraw(dod->edit(), drawLines, nullptr);

            sod->output.valid = true;
            sod->output.tissues.clear();
            // positions of the last step: emitted by OzSim.dll with the solver frame of that step (consistent with its draw)
            if (!takeTissueOutputs(OZ_SIM_OUTPUTS_REEMIT)) return emitInvalidOutputs();
            data.outputValue(aOutSolved).setMPxData(sod);
            data.setClean(aOutSolved);
            if (!drawOk) return emitInvalidDraw("oz_sim_get_draw");
            data.outputValue(aOutDraw).setMPxData(dod);
            data.setClean(aOutDraw);
            return MS::kSuccess;
        }
        if (reemit != OZ_SIM_NO_DRAW)
        {
            data.outputValue(aOutSolved).setMPxData(sod);
            data.setClean(aOutSolved);
            return emitInvalidDraw("oz_sim_draw_reemit");
        }
        return emitRestDraw();
    }

    // Invalid outputs: refused call, start frame capture refused, empty or failed build (failure: kFailure), disabled
    MStatus emitInvalidResult()
    {
        emitInvalid();
        return (r.kind == OZ_SIM_EVAL_INVALID && r.failure) ? MS::kFailure : MS::kSuccess;
    }

    // 10. STEP: step of one frame (OzSim.dll, docs/theory/ozsim.rst)
    // The node gives only its Maya fields (field callback); OzSim holds the live values (sets, overlay) and composes the
    // link entries itself, pushes them to the SOFA scene and steps it `substeps` times (dt = (1/fps)/substeps), the bones
    // interpolated per substep from the previous frame (history kept in the OzSim handle).
    // False with `status` when the step fails (the invalid outputs are emitted).
    bool stepFrame(MStatus& status)
    {
        OzSimStepResult res{};
        res.struct_size = (int)sizeof(OzSimStepResult);
        int stepStatus = OZ_SIM_STEP_OK;
        try
        {
            // Maya fields (tFieldAdaptor): resolved once per frame, never part of the scene
            // signature. No body with a field = no field pair, no callback (historical, bit-identical path). OzSim calls
            // fieldForcesTrampoline once per (pair, substep) with the points of the pair (world cm).
            std::vector<FieldBody> fieldBodies;
            gatherFieldBodies(payloadPtrs, sub, fieldBodies);
            FieldHost fieldHost;
            std::vector<OzSimFieldPair> fieldPairs;   // one per (body, mode) with at least one field (oz_fields::pairs)
            {
                std::vector<oz_fields::BodyFields> bodyFields;
                for (const FieldBody& fb : fieldBodies)
                {
                    oz_fields::BodyFields b;
                    b.body = fb.body;
                    b.count[0] = fb.fields[0].size();
                    b.count[1] = fb.fields[1].size();
                    bodyFields.push_back(b);
                }
                for (const oz_fields::Pair& pr : oz_fields::pairs(bodyFields))
                {
                    fieldHost.pairs.push_back(FieldHost::Pair{&fieldBodies[pr.index], pr.mode});
                    OzSimFieldPair fp;
                    fp.body = pr.body;
                    fp.mode = pr.mode;
                    fieldPairs.push_back(fp);
                }
            }
            fieldError.clear();
            fieldHost.error = &fieldError;

            // Solver links: the link cut warnings, the arming, `activated` and link_prev are composed by oz_sim_step itself
            // from the links the handle kept in oz_sim_links_prepare (the frame carries no link entry)
            const OzSimFrame& frame = n.m_frameBuilder.finishStep(fieldPairs, fieldForcesTrampoline, &fieldHost);
            InSimFlag inSim(n.m_inSim);   // m_inSim set for the duration of the call, exception included
            // positions NULL: the step writes into the handle's own buffer (0.22, zero-filled by the call)
            stepStatus = oz_sim_loader::step(n.m_sim, &n.m_sceneBuilder.scene(), &frame, nullptr, 0, &res);
        }
        catch (const std::exception& e)
        {
            MGlobal::displayError(MString("[sofaSolverShape] step failed: ") + e.what());
            emitInvalid(); status = MS::kFailure; return false;
        }
        if (stepStatus == OZ_SIM_STEP_SOFA_FAILED || stepStatus == OZ_SIM_STEP_EXCEPTION)
        {
            // the SOFA state is undefined after a failed sofa_step: OzSim marks the scene not built (never stepped again,
            // rebuilt by the next first step)
            // a failed field callback: its own text, as when the field step ran in the node
            const char* why = stepStatus == OZ_SIM_STEP_EXCEPTION && !fieldError.empty() ? fieldError.c_str()
                            : (res.error ? res.error : "");
            MGlobal::displayError(MString("[sofaSolverShape] step failed: ") + why);
            emitInvalid(); status = MS::kFailure; return false;
        }
        if (stepStatus != OZ_SIM_STEP_OK) { emitInvalid(); status = MS::kFailure; return false; }
        profile.lap("step");
        return true;
    }

    // oSolved of the step (tissue outputs made by OzSim.dll from the frame just stepped), then the STEP publication of the links.
    // False when the outputs were refused (the invalid outputs are emitted).
    bool emitStepOutputs(MStatus& status)
    {
        sod->output.valid = true;
        sod->output.tissues.clear();
        if (!takeTissueOutputs(OZ_SIM_OUTPUTS_STEP)) { status = emitInvalidOutputs(); return false; }
        // the STEP publication: the handle's built bodies (bodies NULL)
        if (pr.n_links) publishLinks(OZ_SIM_LINK_PUBLISH_STEP, nullptr);
        profile.lap("publish");

        data.outputValue(aOutSolved).setMPxData(sod);
        data.setClean(aOutSolved);
        profile.lap("output");
        return true;
    }

    // DrawOutputData (for tSolverDraw), computed by OzSim.dll (oz_sim_draw_step) from the step it just made
    MStatus emitStepDraw()
    {
        {
            OzSimDrawStepInput stepIn{};
            stepIn.struct_size     = (int)sizeof(OzSimDrawStepInput);
            stepIn.current_frame   = solverParams.current_frame;
            stepIn.world_scale     = solverParams.world_scale;
            stepIn.built           = nullptr;   // 0.22: the handle's built bodies and tissue outputs of the step
            stepIn.tissues         = nullptr;
            stepIn.n_tissues       = 0;
            // the DLL records the draw itself (oz_sim_cache_record): no cache blob
            stepIn.want_cache_blob = 0;
            stepIn.profile         = profile.kProfile ? 1 : 0;

            MObject drawObj = MFnPluginData().create(DrawOutputData::kTypeId);
            MFnPluginData fnDraw(drawObj);
            DrawOutputData* dod = static_cast<DrawOutputData*>(fnDraw.data());
            std::vector<std::string> drawLines;
            std::string drawProfile;
            if (oz_sim_loader::draw_step(n.m_sim, &n.m_sceneBuilder.scene(), &stepIn) != OZ_SIM_OK
                || !takeDraw(dod->edit(), drawLines, &drawProfile))
                return emitInvalidDraw("oz_sim_draw_step");
            if (profile.kProfile) profile.prof += drawProfile;

            // tCache: the simulated frame is recorded by OzSim.dll (positions in world meters, its solver state, its step draw
            // and the bone signature), not after an edit that cleared the cache (its stale flag) nor on an ignored cache
            if (cache)
            {
                // positions NULL: the handle's step buffer (0.22)
                OzSimCacheRecordInput recIn{(int)sizeof(OzSimCacheRecordInput), cache, cacheStoreState ? 1 : 0,
                                            cacheStoreDraw ? 1 : 0, nullptr, 0, solverParams.world_scale};
                OzSimCacheRecordResult recOut{};
                recOut.struct_size = (int)sizeof(OzSimCacheRecordResult);
                oz_sim_loader::cache_record(n.m_sim, &n.m_sceneBuilder.scene(), &recIn, &recOut);
                if (recOut.cache_on) profile.lap("cache");
            }
            data.outputValue(aOutDraw).setMPxData(dod);
            data.setClean(aOutDraw);
        }
        profile.lap("draw");
        if (profile.kProfile) log("[sofaSolverShape] compute ms: " + profile.prof);
        profile.logMem(n.m_sim, debugLevel);

        return MS::kSuccess;
    }

    // The host sequence of IOzSim.h (see the map at the top of the file)
    MStatus run()
    {
        readFrameInputs();
        makeSolvedOutput();
        if (!hostReady())            { emitInvalid(); return MS::kSuccess; }
        if (!solverParams.enable)    return evaluateDisabled();               // "solver disabled"
        if (!collectBodies())        { emitInvalid(); return MS::kSuccess; }  // iGeo, subtissues
        if (!readHandleState())      return MS::kFailure;                     // 1. oz_sim_get_info (emitInvalid inside)
        prepareLinks();                                                       // 2. oz_sim_links_prepare
        announceSets();                                                       // 3. oz_sim_sets
        if (currentFrame <= startFrame && pr.n_links) publishRestPose();      // 4. links REST
        announceOverlay();                                                    // 5. oz_sim_overlay
        readCacheInput();
        collectAttachments();
        // 6. No deformable tissue: no SOFA scene can be built, but the bones (colliders) must stay visible: the draw is
        // independent of the simulation. The scene (pure, filled once) is counted, then drawn at rest: oz_sim_evaluate is not
        // called here.
        fillScene();
        if (countSolvedVertices() == 0) return emitRestDraw();
        MStatus status = MS::kSuccess;
        if (!evaluate(status))       return status;                           // 7. oz_sim_evaluate
        if (r.built_now)             reportBuild();                           // 8. host messages of the build
        if (r.kind == OZ_SIM_EVAL_RESUME_PENDING) resumeIfPending();          // 9. oz_sim_evaluate_resume
        adoptBuiltLayout();
        // 10. outputs by result kind
        if (r.kind == OZ_SIM_EVAL_REST)   return emitRestFrame();
        if (r.kind == OZ_SIM_EVAL_CACHED) return emitCachedFrame();
        if (r.kind == OZ_SIM_EVAL_REEMIT) return emitReemit();
        if (r.kind != OZ_SIM_EVAL_STEP)   return emitInvalidResult();
        profile.lap("signature");
        if (!stepFrame(status))      return status;
        if (!emitStepOutputs(status)) return status;
        return emitStepDraw();
    }
};

MStatus SofaSolverShapeNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutSolved && plug != aOutDraw)
        return MS::kUnknownParameter;

    Evaluation ev(*this, data);
    return ev.run();
}
