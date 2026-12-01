#pragma once

#include <maya/MPxCommand.h>
#include <maya/MSyntax.h>
#include <maya/MArgDatabase.h>
#include <maya/MStringArray.h>
#include <maya/MDGModifier.h>
#include <maya/MDagModifier.h>
#include <maya/MObject.h>
#include <maya/MArgList.h>
#include <memory>
#include <vector>

class FemCommand : public MPxCommand
{
public:
    static const MString kCommandName;

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    MStatus redoIt() override;
    MStatus undoIt() override;
    bool    isUndoable() const override { return m_isUndoable; }
    bool    hasSyntax()  const override { return true; }

private:
    // Undo: MEL commands run in reverse order. Redo: the command runs again from its arguments and the selection it
    // had (the undo put the scene back as it was before the doIt)
    MStringArray m_undoCmds;
    bool m_isUndoable = true;
    struct Arg { char type; MString s; double d; };   // 's' string, 'b' bool, 'i' int, 'd' double (in d)
    std::vector<Arg> m_args;    // arguments of the doIt
    MStringArray m_selection;   // objects of the doIt (given, else the selection) as selection strings (components kept)
    MString m_useSolver;        // -useSolver of the current run ("" = resolved from the objects / default)
    // Solver of a command acting on `objects` (fem_builder::resolveSolver with -useSolver); creates one when the scene has none
    MStatus solverFor(const MStringArray& objects, MDGModifier& mod, MString& xf, MString& sh, MStringArray& created);
    MStatus doSelectSolver(const MArgDatabase& adb);

    // Graph changes done by modifiers (fat bake / retopo, cut seams, deleted cut planes and nodes of fem -remove).
    // New ones for each run: a redo runs the command again.
    std::unique_ptr<MDGModifier>  m_dgMod, m_dgDeleteMod;
    std::unique_ptr<MDagModifier> m_dagDeleteMod;   // DAG nodes deleted by the command: after m_dgDeleteMod
    bool        m_hasDgMod = false;
    MObject     m_bakeOrig, m_bakeMesh;

    // One run of the command (doIt and redoIt); on failure, what it did is rolled back
    MStatus run(const MArgList& args);
    void    resetState();
    MStatus dispatch(const MArgDatabase& adb);

    // Actions per flag
    MStatus doSolver        (const MArgDatabase& adb);
    MStatus doCache         (const MArgDatabase& adb);
    MStatus doSet           (const MArgDatabase& adb);
    MStatus doAttributeOverride(const MArgDatabase& adb);
    MStatus doOverrideAttr  (const MArgDatabase& adb, bool remove);
    MStatus doOverrideController(const MArgDatabase& adb);
    MStatus doOverrideConnect(const MArgDatabase& adb, bool disconnect);
    MStatus doLink          (const MArgDatabase& adb);
    MStatus doUnlink        (const MArgDatabase& adb);
    MStatus doDampingProbe  (const MArgDatabase& adb);
    MStatus doProbeBind     (const MArgDatabase& adb);
    MStatus doProbeCalibrate(const MArgDatabase& adb);
    MStatus doSetRepair     (const MArgDatabase& adb);
    MStatus doOzId          (const MArgDatabase& adb);
    MStatus doBoneStackOrder();
    MStatus doSetFromCollisionSets(const MArgDatabase& adb);
    MStatus doFat           (const MArgDatabase& adb);
    MStatus doCut           (const MArgDatabase& adb);
    MStatus doCutPlane      (const MArgDatabase& adb, int mode);
    MStatus doCutRegions    (const MArgDatabase& adb);
    MStatus doCutSeam       (const MArgDatabase& adb);
    MStatus doFatProject    (const MStringArray& objects, bool autoAttach, int minHits, int backend);
    MStatus doFatAutoAttach (const MArgDatabase& adb);
    MStatus doFatTarget     (const MArgDatabase& adb, bool remove);
    MStatus doFatTargetPrune(const MArgDatabase& adb);
    MStatus doFatRelink     (const MArgDatabase& adb, int side);
    MStatus doFatSculpt     (const MArgDatabase& adb, int action);
    MStatus doRetopo        (const MArgDatabase& adb, int mode, bool fatAlias);
    MStatus doFatProjectInner(const MArgDatabase& adb, bool remove);
    MStatus doFatInnerModel (const MArgDatabase& adb);
    MStatus doFatCreateInner(const MArgDatabase& adb);
    MStatus doTissue        (const MArgDatabase& adb);
    MStatus doCloth         (const MArgDatabase& adb);
    MStatus doBone          (const MArgDatabase& adb);
    MStatus doMaterial      (const MArgDatabase& adb);
    MStatus doCollisionMap  (const MArgDatabase& adb);
    MStatus doFiber         (const MArgDatabase& adb);
    MStatus doRestShape     (const MArgDatabase& adb);
    MStatus doUserTetMesh   (const MArgDatabase& adb);
    MStatus doLineOfAction  (const MArgDatabase& adb);
    MStatus doLineOfActionCurve(const MArgDatabase& adb);
    MStatus doRivetToBone   (const MArgDatabase& adb);
    MStatus doRivetLocator  (const MArgDatabase& adb);
    MStatus doRivetCurveEnds(const MArgDatabase& adb);
    MStatus doRivetLink     (const MArgDatabase& adb);
    MStatus doRivetUpdate   (const MArgDatabase& adb);
    MStatus doAttachment    (const MArgDatabase& adb);
    MStatus doEmbedder      (const MArgDatabase& adb);
    MStatus doConnectField  (const MArgDatabase& adb);
    MStatus doSubtissue     (const MArgDatabase& adb, bool add);
    MStatus doRemove        (const MArgDatabase& adb);
    MStatus doDefaultSolver (const MArgDatabase& adb);
    MStatus doBackend       (const MArgDatabase& adb);
    MStatus doDebugLevel    (const MArgDatabase& adb);
    MStatus doHelp          ();

    // Helpers
    // Resolves the list of objects: provided args first, otherwise the active selection.
    MStatus getObjects(const MArgDatabase& adb, MStringArray& outNames);
};
