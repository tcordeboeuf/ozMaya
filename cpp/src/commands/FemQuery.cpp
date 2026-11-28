#include "FemQuery.h"

#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MIntArray.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>

#include <algorithm>

namespace fem_query
{
namespace
{
    MString type_of(const MObject& n)
    {
        return n.isNull() ? MString() : MFnDependencyNode(n).typeName();
    }

    bool is_solver_shape_type(const MString& t) { return t == "sofaSolverShape"; }
    bool is_body_type(const MString& t)         { return t == "tTissue" || t == "tCloth" || t == "tBone"; }
    bool is_chain_type(const MString& t)
    {
        return is_body_type(t) || t == "tTets" || t == "tMaterial" || t == "tFiber" || t == "tRestShape" || t == "tCollisionMap";
    }

    bool contains(const std::vector<MObject>& v, const MObject& n)
    {
        return std::find(v.begin(), v.end(), n) != v.end();
    }

    void push_unique(std::vector<MObject>& v, const MObject& n)
    {
        if (!n.isNull() && !contains(v, n)) v.push_back(n);
    }

    MPlug plug_of(const MObject& node, const char* attr)
    {
        MStatus s;
        MPlug p = MFnDependencyNode(node).findPlug(attr, false, &s);
        return s ? p : MPlug();
    }

    // Node driving node.attr (null when not connected)
    MObject source_of(const MObject& node, const char* attr)
    {
        if (node.isNull()) return MObject();
        const MPlug p = plug_of(node, attr);
        if (p.isNull()) return MObject();
        const MPlug src = p.source();
        return src.isNull() ? MObject() : src.node();
    }

    // Nodes fed by the plug, in connection order (listConnections order)
    std::vector<MObject> destinations_of(const MPlug& p)
    {
        std::vector<MObject> out;
        if (p.isNull()) return out;
        MPlugArray dst;
        p.destinations(dst);
        for (unsigned int i = 0; i < dst.length(); ++i)
            out.push_back(dst[i].node());
        return out;
    }

    std::vector<MObject> destinations_of(const MObject& node, const char* attr)
    {
        return node.isNull() ? std::vector<MObject>() : destinations_of(plug_of(node, attr));
    }

    // Sources of the connected elements of an array plug, in logical index order
    std::vector<MObject> array_sources(const MObject& node, const char* attr)
    {
        std::vector<MObject> out;
        MPlug arr = plug_of(node, attr);
        if (arr.isNull() || !arr.isArray()) return out;
        MIntArray logical;
        arr.getExistingArrayAttributeIndices(logical);
        std::vector<int> idx(logical.length());
        for (unsigned int i = 0; i < logical.length(); ++i) idx[i] = logical[i];
        std::sort(idx.begin(), idx.end());
        for (int i : idx)
        {
            const MPlug src = arr.elementByLogicalIndex((unsigned int)i).source();
            if (!src.isNull()) out.push_back(src.node());
        }
        return out;
    }

    // tGeo at the root of a payload chain (x.iGeo <- y.oGeo)
    MObject root_of(MObject node)
    {
        for (int guard = 0; guard < 64 && !node.isNull(); ++guard)
        {
            if (type_of(node) == "tGeo") return node;
            node = source_of(node, "iGeo");
        }
        return MObject();
    }

    // tGeo built from a mesh: a shape of the transform (visible or Orig) feeds tGeo.iInMesh
    MObject geo_of_dag(const MObject& dagNode)
    {
        MDagPath path;
        if (MDagPath::getAPathTo(dagNode, path) != MS::kSuccess) return MObject();
        if (path.node().hasFn(MFn::kShape)) path.pop();
        MFnDagNode fnXf(path);
        for (unsigned int c = 0; c < fnXf.childCount(); ++c)
        {
            const MObject child = fnXf.child(c);
            if (!child.hasFn(MFn::kMesh)) continue;
            for (const MObject& d : destinations_of(child, "outMesh"))
                if (type_of(d) == "tGeo") return d;
        }
        // A source mesh of a multi-mesh body (fem -tissue -parts, fat inner / outer): its rest shape feeds a tPart, whose
        // combined mesh is the Orig of the sim mesh, which feeds the tGeo
        for (unsigned int c = 0; c < fnXf.childCount(); ++c)
        {
            const MObject child = fnXf.child(c);
            if (!child.hasFn(MFn::kMesh)) continue;
            for (const MObject& part : destinations_of(child, "outMesh"))
            {
                if (type_of(part) != "tPart") continue;
                for (const MObject& simOrig : destinations_of(part, "outMesh"))
                    for (const MObject& d : destinations_of(simOrig, "outMesh"))
                        if (type_of(d) == "tGeo") return d;
            }
        }
        return MObject();
    }

