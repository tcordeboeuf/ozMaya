#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPlug.h>
#include <maya/MDataBlock.h>

// tSolverLink (docs/theory/solver_links.rst): contact settings between two solvers. An
// independent node on the input side of both solvers: it reads no solver output (no DG cycle), the surfaces are exchanged
// inside the solver DLL. oLink (LinkData) feeds sofaSolverShape.iLinks[k] of the two linked solvers.
//
// The solvers are identified by CONNECTION: sofaSolverShape.message -> solverA / solverB. compute() turns them into the UUID
// of the connected nodes (never a name: two references of one asset hold the same names under two namespaces).
// Created by `fem -link A B`.
class TSolverLinkNode : public MPxNode
{
public:
    TSolverLinkNode() = default;
    ~TSolverLinkNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;

    static MObject aSolverA;           // solverA / sla          message (input: sofaSolverShape.message)
    static MObject aSolverB;           // solverB / slb          message
    static MObject aEnable;            // enable / en            bool, 1
    static MObject aContactWeight;     // contactWeight / cw     double 0..1, 1, keyable
    static MObject aActivationFrame;   // activationFrame / af   double, -1e9
    static MObject aRampFrames;        // rampFrames / rf        int >= 0, 0
    static MObject aYieldA;            // yieldA / ya            double 0..1, 1
    static MObject aYieldB;            // yieldB / yb            double 0..1, 1
    static MObject aStiffnessScale;    // stiffnessScale / ss    double >= 0, 1
    static MObject aContactRunup;      // contactRunup / crn int >= 0, 0
    static MObject aStartFrameA;       // startFrameA / sfa double, <- tSolverTransform.startFrame (fem -link)
    static MObject aStartFrameB;
    static MObject aArmDepth;          // armDepth / ard double >= 0 [m], 0.01
    static MObject aMaxContactLength;  // maxContactLength / mcl double >= 0 [m], 0
    static MObject aExtrapolate;       // extrapolate / extr     bool, 1
    static MObject aColliderMode;      // colliderMode / clm    enum perBody = 0 / perLink = 1, 1 (structural: rebuild at restart)
    static MObject aRelaxation;        // relaxation / rlx       double 0..1, 0.5
    static MObject aSetsA;             // setsA / sta            string (tSet rule "@name @name2"), ""
    static MObject aSetsB;             // setsB / stb            string
    static MObject aSyncConnections;   // syncConnections / syc  string: connections made by -syncSubsteps / -syncRunup (fem -unlink)
    static MObject aOutLink;           // oLink / oLk            LinkData -> sofaSolverShape.iLinks[k]
    static MObject aOutInfo;           // oLinkInfo / oLki       text dump of the same record (tests), hidden, not storable
};
