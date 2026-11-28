#pragma once

#include <maya/MPxCommand.h>
#include <maya/MSyntax.h>

// Maya command "femQuery": query the FEM rig (clone of the reference query command, same flags, same order rules,
// same validation; reference type names accepted as aliases). Graph walking in FemQuery.h.
//   femQuery -t tTissue;            // tissues of the selected bodies (whole scene if nothing selected)
//   femQuery -m -t tFiber;          // meshes of the bodies that have a fiber
//   femQuery -as -bt tAttachment1;  // body type of the attachment source
// Returns a string array (nothing when nothing is found), -help returns a string. Non-undoable.
class FemQueryCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femQuery"

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    bool    isUndoable() const override { return false; }
    bool    hasSyntax()  const override { return true; }
};
