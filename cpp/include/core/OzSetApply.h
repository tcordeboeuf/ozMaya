#pragma once
// Maya side of the collision sets (docs/theory/overrides_and_probes.rst): SetData records of the solver +
// body payloads -> oz_sets::compile -> the collision values each body hands to the DLL. One source of truth, used by
// sofaSolverShape (build and live push) and by femExport (export frame and per-frame sampling of the live block).
// The Maya-free half (graph resolution OzSetGraph.h, compile step, effective values, override overlay, messages) is in
// cpp/common; this header collects the set graph from the SetData plugs and reads the DriverData plugs.
#include "OzSetApplyRules.h"
#include "SetData.h"
#include "DriverData.h"
#include "GeoPayload.h"
#include "OzSubtissueLayout.h"

#include <maya/MObject.h>
#include <maya/MObjectHandle.h>

#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace oz_set_apply {

// "No tets" warning of the solver shape (once per name for the session), shared by the node and its evaluation
void warnNoTets(const std::string& who);

// Bodies handed to compileSolverSets, in payload order: the enabled bones and the solved tissues / cloths (a disabled body,
// a resolved subtissue and the attachments are left out). The one filter shared by sofaSolverShape.compute, femSetQuery and
// the checks of fem -setFromCollisionSets. The second form resolves the subtissues itself.
void selectSetBodies(const std::vector<const GeoPayload*>& payloads, const SubtissueLayout& sub,
                     std::vector<const GeoPayload*>& out);
void selectSetBodies(const std::vector<const GeoPayload*>& payloads, std::vector<const GeoPayload*>& out);

// Transform path -> handle, kept by the node between computes (a rename keeps the handle valid; a deleted node is
// resolved again by path).
struct ResolveCache { std::unordered_map<std::string, MObjectHandle> byPath; };

// The compiled sets plus the Maya records they were read from
struct SolverSets : SolverSetsCore
{
    std::deque<SetRecord> extraRecords;        // reached but not connected sets, read from their oSet plug
    std::vector<const SetRecord*> setRecs;     // the record of every set, same order as setIn / setNames (femSetQuery)
};

// bodies : the payloads handed to the compiler, in payload order (resolved tissues and fats, cloths, bones).
// all    : every payload of the solver, to tell a subtissue / a disabled body from a foreign member (diagnostics only).
// sets   : the records read from iSets[]; the sets reached through children but not connected are read here.
// Nothing is compiled (active = false, no message) when there is no set or no body: scenes without sets keep the legacy path.
void compileSolverSets(const std::vector<const GeoPayload*>& bodies, const std::vector<const GeoPayload*>& all,
                       const std::vector<const SetRecord*>& sets, ResolveCache& cache, SolverSets& out);

// The Maya half of compileSolverSets: collects the SetGraph (live handles -> text keys + live names, the reached sets read from
// their oSet plug) and resolves it with resolveSetGraph (OzSetGraph.h, no Maya), which fills `r` (what compileResolved takes)
// with the bodies, sets, driver rules and resolution diagnostics; `out` receives only the Maya records (extraRecords, setRecs).
// Nothing is resolved (r.compile = false, no message) when there is no set or no body.
void resolveSolverSets(const std::vector<const GeoPayload*>& bodies, const std::vector<const GeoPayload*>& all,
                       const std::vector<const SetRecord*>& sets, ResolveCache& cache, SolverSets& out, ResolvedSets& r);

// Live record of a DriverData (the name is read from the node: a rename does not dirty the data)
oz_driver::Driver driverOf(const DriverData& d);

// Everything compileSolverSets needs, read from the plugs of a sofaSolverShape outside any compute (femSetQuery,
// fem -setFromCollisionSets). The bodies are filtered by selectSetBodies, the filter of sofaSolverShape.compute: one source
// of truth. Not copyable once filled (bodies / recordPtrs point into payloads / records).
struct SolverSnapshot
{
    std::vector<GeoPayload> payloads;          // iGeo, in plug order (copies)
    std::vector<SetRecord>  records;           // iSets, in plug order (copies)
    std::vector<const GeoPayload*> ptrs, bodies;
    std::vector<const SetRecord*>  recordPtrs;
    ResolveCache cache;
    SolverSets   sets;
    std::vector<oz_driver::Driver> drivers;    // iOverrides in plug order, then iProbes (kind probe, weight 0 when the switch is off)
    bool probesEnabled = true;                 // tSolverRunup.enableDampingProbes
    oz_driver::Overlay overlay;                // built from sets + drivers
    SolverSnapshot() = default;
    SolverSnapshot(const SolverSnapshot&) = delete;
    SolverSnapshot& operator=(const SolverSnapshot&) = delete;
};
// Reads iGeo and iSets by plug (forces the upstream evaluation) and compiles the sets, as compute does.
void snapshotSolver(const MObject& shapeObj, SolverSnapshot& snap);

} // namespace oz_set_apply