    Body make_body(const MObject& geo)
    {
        Body b;
        b.geo = geo;
        b.chain.push_back(geo);
        MObject cur = geo;
        for (int guard = 0; guard < 64; ++guard)
        {
            MObject next;
            for (const MObject& d : destinations_of(cur, "oGeo"))
                if (is_chain_type(type_of(d)) && !contains(b.chain, d)) { next = d; break; }
            if (next.isNull()) break;
            if (b.node.isNull() && is_body_type(type_of(next))) b.node = next;
            b.chain.push_back(next);
            cur = next;
        }
        // Fat layer: the tFat feeding tGeo.iFatData belongs to the body (after its payload chain)
        {
            const MObject fat = source_of(geo, "iFatData");
            if (type_of(fat) == "tFat") b.chain.push_back(fat);
            // projected inner: tFatProject feeds the inner rest shape (tFat.iInner)
            const MObject project = source_of(source_of(fat, "iInner"), "inMesh");
            if (type_of(project) == "tFatProject") b.chain.push_back(project);
        }
        const MObject shape = source_of(geo, "iInMesh");
        MDagPath p;
        if (!shape.isNull() && shape.hasFn(MFn::kDagNode) && MDagPath::getAPathTo(shape, p) == MS::kSuccess)
        {
            p.pop();
            b.mesh = p;
        }
        return b;
    }

    // Solver shape fed by the chain (last payload node -> solverShape.iGeo[])
    MObject solver_of(const Body& b)
    {
        for (auto it = b.chain.rbegin(); it != b.chain.rend(); ++it)
            for (const MObject& d : destinations_of(*it, "oGeo"))
                if (is_solver_shape_type(type_of(d))) return d;
        return MObject();
    }

    // Attachments where the body is source or target, in creation order: the order of the solver
    // array (iAttachment[] logical index), as the reference solver follows the geo output connection order. They are
    // fed by different nodes of the chain, so the chain connection order alone is not the creation one.
    std::vector<MObject> attachments_of(const Body& b, const MObject& solver)
    {
        std::vector<MObject> found;
        for (const MObject& n : b.chain)
            for (const MObject& d : destinations_of(n, "oGeo"))
                if (type_of(d) == "tAttachment") push_unique(found, d);
        std::vector<MObject> out;
        for (const MObject& a : array_sources(solver, "iAttachment"))
            if (contains(found, a)) push_unique(out, a);
        for (const MObject& a : found)
            push_unique(out, a);
        return out;
    }

    // Solver shape behind a solver level node (shape, tSolverTransform, tEmbedder, tSolverDraw, tSolverRunup)
    MObject solver_from(const MObject& node)
    {
        const MString t = type_of(node);
        if (is_solver_shape_type(t)) return node;
        if (t == "tEmbedder") return source_of(node, "iSolved");
        if (t == "tSolverDraw")     return source_of(node, "iDraw");
        if (t == "tSolverRunup")
            for (const MObject& d : destinations_of(node, "oRunup"))
                if (is_solver_shape_type(type_of(d))) return d;
        if (t == "tSolverTransform")
        {
            MFnDagNode fn(node);
            for (unsigned int c = 0; c < fn.childCount(); ++c)
                if (is_solver_shape_type(type_of(fn.child(c)))) return fn.child(c);
        }
        return MObject();
    }

    MObject transform_of(const MObject& shape)
    {
        if (shape.isNull() || !shape.hasFn(MFn::kDagNode)) return MObject();
        MFnDagNode fn(shape);
        return fn.parentCount() > 0 ? fn.parent(0) : MObject();
    }

    MObject embedder_of(const MObject& solver)
    {
        for (const MObject& d : destinations_of(solver, "oSolved"))
            if (type_of(d) == "tEmbedder") return d;
        return MObject();
    }

    class Resolver
    {
    public:
        Scope scope;

