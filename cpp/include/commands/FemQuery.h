#pragma once

#include <maya/MDagPath.h>
#include <maya/MObject.h>
#include <maya/MSelectionList.h>
#include <maya/MString.h>

#include <vector>

// Scene queries on the FEM rig, behind the femQuery command (clone of the reference query command, behaviour
// measured on the reference solver). Pure DG walking (never listHistory):
//   body payload chain  tGeo -> tTissue | tCloth | tBone -> tTets -> tMaterial... (tFiber, tRestShape)
//   solver arrays       solverShape.iGeo[] (bodies), solverShape.iAttachment[] (attachments)
namespace fem_query
{
    // A simulation body: its tGeo and the payload chain that follows it
    struct Body
    {
        MObject              geo;     // tGeo
        MObject              node;    // tTissue, tCloth or tBone (null when the chain is cut)
        std::vector<MObject> chain;   // tGeo first, then the payload nodes in data flow order
        MDagPath             mesh;    // transform of the Maya mesh the body was built from
    };

    // What a list of inputs resolves to, in the reference order (first occurrence, no duplicates)
    struct Scope
    {
        std::vector<Body>    bodies;
        std::vector<MObject> attachments;
        std::vector<MObject> solvers;      // solver shapes (sofaSolverShape)
    };

    // Resolves the inputs (meshes, components, FEM nodes, attachments, solvers); an empty list
    // means the whole scene, solver by solver. sceneHasSolver is false when an empty list finds
    // no solver at all.
    Scope resolve(const MSelectionList& items, bool& sceneHasSolver);

    // Canonical FEM node type of a -type value (reference z* names accepted), "" when unknown.
    // Solver shapes: "tSolverShape" or the concrete sofaSolverShape.
    MString canonical_type(const MString& type);

    bool is_solver_level_type(const MString& canonicalType);   // solver shape, transform, embedder, cache

    // Nodes of the canonical type in the scope, in the reference order (bodies, then their chains)
    std::vector<MObject> nodes_of_type(const Scope& scope, const MString& canonicalType);

    // Bodies of the scope having at least one node of the canonical body-level type
    std::vector<const Body*> bodies_with_type(const Scope& scope, const MString& canonicalType);

    // All the FEM nodes of the scope, grouped by type in the reference -allTypes order
    std::vector<MObject> all_nodes(const Scope& scope);

    std::vector<MObject> rivets(const Scope& scope);         // tRivetToBone pinned to the bones
    std::vector<MObject> lines_of_action(const Scope& scope);// tLineOfAction of the fibers

    // Source / target body of each attachment (one entry per attachment, null body if unresolved)
    std::vector<const Body*> attachment_bodies(const Scope& scope, bool target, std::vector<Body>& storage);

    // Direct subtissues (tTissue nodes wired to oChildTissue) of the tissue bodies of the scope, in connection order
    std::vector<MObject> sub_tissues(const Scope& scope);
    // Body (payload chain + mesh) a tissue node belongs to
    Body body_of_node(const MObject& bodyNode);

    MString body_type(const Body& body);                     // tTissue / tCloth / tBone

    // Leaf name (the reference returns the leaf name even when ambiguous), full DAG path when longNames
    MString node_name(const MObject& node, bool longNames);
    MString mesh_name(const Body& body, bool longNames);
}
