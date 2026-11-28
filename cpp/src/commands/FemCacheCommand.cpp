#include "FemCacheCommand.h"
#include "TCacheNode.h"
#include "SofaSolverShapeNode.h"
#include "TSolverTransformNode.h"
#include "FemGlobals.h"
#include "FemBuilder.h"
#include "OzSolverDeps.h"
#include "dll_loader/OzSimLoader.h"

#include <maya/MGlobal.h>
#include <maya/MSelectionList.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnDagNode.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MIntArray.h>
#include <maya/MStringArray.h>
#include <maya/MObjectHandle.h>
#include <maya/MItDependencyNodes.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

#define kFlagClear        "-c"
#define kFlagClearLong    "-clear"
#define kFlagSave         "-s"
#define kFlagSaveLong     "-save"
#define kFlagLoad         "-l"
#define kFlagLoadLong     "-load"
#define kFlagStart        "-ts"
#define kFlagStartLong    "-timeStart"
#define kFlagEnd          "-te"
#define kFlagEndLong      "-timeEnd"
#define kFlagQuery        "-q"
#define kFlagQueryLong    "-query"
#define kFlagMemory       "-mem"
#define kFlagMemoryLong   "-memory"
#define kFlagDownstream   "-ds"
#define kFlagDownstreamLong "-downstream"
#define kFlagStale        "-us"
#define kFlagStaleLong    "-upstreamStale"
#define kFlagSourceFile   "-sf"
#define kFlagSourceFileLong "-sourceFile"
#define kFlagAvailable    "-av"
#define kFlagAvailableLong "-available"
#define kFlagHelp         "-h"
#define kFlagHelpLong     "-help"

const char* FemCacheCommand::kCommandName = "femCache";

void* FemCacheCommand::creator() { return new FemCacheCommand(); }

MSyntax FemCacheCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagClear,  kFlagClearLong);
    syntax.addFlag(kFlagSave,   kFlagSaveLong,  MSyntax::kString);
    syntax.addFlag(kFlagLoad,   kFlagLoadLong,  MSyntax::kString);
    syntax.addFlag(kFlagStart,  kFlagStartLong, MSyntax::kDouble);
    syntax.addFlag(kFlagEnd,    kFlagEndLong,   MSyntax::kDouble);
    syntax.addFlag(kFlagQuery,  kFlagQueryLong);
    syntax.addFlag(kFlagMemory, kFlagMemoryLong);
    syntax.addFlag(kFlagDownstream, kFlagDownstreamLong);
    syntax.addFlag(kFlagStale,  kFlagStaleLong);
    syntax.addFlag(kFlagSourceFile, kFlagSourceFileLong);
    syntax.addFlag(kFlagAvailable, kFlagAvailableLong);
    syntax.addFlag(kFlagHelp,   kFlagHelpLong);
    syntax.setObjectType(MSyntax::kStringObjects, 0, 1);
    syntax.useSelectionAsDefault(false);
    syntax.enableQuery(false);
    syntax.enableEdit(false);
    return syntax;
}

namespace {
    const char* kHelp =
        "femCache [flags] [<tCache> | <solver>]\n"
        "  -c   -clear              Clears the simulation cache (frames in [-timeStart, -timeEnd]).\n"
        "  -s   -save <file>        Saves the cache (frames in [-timeStart, -timeEnd]) and sets tCache.cacheFile.\n"
        "  -l   -load <file>        Replaces the cache with the file content and sets tCache.cacheFile.\n"
        "  -ts  -timeStart <float>  Start frame of the clear / save (default: -infinity).\n"
        "  -te  -timeEnd <float>    End frame of the clear / save (default: infinity).\n"
        "  -q   -query              Returns the cached frames.\n"
        "  -sf  -sourceFile         With -query: the file the cache is based on (last load / save), empty for a RAM or\n"
        "                           detached cache.\n"
        "  -mem -memory             Returns the RAM used by the cache (MB).\n"
        "  -ds  -downstream         With -clear: also clears the caches of the solvers that read this one (chains),\n"
        "                           and of theirs.\n"
        "  -us  -upstreamStale      With -query: the cached frames played back with other bone poses than at their\n"
        "                           record (a solver upstream or a bone changed since).\n"
        "  -av  -available          Returns 1 when the plug-in loaded OzSim.dll (the cache lives there), else 0;\n"
        "                           takes no target and shows no error.\n"
        "Target: a tCache or its transform, a sofaSolverShape or tSolverTransform, else the solver of the selection\n"
        "(its bodies included), else the default solver. The solver needs a tCache: fem -cache.";

    bool nodeOf(const MString& name, MObject& out)
    {
        MSelectionList sl;
        return sl.add(name) == MS::kSuccess && sl.getDependNode(0, out) == MS::kSuccess;
    }

