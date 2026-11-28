#pragma once

#include <maya/MPxCommand.h>
#include <maya/MSyntax.h>

#include <nlohmann/json.hpp>

#include <string>

namespace oz_set_apply { struct SolverSnapshot; }

// The femSetQuery JSON of a compiled solver snapshot (also the "sets" section of femExport). pairA / pairB empty = no
// pairExplain; `error` is filled when -pair cannot be answered.
nlohmann::json setQueryToJson(const oz_set_apply::SolverSnapshot& snap, const std::string& xf, const std::string& shape,
                              const std::string& pairA, const std::string& pairB, std::string& error);

// Maya command "femSetQuery": the collision sets of a solver, compiled the way sofaSolverShape compiles them
// (oz_set_apply::compileSolverSets on the same bodies, one source of truth). Returns one JSON string. Non-undoable.
//   femSetQuery -json;                      // default solver
//   femSetQuery -json tSolverTransform1;    // a solver transform or its sofaSolverShape (also taken from the selection)
//   femSetQuery -json -pair muscleA bone1;  // adds "pairExplain": why the two bodies collide or not
// Bodies are named by their DLL name, their transform (short or full path) or any transform of the body (a fat: inner or outer).
class FemSetQueryCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femSetQuery"

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    bool    isUndoable() const override { return false; }
    bool    hasSyntax()  const override { return true; }
};
