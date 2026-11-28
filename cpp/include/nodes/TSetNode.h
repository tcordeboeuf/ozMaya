#pragma once

#include <maya/MPxObjectSet.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPlug.h>
#include <maya/MDataBlock.h>

#include "OzSetRules.h"

// tSet: a collision set (docs/theory/overrides_and_probes.rst). A real Maya object set (MPxObjectSet, registered as
// MPxNode::kObjectSet, not a plain dependency node), so `sets -add`, the Outliner, drag and drop and `select -noExpand`
// work as on any set. It carries a collision rule (text, compiled by OzSetRules) and publishes
// it, plus its direct members, on oSet (SetData) for sofaSolverShape.iSets[k].
//
// Maya pitfalls handled here:
//  - the last member removed does not delete the set (canBeDeleted() is always false);
//  - members are body nodes (tTissue / tFat / tCloth / tBone, through their message) and child tSets: legalConnection
//    refuses meshes, components, any other node and a body already in another tSet (one set per body), so a duplicated
//    mesh never joins a set. A scene read from disk keeps
//    its legacy mesh members (SetRecord.legacyDagMembers) until fem_builder::repairSets converts them;
//  - the membership is read from the connections of the node's own plugs, no other node is evaluated;
//  - `select set` and `setKeyframe set` act on the members: always use `select -noExpand` and plug syntax.
class TSetNode : public MPxObjectSet
{
public:
    TSetNode() = default;
    ~TSetNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;
    bool    canBeDeleted(bool isSrcNode) override;
    MStatus legalConnection(const MPlug& plug, const MPlug& otherPlug, bool asSrc, bool& isLegal) const override;

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;

    // A body is in one tSet only: legalConnection refuses a second set. fem_builder lifts the rule while it converts the
    // mesh members of an old scene (a mesh could be in several sets), then the migration makes them exclusive again.
    static bool    s_allowSharedBodies;

    static MObject aMaster;          // master / mst     hidden, locked by fem_builder on the solver master
    static MObject aEnable;          // enable / en      keyable
    static MObject aPriority;        // priority / pri   keyable
    static MObject aCollisionRule;   // collisionRule / cRl
    static MObject aOverrideRule;    // overrideRule / oRl   "@name ..." tAttributeOverride of the solver (locked on the master)
    static MObject aDampingRule;     // dampingRule / dRl    "@name ..." tDampingProbe of the solver (locked on the master)
    static MObject aOutSet;          // oSet / oSt       SetData, not storable, not writable, hidden
    static MObject aOutSetInfo;      // oSetInfo / oSi   text dump of the same record (tests and diagnostics: getAttr cannot
                                     //                  print a SetData), not storable, not writable, hidden, evaluated on demand
};
