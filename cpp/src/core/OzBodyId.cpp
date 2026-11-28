#include "OzBodyId.h"
#include "FemBuilder.h"
#include "TGeoNode.h"
#include "SofaSolverShapeNode.h"

#include <maya/MDGMessage.h>
#include <maya/MFileIO.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MGlobal.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MModelMessage.h>
#include <maya/MObjectHandle.h>
#include <maya/MPlugArray.h>
#include <maya/MPlug.h>
#include <maya/MUuid.h>

#include <algorithm>
#include <cstdio>
#include <map>

namespace oz_body_id
{

static MCallbackId                g_addedCb       = 0;
static MCallbackId                g_duplicateCb   = 0;
static bool                       g_idleScheduled = false;
static std::vector<MObjectHandle> g_pending;        // tGeo added since the last pass (they lose a clash)

std::string canonical(const std::string& s)
{
    if (s.size() != 36) return std::string();
    std::string out(s);
    for (size_t i = 0; i < out.size(); ++i)
    {
        char& c = out[i];
        if (i == 8 || i == 13 || i == 18 || i == 23)
        {
            if (c != '-') return std::string();
            continue;
        }
        if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return std::string();
    }
    return out;
}

static std::string mayaUuidOf(const MObject& node)
{
    return canonical(MFnDependencyNode(node).uuid().asString().asChar());
}

static std::string newUuid()
{
    MUuid u;
    u.generate();
    return canonical(u.asString().asChar());
}

static std::string storedOf(const MObject& node)
{
    return MPlug(node, TGeoNode::aOzId).asString().asChar();
}

std::string effectiveId(const MObject& geo)
{
    return effectiveId(geo, storedOf(geo));
}

std::string effectiveId(const MObject& geo, const std::string& stored)
{
    const std::string id = canonical(stored);
    return id.empty() ? mayaUuidOf(geo) : id;
}

static bool isOzNode(const MObject& node)
{
    return (MFnDependencyNode(node).typeId().id() & 0xFFFFFF00u) == 0x00127700u;
}

// Solver shapes whose iGeo the body chain of `geo` reaches (tGeo -> tTissue / tCloth / tBone -> tMaterial... -> iGeo[k]).
// Only Oz nodes are walked: a simulated mesh feeding another solver does not make its body a member of that solver.
static std::vector<std::string> solversOf(const MObject& geo)
{
    std::vector<std::string> solvers;
    std::vector<MObject> seen;   // a body chain is a few nodes
    std::vector<MObject> todo{geo};
    while (!todo.empty())
    {
        const MObject node = todo.back();
        todo.pop_back();
        if (std::find(seen.begin(), seen.end(), node) != seen.end()) continue;
        seen.push_back(node);
        MFnDependencyNode fn(node);
        MPlugArray plugs;
        fn.getConnections(plugs);
        for (unsigned int i = 0; i < plugs.length(); ++i)
        {
            MPlugArray dests;
            plugs[i].connectedTo(dests, false, true);
            for (unsigned int d = 0; d < dests.length(); ++d)
            {
                const MObject dst = dests[d].node();
                if (!isOzNode(dst)) continue;
                if (MFnDependencyNode(dst).typeId() == SofaSolverShapeNode::typeId)
                {
                    if (dests[d].attribute() == SofaSolverShapeNode::aInGeo)
                        solvers.push_back(MFnDagNode(dst).fullPathName().asChar());   // short names can repeat
                    continue;
                }
                todo.push_back(dst);
            }
        }
    }
    std::sort(solvers.begin(), solvers.end());
    solvers.erase(std::unique(solvers.begin(), solvers.end()), solvers.end());
    return solvers;
}

static bool isPending(const MObject& node)
{
    for (const MObjectHandle& h : g_pending)
        if (h.isValid() && h.object() == node) return true;
    return false;
}

std::vector<Entry> plan()
{
    // groups: referenced (never written), nodes already in the scene, nodes added since the last pass
    std::vector<Entry> groups[3];
    for (MItDependencyNodes it(MFn::kPluginDependNode); !it.isDone(); it.next())
    {
        const MObject node = it.thisNode();
        MFnDependencyNode fn(node);
        if (fn.typeId() != TGeoNode::typeId) continue;
        Entry e;
        e.node       = node;
        e.name       = fn.absoluteName().asChar();
        if (!e.name.empty() && e.name[0] == ':') e.name.erase(0, 1);
        e.stored     = storedOf(node);
        e.referenced = fn.isFromReferencedFile();
        e.solvers    = solversOf(node);
        groups[e.referenced ? 0 : (isPending(node) ? 2 : 1)].push_back(e);
    }
    std::vector<Entry> out;
    // per solver: id -> node keeping it. A tGeo in no solver clashes with nothing (checked when it joins one).
    std::map<std::string, std::map<std::string, std::string>> taken;
    auto clashOf = [&](const Entry& e, const std::string& id) -> std::string {
        for (const std::string& s : e.solvers)
        {
            auto it = taken[s].find(id);
            if (it != taken[s].end()) return it->second;
        }
        return std::string();
    };
    for (auto& group : groups)
        for (Entry& e : group)
        {
            e.id = canonical(e.stored);
            e.status = "ok";
            if (e.id.empty())
            {
                e.status = e.stored.empty() ? "missing" : "invalid";
                e.id = mayaUuidOf(e.node);
            }
            else if (e.id != e.stored)
                e.status = "invalid";   // a UUID in upper case: rewritten in lower case
            const std::string clash = clashOf(e, e.id);
            if (!clash.empty())
            {
                e.duplicateOf = clash;
                if (e.referenced)
                    e.status = "unresolved";
                else
                {
                    e.status = "duplicate";
                    do e.id = newUuid(); while (!clashOf(e, e.id).empty());
                }
            }
            for (const std::string& s : e.solvers) taken[s].emplace(e.id, e.name);
            out.push_back(e);
        }
    return out;
}

static std::string jsonString(const std::string& s)
{
    std::string out = "\"";
    for (char c : s)
    {
        if (c == '"' || c == '\\') out += '\\';
        if ((unsigned char)c < 0x20)
        {
            // control characters of a hand-typed ozId (the "invalid" case the report shows)
            char hex[8];
            snprintf(hex, sizeof(hex), "\\u%04x", (unsigned)(unsigned char)c);
            out += hex;
            continue;
        }
        out += c;
    }
    return out + "\"";
}

static std::string solverList(const Entry& e)
{
    std::string out;
    for (const std::string& s : e.solvers) out += (out.empty() ? "" : ", ") + jsonString(s);
    return out;
}

std::string report(const std::vector<Entry>& entries, int embedderLinks)
{
    std::map<std::string, int> counts;
    std::string bodies;
    for (const Entry& e : entries)
    {
        // a referenced tGeo without an id has nothing to repair (its Maya uuid is its id): not counted as missing
        if (!(e.referenced && e.status == "missing")) ++counts[e.status];
        if (!bodies.empty()) bodies += ", ";
        bodies += "{\"node\": " + jsonString(e.name) + ", \"stored\": " + jsonString(e.stored) + ", \"id\": " + jsonString(e.id)
                + ", \"status\": " + jsonString(e.status)
                + ", \"duplicateOf\": " + jsonString(e.duplicateOf) + ", \"solvers\": [" + solverList(e) + "]" + ", \"referenced\": " + (e.referenced ? "true" : "false")
                + ", \"repair\": " + (e.changes() ? "true" : "false") + "}";
    }
    return "{\"bodies\": [" + bodies + "], \"missing\": " + std::to_string(counts["missing"]) + ", \"invalid\": "
         + std::to_string(counts["invalid"]) + ", \"duplicates\": " + std::to_string(counts["duplicate"]) + ", \"unresolved\": "
         + std::to_string(counts["unresolved"]) + ", \"embedderLinks\": " + std::to_string(embedderLinks) + "}";
}

static MString messageOf(const Entry& e)
{
    std::string why = e.status == "missing" ? "no id, seeded with its Maya uuid"
                    : e.status == "invalid" ? "invalid id \"" + e.stored + "\""
                    : "same id as " + e.duplicateOf + ", new id";
    return MString("[oz id] ") + e.name.c_str() + ": ozId " + e.id.c_str() + " (" + why.c_str() + ")";
}

static void warnUnresolved(const Entry& e)
{
    MGlobal::displayWarning(MString("[oz id] ") + e.name.c_str() + ": referenced, same id as " + e.duplicateOf.c_str()
                            + " in the same solver (each referenced rig should have its own solver)");
}

std::vector<std::string> repair(MDGModifier& mod)
{
    std::vector<std::string> changed;
    for (const Entry& e : plan())
    {
        if (e.status == "unresolved") warnUnresolved(e);
        if (!e.changes()) continue;
        mod.newPlugValueString(MPlug(e.node, TGeoNode::aOzId), e.id.c_str());
        MGlobal::displayInfo(messageOf(e));
        changed.push_back(e.name);
    }
    for (const auto& link : fem_builder::embedderIdLinksToMake())
    {
        mod.connect(link.first, link.second);
        MGlobal::displayInfo(MString("[oz id] ") + link.second.name() + " <- " + link.first.name());
        changed.push_back(link.second.name().asChar());
    }
    g_pending.clear();
    return changed;
}

void repairNow()
{
    if (MFileIO::isReadingFile()) return;
    g_idleScheduled = false;   // a queued fem -ozIdPending finds nothing left
    g_pending.erase(std::remove_if(g_pending.begin(), g_pending.end(), [](const MObjectHandle& h) { return !h.isAlive(); }),
                    g_pending.end());
    for (const Entry& e : plan())
    {
        if (e.status == "unresolved") warnUnresolved(e);
        if (!e.changes()) continue;
        if (MPlug(e.node, TGeoNode::aOzId).setString(e.id.c_str()) != MS::kSuccess)
        {
            MGlobal::displayWarning(MString("[oz id] ") + e.name.c_str() + ": ozId could not be written (locked?)");
            continue;
        }
        MGlobal::displayInfo(messageOf(e));
    }
    // embedder slots follow the id of their tGeo (new slot, old scene): silent, the slot falls back to its rank meanwhile
    const auto links = fem_builder::embedderIdLinksToMake();
    if (!links.empty())
    {
        MDGModifier mod;
        for (const auto& link : links) mod.connect(link.first, link.second);
        if (mod.doIt() != MS::kSuccess)
            MGlobal::displayWarning("[oz id] tEmbedder.tissueOzId: some slots could not be connected (locked?)");
    }
    g_pending.clear();
}

void repairPending()
{
    g_idleScheduled = false;
    if (!g_pending.empty()) repairNow();
}

// duplicate copies the stored ozId after creating the nodes: the pass runs once it is done
static void onAfterDuplicate(void*)
{
    repairPending();
}

// A tGeo added outside a file read (fem, duplicate, createNode, undo of a delete): its attributes are not set yet (duplicate
// copies them after the creation), the pass runs at the end of the fem command or on idle
static void onNodeAdded(MObject& node, void*)
{
    g_pending.push_back(MObjectHandle(node));
    if (MFileIO::isReadingFile() || g_idleScheduled) return;
    g_idleScheduled = true;
    MGlobal::executeCommandOnIdle("if (`exists fem`) fem -ozIdPending;", false);
}

void installCallbacks()
{
    if (g_addedCb == 0)
        g_addedCb = MDGMessage::addNodeAddedCallback(onNodeAdded, TGeoNode::typeName);
    if (g_duplicateCb == 0)
        g_duplicateCb = MModelMessage::addAfterDuplicateCallback(onAfterDuplicate, nullptr);
}

void removeCallbacks()
{
    if (g_addedCb != 0)
    {
        MMessage::removeCallback(g_addedCb);
        g_addedCb = 0;
    }
    if (g_duplicateCb != 0)
    {
        MMessage::removeCallback(g_duplicateCb);
        g_duplicateCb = 0;
    }
    g_pending.clear();
    g_idleScheduled = false;
}

} // namespace oz_body_id
