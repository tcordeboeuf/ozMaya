#include "FemExportCommand.h"
#include "SofaSolverShapeNode.h"
#include "SolverParamData.h"
#include "SolverOutputData.h"
#include "FemBuilder.h"
#include "LinkData.h"
#include "dll_loader/SOFASolverLoader.h"
#include "dll_loader/OzSimLoader.h"

#include <maya/MAnimControl.h>
#include <maya/MTime.h>
#include <maya/MArgDatabase.h>
#include <maya/MArgList.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MSelectionList.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnPluginData.h>
#include <maya/MGlobal.h>
#include <maya/MFileIO.h>
#include <maya/MPlug.h>
#include <maya/MObject.h>
#include <maya/MString.h>
#include <maya/MStringArray.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// Flags
// ---------------------------------------------------------------------------

#define kFlagFile          "-f"
#define kFlagFileLong      "-file"
#define kFlagSolver        "-s"
#define kFlagSolverLong    "-solver"
#define kFlagBackend       "-b"
#define kFlagBackendLong   "-backend"
#define kFlagSample        "-sf"
#define kFlagSampleLong    "-sampleFrames"

// ---------------------------------------------------------------------------

const char* FemExportCommand::kCommandName = "femExport";

void* FemExportCommand::creator() { return new FemExportCommand(); }

MSyntax FemExportCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagFile,    kFlagFileLong,    MSyntax::kString);
    syntax.addFlag(kFlagSolver,  kFlagSolverLong,  MSyntax::kString);
    syntax.makeFlagMultiUse(kFlagSolver);   // -solver a -solver b: several solvers recorded in one set of frames (.ozrec only)
    syntax.addFlag(kFlagBackend, kFlagBackendLong, MSyntax::kString);
    syntax.addFlag(kFlagSample,  kFlagSampleLong,  MSyntax::kLong);
    return syntax;
}

// ---------------------------------------------------------------------------
// Solver links (tSolverLink): the linked solvers are evaluated with the exported one so that the registry of SOFASolver.dll
// holds their publications; the link colliders themselves are dropped from the study by OzSim.dll
// ---------------------------------------------------------------------------
namespace
{
struct LinkExport
{
    LinkPayload lp;
    int         side = 0;   // 0 = this shape is solverA of the link, 1 = solverB
};

void readLinks(const MObject& shapeObj, std::vector<LinkExport>& out)
{
    MFnDependencyNode fn(shapeObj);
    MPlug arr = fn.findPlug("iLinks", false);
    if (arr.isNull() || !arr.isArray()) return;
    const std::string me = oz_link::nodeIdentity(shapeObj);
    const unsigned int n = arr.numConnectedElements();
    for (unsigned int i = 0; i < n; ++i)
    {
        MObject d = arr.connectionByPhysicalIndex(i).asMObject();
        if (d.isNull() || d.apiType() != MFn::kPluginData) continue;
        MFnPluginData fnData(d);
        if (fnData.typeId() != LinkData::kTypeId) continue;
        const LinkData* ld = static_cast<const LinkData*>(fnData.data());
        if (!ld) continue;
        const LinkPayload& lp = ld->record;
        const int side = (!lp.uuidA.empty() && lp.uuidA == me) ? 0 : ((!lp.uuidB.empty() && lp.uuidB == me) ? 1 : -1);
        if (side < 0 || lp.uuid.empty() || lp.uuidA.empty() || lp.uuidB.empty()) continue;
        bool dup = false;
        for (const LinkExport& l : out) dup = dup || l.lp.uuid == lp.uuid;
        if (dup) continue;
        LinkExport le;
        le.lp   = lp;
        le.side = side;
        out.push_back(std::move(le));
    }
}

// Every sofaSolverShape that takes part in one of the links, the exported one included
void linkedShapes(const MObject& shapeObj, const std::vector<LinkExport>& links, std::vector<MObject>& out)
{
    out.push_back(shapeObj);
    MItDependencyNodes it(MFn::kPluginLocatorNode);
    for (; !it.isDone(); it.next())
    {
        MObject o = it.thisNode();
        if (o == shapeObj) continue;
        if (MFnDependencyNode(o).typeId() != SofaSolverShapeNode::typeId) continue;
        const std::string id = oz_link::nodeIdentity(o);
        for (const LinkExport& l : links)
            if (id == l.lp.uuidA || id == l.lp.uuidB) { out.push_back(o); break; }
    }
}
} // namespace


