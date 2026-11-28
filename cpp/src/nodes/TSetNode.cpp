#include "TSetNode.h"
#include "SetData.h"
#include "OzSetApply.h"

#include <maya/MDagPath.h>
#include <maya/MFnAttribute.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnStringData.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MDataHandle.h>
#include <maya/MFileIO.h>
#include <maya/MGlobal.h>
#include <maya/MObjectHandle.h>
#include <maya/MPlugArray.h>

#include <cstdio>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

MTypeId TSetNode::typeId   = MTypeId(0x0012771B);
MString TSetNode::typeName = "tSet";

MObject TSetNode::aMaster;
MObject TSetNode::aEnable;
MObject TSetNode::aPriority;
MObject TSetNode::aCollisionRule;
MObject TSetNode::aOverrideRule;
MObject TSetNode::aDampingRule;
MObject TSetNode::aOutSet;
MObject TSetNode::aOutSetInfo;
bool    TSetNode::s_allowSharedBodies = false;

namespace
{
// Transform designated by a whole-object source plug (instObjGroups[i] of a transform or of a shape). A shape is
// normalized to its parent transform (instance i of the shape under its i-th parent).
MObject transformOfMember(const MPlug& src)
{
    MObject node = src.node();
    if (!node.hasFn(MFn::kDagNode))
        return MObject::kNullObj;
    if (node.hasFn(MFn::kTransform))
        return node;
    MFnDagNode fnDag(node);
    unsigned int idx = src.isElement() ? src.logicalIndex() : 0;
    if (idx >= fnDag.parentCount())
        idx = 0;
    return fnDag.parent(idx);
}

bool sourceAttrIs(const MPlug& src, const char* longName)
{
    return MFnAttribute(src.attribute()).name() == longName;
}

// Node types that stand for a body in a set: their message goes to dnSetMembers (the Outliner shows their icon)
bool isBodyNodeType(const MString& type)
{
    return type == "tTissue" || type == "tFat" || type == "tCloth" || type == "tBone";
}

MObject sourceNodeOf(const MObject& node, const char* attr)
{
    const MPlug plug = MFnDependencyNode(node).findPlug(attr, false);
    if (plug.isNull())
        return MObject::kNullObj;
    MPlugArray sources;
    plug.connectedTo(sources, true, false);
    return sources.length() > 0 ? sources[0].node() : MObject::kNullObj;
}

// Transform a body node stands for, from the connections only (no node is evaluated): a tFat its inner
// (iInnerMatrix <- worldMatrix), the others the mesh of the tGeo up their iGeo chain (tGeo.iNeutralMesh <- worldMatrix)
MObject transformOfBodyNode(const MObject& node)
{
    MObject xform;
    if (MFnDependencyNode(node).typeName() == "tFat")
        xform = sourceNodeOf(node, "iInnerMatrix");
    else
    {
        MObject cur = node;
        for (int guard = 0; guard < 16 && !cur.isNull(); ++guard)
        {
            if (MFnDependencyNode(cur).typeName() == "tGeo")
            {
                xform = sourceNodeOf(cur, "iNeutralMesh");
                break;
            }
            cur = sourceNodeOf(cur, "iGeo");
        }
    }
    return (!xform.isNull() && xform.hasFn(MFn::kTransform)) ? xform : MObject::kNullObj;
}

// Text dump of a record, one "key=value" per line, lists separated by ';' (a DAG path contains '|'): what oSetInfo prints. Members are full DAG
// paths of the transforms, children are namespace-qualified names (same form as SetRecord.name).
std::string describeRecord(const SetRecord& rec)
{
    auto num = [](double v) { char b[48]; std::snprintf(b, sizeof(b), "%g", v); return std::string(b); };
    std::string out;
    out += "name=" + rec.name + "\n";
    out += std::string("master=") + (rec.master ? "1" : "0") + "\n";
    out += std::string("enable=") + (rec.enable ? "1" : "0") + "\n";
    out += "priority=" + std::to_string(rec.priority) + "\n";
    out += "members=";
    bool first = true;
    for (const MObjectHandle& h : rec.members)
    {
        MDagPath path;
        if (!h.isValid() || !MDagPath::getAPathTo(h.object(), path)) continue;
        out += (first ? "" : ";") + std::string(path.fullPathName().asChar());
        first = false;
    }
    out += "\nbodyNodes=";
    first = true;
    for (const SetRecord::BodyNode& b : rec.bodyNodes)
    {
        if (!b.node.isValid()) continue;
        std::string n = MFnDependencyNode(b.node.object()).absoluteName().asChar();
        if (!n.empty() && n[0] == ':') n.erase(0, 1);
        out += (first ? "" : ";") + n;
        first = false;
    }
    out += "\nchildren=";
    first = true;
    for (const MObjectHandle& h : rec.children)
    {
        if (!h.isValid()) continue;
        std::string n = MFnDependencyNode(h.object()).absoluteName().asChar();
        if (!n.empty() && n[0] == ':') n.erase(0, 1);
        out += (first ? "" : ";") + n;
        first = false;
    }
    out += "\ncomponentMembers=" + std::to_string(rec.componentMembers) + "\n";
    out += "foreignDnMembers=" + std::to_string(rec.foreignDnMembers) + "\n";
    out += "legacyDagMembers=" + std::to_string(rec.legacyDagMembers) + "\n";
    out += "rule=" + rec.rule + "\n";
    out += "overrideRule=" + rec.overrideRule + "\n";
    out += "dampingRule=" + rec.dampingRule + "\n";
    return out;
}
}