    // Another live tCache that reads (or is about to read) `path`: saving over that file would change what it plays back. The
    // rule is OzSim's (oz_cache_find_reader); the plug-in lists the other tCache nodes: their handle, whether their file went
    // through it, the cacheFile a node not evaluated yet will load. Returns the node name, empty when none. Deleted nodes (undo
    // queue) are not iterated.
    MString otherCacheReading(const MObject& self, const char* path)
    {
        std::vector<MString> names;
        std::vector<std::string> files;
        std::vector<OzCacheFileUse> uses;
        MItDependencyNodes it(MFn::kPluginLocatorNode);
        for (; !it.isDone(); it.next())
        {
            const MObject o = it.thisNode();
            if (MObjectHandle(o) == MObjectHandle(self)) continue;
            MFnDependencyNode fn(o);
            if (fn.typeId() != TCacheNode::typeId) continue;
            TCacheNode* other = dynamic_cast<TCacheNode*>(fn.userNode());
            if (!other) continue;
            OzCacheFileUse u = {};
            u.struct_size = (int)sizeof(OzCacheFileUse);
            u.cache = other->existingCacheHandle();
            u.handled = other->fileHandled() ? 1 : 0;
            names.push_back(fn.name());
            files.push_back(fn.findPlug(TCacheNode::aCacheFile, false).asString().asUTF8());
            uses.push_back(u);
        }
        for (size_t k = 0; k < uses.size(); ++k) uses[k].declared_file = files[k].c_str();
        int64_t reader = -1;
        if (oz_sim_loader::cache_find_reader(uses.data(), (int64_t)uses.size(), path, &reader) != OZ_SIM_OK || reader < 0)
            return MString();
        return names[(size_t)reader];
    }

    // tCache source of a sofaSolverShape.iCache
    MObject cacheOfSolverShape(const MObject& shape)
    {
        MPlugArray src;
        MPlug(shape, SofaSolverShapeNode::aInCache).connectedTo(src, true, false);
        if (src.length() > 0 && MFnDependencyNode(src[0].node()).typeId() == TCacheNode::typeId) return src[0].node();
        return MObject::kNullObj;
    }

    // tCache of a node: itself, its tCache shape (transform), or the cache of a solver shape / solver transform
    MObject resolveCache(const MObject& obj)
    {
        MFnDependencyNode fn(obj);
        if (fn.typeId() == TCacheNode::typeId) return obj;
        if (fn.typeId() == SofaSolverShapeNode::typeId) return cacheOfSolverShape(obj);
        if (obj.hasFn(MFn::kDagNode))
        {
            MFnDagNode dag(obj);
            for (unsigned int i = 0; i < dag.childCount(); ++i)
            {
                MObject ch = dag.child(i);
                const MTypeId t = MFnDependencyNode(ch).typeId();
                if (t == TCacheNode::typeId) return ch;
                if (t == SofaSolverShapeNode::typeId)
                {
                    MObject c = cacheOfSolverShape(ch);
                    if (!c.isNull()) return c;
                }
            }
        }
        return MObject::kNullObj;
    }
}