        // Adds a body (and its solver); with its attachments when resolved directly
        void add_body(const MObject& geo, bool withAttachments)
        {
            if (geo.isNull()) return;
            int idx = -1;
            for (size_t i = 0; i < scope.bodies.size(); ++i)
                if (scope.bodies[i].geo == geo) { idx = (int)i; break; }
            if (idx < 0)
            {
                scope.bodies.push_back(make_body(geo));
                m_attachmentsAdded.push_back(false);
                idx = (int)scope.bodies.size() - 1;
            }
            if (withAttachments && !m_attachmentsAdded[idx])
            {
                m_attachmentsAdded[idx] = true;
                for (const MObject& a : attachments_of(scope.bodies[idx], solver_of(scope.bodies[idx])))
                    push_unique(scope.attachments, a);
            }
            push_unique(scope.solvers, solver_of(scope.bodies[idx]));
        }

        // A solver brings all its bodies and all its attachments (array index order)
        void add_solver(const MObject& solver)
        {
            if (solver.isNull()) return;
            push_unique(scope.solvers, solver);
            for (const MObject& src : array_sources(solver, "iGeo"))
                add_body(root_of(src), false);
            for (const MObject& src : array_sources(solver, "iAttachment"))
                if (type_of(src) == "tAttachment") push_unique(scope.attachments, src);
        }

        // An attachment brings its source and target bodies, not their other attachments
        void add_attachment(const MObject& att)
        {
            add_body(root_of(source_of(att, "iGeo1Data")), false);
            add_body(root_of(source_of(att, "iGeo2")), false);
            push_unique(scope.attachments, att);
        }

