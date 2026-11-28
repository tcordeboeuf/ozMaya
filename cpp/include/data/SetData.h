#pragma once

#include <maya/MPxData.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MObjectHandle.h>
#include "OzSetRules.h"

#include <string>
#include <vector>

// What a tSet publishes on its oSet plug: its own values plus its direct members, as read from the connections of the
// set (no other node is evaluated). The solver turns the records of all its sets into oz_sets::SetIn (OzSetApply, 1b).
struct SetRecord
{
    MObjectHandle self;                  // the tSet node
    std::string name;                    // namespace-qualified, no leading ':' (MFnDependencyNode::absoluteName() minus ':')
    bool master = false, enable = true;
    int priority = 0;
    std::string rule;                    // collisionRule
    std::string overrideRule;            // "@name ..." tAttributeOverride cited by name (OzDriverRules); ignored on the master
    std::string dampingRule;             // "@name ..." tDampingProbe cited by name; ignored on the master
    std::vector<MObjectHandle> members;  // transforms of the bodies (from the body nodes, plus legacy DAG members), deduplicated
    struct BodyNode { MObjectHandle node, transform; };
    std::vector<BodyNode> bodyNodes;     // DN members tTissue / tFat / tCloth / tBone and the transform each one stands for
    std::vector<MObjectHandle> children; // DN members of type tSet
    int componentMembers = 0;            // refused / ignored component members (diagnostic)
    int foreignDnMembers = 0;            // DN members that are neither tSet nor body nodes (diagnostic)
    int legacyDagMembers = 0;            // whole DAG objects (meshes) still in the set, from a scene of before the body nodes
};

// MPxData carrying a SetRecord in the Maya DG (tSet.oSet -> sofaSolverShape.iSets[k]).
// Same pattern as GeoData: pure transport, serialization is a no-op (transient data, never stored).
class SetData : public MPxData
{
public:
    SetData() = default;
    ~SetData() override = default;

    MStatus         readASCII(const MArgList& args, unsigned int& lastParsedIndex) override;
    MStatus         readBinary(std::istream& in, unsigned int length) override;
    MStatus         writeASCII(std::ostream& out) override;
    MStatus         writeBinary(std::ostream& out) override;
    void            copy(const MPxData& other) override;
    MTypeId         typeId() const override;
    MString         name() const override;

    static void*    creator();

    static MTypeId  kTypeId;
    static MString  kTypeName;

    SetRecord record;
};