MStatus FemCacheCommand::doIt(const MArgList& args)
{
    MStatus st;
    MArgDatabase db(syntax(), args, &st);
    if (!st) return st;
    if (db.isFlagSet(kFlagHelp)) { MGlobal::displayInfo(kHelp); return MS::kSuccess; }
    if (db.isFlagSet(kFlagAvailable)) { setResult(oz_sim_loader::is_loaded() ? 1 : 0); return MS::kSuccess; }

    // --- target: argument, then selection, then the default solver ---
    MObject cacheObj;
    MStringArray objs;
    db.getObjects(objs);
    if (objs.length() > 0)
    {
        MObject o;
        if (!nodeOf(objs[0], o)) { MGlobal::displayError(MString("[femCache] no node named ") + objs[0]); return MS::kFailure; }
        cacheObj = resolveCache(o);
        if (cacheObj.isNull())
        {
            MGlobal::displayError(MString("[femCache] ") + objs[0] + " has no tCache (fem -cache adds one)");
            return MS::kFailure;
        }
    }
    else
    {
        MSelectionList sel;
        MGlobal::getActiveSelectionList(sel);
        for (unsigned int i = 0; i < sel.length() && cacheObj.isNull(); ++i)
        {
            MObject o;
            if (sel.getDependNode(i, o) == MS::kSuccess) cacheObj = resolveCache(o);
        }
        if (cacheObj.isNull())
        {
            // the solver of the selection (its bodies, its nodes), else the default / only solver
            MStringArray names;
            sel.getSelectionStrings(names);
            MString xf, sh;
            const MStatus rs = fem_builder::resolveSetSolver(names, xf, sh);
            if (rs == MS::kFailure) return rs;   // ambiguous: the error is shown
            MObject o;
            if (rs == MS::kSuccess && nodeOf(sh, o)) cacheObj = resolveCache(o);
        }
        if (cacheObj.isNull())
        {
            MGlobal::displayError("[femCache] no tCache found (select a solver or its cache; fem -cache adds one)");
            return MS::kFailure;
        }
    }
    MFnDependencyNode fnCache(cacheObj);
    TCacheNode* node = dynamic_cast<TCacheNode*>(fnCache.userNode());
    if (!node) return MS::kFailure;

    double t0 = -std::numeric_limits<double>::infinity();
    double t1 =  std::numeric_limits<double>::infinity();
    if (db.isFlagSet(kFlagStart)) db.getFlagArgument(kFlagStart, 0, t0);
    if (db.isFlagSet(kFlagEnd))   db.getFlagArgument(kFlagEnd, 0, t1);
    if (t0 > t1) { MGlobal::displayError("[femCache] -timeStart is greater than -timeEnd"); return MS::kFailure; }
    if (db.isFlagSet(kFlagSourceFile) && !db.isFlagSet(kFlagQuery))
    {
        MGlobal::displayError("[femCache] -sourceFile needs -query");
        return MS::kFailure;
    }
    // the cache lives in OzSim.dll (IOzCache.h): without the DLL the tCache is inert
    const bool needsCache = db.isFlagSet(kFlagQuery) || db.isFlagSet(kFlagMemory) || db.isFlagSet(kFlagLoad)
                         || db.isFlagSet(kFlagSave) || db.isFlagSet(kFlagClear) || db.isFlagSet(kFlagSourceFile);
    OzCacheHandle cache = needsCache ? node->cacheHandle() : nullptr;
    if (needsCache && !cache)
    {
        MGlobal::displayError("[femCache] OzSim.dll is not loaded: the simulation cache is not available");
        return MS::kFailure;
    }
    auto rangeText = [&]() {
        auto f = [](double t) { return std::isinf(t) ? std::string(t < 0 ? "-inf" : "inf") : std::to_string((int)t); };
        return MString((f(t0) + ":" + f(t1)).c_str());
    };

    if (db.isFlagSet(kFlagQuery) && db.isFlagSet(kFlagSourceFile))
    {
        OzCacheOrigin org = {};
        org.struct_size = (int)sizeof(OzCacheOrigin);
        MString src;
        if (oz_sim_loader::cache_origin(cache, &org) == OZ_SIM_OK && org.loaded && !org.detached && org.source_len > 0)
            src.setUTF8(std::string(org.source, org.source_len).c_str());
        setResult(src);
        return MS::kSuccess;
    }
    if (db.isFlagSet(kFlagQuery))
    {
        MIntArray frames;
        const int* list = nullptr;
        int64_t n = 0;
        if (oz_sim_loader::cache_frames(cache, db.isFlagSet(kFlagStale) ? OZ_CACHE_FRAMES_UPSTREAM_STALE : OZ_CACHE_FRAMES_ALL,
                                        &list, &n) == OZ_SIM_OK)
            for (int64_t i = 0; i < n; ++i) frames.append(list[i]);
        setResult(frames);
        return MS::kSuccess;
    }
    if (db.isFlagSet(kFlagMemory))
    {
        OzCacheInfo info = {};
        info.struct_size = (int)sizeof(OzCacheInfo);
        oz_sim_loader::cache_get_info(cache, &info);
        setResult((double)info.memory_bytes / (1024.0 * 1024.0));
        return MS::kSuccess;
    }

    // the cache owned by tCache is the same whatever its enable state: clear / save / load act on it directly
    if (db.isFlagSet(kFlagLoad))
    {
        MString path;
        db.getFlagArgument(kFlagLoad, 0, path);
        const char* err = nullptr;
        if (oz_sim_loader::cache_load(cache, path.asUTF8(), &err) != OZ_SIM_OK)
        {
            MString msg;
            msg.setUTF8(err ? err : "oz_cache_load failed");   // the DLL text can hold the UTF-8 path
            MGlobal::displayError(MString("[femCache] ") + msg);
            return MS::kFailure;
        }
        node->markFileHandled();
        MPlug(cacheObj, TCacheNode::aCacheFile).setString(path);
        TCacheNode::touch(cacheObj);
        OzCacheInfo info = {};
        info.struct_size = (int)sizeof(OzCacheInfo);
        const char* ranges = nullptr;
        const bool empty = oz_sim_loader::cache_get_info(cache, &info) != OZ_SIM_OK || info.frame_count == 0;
        if (!empty && (oz_sim_loader::cache_ranges(cache, &ranges) != OZ_SIM_OK || !ranges)) ranges = "";
        MGlobal::displayInfo(MString("[femCache] Cache loaded from ") + path + ". Cached frames: "
                             + (empty ? "none" : ranges));
        return MS::kSuccess;
    }
    if (db.isFlagSet(kFlagSave))
    {
        MString path;
        db.getFlagArgument(kFlagSave, 0, path);
        // refused before the file is opened: another tCache plays back from that file
        const MString reader = otherCacheReading(cacheObj, path.asUTF8());
        if (reader.length() > 0)
        {
            MGlobal::displayError(MString("[femCache] save refused: ") + path + " is read by " + reader
                                  + " (save to another file, or load another file in " + reader + ")");
            return MS::kFailure;
        }
        const char* err = nullptr;
        if (oz_sim_loader::cache_save(cache, path.asUTF8(), t0, t1, &err) != OZ_SIM_OK)
        {
            MString msg;
            msg.setUTF8(err ? err : "oz_cache_save failed");
            MGlobal::displayError(MString("[femCache] ") + msg);
            return MS::kFailure;
        }
        node->markFileHandled();
        MPlug(cacheObj, TCacheNode::aCacheFile).setString(path);
        std::error_code ec;
        const double mb = (double)std::filesystem::file_size(std::filesystem::u8path(path.asUTF8()), ec) / (1024.0 * 1024.0);
        char size[64];
        std::snprintf(size, sizeof size, " (%.2f MB)", ec ? 0.0 : mb);
        MGlobal::displayInfo(MString("[femCache] Cache saved to ") + path + size + ". Saved frame range " + rangeText());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kFlagClear))
    {
        int64_t removed = 0;
        oz_sim_loader::cache_clear(cache, t0, t1, &removed);
        size_t n = (size_t)removed;
        TCacheNode::touch(cacheObj);
        MGlobal::displayInfo(MString("[femCache] Cache cleared. Cleared frame range ") + rangeText() + " (" + (int)n + " frames)");
        if (db.isFlagSet(kFlagDownstream))
        {
            // the solvers that read this one, and theirs (oz_solver_deps): their frames of the range were simulated on it. The
            // plug-in lists the solvers reachable from the shapes this tCache feeds and their dependencies; OzSim walks and clears
            // (oz_cache_clear_downstream), the clears come back in the order of the walk
            std::vector<MObject> solvers, cacheNodes;
            std::vector<OzCacheHandle> caches;
            std::vector<OzCacheEdge> edges;
            auto indexOf = [&](const MObject& shape) {
                for (size_t k = 0; k < solvers.size(); ++k)
                    if (MObjectHandle(solvers[k]) == MObjectHandle(shape)) return (int64_t)k;
                const MObject c = cacheOfSolverShape(shape);
                TCacheNode* cn = c.isNull() ? nullptr : dynamic_cast<TCacheNode*>(MFnDependencyNode(c).userNode());
                solvers.push_back(shape);
                cacheNodes.push_back(cn ? c : MObject::kNullObj);
                caches.push_back(cn ? cn->cacheHandle() : nullptr);
                return (int64_t)solvers.size() - 1;
            };
            MPlugArray dst;
            MPlug(cacheObj, TCacheNode::aOutCache).connectedTo(dst, false, true);
            std::vector<int64_t> starts;
            for (unsigned int k = 0; k < dst.length(); ++k) starts.push_back(indexOf(dst[k].node()));
            for (size_t k = 0; k < solvers.size(); ++k)   // grows while the dependencies are found
            {
                const MObject shape = solvers[k];
                for (const MObject& down : oz_solver_deps::downstreamSolvers(shape))
                {
                    const int64_t d = indexOf(down);
                    edges.push_back(OzCacheEdge{(int64_t)k, d});
                }
            }
            std::vector<OzCacheClearEvent> events(edges.size());
            int64_t nEvents = 0;
            if (oz_sim_loader::cache_clear_downstream(caches.data(), (int64_t)caches.size(), starts.data(), (int64_t)starts.size(),
                                                      edges.data(), (int64_t)edges.size(), t0, t1, events.data(),
                                                      (int64_t)events.size(), &nEvents) != OZ_SIM_OK)
            {
                MGlobal::displayError("[femCache] the downstream caches could not be cleared");
                return MS::kFailure;
            }
            for (int64_t k = 0; k < nEvents; ++k)
            {
                const MObject c = cacheNodes[(size_t)events[(size_t)k].solver];
                const size_t m = (size_t)events[(size_t)k].removed;
                TCacheNode::touch(c);
                n += m;
                MGlobal::displayInfo(MString("[femCache] Downstream cache ") + MFnDependencyNode(c).name() + " cleared ("
                                     + (int)m + " frames)");
            }
        }
        setResult((int)n);
        return MS::kSuccess;
    }
    MGlobal::displayInfo(kHelp);
    return MS::kSuccess;
}
