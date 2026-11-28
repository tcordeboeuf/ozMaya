#pragma once

#include <maya/MDGModifier.h>
#include <maya/MFileIO.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MNodeMessage.h>
#include <maya/MObject.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>

// Driver nodes (tLineOfAction, tSolverRunup, tOverrideController): deleting a driver means its behavior is no longer
// wanted, but Maya leaves the last driven value on a disconnected numeric plug (a rest shape weight stuck at 1, an override
// weight still active). Before the delete, each numeric plug the driver feeds is disconnected and set back to its default
// (a compound: each numeric child). The edits go into the modifier of the delete, so its undo restores the connection and
// the value. Plugin data inputs are not touched: their receivers ignore a disconnected element.
namespace oz_delete_reset
{

inline bool resetNumeric(const MPlug& plug, MDGModifier& modifier)
{
    const MObject attr = plug.attribute();
    if (attr.hasFn(MFn::kNumericAttribute))
    {
        // getDefault(double&) only holds for floating types: a bool or an integer default is read with its own type
        MFnNumericAttribute fnNum(attr);
        switch (fnNum.unitType())
        {
        case MFnNumericData::kBoolean:
        {
            bool def = false;
            if (fnNum.getDefault(def) == MS::kSuccess) modifier.newPlugValueBool(plug, def);
            break;
        }
        case MFnNumericData::kByte:
        case MFnNumericData::kChar:
        case MFnNumericData::kShort:
        case MFnNumericData::kInt:
        {
            int def = 0;
            if (fnNum.getDefault(def) == MS::kSuccess) modifier.newPlugValueInt(plug, def);
            break;
        }
        case MFnNumericData::kFloat:
        case MFnNumericData::kDouble:
        {
            double def = 0.0;
            if (fnNum.getDefault(def) == MS::kSuccess) modifier.newPlugValueDouble(plug, def);
            break;
        }
        default:
            break;   // other types (several values, address): left as they are
        }
        return true;
    }
    if (attr.hasFn(MFn::kCompoundAttribute))
    {
        bool any = false;
        for (unsigned int c = 0; c < plug.numChildren(); ++c)
            any = resetNumeric(plug.child(c), modifier) || any;
        return any;
    }
    return false;
}

inline void onAboutToDelete(MObject& node, MDGModifier& modifier, void*)
{
    if (MFileIO::isReadingFile() || MFileIO::isNewingFile() || MFileIO::isOpeningFile()) return;
    MPlugArray outs;
    MFnDependencyNode(node).getConnections(outs);
    for (unsigned int i = 0; i < outs.length(); ++i)
    {
        MPlugArray dsts;
        outs[i].connectedTo(dsts, false, true);
        for (unsigned int d = 0; d < dsts.length(); ++d)
        {
            if (dsts[d].node() == node) continue;
            const MObject attr = dsts[d].attribute();
            if (!attr.hasFn(MFn::kNumericAttribute) && !attr.hasFn(MFn::kCompoundAttribute)) continue;
            modifier.disconnect(outs[i], dsts[d]);
            resetNumeric(dsts[d], modifier);
        }
    }
}

// postConstructor of a driver node; the id is removed by the destructor
inline MCallbackId install(MObject node)
{
    return MNodeMessage::addNodeAboutToDeleteCallback(node, onAboutToDelete, nullptr);
}

} // namespace oz_delete_reset
