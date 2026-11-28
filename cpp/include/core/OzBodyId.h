#pragma once
// Oz id of a body (docs/theory/ozsim.rst): a UUID string ("8-4-4-4-12", lowercase hexadecimal)
// stored on the tGeo (ozId). It names the body for the cache, the embedder and the rig whatever the mesh is called, and never
// enters the scene signature: giving or repairing an id rebuilds nothing.
//
// Rule (one pass over every tGeo, shared by the callbacks and fem -ozIdRepair):
//   - an empty ozId is seeded with the Maya MUuid of the tGeo (lowercase);
//   - an id only has to be unique INSIDE a solver (the bodies whose chain reaches its iGeo): a cache is read back on a
//     solver, so two assets with their own solvers (two references of one rig, an asset imported twice) keep the same ids.
//     In a solver the first keeps its id: referenced tGeo first (their attribute is never written), then the nodes already
//     in the scene, then the nodes added since the last pass (duplicate, import), each group in MItDependencyNodes order.
//     The others get a new MUuid::generate, with one message per changed node. A tGeo in no solver clashes with nothing;
//   - a referenced tGeo is never written (reference edit): its id is its MUuid when its file left ozId empty. Two
//     referenced tGeo with the same id in one solver are reported (unresolved), not fixed.
// The same pass connects tGeo.ozId -> tEmbedder.tissueOzId[slot] where it is missing (the embedder takes the tissue of that id;
// a referenced embedder is left on its tissueIndex).
// Run after kAfterOpen / kAfterImport / a reference load, at the end of every fem command, after a duplicate, and on idle
// after a node added outside a command (createNode by script). Never in compute().

#include <maya/MDGModifier.h>
#include <maya/MObject.h>
#include <maya/MString.h>

#include <string>
#include <vector>

namespace oz_body_id
{

// "8-4-4-4-12" hexadecimal, any case -> lowercase; "" when `s` is not a UUID
std::string canonical(const std::string& s);

// Id of a tGeo as the solver uses it: its stored id (canonical), or its MUuid when empty or invalid
std::string effectiveId(const MObject& geo);
// The same from a stored value read by the caller (TGeoNode::compute reads ozId through its MDataBlock)
std::string effectiveId(const MObject& geo, const std::string& stored);

struct Entry
{
    MObject     node;
    std::string name;        // node name (namespace-qualified)
    std::string stored;      // ozId as stored
    std::string id;          // id after the pass (stored when unchanged)
    std::vector<std::string> solvers;   // solver shapes reached by the body chain (sorted)
    std::string status;      // "ok", "missing" (empty: seeded with the MUuid), "invalid", "duplicate", "unresolved" (referenced
                             // duplicate: cannot be written)
    std::string duplicateOf; // the node that keeps the id (duplicate / unresolved)
    bool        referenced = false;
    bool        changes() const { return !referenced && id != stored; }
};

// The pass, without writing anything: every tGeo with its stored and planned id
std::vector<Entry> plan();

// JSON report of plan() for fem -ozIdCheck: {"bodies": [{node, stored, id, status, duplicateOf, solvers, referenced, repair}],
// "missing": n (referenced tGeo left out: nothing to repair), "invalid": n, "duplicates": n, "unresolved": n, "embedderLinks": n (tEmbedder slots whose tissueOzId is not
// connected from their tGeo yet)}
std::string report(const std::vector<Entry>& entries, int embedderLinks);

// Writes the planned ids into `mod` (undoable, fem -ozIdRepair), and the missing tGeo.ozId -> tEmbedder.tissueOzId[slot]
// connections (fem_builder::embedderIdLinksToMake). Returns the changed node names and the connected slots.
std::vector<std::string> repair(MDGModifier& mod);

// Writes the planned ids and the missing embedder connections directly (callbacks, end of a fem command: not in the undo
// queue). No-op while a file is read.
void repairNow();

// repairNow() when a tGeo was added since the last pass (after duplicate, idle: fem -ozIdPending)
void repairPending();

// Node added (tGeo only) and after duplicate callbacks (plugin load / unload)
void installCallbacks();
void removeCallbacks();

} // namespace oz_body_id
