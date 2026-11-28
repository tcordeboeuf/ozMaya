#include "FemGlobals.h"
#include "FemGlobalsNode.h"

#include <maya/MSelectionList.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnDagNode.h>
#include <maya/MFileIO.h>
#include <maya/MGlobal.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MNodeMessage.h>
#include <maya/MPlug.h>
#include <maya/MString.h>
#include <maya/MPlugArray.h>

#include <string>

static MCallbackId g_renameCb = 0;

// The femGlobals node of the scene: ":femGlobals", in the root namespace. The femGlobals of a referenced or imported asset
// ("ns:femGlobals") is never read nor modified: the default solver belongs to the scene, not to an asset.
static MObject findGlobalsNode()
{
    MSelectionList sel;
    MObject obj;
    if (sel.add(MString(":") + FemGlobalsNode::typeName) == MS::kSuccess && sel.getDependNode(0, obj) == MS::kSuccess
        && MFnDependencyNode(obj).typeId() == FemGlobalsNode::typeId)
        return obj;
    return MObject::kNullObj;
}

static bool isSolverTransform(const MObject& obj)
{
    return !obj.isNull() && MFnDependencyNode(obj).typeName() == "tSolverTransform";
}

// Name as stored / compared: no leading '|' or ':'
static std::string bareName(const MString& name)
{
    std::string s = name.asChar();
    while (!s.empty() && (s[0] == '|' || s[0] == ':')) s.erase(0, 1);
    return s;
}

// Rename of the default tSolverTransform (also the undo / redo of a rename, names swapped): the stored name follows
static void onNameChanged(MObject& node, const MString& prevName, void*)
{
    if (MFileIO::isReadingFile() || MFileIO::isNewingFile() || !isSolverTransform(node)) return;
    const MString stored = fem_globals::getStoredDefaultSolver();
    if (stored.length() == 0 || bareName(stored) != bareName(prevName)) return;
    fem_globals::setDefaultSolver(MFnDependencyNode(node).name());
}

