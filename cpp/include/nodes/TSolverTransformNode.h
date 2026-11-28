#pragma once

#include <maya/MPxTransform.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

// Universal DAG transform node, parent of the sofaSolverShape locator.
// Responsibility: time and scale only. Independent of the solver.
//   - Receives time1.outTime, computes sofa_frame = currentFrame - startFrame.
//   - Reads its own localScaleX to derive world_scale (cm->m: scale 0.01 or 1/scaleX).
//   - Emits oSolverParams (SolverParamData) with sofa_frame + world_scale.
class TSolverTransformNode : public MPxTransform
{
public:
    TSolverTransformNode() = default;
    ~TSolverTransformNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs
    static MObject  aInTime;           // MTime, connected to time1.outTime
    static MObject  aStartFrame;       // int
    static MObject  aWorldScale;       // float — cm->m: 0.01 (1 Maya unit = 1cm)
    static MObject  aEnable;           // bool
    static MObject  aSimOrder;         // int, order of the solvers in the Solver Manager (fem -solver: max + 1)
    static MObject  aDebugLevel;       // enum inherit / full / silent / none: FEM log level of this solver (inherit = fem -debugLevel)

    // Output
    static MObject  aOutSolverParams;  // SolverParamData (sofa_frame + world_scale)
};