void* TSetNode::creator() { return new TSetNode(); }

// A set that loses its last member is normally deleted by Maya. A tSet legitimately stays empty (a set only cited by a
// rule), so it is never deleted this way (an explicit `delete` still works).
bool TSetNode::canBeDeleted(bool) { return false; }

// Only body nodes (tTissue / tFat / tCloth / tBone) and child tSets are members: a mesh, a component (it would insert
// groupId / groupParts in the history of the mesh) or any other node is refused, so a duplicated mesh never joins a set.
// A scene read from disk keeps its legacy mesh members: fem_builder converts them to body nodes once the file is open.
MStatus TSetNode::legalConnection(const MPlug& plug, const MPlug& otherPlug, bool asSrc, bool& isLegal) const
{
    if (asSrc)
        return MS::kUnknownParameter;
    const bool reading = MFileIO::isReadingFile();
    if (plug.attribute() == MPxObjectSet::dagSetMembers)
    {
        if (reading && MFnAttribute(otherPlug.attribute()).name() != "objectGroups")
            return MS::kUnknownParameter;
        isLegal = false;
        if (!reading)
            MGlobal::displayWarning(MString("[collision sets] ") + otherPlug.name() + " refused by " + MFnDependencyNode(thisMObject()).name()
                                    + ": a collision set holds body nodes (tTissue, tFat, tCloth, tBone) and tSets, not meshes"
                                      " (FEM > Collision Sets > Add to Set takes the body node of a mesh)");
        return MS::kSuccess;
    }
    if (plug.attribute() == MPxObjectSet::DNSetMembers)
    {
        if (reading)
            return MS::kUnknownParameter;   // never dropped while a file is read: compute counts it (foreignDnMembers)
        const MString type = MFnDependencyNode(otherPlug.node()).typeName();
        isLegal = sourceAttrIs(otherPlug, "message") && (type == typeName || isBodyNodeType(type));
        if (!isLegal)
        {
            MGlobal::displayWarning(MString("[collision sets] ") + otherPlug.name() + " refused by " + MFnDependencyNode(thisMObject()).name()
                                    + ": only tTissue, tFat, tCloth, tBone and tSet nodes can be members");
            return MS::kSuccess;
        }
        // a body is in one set only: it has to leave its set first (FEM > Collision Sets > Add to Set moves it)
        if (type != typeName && !s_allowSharedBodies)
        {
            MPlugArray holders;
            otherPlug.connectedTo(holders, false, true);
            for (unsigned int i = 0; i < holders.length(); ++i)
            {
                const MObject holder = holders[i].node();
                if (holder == thisMObject() || MFnDependencyNode(holder).typeId() != typeId
                    || holders[i].attribute() != MPxObjectSet::DNSetMembers)
                    continue;
                isLegal = false;
                MGlobal::displayWarning(MString("[collision sets] ") + MFnDependencyNode(otherPlug.node()).name() + " is already in "
                                        + MFnDependencyNode(holder).name() + ": a body is in one set only (FEM > Collision Sets > Add to Set moves it)");
                break;
            }
        }
        return MS::kSuccess;
    }
    return MS::kUnknownParameter;
}

