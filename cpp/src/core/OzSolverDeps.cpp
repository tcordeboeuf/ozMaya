#include "OzSolverDeps.h"
#include "SofaSolverShapeNode.h"

#include <maya/MFnDependencyNode.h>
#include <maya/MFnDagNode.h>
#include <maya/MItDependencyGraph.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MObjectHandle.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>

namespace oz_solver_deps
{

static bool isSolverShape(const MObject& n)
{
    return !n.isNull() && MFnDependencyNode(n).typeId() == SofaSolverShapeNode::typeId;
}

static void addUnique(std::vector<MObject>& v, const MObject& n)
{
    const MObjectHandle h(n);
    for (const MObject& e : v) if (MObjectHandle(e) == h) return;
    v.push_back(n);
}

std::vector<MObject> allSolverShapes()
{
    std::vector<MObject> out;
    for (MItDependencyNodes it(MFn::kPluginLocatorNode); !it.isDone(); it.next())
        if (isSolverShape(it.thisNode())) out.push_back(it.thisNode());
    return out;
}

std::vector<MObject> upstreamSolvers(const MObject& shape)
{
    std::vector<MObject> out;
    if (!isSolverShape(shape)) return out;
    const MObjectHandle self(shape);
    MFnDependencyNode fn(shape);
    // the inputs that carry scene data (the solver params / cache index are local to the solver)
    for (const char* name : {"iGeo", "iAttachment", "iSets", "iOverrides", "iProbes", "iSolverMatrix"})
    {
        MPlug arr = fn.findPlug(name, false);
        if (arr.isNull()) continue;
        std::vector<MPlug> roots;
        if (arr.isArray())
            for (unsigned int i = 0, n = arr.numConnectedElements(); i < n; ++i) roots.push_back(arr.connectionByPhysicalIndex(i));
        else if (arr.isConnected())
            roots.push_back(arr);
        for (const MPlug& root : roots)
        {
            MStatus st;
            MItDependencyGraph it(const_cast<MPlug&>(root), MFn::kInvalid, MItDependencyGraph::kUpstream,
                                  MItDependencyGraph::kDepthFirst, MItDependencyGraph::kPlugLevel, &st);
            if (!st) continue;
            for (; !it.isDone(); it.next())
            {
                const MObject n = it.currentItem();
                if (!isSolverShape(n) || MObjectHandle(n) == self) continue;
                addUnique(out, n);
                it.prune();   // what feeds the other solver is its own business
            }
        }
    }
    return out;
}

std::vector<MObject> downstreamSolvers(const MObject& shape)
{
    std::vector<MObject> out;
    const MObjectHandle self(shape);
    for (const MObject& other : allSolverShapes())
    {
        if (MObjectHandle(other) == self) continue;
        for (const MObject& up : upstreamSolvers(other))
            if (MObjectHandle(up) == self) { addUnique(out, other); break; }
    }
    return out;
}

// the tSolverTransform of a shape (enable / startFrame live there), null if none
static MObject transformOf(const MObject& shape)
{
    MFnDagNode dn(shape);
    return dn.parentCount() > 0 ? dn.parent(0) : MObject::kNullObj;
}

MString chainWarnings(const MObject& shape)
{
    MString msg;
    const MObject xf = transformOf(shape);
    if (xf.isNull()) return msg;
    const MFnDependencyNode fx(xf);
    const double start = fx.findPlug("startFrame", false).asDouble();
    for (const MObject& up : upstreamSolvers(shape))
    {
        const MObject uxf = transformOf(up);
        if (uxf.isNull()) continue;
        const MFnDependencyNode fu(uxf);
        const MString uname = MFnDagNode(uxf).partialPathName();
        if (!fu.findPlug("enable", false).asBool())
            msg += MString(msg.length() ? "; " : "") + "it reads solver " + uname + ", which is disabled: those bones stay at rest";
        else if (fu.findPlug("startFrame", false).asDouble() > start)
            msg += MString(msg.length() ? "; " : "") + "it starts before solver " + uname + " (start frame "
                   + fu.findPlug("startFrame", false).asDouble() + "), whose bodies stay at rest until then";
    }
    return msg;
}

} // namespace oz_solver_deps
