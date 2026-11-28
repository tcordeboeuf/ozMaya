#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

// Non-DAG singleton node that centralizes the global state of the FEM plugin.
// Only one "femGlobals" node exists per scene — created automatically.
//
// Attributs :
//   solver[]    (message array) — sofaSolverShape.message → femGlobals.solver[i]
//                                 The order = future execution order of the simulations.
//   defaultSolver (string)      — name of the active tSolverTransform.
//   defaultSolverBackend (string) — obsolete, kept so saved scenes load without warnings.
//   debugLevel  (int)           — 0=Full, 1=Silent, 2=None.
class FemGlobalsNode : public MPxNode
{
public:
    FemGlobalsNode()  = default;
    ~FemGlobalsNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    static MObject  aSolver;                  // message array — connections to the solverShapes
    static MObject  aDefaultSolver;           // string
    static MObject  aDefaultSolverNode;       // message <- default tSolverTransform.message (found again after a rename)
    static MObject  aDefaultSolverBackend;    // string, obsolete (saved scenes only)
    static MObject  aDebugLevel;              // int (0=Full, 1=Silent, 2=None)
};
