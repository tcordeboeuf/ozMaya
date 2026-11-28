#pragma once

#include <maya/MObject.h>
#include <maya/MString.h>

#include <vector>

// Dependencies between solvers (docs/theory/solver_links.rst): solver B depends on solver A when an input of B's
// sofaSolverShape (bodies, attachments, sets, drivers, solver matrix) reads, through the DG, an output of A's shape: the bone
// of B is a copy of a mesh of A driven by a blendShape (a chain). Plug-level upstream walk (MItDependencyGraph, kPlugLevel)
// stopped at the other solver shapes: only real data dependencies count, never listHistory.
namespace oz_solver_deps
{
    // sofaSolverShape nodes of the scene (all namespaces)
    std::vector<MObject> allSolverShapes();

    // Solver shapes whose outputs the inputs of `shape` read (direct dependencies, the walk stops at the first solver met)
    std::vector<MObject> upstreamSolvers(const MObject& shape);

    // Solver shapes that read the outputs of `shape` (direct dependents)
    std::vector<MObject> downstreamSolvers(const MObject& shape);

    // Warnings of a dependent solver at its build: an upstream solver disabled (its bones stay at rest) or starting after
    // it (they are at rest until then). "" when none.
    MString chainWarnings(const MObject& shape);
}
