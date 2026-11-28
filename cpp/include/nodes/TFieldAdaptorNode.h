#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <string>
#include <vector>

// tFieldAdaptor: links one Maya field to the bodies (tTissue / tCloth) it pushes.
//   <field>.message -> field, outField -> <tTissue|tCloth>.fields[k]
// The node computes nothing: the solver shape reads isNormal and the connection of `field` every frame and evaluates
// the field per substep (MFnField::getForceAtPoint). Fields are live: they never trigger a scene rebuild.
class TFieldAdaptorNode : public MPxNode
{
public:
    TFieldAdaptorNode() = default;
    ~TFieldAdaptorNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    static MObject  aField;      // field / fld       message, input (<field>.message)
    static MObject  aIsNormal;   // isNormal / isn    bool, default false: project the force on the surface normal
    static MObject  aOutField;   // outField / ofd    message, output (-> tTissue.fields[] / tCloth.fields[])

    // Names of the tFieldAdaptor nodes connected to the message array `fieldsAttr` of `node`, by increasing logical
    // index. Reads the plug connections directly (no listHistory).
    static void collectAdaptorNames(const MObject& node, const MObject& fieldsAttr, std::vector<std::string>& out);
};