// ---------------------------------------------------------------------------
// recordSofaScenes — femExport -file x.ozrec: records every call the shapes make to OzSim.dll over the sampled frames
// (docs/theory/ozsim_testing.rst). `recorded` = the shapes to record (order of the -solver flags), one
// file each. The linked solvers that are not recorded are evaluated too: drawn first, then the recorded shapes in order, at
// every frame (guaranteed in batch only: an interactive viewport refresh may evaluate shapes earlier, harmless above the
// start frame). One shape = the single-solver export (linked solvers first, the exported shape last).
// ---------------------------------------------------------------------------

// Refusals of one shape (it must be a sofaSolverShape, at its start frame, without a tCache in playback)
static MStatus checkRecordable(const MObject& shapeObj, SofaSolverShapeNode*& node)
{
    MFnDependencyNode sfn(shapeObj);
    node = dynamic_cast<SofaSolverShapeNode*>(sfn.userNode());
    if (!node)
    {
        MGlobal::displayError(MString("[femExport] ") + sfn.name() + " is not a sofaSolverShape node");
        return MS::kInvalidParameter;
    }

    // Refusal: the recording must start at the start frame (same test as the link export)
    {
        SolverParams sp;
        MPlug spPlug = sfn.findPlug("iSolverParams", false);
        if (!spPlug.isNull())
        {
            MObject spObj = spPlug.asMObject();
            if (!spObj.isNull() && spObj.apiType() == MFn::kPluginData)
            {
                SolverParamData* spd = static_cast<SolverParamData*>(MFnPluginData(spObj).data());
                if (spd) sp = spd->params;
            }
        }
        const int now = (int)std::floor(MAnimControl::currentTime().as(MTime::uiUnit()) + 0.5);
        if (now != sp.start_frame)
        {
            MGlobal::displayError(MString("[femExport] the recording simulates the frames from the start frame. Go to frame ")
                                  + sp.start_frame + " (current " + now + ") and export again");
            return MS::kFailure;
        }
    }

    // Refusal: a tCache in playback would serve frames instead of simulating them
    {
        MPlug cp = sfn.findPlug("iCache", false);
        if (!cp.isNull() && cp.asInt() > 0)
        {
            MString cacheName = "<tCache>";
            MPlug src = cp.source();
            if (!src.isNull()) cacheName = MFnDependencyNode(src.node()).name();
            MGlobal::displayError(MString("[femExport] the solver reads a tCache: set ") + cacheName
                                  + ".cache to 0 to record (the recording simulates the frames)");
            return MS::kFailure;
        }
    }
    return MS::kSuccess;
}

// Frames recorded after the start frame: -sampleFrames, or up to the end of the playback range (.ozrec and .json alike)
static int sampleFramesOf(const MArgDatabase& adb)
{
    int frames = 0;
    if (adb.isFlagSet(kFlagSample))
        adb.getFlagArgument(kFlagSample, 0, frames);
    else
        frames = (int)std::floor(MAnimControl::maxTime().as(MTime::uiUnit()) - MAnimControl::currentTime().as(MTime::uiUnit()));
    return std::max(0, std::min(frames, 20000));
}

