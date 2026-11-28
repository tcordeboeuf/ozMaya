#include "OzOverrideController.h"
#include "OzDriverRules.h"
#include "TOverrideControllerNode.h"
#include "TAttributeOverrideNode.h"
#include "TDampingProbeNode.h"
#include "TSetNode.h"

#include <maya/MFileIO.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MGlobal.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MNodeMessage.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MStringArray.h>

#include <climits>
#include <set>

namespace oz_override_controller
{

static MCallbackId g_renameCb = 0;
static bool        g_busy     = false;   // the callbacks never re-enter

// Name of a node as the rules cite it: namespace-qualified, no leading ':'
static std::string absoluteNameOf(const MObject& node)
{
    std::string n = MFnDependencyNode(node).absoluteName().asChar();
    if (!n.empty() && n[0] == ':') n.erase(0, 1);
    return n;
}

std::string aliasBase(const std::string& nodeName)
{
    const size_t colon = nodeName.rfind(':');
    std::string s = colon == std::string::npos ? nodeName : nodeName.substr(colon + 1);
    for (char& c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) c = '_';
    if (s.empty()) s = "override";
    if (s[0] >= '0' && s[0] <= '9') s = "o" + s;
    return s;
}

static std::string elementName(unsigned int index) { return "overrideWeight[" + std::to_string(index) + "]"; }

std::string uniqueAlias(const MObject& controller, const std::string& base, unsigned int selfIndex)
{
    MFnDependencyNode fn(controller);
    std::set<std::string> taken;
    MStringArray list;
    fn.getAliasList(list);
    // the alias of the element itself does not count (a rename that keeps its name keeps its alias)
    std::string self;
    if (selfIndex != UINT_MAX)
        self = fn.plugsAlias(MPlug(controller, TOverrideControllerNode::aOverrideWeight).elementByLogicalIndex(selfIndex)).asChar();
    for (unsigned int i = 0; i + 1 < list.length(); i += 2)
        if (self.empty() || std::string(list[i].asChar()) != self) taken.insert(list[i].asChar());
    std::string candidate = base;
    for (int n = 1; taken.count(candidate) || fn.hasAttribute(candidate.c_str()); ++n)
        candidate = base + "_" + std::to_string(n);
    return candidate;
}

std::vector<Slot> slotsOf(const MObject& overrideNode)
{
    std::vector<Slot> slots;
    MPlugArray dsts;
    MFnDependencyNode(overrideNode).findPlug("message", false).connectedTo(dsts, false, true);
    for (unsigned int i = 0; i < dsts.length(); ++i)
        if (dsts[i].attribute() == TOverrideControllerNode::aOverrideNode && dsts[i].isElement())
            slots.push_back({dsts[i].node(), dsts[i].logicalIndex()});
    return slots;
}

int elementOf(const MObject& controller, const MObject& overrideNode)
{
    for (const Slot& s : slotsOf(overrideNode))
        if (s.controller == controller) return (int)s.index;
    return -1;
}

std::string aliasOf(const MObject& controller, unsigned int index)
{
    MPlug el = MPlug(controller, TOverrideControllerNode::aOverrideWeight).elementByLogicalIndex(index);
    return MFnDependencyNode(controller).plugsAlias(el).asChar();
}

std::string refreshAlias(const MObject& controller, unsigned int index, const MObject& overrideNode)
{
    MFnDependencyNode fn(controller);
    MPlug el = MPlug(controller, TOverrideControllerNode::aOverrideWeight).elementByLogicalIndex(index);
    const std::string desired = uniqueAlias(controller, aliasBase(MFnDependencyNode(overrideNode).name().asChar()), index);
    const std::string current = fn.plugsAlias(el).asChar();
    if (current == desired) return current;
    const MString name = elementName(index).c_str();
    if (!current.empty()) fn.setAlias(current.c_str(), name, el, false);
    fn.setAlias(desired.c_str(), name, el, true);
    return desired;
}

// ---- rename ----

// Every tSet of the scene: the rule `dampingRule` (probes) or `overrideRule` rewritten from oldName to newName
static void rewriteRules(bool probe, const std::string& oldName, const std::string& newName)
{
    for (MItDependencyNodes it(MFn::kPluginObjectSet); !it.isDone(); it.next())
    {
        const MObject node = it.thisNode();
        MFnDependencyNode fn(node);
        if (fn.typeId() != TSetNode::typeId) continue;
        MPlug plug = fn.findPlug(probe ? TSetNode::aDampingRule : TSetNode::aOverrideRule, false);
        if (plug.isNull()) continue;
        const std::string rule = plug.asString().asChar();
        if (rule.find('@') == std::string::npos) continue;
        int changed = 0;
        const std::string rewritten = oz_driver::renameInRule(absoluteNameOf(node), rule, oldName, newName, &changed);
        if (changed > 0) plug.setString(rewritten.c_str());
    }
}

static bool isProbeTransform(const MObject& node)
{
    if (!node.hasFn(MFn::kTransform)) return false;
    MFnDagNode dag(node);
    for (unsigned int i = 0; i < dag.childCount(); ++i)
        if (MFnDependencyNode(dag.child(i)).typeId() == TDampingProbeNode::typeId) return true;
    return false;
}

// Name changed (also fired by the undo / redo of a rename, with the names swapped): the state is rebuilt from the current
// names, so applying it twice is harmless. Not during a file read (the file is consistent, the names of a reference or an
// import are decided by Maya).
static void onNameChanged(MObject& node, const MString& prevName, void*)
{
    if (g_busy || MFileIO::isReadingFile() || MFileIO::isNewingFile()) return;
    if (!node.hasFn(MFn::kDependencyNode)) return;
    const bool isOverride = MFnDependencyNode(node).typeId() == TAttributeOverrideNode::typeId;
    if (!isOverride && !isProbeTransform(node)) return;

    g_busy = true;
    const std::string newName = absoluteNameOf(node);
    std::string oldName = prevName.asChar();
    // prevName carries its namespace ("ns1:bar"; "baz" is in the root namespace), also when it comes from an undo
    if (!oldName.empty() && oldName[0] == ':') oldName.erase(0, 1);
    if (isOverride)
        for (const Slot& s : slotsOf(node))
            refreshAlias(s.controller, s.index, node);
    if (oldName != newName)
        rewriteRules(!isOverride, oldName, newName);
    g_busy = false;
}

// ---- delete ----

// The override is about to be deleted: its elements (value, animation, alias, owner) go with it. The commands run in the modifier
// of the delete, so one undo brings the node, its connections and all of this back.
void onOverrideAboutToDelete(MObject& node, MDGModifier& modifier, void*)
{
    if (g_busy || MFileIO::isReadingFile() || MFileIO::isNewingFile()) return;
    MString cmd;
    for (const Slot& s : slotsOf(node))
    {
        if (!s.controller.hasFn(MFn::kDagNode)) continue;
        const MString ctrl = MFnDagNode(s.controller).fullPathName();
        const MString weight = ctrl + "." + elementName(s.index).c_str();
        const MString owner = ctrl + ".overrideNode[" + s.index + "]";
        const std::string alias = aliasOf(s.controller, s.index);
        cmd += MString("{ string $c[] = `listConnections -source true -destination false -type animCurve \"") + weight
             + "\"`; if (size($c) > 0) delete $c; }\n";
        if (!alias.empty())
            cmd += MString("catchQuiet(`aliasAttr -remove \"") + ctrl + "." + alias.c_str() + "\"`);\n";
        cmd += MString("catchQuiet(`removeMultiInstance -break true \"") + weight + "\"`);\n";
        cmd += MString("catchQuiet(`removeMultiInstance -break true \"") + owner + "\"`);\n";
    }
    if (cmd.length() > 0) modifier.commandToExecute(cmd);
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

} // namespace oz_override_controller
