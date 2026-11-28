#include "FemGlobalsNode.h"

#include <maya/MFnMessageAttribute.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnData.h>

MTypeId FemGlobalsNode::typeId   = MTypeId(0x00127730);
MString FemGlobalsNode::typeName = "femGlobals";

MObject FemGlobalsNode::aSolver;
MObject FemGlobalsNode::aDefaultSolver;
MObject FemGlobalsNode::aDefaultSolverNode;
MObject FemGlobalsNode::aDefaultSolverBackend;
MObject FemGlobalsNode::aDebugLevel;

void* FemGlobalsNode::creator() { return new FemGlobalsNode(); }

MStatus FemGlobalsNode::compute(const MPlug&, MDataBlock&)
{
    return MS::kUnknownParameter;
}

MStatus FemGlobalsNode::initialize()
{
    MFnMessageAttribute  mAttr;
    MFnTypedAttribute    tAttr;
    MFnNumericAttribute  nAttr;

    // solver[]: message array, each element = a connected sofaSolverShape
    aSolver = mAttr.create("solver", "slv");
    mAttr.setArray(true);
    mAttr.setStorable(false);
    mAttr.setConnectable(true);
    addAttribute(aSolver);

    // defaultSolver: name of the active tSolverTransform
    aDefaultSolver = tAttr.create("defaultSolver", "dfS", MFnData::kString);
    tAttr.setStorable(true);
    tAttr.setWritable(true);
    addAttribute(aDefaultSolver);

    // defaultSolverNode: the default tSolverTransform by connection (its .message), when the name no longer resolves
    aDefaultSolverNode = mAttr.create("defaultSolverNode", "dfN");
    mAttr.setStorable(true);
    mAttr.setConnectable(true);
    addAttribute(aDefaultSolverNode);

    // defaultSolverBackend — obsolete (SOFA is the only backend), kept so saved scenes load without warnings
    aDefaultSolverBackend = tAttr.create("defaultSolverBackend", "dfB", MFnData::kString);
    tAttr.setStorable(true);
    tAttr.setWritable(true);
    addAttribute(aDefaultSolverBackend);

    // debugLevel — 0=Full, 1=Silent, 2=None
    aDebugLevel = nAttr.create("debugLevel", "dbL", MFnNumericData::kInt, 0);
    nAttr.setStorable(true);
    nAttr.setWritable(true);
    nAttr.setMin(0);
    nAttr.setMax(2);
    addAttribute(aDebugLevel);

    return MS::kSuccess;
}