static MStatus recordSofaScenes(const std::vector<MObject>& recorded, const std::vector<MString>& paths, int sampleFrames,
                                bool announce)
{
    const size_t nRec = recorded.size();
    if (nRec == 0 || paths.size() != nRec) return MS::kInvalidParameter;

    // Refusals per shape, before anything is evaluated
    std::vector<SofaSolverShapeNode*> nodes(nRec, nullptr);
    for (size_t k = 0; k < nRec; ++k)
    {
        for (size_t j = 0; j < k; ++j)
            if (recorded[j] == recorded[k])
            {
                MGlobal::displayError(MString("[femExport] the solver ") + MFnDependencyNode(recorded[k]).name()
                                      + " is given twice");
                return MS::kInvalidParameter;
            }
        const MStatus cs = checkRecordable(recorded[k], nodes[k]);
        if (cs != MS::kSuccess) return cs;
    }

    // Shapes to draw: the linked solvers that are not recorded first, then the recorded shapes (order of the flags)
    std::vector<std::vector<LinkExport>> links(nRec);
    std::vector<MObject> unrecorded;
    for (size_t k = 0; k < nRec; ++k)
    {
        readLinks(recorded[k], links[k]);
        std::vector<MObject> group;
        linkedShapes(recorded[k], links[k], group);   // group[0] = the recorded shape
        for (size_t g = 1; g < group.size(); ++g)
        {
            bool known = false;
            for (const MObject& r : recorded) known = known || r == group[g];
            for (const MObject& u : unrecorded) known = known || u == group[g];
            if (!known) unrecorded.push_back(group[g]);
        }
    }
    std::vector<MObject> shapes = unrecorded;
    shapes.insert(shapes.end(), recorded.begin(), recorded.end());

    const double t0 = MAnimControl::currentTime().as(MTime::uiUnit());
    auto setTime = [&](double t) { MGlobal::executeCommand(MString("currentTime ") + t); };
    // Pulls oSolved of a shape; true when it holds a valid SolverOutputData
    auto draw = [&](const MObject& sh) -> bool {
        MPlug p = MFnDependencyNode(sh).findPlug("oSolved", false);
        if (p.isNull()) return false;
        MObject d = p.asMObject();
        if (d.isNull() || d.apiType() != MFn::kPluginData) return false;
        MFnPluginData fd(d);
        if (fd.typeId() != SolverOutputData::kTypeId) return false;
        const SolverOutputData* sod = static_cast<const SolverOutputData*>(fd.data());
        return sod && sod->output.valid;
    };
    auto dirty = [&](const MObject& sh) {
        MFnDagNode dn(sh);
        MGlobal::executeCommand(MString("dgdirty \"") + dn.fullPathName() + "\"");
    };

    // Frame S: every shape recomputes, the recorded ones included: the registry then holds the rest publication of both sides of
    // every link before record_begin resets the handles (the JSON exports before this call push frame S out of the registry)
    for (const MObject& sh : shapes) dirty(sh);
    for (const MObject& u : unrecorded) draw(u);
    for (const MObject& r : recorded) draw(r);

    // The registry must hold a rest publication of the other side of every link at frame S (recorded or not)
    {
        const int S = (int)std::floor(t0 + 0.5);
        for (size_t k = 0; k < nRec; ++k)
            for (const LinkExport& l : links[k])
            {
                int n = 0;
                SOFALinkSnapshot s = sofasolver_loader::link_available()
                                     ? sofasolver_loader::link_acquire(l.lp.uuid.c_str(), 1 - l.side, S) : nullptr;
                if (s)
                {
                    n = sofasolver_loader::link_snapshot_count(s);
                    sofasolver_loader::link_release(s);
                }
                if (n <= 0)
                {
                    // name the solver of the other side (its shape is among the drawn ones when it is connected)
                    const std::string& other = l.side == 0 ? l.lp.uuidB : l.lp.uuidA;
                    MString otherName("?");
                    for (const MObject& sh : shapes)
                        if (oz_link::nodeIdentity(sh) == other) otherName = MFnDependencyNode(sh).name();
                    MGlobal::displayError(MString("[femExport] ") + MFnDependencyNode(recorded[k]).name() + ": the linked solver "
                                          + otherName + " published nothing at the start frame " + S + " (link " + l.lp.name.c_str()
                                          + "): it is probably disabled, has no tissue with tets, or failed to evaluate there");
                    return MS::kFailure;
                }
            }
    }

    // Begin every recording; one failure stops the ones already started
    size_t nBegun = 0;
    for (size_t k = 0; k < nRec; ++k)
    {
        MFnDependencyNode sfn(recorded[k]);
        std::string error;   // local to each solver
        MString hostInfo = MString("Maya ") + MGlobal::mayaVersion() + "\nscene: " + MFileIO::currentFile()
                           + "\nshape: " + sfn.name() + "\nsampleFrames: " + sampleFrames;
        if (nodes[k]->beginOzSimRecording(paths[k].asUTF8(), hostInfo.asUTF8(), error) != MS::kSuccess)
        {
            MGlobal::displayError(MString("[femExport] cannot record ") + sfn.name() + " into " + paths[k] + ": " + error.c_str());
            for (size_t j = 0; j < nBegun; ++j)
            {
                OzSimRecordStats st{};
                st.struct_size = (int)sizeof(OzSimRecordStats);
                std::string ignored;
                nodes[j]->endOzSimRecording(st, ignored);
            }
            return MS::kFailure;
        }
        ++nBegun;
    }

    // The first recorded evaluations: the REST capture at S (a rest output is never "valid"), in the order of the flags
    for (const MObject& r : recorded) dirty(r);   // drawn once before record_begin: recompute under the recording
    for (size_t k = 0; k < nRec; ++k) draw(recorded[k]);
    bool ok = true;
    int badFrame = 0;
    size_t badShape = 0;
    for (int j = 1; ok && j <= sampleFrames; ++j)
    {
        setTime(t0 + (double)j);
        for (const MObject& u : unrecorded) draw(u);
        for (size_t k = 0; k < nRec; ++k)
        {
            const bool v = draw(recorded[k]);   // a recorded shape must hold a valid solved output at every frame > S
            if (!v && ok) { ok = false; badFrame = j; badShape = k; }
        }
    }

    // End every recording (also after a failure: all the recordings stop together)
    bool failed = false;
    std::vector<OzSimRecordStats> stats(nRec);
    for (size_t k = 0; k < nRec; ++k)
    {
        stats[k] = OzSimRecordStats{};
        stats[k].struct_size = (int)sizeof(OzSimRecordStats);
        std::string error;   // local to each solver
        const MStatus es = nodes[k]->endOzSimRecording(stats[k], error);
        if (es != MS::kSuccess || stats[k].failed)
        {
            MGlobal::displayError(MString("[femExport] recording of ") + MFnDependencyNode(recorded[k]).name() + " failed: "
                                  + ((stats[k].reason && stats[k].reason[0]) ? stats[k].reason : error.c_str()));
            failed = true;
        }
    }
    setTime(t0);   // not recorded
    if (failed) return MS::kFailure;
    if (!ok)
    {
        MGlobal::displayError(MString("[femExport] ") + MFnDependencyNode(recorded[badShape]).name()
                              + " produced no valid solved data at frame " + (t0 + (double)badFrame) + ": the recording stops there");
        return MS::kFailure;
    }
    for (size_t k = 0; k < nRec; ++k)
        if (stats[k].n_calls == 0)
        {
            MGlobal::displayError(MString("[femExport] ") + MFnDependencyNode(recorded[k]).name()
                                  + " made no call to OzSim.dll: nothing recorded");
            failed = true;
        }
    if (failed) return MS::kFailure;
    if (announce)
        for (size_t k = 0; k < nRec; ++k)
        {
            const OzSimRecordStats& st = stats[k];
            MGlobal::displayInfo(MString("[femExport] recorded ") + sampleFrames + " frames of " + MFnDependencyNode(recorded[k]).name()
                                 + " into " + paths[k] + " (" + (int)st.n_calls + " calls, " + (double)st.n_bytes / (1024.0 * 1024.0) + " MB)"
                                 + ((st.unreplayable && st.reason && st.reason[0]) ? MString(" - not replayable: ") + st.reason : MString("")));
        }
    return MS::kSuccess;
}

