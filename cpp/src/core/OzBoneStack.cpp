#include "OzBoneStack.h"

#include <maya/MDGMessage.h>
#include <maya/MFileIO.h>
#include <maya/MFnAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MGlobal.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MPlug.h>

#include <algorithm>

namespace oz_bone_stack
{

static MCallbackId g_addedCb       = 0;
static bool        g_idleScheduled = false;

// Deformer types registered by the plugin: they belong at the tail of a bone stack
static bool isOzDeformer(const MFnDependencyNode& fn)
{
    static const char* kTypes[] = {"tAttachment", "tTets", "tMaterial", "tFiber", "tFatProject", "tRestShape",
                                   "tCollisionMap", "tSplit", "tRivetToBone", "tEmbedder"};
    const MString type = fn.typeName();
    for (const char* t : kTypes)
        if (type == t) return true;
    return false;
}

// A deformer of the stack: `top` receives the geometry from upstream (input[k].inputGeometry, or the inputGeometry of the
// groupParts right above it), `bottom` is its outputGeometry[k]
struct Unit
{
    MPlug top;
    MPlug bottom;
    bool  oz = false;
};

// Stack of a visible mesh shape, upstream -> downstream, and the plug feeding its first deformer. False when the chain is not
// a plain line of deformers (no deformer, unconnected input, a deformer twice).
static bool stackOf(const MObject& shape, std::vector<Unit>& units, MPlug& head)
{
    units.clear();
    MPlug dst = MFnDependencyNode(shape).findPlug("inMesh", false);
    std::vector<MObject> seen;
    for (int guard = 0; guard < 256; ++guard)
    {
        const MPlug src = dst.source();
        if (src.isNull()) return false;
        MObject node = src.node();
        if (!node.hasFn(MFn::kGeometryFilt) || !src.isElement()
            || MFnAttribute(src.attribute()).name() != "outputGeometry")
        {
            head = src;
            break;
        }
        if (std::find(seen.begin(), seen.end(), node) != seen.end()) return false;
        seen.push_back(node);
        MFnDependencyNode fn(node);
        MObject inGeoAttr = fn.attribute("inputGeometry");
        MPlug top = fn.findPlug("input", false).elementByLogicalIndex(src.logicalIndex()).child(inGeoAttr);
        for (MPlug up = top.source(); !up.isNull() && MFnDependencyNode(up.node()).typeName() == "groupParts"; up = top.source())
            top = MFnDependencyNode(up.node()).findPlug("inputGeometry", false);
        units.push_back({top, src, isOzDeformer(fn)});
        dst = top;
    }
    std::reverse(units.begin(), units.end());
    return !units.empty() && !head.isNull();
}

static bool outOfOrder(const std::vector<Unit>& units)
{
    bool ozAbove = false;
    for (const Unit& u : units)
    {
        if (u.oz) ozAbove = true;
        else if (ozAbove) return true;
    }
    return false;
}

// Visible shapes of the bone meshes (tBone.animatedMesh <- shape.worldMesh), once each (a bone of several solvers)
static std::vector<MObject> boneShapes()
{
    std::vector<MObject> shapes;
    for (MItDependencyNodes it(MFn::kPluginDependNode); !it.isDone(); it.next())
    {
        MFnDependencyNode fn(it.thisNode());
        if (fn.typeName() != "tBone") continue;
        const MPlug src = fn.findPlug("animatedMesh", false).source();
        if (src.isNull()) continue;
        MObject shape = src.node();
        if (shape.hasFn(MFn::kMesh) && std::find(shapes.begin(), shapes.end(), shape) == shapes.end())
            shapes.push_back(shape);
    }
    return shapes;
}

std::vector<Stack> plan()
{
    std::vector<Stack> out;
    for (const MObject& shape : boneShapes())
    {
        std::vector<Unit> units;
        MPlug head;
        if (!stackOf(shape, units, head) || !outOfOrder(units)) continue;
        Stack s;
        s.shape = shape;
        s.name  = MFnDependencyNode(shape).name().asChar();
        for (const Unit& u : units) s.order.push_back(MFnDependencyNode(u.bottom.node()).name().asChar());
        out.push_back(s);
    }
    return out;
}

std::vector<std::string> reorder(MDGModifier& mod)
{
    g_idleScheduled = false;   // the next deformer added schedules the next pass
    std::vector<std::string> changed;
    for (const Stack& s : plan())
    {
        std::vector<Unit> units;
        MPlug head;
        if (!stackOf(s.shape, units, head)) continue;
        const MPlug inMesh = MFnDependencyNode(s.shape).findPlug("inMesh", false);

        // the links as they are
        mod.disconnect(head, units.front().top);
        for (size_t i = 0; i + 1 < units.size(); ++i) mod.disconnect(units[i].bottom, units[i + 1].top);
        mod.disconnect(units.back().bottom, inMesh);

        // rig deformers first, Oz deformers last, each group in its order
        std::vector<Unit> sorted;
        for (const Unit& u : units) if (!u.oz) sorted.push_back(u);
        for (const Unit& u : units) if (u.oz) sorted.push_back(u);
        mod.connect(head, sorted.front().top);
        for (size_t i = 0; i + 1 < sorted.size(); ++i) mod.connect(sorted[i].bottom, sorted[i + 1].top);
        mod.connect(sorted.back().bottom, inMesh);

        std::string order;
        for (const Unit& u : sorted) order += std::string(order.empty() ? "" : " -> ") + MFnDependencyNode(u.bottom.node()).name().asChar();
        MGlobal::displayInfo(MString("[fem] bone stack ") + s.name.c_str() + ": " + order.c_str());
        changed.push_back(s.name);
    }
    return changed;
}

void warnOutOfOrder()
{
    for (const Stack& s : plan())
    {
        std::string order;
        for (const std::string& n : s.order) order += (order.empty() ? "" : " -> ") + n;
        MGlobal::displayWarning(MString("[fem] bone ") + s.name.c_str() + ": a rig deformer sits below an Oz deformer (" + order.c_str()
                                + "), the rig depends on the solver. Fix: fem -boneStackOrder");
    }
}

// A deformer added outside a file read (skinCluster, blendShape, deformer...): its connections are made after the node, the
// pass runs on idle
static void onNodeAdded(MObject&, void*)
{
    if (MFileIO::isReadingFile() || MFileIO::isOpeningFile() || MFileIO::isNewingFile() || g_idleScheduled) return;
    g_idleScheduled = true;
    MGlobal::executeCommandOnIdle("if (`exists fem`) fem -boneStackOrder;", false);
}

void installCallbacks()
{
    if (g_addedCb == 0)
        g_addedCb = MDGMessage::addNodeAddedCallback(onNodeAdded, "geometryFilter");
}

void removeCallbacks()
{
    if (g_addedCb != 0)
    {
        MMessage::removeCallback(g_addedCb);
        g_addedCb = 0;
    }
    g_idleScheduled = false;
}

} // namespace oz_bone_stack
