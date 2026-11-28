#include "OzSetApply.h"
#include "GeoData.h"
#include "OzSetGraph.h"
#include "OzSolvedPayload.h"

#include <maya/MDagPath.h>
#include <maya/MFnDagNode.h>
#include <maya/MGlobal.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnPluginData.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MSelectionList.h>
#include <maya/MString.h>
#include <maya/MUuid.h>

#include <chrono>
#include <unordered_set>
#include <utility>

namespace oz_set_apply {

void warnNoTets(const std::string& who)
{
    static std::unordered_set<std::string> s_warnedNoTets;
    if (s_warnedNoTets.insert(who).second)
        MGlobal::displayWarning(MString("[sofaSolverShape] tissue ") + who.c_str()
                                + " has no tets (tTets missing or failed): left out of the simulation");
}

void selectSetBodies(const std::vector<const GeoPayload*>& payloads, const SubtissueLayout& sub,
                     std::vector<const GeoPayload*>& out)
{
    out.clear();
    for (const GeoPayload* gp : payloads)
    {
        if (gp->kind == GeoKind::Attachment) continue;
        if (gp->kind == GeoKind::Collider ? gp->bone_enable : (isSolvedPayload(*gp, sub, warnNoTets) && gp->tissue_enable))
            out.push_back(gp);
    }
}

void selectSetBodies(const std::vector<const GeoPayload*>& payloads, std::vector<const GeoPayload*>& out)
{
    SubtissueLayout sub;
    resolveSubtissues(payloads, sub);
    selectSetBodies(payloads, sub, out);
}

namespace {

// Namespace-qualified node name without the leading ':' (the form OzSetRules resolves names in)
std::string liveName(const MObject& o)
{
    std::string n = MFnDependencyNode(o).absoluteName().asChar();
    if (!n.empty() && n[0] == ':') n.erase(0, 1);
    return n;
}

// Identity key of a live node (equal keys = same node, as equal handles): the first full DAG path of a DAG node (an instanced
// transform keeps one key), the namespace-qualified name of a DG node (no '|': never equal to a DAG key)
std::string nodeKey(const MObject& o)
{
    if (o.hasFn(MFn::kDagNode))
    {
        const std::string p = MFnDagNode(o).fullPathName().asChar();
        if (!p.empty()) return p;
        return "@" + std::string(MFnDependencyNode(o).uuid().asString().asChar());
    }
    return liveName(o);
}

SetGraphNode graphNode(const MObject& o)
{
    return {nodeKey(o), liveName(o)};
}

// A record as the graph sees it: live nodes only, record order
SetGraphSet graphSet(const SetRecord& rec, const MObjectHandle& self, bool connected)
{
    SetGraphSet gs;
    gs.self         = graphNode(self.object());
    gs.connected    = connected;
    gs.master       = rec.master;
    gs.enable       = rec.enable;
    gs.priority     = rec.priority;
    gs.rule         = rec.rule;
    gs.overrideRule = rec.overrideRule;
    gs.dampingRule  = rec.dampingRule;
    for (const MObjectHandle& c : rec.children)
        if (c.isValid()) gs.children.push_back(nodeKey(c.object()));
    for (const MObjectHandle& m : rec.members)
        if (m.isValid() && m.isAlive()) gs.members.push_back(graphNode(m.object()));
    for (const SetRecord::BodyNode& bn : rec.bodyNodes)
    {
        if (!bn.node.isValid() || !bn.node.isAlive()) continue;
        SetGraphBodyNode g;
        g.node         = graphNode(bn.node.object());
        g.hasTransform = bn.transform.isValid();
        if (g.hasTransform) g.transformKey = nodeKey(bn.transform.object());
        gs.bodyNodes.push_back(std::move(g));
    }
    gs.componentMembers = rec.componentMembers;
    gs.legacyDagMembers = rec.legacyDagMembers;
    gs.foreignDnMembers = rec.foreignDnMembers;
    return gs;
}

MObjectHandle resolvePath(ResolveCache& cache, const std::string& path)
{
    if (path.empty()) return MObjectHandle();
    auto it = cache.byPath.find(path);
    if (it != cache.byPath.end() && it->second.isValid() && it->second.isAlive())
        return it->second;
    MSelectionList sl;
    MObject node;
    if (sl.add(MString(path.c_str())) != MS::kSuccess || sl.getDependNode(0, node) != MS::kSuccess || node.isNull())
    {
        cache.byPath.erase(path);
        return MObjectHandle();
    }
    const MObjectHandle h(node);
    cache.byPath[path] = h;
    return h;
}

} // namespace

void resolveSolverSets(const std::vector<const GeoPayload*>& bodies, const std::vector<const GeoPayload*>& all,
                       const std::vector<const SetRecord*>& sets, ResolveCache& cache, SolverSets& out, ResolvedSets& r)
{
    out.active = false;
    out.setRecs.clear();
    r = ResolvedSets();
    if (sets.empty() || bodies.empty())
        return;                                        // nothing read (resolveSetGraph would return the same)

    // Collection: live handles -> keys + names. The graph's sets: the connected records (a deleted set is left out), then
    // the ones reached through children but not connected to iSets, read from their oSet plug in the order of the walk
    // of resolveSetGraph (connected sets deduplicated, then breadth first).
    SetGraph graph;
    graph.hasSetInputs = true;
    std::vector<const SetRecord*> graphRecs;              // record per graph.sets entry
    std::vector<const SetRecord*> walk;
    std::unordered_set<std::string> seen;
    for (const SetRecord* rec : sets)
    {
        if (!rec || !rec->self.isValid() || !rec->self.isAlive()) continue;
        graph.sets.push_back(graphSet(*rec, rec->self, true));
        graphRecs.push_back(rec);
        if (seen.insert(graph.sets.back().self.key).second) walk.push_back(rec);
    }
    for (size_t i = 0; i < walk.size(); ++i)            // the list grows while it is walked (cycles end on the key test)
    {
        const SetRecord* rec = walk[i];
        for (const MObjectHandle& child : rec->children)
        {
            if (!child.isValid() || !child.isAlive()) continue;
            const std::string key = nodeKey(child.object());
            if (seen.count(key)) continue;
            MPlug plug = MFnDependencyNode(child.object()).findPlug("oSet", false);
            if (plug.isNull()) continue;
            MObject d;
            if (plug.getValue(d) != MS::kSuccess || d.isNull() || d.apiType() != MFn::kPluginData) continue;
            MFnPluginData fnData(d);
            if (fnData.typeId() != SetData::kTypeId) continue;
            const SetData* sd = static_cast<const SetData*>(fnData.data());
            if (!sd) continue;
            out.extraRecords.push_back(sd->record);
            seen.insert(key);
            walk.push_back(&out.extraRecords.back());
            graphRecs.push_back(&out.extraRecords.back());
            graph.sets.push_back(graphSet(out.extraRecords.back(), child, false));
        }
    }

    // Bodies: the resolved transforms designating each one; the other payloads (diagnostics: subtissue, disabled body)
    graph.bodyTransforms.resize(bodies.size());
    for (size_t b = 0; b < bodies.size(); ++b)
        for (const std::string& p : bodyTransformPaths(*bodies[b]))
        {
            const MObjectHandle h = resolvePath(cache, p);
            if (h.isValid()) graph.bodyTransforms[b].push_back(graphNode(h.object()));
        }
    // The other payloads are resolved only when a member matches no body (as before: their paths may be stale after a rename,
    // and the cache must not learn them earlier)
    std::unordered_set<std::string> bodyKeys;
    for (const std::vector<SetGraphNode>& t : graph.bodyTransforms)
        for (const SetGraphNode& n : t) bodyKeys.insert(n.key);
    bool needOthers = false;
    for (const SetGraphSet& gs : graph.sets)
        for (const SetGraphNode& m : gs.members)
            if (!bodyKeys.count(m.key)) { needOthers = true; break; }
    graph.payloadKeys.resize(all.size());
    const std::unordered_set<const GeoPayload*> inBodies(bodies.begin(), bodies.end());
    for (size_t i = 0; needOthers && i < all.size(); ++i)
    {
        const GeoPayload* p = all[i];
        if (!p || p->kind == GeoKind::Attachment || inBodies.count(p)) continue;
        for (const std::string& path : bodyTransformPaths(*p))
        {
            const MObjectHandle h = resolvePath(cache, path);
            if (h.isValid()) graph.payloadKeys[i].push_back(nodeKey(h.object()));
        }
    }

    // Resolution (Maya-free: OzSetGraph)
    std::vector<int> order;
    resolveSetGraph(bodies, all, graph, r, &order);
    out.setRecs.reserve(order.size());
    for (int g : order) out.setRecs.push_back(graphRecs[(size_t)g]);
}

void compileSolverSets(const std::vector<const GeoPayload*>& bodies, const std::vector<const GeoPayload*>& all,
                       const std::vector<const SetRecord*>& sets, ResolveCache& cache, SolverSets& out)
{
    const auto t0 = std::chrono::steady_clock::now();
    ResolvedSets r;
    resolveSolverSets(bodies, all, sets, cache, out, r);
    if (!r.compile)
    {
        out.setOverrideRules.clear();
        out.setDampingRules.clear();
        return;
    }
    // --- Compile (Maya-free: OzSetApplyRules) ---
    compileResolved<GeoPayload>(bodies, std::move(r), out);

    out.compileMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

oz_driver::Driver driverOf(const DriverData& d)
{
    oz_driver::Driver r = d.record;
    if (d.self.isValid() && d.self.isAlive()) r.name = liveName(d.self.object());
    return r;
}

void snapshotSolver(const MObject& shapeObj, SolverSnapshot& snap)
{
    MFnDependencyNode fn(shapeObj);

    MPlug geoArray = fn.findPlug("iGeo", false);
    if (!geoArray.isNull() && geoArray.isArray())
    {
        // The connected elements, not numElements(): right after a file read the array may report no element yet
        const unsigned int n = geoArray.numConnectedElements();
        snap.payloads.reserve(n);
        for (unsigned int i = 0; i < n; ++i)
        {
            MObject d = geoArray.connectionByPhysicalIndex(i).asMObject();   // forces the upstream evaluation
            if (d.isNull() || d.apiType() != MFn::kPluginData) continue;
            MFnPluginData fnData(d);
            const GeoData* gd = static_cast<const GeoData*>(fnData.data());
            if (gd) snap.payloads.push_back(gd->payload);
        }
    }
    MPlug setArray = fn.findPlug("iSets", false);
    if (!setArray.isNull() && setArray.isArray())
    {
        const unsigned int n = setArray.numConnectedElements();
        snap.records.reserve(n);
        for (unsigned int i = 0; i < n; ++i)
        {
            MObject d = setArray.connectionByPhysicalIndex(i).asMObject();
            if (d.isNull() || d.apiType() != MFn::kPluginData) continue;
            MFnPluginData fnData(d);
            if (fnData.typeId() != SetData::kTypeId) continue;
            const SetData* sd = static_cast<const SetData*>(fnData.data());
            if (sd) snap.records.push_back(sd->record);
        }
    }
    MPlug ovArray = fn.findPlug("iOverrides", false);
    if (!ovArray.isNull() && ovArray.isArray())
    {
        const unsigned int n = ovArray.numConnectedElements();
        for (unsigned int i = 0; i < n; ++i)
        {
            MObject d = ovArray.connectionByPhysicalIndex(i).asMObject();
            if (d.isNull() || d.apiType() != MFn::kPluginData) continue;
            MFnPluginData fnData(d);
            if (fnData.typeId() != DriverData::kTypeId) continue;
            const DriverData* dd = static_cast<const DriverData*>(fnData.data());
            if (dd) snap.drivers.push_back(driverOf(*dd));
        }
    }
    {
        MPlug en = fn.findPlug("iEnableDampingProbes", false);
        snap.probesEnabled = en.isNull() ? true : en.asBool();
        std::vector<oz_driver::Driver> probes;
        MPlug pbArray = fn.findPlug("iProbes", false);
        if (!pbArray.isNull() && pbArray.isArray())
        {
            const unsigned int n = pbArray.numConnectedElements();
            for (unsigned int i = 0; i < n; ++i)
            {
                MObject d = pbArray.connectionByPhysicalIndex(i).asMObject();
                if (d.isNull() || d.apiType() != MFn::kPluginData) continue;
                MFnPluginData fnData(d);
                if (fnData.typeId() != DriverData::kTypeId) continue;
                const DriverData* dd = static_cast<const DriverData*>(fnData.data());
                if (dd) probes.push_back(driverOf(*dd));
            }
        }
        oz_driver::appendProbes(snap.drivers, probes, snap.probesEnabled);
    }
    for (const GeoPayload& g : snap.payloads) snap.ptrs.push_back(&g);
    for (const SetRecord& r : snap.records)   snap.recordPtrs.push_back(&r);
    selectSetBodies(snap.ptrs, snap.bodies);   // also without a set: femSetQuery lists the bodies of a legacy solver
    compileSolverSets(snap.bodies, snap.ptrs, snap.recordPtrs, snap.cache, snap.sets);
    buildOverrideOverlay(snap.sets, snap.drivers, snap.overlay);
}

} // namespace oz_set_apply