// ---------------------------------------------------------------------------
// doIt
// ---------------------------------------------------------------------------
MStatus FemExportCommand::doIt(const MArgList& args)
{
    MStatus      status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status)
    {
        MGlobal::displayError("[femExport] Invalid arguments");
        return status;
    }

    // --- Parse -file (required) ---
    if (!adb.isFlagSet(kFlagFile))
    {
        MGlobal::displayError("[femExport] -file flag is required");
        return MS::kInvalidParameter;
    }
    MString filePath;
    adb.getFlagArgument(kFlagFile, 0, filePath);

    // --- -backend is kept for older scripts: SOFA is the only backend ---
    if (adb.isFlagSet(kFlagBackend))
    {
        MString backend;
        adb.getFlagArgument(kFlagBackend, 0, backend);
        if (backend != "sofa")
        {
            MGlobal::displayError("[femExport] -backend: the only backend is 'sofa'");
            return MS::kInvalidParameter;
        }
    }
    const MTypeId wantedTypeId   = SofaSolverShapeNode::typeId;
    const char*   wantedTypeName = "sofaSolverShape";

    // --- Find the solver shape nodes: every -solver (a solver transform or shape), else the solver of the selection (its solver
    // nodes, its bodies), the default solver, the only one of the scene (fem_builder::resolveSolver). The fallback to the
    // selection / default is made solver by solver: with no -solver there is one resolution with an empty name ---
    std::vector<MString> solverNames;
    {
        const unsigned int nUses = adb.numberOfFlagUses(kFlagSolver);
        for (unsigned int i = 0; i < nUses; ++i)
        {
            MArgList al;
            adb.getFlagArgumentList(kFlagSolver, i, al);
            solverNames.push_back(al.asString(0));
        }
        if (solverNames.empty()) solverNames.push_back(MString());
    }
    std::vector<MObject> shapeObjs;
    {
        MSelectionList active;
        MGlobal::getActiveSelectionList(active);
        MStringArray objects;
        active.getSelectionStrings(objects);
        for (const MString& solverName : solverNames)
        {
            MString xf, sh;
            const MStatus rs = fem_builder::resolveSetSolver(objects, xf, sh, solverName);
            if (rs != MS::kSuccess)
            {
                if (rs == MS::kNotFound) MGlobal::displayError(MString("[femExport] No ") + wantedTypeName + " found in scene");
                return MS::kInvalidParameter;
            }
            MObject obj;
            MSelectionList sel;
            if (sel.add(sh) != MS::kSuccess || sel.getDependNode(0, obj) != MS::kSuccess
                || MFnDependencyNode(obj).typeId() != wantedTypeId)
            {
                MGlobal::displayError(MString("[femExport] ") + sh + " is not a " + wantedTypeName);
                return MS::kInvalidParameter;
            }
            shapeObjs.push_back(obj);
        }
    }
    const bool multi = shapeObjs.size() > 1;

    // --- .ozrec: record the OzSim.dll calls instead of writing the JSON scene. Several solvers: x_<i>.ozrec (i = order of
    // the -solver flags), one set of frames for all; the result is the list of the paths ---
    {
        std::string ext = std::string(filePath.asUTF8());
        ext = ext.size() >= 6 ? ext.substr(ext.size() - 6) : std::string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (ext == ".ozrec")
        {
            const int frames = sampleFramesOf(adb);
            std::vector<MString> paths;
            if (!multi)
                paths.push_back(filePath);
            else
            {
                const std::string full = filePath.asUTF8();
                const std::string stem = full.substr(0, full.size() - 6);
                const std::string tail = full.substr(full.size() - 6);
                for (size_t i = 0; i < shapeObjs.size(); ++i)
                {
                    MString pth;
                    pth.setUTF8((stem + "_" + std::to_string(i) + tail).c_str());
                    paths.push_back(pth);
                }
            }
            const MStatus rs = recordSofaScenes(shapeObjs, paths, frames, true);
            if (rs == MS::kSuccess)
            {
                if (!multi) setResult(filePath);
                else
                {
                    MStringArray res;
                    for (const MString& pth : paths) res.append(pth);
                    setResult(res);
                }
            }
            return rs;
        }
    }

    if (multi)
    {
        MGlobal::displayError("[femExport] several -solver need a .ozrec file (a .json study holds one solver)");
        return MS::kInvalidParameter;
    }
    const MObject shapeObj = shapeObjs[0];

    // --- .json: record the evaluation(s) into a temporary .ozrec, then OzSim.dll writes the study from it. Without
    // -sampleFrames: up to the end of the playback range, as for a .ozrec ---
    {
        if (!oz_sim_loader::study_write_from_record)
        {
            MGlobal::displayError("[femExport] OzSim.dll >= 0.15 is required (study entries)");
            return MS::kFailure;
        }
        const int frames = sampleFramesOf(adb);

        const std::string tmp = std::string(filePath.asUTF8()) + ".tmp.ozrec";
        MString tmpPath;
        tmpPath.setUTF8(tmp.c_str());
        std::error_code ec;
        const MStatus rs = recordSofaScenes(std::vector<MObject>{shapeObj}, std::vector<MString>{tmpPath}, frames, false);
        if (rs != MS::kSuccess)
        {
            std::filesystem::remove(std::filesystem::u8path(tmp), ec);
            return rs;
        }

        OzSimStudyWriteStats stats{};
        stats.struct_size = (int)sizeof(OzSimStudyWriteStats);
        const char* err = nullptr;
        const int rc = oz_sim_loader::study_write_from_record(tmp.c_str(), filePath.asUTF8(), 0, &stats, &err);
        if (rc != OZ_SIM_OK)
        {
            MGlobal::displayError(MString("[femExport] cannot write the study: ") + ((err && err[0]) ? err : "unknown error")
                                  + " (recording kept: " + tmp.c_str() + ")");
            return MS::kFailure;
        }
        std::filesystem::remove(std::filesystem::u8path(tmp), ec);
        char msg[4096];
        std::snprintf(msg, sizeof(msg), "[femExport] Exported (sofa) to '%s' \xE2\x80\x94 %d frames, %d evaluations (%s)",
                      filePath.asUTF8(), frames, (int)stats.n_evaluations, (stats.notes && stats.notes[0]) ? stats.notes : "no note");
        MString m;
        m.setUTF8(msg);
        MGlobal::displayInfo(m);
        setResult(filePath);
        return MS::kSuccess;
    }
}
