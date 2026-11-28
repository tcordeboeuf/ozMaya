#pragma once

#include <maya/MPxCommand.h>
#include <maya/MSyntax.h>
#include <maya/MArgDatabase.h>

// Maya command "femExport" — records the calls of a sofaSolverShape to OzSim.dll (.ozrec), or writes an OzSim study (.json,
// converted by OzSim.dll from a temporary recording) consumable by ozsim.exe. Non-undoable. Usage:
//   femExport -file "C:/tmp/scene.json"                            // the only sofaSolverShape of the scene (start frame only)
//   femExport -file "C:/tmp/scene.json" -sampleFrames 30           // study of 30 simulated frames
//   femExport -file "C:/tmp/scene.ozrec" -solver sofaSolverShape1  // recording of a specific node
//   femExport -file "C:/tmp/x.ozrec" -solver a -solver b           // several solvers, one set of frames: x_0.ozrec, x_1.ozrec
//                                                                  // (order of the flags); the result is the list of paths
// Several -solver need a .ozrec file. A single -solver (or the selection) behaves as before.
// -backend is still accepted for older scripts, "sofa" only.
class FemExportCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femExport"

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    bool    isUndoable() const override { return false; }
    bool    hasSyntax()  const override { return true; }
};