    private:
        std::vector<bool> m_attachmentsAdded;
    };
}

Scope resolve(const MSelectionList& items, bool& sceneHasSolver)
{
    Resolver r;
    sceneHasSolver = true;

    if (items.length() == 0)
    {
        // Whole scene: every solver in creation order
        bool found = false;
        for (MItDependencyNodes it; !it.isDone(); it.next())
        {
            const MObject n = it.thisNode();
            if (!is_solver_shape_type(type_of(n))) continue;
            found = true;
            r.add_solver(n);
        }
        sceneHasSolver = found;
        return r.scope;
    }

    for (unsigned int i = 0; i < items.length(); ++i)
    {
        MObject node;
        if (items.getDependNode(i, node) != MS::kSuccess || node.isNull())
            continue;
        const MString t = type_of(node);
        if (t == "tAttachment")
            r.add_attachment(node);
        else if (t == "tGeo" || is_chain_type(t))
            r.add_body(root_of(node), true);
        else if (t == "tFat")
        {
            for (const MObject& d : destinations_of(node, "oFat"))
                if (type_of(d) == "tGeo") { r.add_body(d, true); break; }
        }
        else if (t == "tFatProject")
        {
            for (const MObject& d : destinations_of(node, "oMesh"))
                if (d.hasFn(MFn::kDagNode)) { r.add_body(geo_of_dag(d), true); break; }
        }
        else if (!solver_from(node).isNull())
            r.add_solver(solver_from(node));
        else if (node.hasFn(MFn::kDagNode))
            r.add_body(geo_of_dag(node), true);
        // anything else (curves, rivets, lines of action, other nodes) is ignored, as the reference solver
    }
    return r.scope;
}

MString canonical_type(const MString& type)
{
    static const char* kTypes[][2] = {
        { "tGeo", "tGeo" },           { "zGeo", "tGeo" },
        { "tTissue", "tTissue" },     { "zTissue", "tTissue" },
        { "tFat", "tFat" },
        { "tFatProject", "tFatProject" },
        { "tBone", "tBone" },         { "zBone", "tBone" },
        { "tCloth", "tCloth" },       { "zCloth", "tCloth" },
        { "tTets", "tTets" },         { "zTet", "tTets" },
        { "tMaterial", "tMaterial" }, { "zMaterial", "tMaterial" },
        { "tFiber", "tFiber" },       { "zFiber", "tFiber" },
        { "tAttachment", "tAttachment" }, { "zAttachment", "tAttachment" },
        { "tRestShape", "tRestShape" },   { "zRestShape", "tRestShape" },
        { "tSolverShape", "tSolverShape" }, { "zSolver", "tSolverShape" },
        { "sofaSolverShape", "sofaSolverShape" },
        { "tSolverTransform", "tSolverTransform" }, { "zSolverTransform", "tSolverTransform" },
        { "tEmbedder", "tEmbedder" }, { "zEmbedder", "tEmbedder" },
        // Reference caches have no equivalent here: valid types that never match
        { "zCache", "zCache" }, { "zCacheTransform", "zCacheTransform" },
    };
    for (const auto& t : kTypes)
        if (type == t[0]) return t[1];
    return MString();
}

bool is_solver_level_type(const MString& t)
{
    return t == "tSolverShape" || is_solver_shape_type(t) || t == "tSolverTransform" || t == "tEmbedder"
        || t == "zCache" || t == "zCacheTransform";
}

std::vector<MObject> nodes_of_type(const Scope& scope, const MString& t)
{
    std::vector<MObject> out;
    if (t == "tAttachment")
        return scope.attachments;
    if (t == "tSolverShape" || is_solver_shape_type(t))
    {
        for (const MObject& s : scope.solvers)
            if (t == "tSolverShape" || type_of(s) == t) push_unique(out, s);
        return out;
    }
    if (t == "tSolverTransform")
    {
        for (const MObject& s : scope.solvers) push_unique(out, transform_of(s));
        return out;
    }
    if (t == "tEmbedder")
    {
        for (const MObject& s : scope.solvers) push_unique(out, embedder_of(s));
        return out;
    }
    for (const Body& b : scope.bodies)
        for (const MObject& n : b.chain)
            if (type_of(n) == t) push_unique(out, n);
    return out;
}

std::vector<const Body*> bodies_with_type(const Scope& scope, const MString& t)
{
    std::vector<const Body*> out;
    for (const Body& b : scope.bodies)
        for (const MObject& n : b.chain)
            if (type_of(n) == t) { out.push_back(&b); break; }
    return out;
}

std::vector<MObject> all_nodes(const Scope& scope)
{
    static const char* kOrder[] = { "tGeo", "tTissue", "tFat", "tFatProject", "tBone", "tCloth", "tTets", "tMaterial", "tFiber",
                                    "tSolverShape", "tSolverTransform", "tEmbedder", "tAttachment", "tRestShape" };
    std::vector<MObject> out;
    for (const char* t : kOrder)
        for (const MObject& n : nodes_of_type(scope, t))
            push_unique(out, n);
    return out;
}

std::vector<MObject> rivets(const Scope& scope)
{
    std::vector<MObject> out;
    for (const Body& b : scope.bodies)
    {
        if (type_of(b.node) != "tBone") continue;
        const MObject shape = source_of(b.node, "animatedMesh");
        if (shape.isNull()) continue;
        const MPlug wm = plug_of(shape, "worldMesh");
        if (wm.isNull()) continue;
        for (const MObject& d : destinations_of(wm.elementByLogicalIndex(0)))
            if (type_of(d) == "tRivetToBone") push_unique(out, d);
    }
    return out;
}

std::vector<MObject> lines_of_action(const Scope& scope)
{
    std::vector<MObject> out;
    for (const Body& b : scope.bodies)
        for (const MObject& n : b.chain)
        {
            if (type_of(n) != "tFiber") continue;
            const MObject loa = source_of(n, "iLineOfActionData");
            if (type_of(loa) == "tLineOfAction") push_unique(out, loa);
        }
    return out;
}

std::vector<const Body*> attachment_bodies(const Scope& scope, bool target, std::vector<Body>& storage)
{
    storage.clear();
    storage.reserve(scope.attachments.size());
    std::vector<const Body*> out;
    for (const MObject& a : scope.attachments)
    {
        const MObject geo = root_of(source_of(a, target ? "iGeo2" : "iGeo1Data"));
        if (geo.isNull()) { out.push_back(nullptr); continue; }
        storage.push_back(make_body(geo));
        out.push_back(&storage.back());
    }
    return out;
}

std::vector<MObject> sub_tissues(const Scope& scope)
{
    std::vector<MObject> out;
    for (const Body& b : scope.bodies)
    {
        if (type_of(b.node) != "tTissue") continue;
        for (const MObject& d : destinations_of(b.node, "oChildTissue"))
            if (type_of(d) == "tTissue") push_unique(out, d);
    }
    return out;
}

Body body_of_node(const MObject& bodyNode)
{
    // the payload chain upstream of the node leads to its tGeo
    return make_body(root_of(bodyNode));
}

MString body_type(const Body& body)
{
    return type_of(body.node);
}

MString node_name(const MObject& node, bool longNames)
{
    if (node.hasFn(MFn::kDagNode))
    {
        MDagPath p;
        if (longNames && MDagPath::getAPathTo(node, p) == MS::kSuccess) return p.fullPathName();
        return MFnDagNode(node).name();
    }
    return MFnDependencyNode(node).name();
}

MString mesh_name(const Body& body, bool longNames)
{
    if (!body.mesh.isValid()) return MString();
    return longNames ? body.mesh.fullPathName() : MFnDagNode(body.mesh).name();
}
}