namespace fem_globals
{

MObject getOrCreate()
{
    MObject existing = findGlobalsNode();
    if (!existing.isNull()) return existing;

    // Create through MEL: simpler than MDagModifier for a non-DAG MPxNode
    MGlobal::executeCommand(MString("createNode femGlobals -name \":") + FemGlobalsNode::typeName + "\";");

    existing = findGlobalsNode();
    if (existing.isNull())
        MGlobal::displayError("[fem] Failed to create femGlobals node");
    return existing;
}

MString nodeName()
{
    MObject node = findGlobalsNode();
    return node.isNull() ? FemGlobalsNode::typeName : MFnDependencyNode(node).name();
}

MString getStoredDefaultSolver()
{
    MObject node = findGlobalsNode();
    if (node.isNull()) return MString();
    MFnDependencyNode fn(node);
    MPlug plug = fn.findPlug(FemGlobalsNode::aDefaultSolver, false);
    if (plug.isNull()) return MString();
    MString val;
    plug.getValue(val);
    return val;
}

MString getDefaultSolver()
{
    const MString stored = getStoredDefaultSolver();
    if (stored.length() > 0)
    {
        MSelectionList sel;
        MObject obj;
        if (sel.add(stored) == MS::kSuccess && sel.getDependNode(0, obj) == MS::kSuccess && isSolverTransform(obj))
            return stored;
        // the name does not resolve (renamed while the plugin was not loaded, namespace of a reference changed): the solver
        // connected to defaultSolverNode when it is still there
        MObject node = findGlobalsNode();
        MPlugArray src;
        if (!node.isNull())
            MFnDependencyNode(node).findPlug(FemGlobalsNode::aDefaultSolverNode, false).connectedTo(src, true, false);
        if (src.length() > 0 && isSolverTransform(src[0].node()))
            return MFnDagNode(src[0].node()).partialPathName();
    }
    // stored name empty or stale (renamed while the plugin was not loaded, deleted): the only solver of the scene
    MObject only;
    int count = 0;
    for (MItDependencyNodes it(MFn::kPluginTransformNode); !it.isDone() && count < 2; it.next())
        if (isSolverTransform(it.thisNode())) { only = it.thisNode(); ++count; }
    if (count == 1) return MFnDagNode(only).partialPathName();
    if (stored.length() > 0)
        MGlobal::displayWarning(MString("[fem] default solver \"") + stored + "\" not found (several solvers in the scene): "
                                + "set one with fem -defaultSolver");
    return MString();
}

void setDefaultSolver(const MString& solverName)
{
    getOrCreate();
    MObject node = findGlobalsNode();
    if (node.isNull()) return;
    MFnDependencyNode fn(node);
    MPlug plug = fn.findPlug(FemGlobalsNode::aDefaultSolver, false);
    if (!plug.isNull())
        plug.setValue(solverName);
    // and by connection (no connection for "")
    const MString dst = fn.name() + ".defaultSolverNode";
    MGlobal::executeCommand(MString("{ string $s[] = `listConnections -plugs true -source true -destination false \"") + dst
                            + "\"`; for ($p in $s) disconnectAttr $p \"" + dst + "\"; }");
    if (solverName.length() > 0)
        MGlobal::executeCommand(MString("if (`objExists \"") + solverName + "\"`) connectAttr -f \"" + solverName + ".message\" \""
                                + dst + "\";");
}

int getDebugLevel()
{
    MObject node = findGlobalsNode();
    if (node.isNull()) return 0;
    MFnDependencyNode fn(node);
    MPlug plug = fn.findPlug(FemGlobalsNode::aDebugLevel, false);
    if (plug.isNull()) return 0;
    int val = 0;
    plug.getValue(val);
    return val;
}

void setDebugLevel(int level)
{
    getOrCreate();
    MObject node = findGlobalsNode();
    if (node.isNull()) return;
    MFnDependencyNode fn(node);
    MPlug plug = fn.findPlug(FemGlobalsNode::aDebugLevel, false);
    if (!plug.isNull())
        plug.setValue(level);
}

void connectSolverShape(const MString& solverShapeName)
{
    getOrCreate();
    // Free index computed in C++: -nextAvailable does not work on message arrays
    MObject node = findGlobalsNode();
    if (node.isNull()) return;
    MFnDependencyNode fn(node);
    MPlug solverArray = fn.findPlug(FemGlobalsNode::aSolver, false);
    if (solverArray.isNull()) return;

    // First element without a connection (one left by an undone fem -solver is reused: its redo gets the same index),
    // else past the last one
    int nextIdx = -1;
    int maxIdx = -1;
    unsigned int n = solverArray.numElements();
    for (unsigned int i = 0; i < n; ++i)
    {
        MPlug elem = solverArray.elementByPhysicalIndex(i);
        const int idx = (int)elem.logicalIndex();
        if (idx > maxIdx) maxIdx = idx;
        if (nextIdx < 0 && !elem.isConnected()) nextIdx = idx;
    }
    if (nextIdx < 0) nextIdx = maxIdx + 1;

    MGlobal::executeCommand(
        MString("connectAttr -f \"") + solverShapeName + ".message\" \""
        + fn.name() + ".solver[" + nextIdx + "]\";"
    );
}

void installCallbacks()
{
    if (g_renameCb == 0)
        g_renameCb = MNodeMessage::addNameChangedCallback(MObject::kNullObj, onNameChanged, nullptr);
}

void removeCallbacks()
{
    if (g_renameCb != 0)
    {
        MMessage::removeCallback(g_renameCb);
        g_renameCb = 0;
    }
}

void applyDebugLevelFromScene()
{
    int lvl = getDebugLevel();
    FemLogLevel femLvl = (lvl == 1) ? FemLogLevel::Silent
                       : (lvl == 2) ? FemLogLevel::None
                                    : FemLogLevel::Full;
    FEMLog::setLevel(femLvl);
}

} // namespace fem_globals