MStatus TSetNode::compute(const MPlug& plug, MDataBlock& data)
{
    const bool wantInfo = plug.attribute() == aOutSetInfo;
    if (plug.attribute() != aOutSet && !wantInfo)
        return MS::kUnknownParameter;

    MStatus status;
    const MObject thisNode = thisMObject();
    SetRecord rec;
    rec.self = MObjectHandle(thisNode);

    // Absolute name without the leading ':' ("crea1:muscles"): OzSetRules resolves names relative to namespaces
    rec.name = MFnDependencyNode(thisNode).absoluteName().asChar();
    if (!rec.name.empty() && rec.name[0] == ':')
        rec.name.erase(0, 1);

    // Values through the datablock (keyed values are evaluated at the solver time)
    rec.master   = data.inputValue(aMaster).asBool();
    rec.enable   = data.inputValue(aEnable).asBool();
    rec.priority = data.inputValue(aPriority).asInt();
    rec.rule     = data.inputValue(aCollisionRule).asString().asChar();
    rec.overrideRule = data.inputValue(aOverrideRule).asString().asChar();
    rec.dampingRule  = data.inputValue(aDampingRule).asString().asChar();
    // Body transforms, deduplicated (hash first, handle comparison on a hash hit)
    std::unordered_set<unsigned int> seenHash;
    auto addMember = [&](const MObject& xform) {
        const MObjectHandle h(xform);
        if (!seenHash.insert(h.hashCode()).second)
            for (const MObjectHandle& m : rec.members)
                if (m == h) return;
        rec.members.push_back(h);
    };

    // Legacy DAG members (a scene of before the body nodes, until fem_builder converts it): the connections of
    // dagSetMembers, normalized to the transform
    {
        MPlug dagPlug(thisNode, MPxObjectSet::dagSetMembers);
        const unsigned int nConnected = dagPlug.numConnectedElements();
        for (unsigned int i = 0; i < nConnected; ++i)
        {
            MPlug element = dagPlug.connectionByPhysicalIndex(i, &status);
            if (!status)
                continue;
            MPlugArray sources;
            element.connectedTo(sources, true, false);
            for (unsigned int s = 0; s < sources.length(); ++s)
            {
                const MPlug& src = sources[s];
                // anything but a whole object (instObjGroups[i]) is a component or an unknown source: ignored
                if (!sourceAttrIs(src, "instObjGroups"))
                {
                    ++rec.componentMembers;
                    continue;
                }
                MObject xform = transformOfMember(src);
                if (xform.isNull())
                {
                    ++rec.componentMembers;
                    continue;
                }
                ++rec.legacyDagMembers;
                addMember(xform);
            }
        }
    }

    // DN members: the message of a tSet is a child, a body node stands for its transform, any other node is counted
    {
        MPlug dnPlug(thisNode, MPxObjectSet::DNSetMembers);
        const unsigned int nConnected = dnPlug.numConnectedElements();
        for (unsigned int i = 0; i < nConnected; ++i)
        {
            MPlug element = dnPlug.connectionByPhysicalIndex(i, &status);
            if (!status)
                continue;
            MPlugArray sources;
            element.connectedTo(sources, true, false);
            for (unsigned int s = 0; s < sources.length(); ++s)
            {
                const MPlug& src = sources[s];
                MObject node = src.node();
                const MFnDependencyNode fnSrc(node);
                if (!sourceAttrIs(src, "message"))
                    ++rec.foreignDnMembers;
                else if (fnSrc.typeId() == typeId)
                    rec.children.push_back(MObjectHandle(node));
                else if (isBodyNodeType(fnSrc.typeName()))
                {
                    // a body node not wired to its mesh still counts as a member, it matches no body
                    const MObject xform = transformOfBodyNode(node);
                    rec.bodyNodes.push_back({MObjectHandle(node), xform.isNull() ? MObjectHandle() : MObjectHandle(xform)});
                    if (!xform.isNull())
                        addMember(xform);
                }
                else
                    ++rec.foreignDnMembers;
            }
        }
    }

    if (wantInfo)
    {
        data.outputValue(aOutSetInfo).setString(MString(describeRecord(rec).c_str()));
        data.setClean(plug);
        return MS::kSuccess;
    }

    MFnPluginData fnOut;
    MObject outObj = fnOut.create(SetData::kTypeId, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    SetData* out = static_cast<SetData*>(fnOut.data(&status));
    CHECK_MSTATUS_AND_RETURN_IT(status);
    out->record = std::move(rec);

    data.outputValue(aOutSet).setMPxData(out);
    data.setClean(plug);
    return MS::kSuccess;
}

MStatus TSetNode::initialize()
{
    MFnNumericAttribute fnNum;
    MFnEnumAttribute    fnEnum;
    MFnTypedAttribute   fnTyped;
    MStatus             status;

    // The membership plugs of MPxObjectSet are statics filled by Maya at registration: they must exist here
    if (MPxObjectSet::dagSetMembers.isNull() || MPxObjectSet::DNSetMembers.isNull())
    {
        MGlobal::displayError("[FEMSolver] tSet: MPxObjectSet membership attributes are not available");
        return MS::kFailure;
    }

    // master: the root set of a solver (<xf>_ozMaster). Hidden; fem_builder locks it with setAttr -lock 1
    aMaster = fnNum.create("master", "mst", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaster));

    // enable: a disabled set is ignored (its rule), its children stay active
    aEnable = fnNum.create("enable", "en", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aEnable));

    // priority: breaks the tie between two sets of the same depth
    aPriority = fnNum.create("priority", "pri", MFnNumericData::kInt, 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPriority));

    {
        MFnStringData fnStr;
        MObject defaultRule = fnStr.create("");
        aCollisionRule = fnTyped.create("collisionRule", "cRl", MFnData::kString, defaultRule, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true); fnTyped.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisionRule));

        // overrideRule / dampingRule: tokens "@name" (tAttributeOverride / tDampingProbe of the solver), own parser
        // (OzDriverRules). The master is a locked container: fem_builder locks both and the solver ignores them there.
        aOverrideRule = fnTyped.create("overrideRule", "oRl", MFnData::kString, defaultRule, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true); fnTyped.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOverrideRule));

        aDampingRule = fnTyped.create("dampingRule", "dRl", MFnData::kString, defaultRule, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true); fnTyped.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aDampingRule));
    }

    // oSet: record of the set (values + direct members) for sofaSolverShape.iSets[k]
    aOutSet = fnTyped.create("oSet", "oSt", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutSet));

    // oSetInfo: the same record as text. getAttr cannot print a SetData, so the tests and the diagnostics read this one.
    {
        MFnStringData fnStr;
        MObject emptyText = fnStr.create("");
        aOutSetInfo = fnTyped.create("oSetInfo", "oSi", MFnData::kString, emptyText, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutSetInfo));
    }

    // Every input, membership included, dirties oSet. A child's attribute does not dirty its parent: the solver
    // reads one oSet per set (flat wiring), never a chain.
    std::vector<MObject> inputs = {aMaster, aEnable, aPriority, aCollisionRule, aOverrideRule, aDampingRule,
                                   MPxObjectSet::dagSetMembers, MPxObjectSet::DNSetMembers};
    for (const MObject& in : inputs)
    {
        CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(in, aOutSet));
        CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(in, aOutSetInfo));
    }

    return MS::kSuccess;
}
