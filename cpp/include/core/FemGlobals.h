#pragma once

#include <maya/MString.h>
#include <maya/MObject.h>
#include "FEMLog.h"

// Access API of the singleton node "femGlobals" (FemGlobalsNode, non-DAG MPxNode).
// Created automatically on demand. Only one per scene.
namespace fem_globals
{
    // Returns the MObject of the femGlobals node (creates it via MEL if absent).
    MObject getOrCreate();

    // Name of the femGlobals node of the scene (a referenced one keeps its namespace), for MEL commands
    MString nodeName();

    // Default solver (tSolverTransform name): the stored one when it resolves, else the solver connected to defaultSolverNode,
    // else the only solver of the scene. Only the femGlobals of the root namespace is used (never an asset's ns:femGlobals).
    MString getDefaultSolver();
    // The stored string as is (undo restores exactly it)
    MString getStoredDefaultSolver();
    void    setDefaultSolver(const MString& solverName);

    // Reads/writes the debugLevel (0=Full, 1=Silent, 2=None).
    int  getDebugLevel();
    void setDebugLevel(int level);

    // Connects a solverShape by message to femGlobals.solver[nextFree].
    void connectSolverShape(const MString& solverShapeName);

    // Applies the debugLevel stored in the scene to FEMLog (called on kAfterOpen).
    void applyDebugLevelFromScene();

    // Rename of the default tSolverTransform: the stored name follows (plugin load / unload)
    void installCallbacks();
    void removeCallbacks();
}
