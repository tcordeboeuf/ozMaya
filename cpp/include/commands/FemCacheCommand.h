#pragma once

#include <maya/MPxCommand.h>
#include <maya/MSyntax.h>
#include <maya/MArgDatabase.h>

// Maya command "femCache" (cache command, docs/theory/oz_files.rst): edits the simulation cache of a solver.
// Non-undoable. Target: a tCache (or its transform), a sofaSolverShape / tSolverTransform, the selection, or the default
// solver. The solver must have a tCache (fem -cache).
//   femCache -clear [-timeStart 20 -timeEnd 50]
//   femCache -save "C:/tmp/shot.ozcache" [-timeStart 1 -timeEnd 100]   // also sets tCache.cacheFile (reloaded on open)
//   femCache -load "C:/tmp/shot.ozcache"                               // replaces the cache, sets tCache.cacheFile
//   femCache -query                                                    // cached frames (int array)
//   femCache -memory                                                   // RAM used by the cache (MB)
class FemCacheCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femCache"

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    bool    isUndoable() const override { return false; }
    bool    hasSyntax()  const override { return true; }
};
