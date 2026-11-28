#include "FemQueryCommand.h"
#include "FemQuery.h"
#include "FemGlobals.h"
#include "FemBuilder.h"
#include "OzSolverDeps.h"

#include <maya/MArgDatabase.h>
#include <maya/MArgList.h>
#include <maya/MGlobal.h>
#include <maya/MSelectionList.h>
#include <maya/MStringArray.h>
#include <maya/MFnDagNode.h>

// -----------------------------------------------------------------------
// Flags (reference query names)
// -----------------------------------------------------------------------

#define kFlagHelp       "-h"
#define kFlagHelpLong   "-help"
#define kFlagType       "-t"
#define kFlagTypeLong   "-type"
#define kFlagAll        "-a"
#define kFlagAllLong    "-allTypes"
#define kFlagMesh       "-m"
#define kFlagMeshLong   "-mesh"
#define kFlagColl       "-cm"
#define kFlagCollLong   "-collisionMesh"
#define kFlagEmb        "-em"
#define kFlagEmbLong    "-embeddedMeshes"
#define kFlagSub        "-st"
#define kFlagSubLong    "-subTissues"
#define kFlagRivet      "-rtb"
#define kFlagRivetLong  "-rivetToBone"
#define kFlagLoa        "-loa"
#define kFlagLoaLong    "-lineOfAction"
#define kFlagSrc        "-as"
#define kFlagSrcLong    "-attachmentSource"
#define kFlagTgt        "-at"
#define kFlagTgtLong    "-attachmentTarget"
#define kFlagBodyType   "-bt"
#define kFlagBodyTypeLong "-bodyType"
#define kFlagDefSolver  "-ds"
#define kFlagDefSolverLong "-defaultSolver"
#define kFlagDeps       "-sd"
#define kFlagDepsLong   "-solverDeps"
#define kFlagDependents "-sdt"
#define kFlagDependentsLong "-solverDependents"
#define kFlagLong       "-l"
#define kFlagLongLong   "-longNames"

namespace
{
    const char* kHelp =
        "femQuery [flags] [<node>...]\n"
        "  -h   -help              <n/a>     this message\n"
        "  -t   -type              <string>  nodes of that type connected to the selected simulation bodies:\n"
        "                                    tGeo tTissue tFat tFatProject tBone tCloth tTets tMaterial tFiber\n"
        "                                    tAttachment tRestShape\n"
        "                                    tSolverShape (or sofaSolverShape) tSolverTransform tEmbedder\n"
        "                                    (reference node names are accepted)\n"
        "  -a   -allTypes          <n/a>     all the FEM nodes of the selection\n"
        "  -m   -mesh              <n/a>     Maya meshes of the selected bodies (combines with -type and -subTissues)\n"
        "  -cm  -collisionMesh     <n/a>     collision meshes (none in FEMSolver)\n"
        "  -em  -embeddedMeshes    <n/a>     additional embedded meshes (none in FEMSolver)\n"
        "  -st  -subTissues        <n/a>     direct sub-tissues (tTissue nodes) of the selected tissues\n"
        "  -rtb -rivetToBone       <n/a>     tRivetToBone nodes of the selected bones\n"
        "  -loa -lineOfAction      <n/a>     tLineOfAction nodes of the selected fibers\n"
        "  -as  -attachmentSource  <n/a>     source mesh of each selected attachment\n"
        "  -at  -attachmentTarget  <n/a>     target mesh of each selected attachment\n"
        "  -bt  -bodyType          <n/a>     body type (tTissue, tBone, tCloth); with -as / -at, of the sources / targets\n"
        "  -ds  -defaultSolver     <n/a>     default solver transform\n"
        "  -l   -longNames         <n/a>     full DAG paths for DAG nodes\n"
        "  -sd  -solverDeps        <n/a>     solvers (transforms) the solver of the selection reads (chains: its bones\n"
        "                                    are driven by their outputs)\n"
        "  -sdt -solverDependents  <n/a>     solvers that read the outputs of the solver of the selection\n"
        "\n"
        "Select (or give) meshes, FEM nodes, attachments or solvers; nothing selected = the whole scene.\n"
        "Clone of the reference query (same order rules and flag priorities).\n"
        "Examples:\n"
        "  string $tissues[] = `femQuery -t tTissue`;\n"
        "  string $meshes[] = `femQuery -m sofaSolverShape1`;\n"
        "  string $sourceTypes[] = `femQuery -as -bt tAttachment1`;";

    MStatus fail_with_help(const MString& msg)
    {
        MGlobal::displayError(MString(FemQueryCommand::kCommandName) + ": " + msg);
        MGlobal::displayInfo(kHelp);
        return MS::kFailure;
    }
}

const char* FemQueryCommand::kCommandName = "femQuery";

void* FemQueryCommand::creator() { return new FemQueryCommand(); }

MSyntax FemQueryCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp,      kFlagHelpLong);
    syntax.addFlag(kFlagType,      kFlagTypeLong, MSyntax::kString);
    syntax.addFlag(kFlagAll,       kFlagAllLong);
    syntax.addFlag(kFlagMesh,      kFlagMeshLong);
    syntax.addFlag(kFlagColl,      kFlagCollLong);
    syntax.addFlag(kFlagEmb,       kFlagEmbLong);
    syntax.addFlag(kFlagSub,       kFlagSubLong);
    syntax.addFlag(kFlagRivet,     kFlagRivetLong);
    syntax.addFlag(kFlagLoa,       kFlagLoaLong);
    syntax.addFlag(kFlagSrc,       kFlagSrcLong);
    syntax.addFlag(kFlagTgt,       kFlagTgtLong);
    syntax.addFlag(kFlagBodyType,  kFlagBodyTypeLong);
    syntax.addFlag(kFlagDefSolver, kFlagDefSolverLong);
    syntax.addFlag(kFlagLong,      kFlagLongLong);
    syntax.addFlag(kFlagDeps,      kFlagDepsLong);
    syntax.addFlag(kFlagDependents, kFlagDependentsLong);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemQueryCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;

    auto set = [&](const char* f) { return adb.isFlagSet(f); };

    // Dependencies between solvers (oz_solver_deps): the solver of the selection (fem_builder::resolveSolver), then the
    // solvers it reads (-sd) or that read it (-sdt). Not a flag of the reference query: handled before its rules.
    if (set(kFlagDeps) || set(kFlagDependents))
    {
        MSelectionList items;
        adb.getObjects(items);
        MStringArray objects;
        items.getSelectionStrings(objects);
        MString xf, sh;
        const MStatus rs = fem_builder::resolveSetSolver(objects, xf, sh);
        if (rs != MS::kSuccess)
        {
            if (rs == MS::kNotFound) MGlobal::displayError(MString(kCommandName) + ": no solver in the scene");
            return MS::kFailure;
        }
        MSelectionList sel;
        MObject shObj;
        if (sel.add(sh) != MS::kSuccess || sel.getDependNode(0, shObj) != MS::kSuccess) return MS::kFailure;
        const std::vector<MObject> deps = set(kFlagDeps) ? oz_solver_deps::upstreamSolvers(shObj)
                                                         : oz_solver_deps::downstreamSolvers(shObj);
        MStringArray result;
        for (const MObject& d : deps)
        {
            MFnDagNode dn(d);
            if (dn.parentCount() == 0) continue;
            MFnDagNode xn(dn.parent(0));
            result.append(set(kFlagLong) ? xn.fullPathName() : xn.partialPathName());
        }
        setResult(result);
        return MS::kSuccess;
    }
    const bool t = set(kFlagType), a = set(kFlagAll), m = set(kFlagMesh), cm = set(kFlagColl),
               em = set(kFlagEmb), st = set(kFlagSub), rtb = set(kFlagRivet), loa = set(kFlagLoa),
               as = set(kFlagSrc), at = set(kFlagTgt), bt = set(kFlagBodyType), ds = set(kFlagDefSolver),
               l = set(kFlagLong), h = set(kFlagHelp);

    // Validation, in the reference order
    if (!(t || a || m || cm || em || st || rtb || loa || as || at || bt || ds || l || h))
        return fail_with_help("No flag provided to femQuery command.");
    if (l && !(t || a || m || cm || em || st || rtb || loa || as || at || bt || ds || h))
        return fail_with_help("'-longNames' flag cannot be the only flag given to femQuery.");
    if (h)
    {
        setResult(MString(kHelp));
        return MS::kSuccess;
    }
    if (ds && (t || a || m || cm || em || st || rtb || loa || as || at || bt))
        return fail_with_help("Cannot specify '-defaultSolver' flag with other flags.");
    if (t && (a || cm || em || as || at || bt))
        return fail_with_help("Invalid flags specified with '-type' flag.");
    if (m && (a || cm || em || as || at || bt))
        return fail_with_help("Invalid flags specified with '-mesh' flag.");
    if (a && (cm || em || as || at || bt))
        return fail_with_help("Cannot specify '-allTypes' flag with other flags.");
    if (cm && (em || as || at || bt))
        return fail_with_help("Cannot specify '-collisionMesh' flag with other flags.");
    if (em && (as || at || bt))
        return fail_with_help("Cannot specify '-embeddedMeshes' flag with other flags.");
    if (as && at)
        return fail_with_help("Cannot specify '-attachmentSource' and '-attachmentTarget' flags simultaneously.");

    MString type;
    if (t)
    {
        MString given;
        adb.getFlagArgument(kFlagType, 0, given);
        type = fem_query::canonical_type(given);
        if (type.length() == 0)
        {
            MGlobal::displayError(MString(kCommandName) + ": Invalid node type '" + given + "' given to '-type' flag.");
            return MS::kFailure;
        }
        if (m && (fem_query::is_solver_level_type(type) || type == "tAttachment"))
        {
            MGlobal::displayError(MString(kCommandName) + ": Cannot query meshes on requested node type '" + given + "'.");
            return MS::kFailure;
        }
    }

    MStringArray result;

    if (ds)
    {
        // Default solver transform, whatever the inputs
        const MString solver = fem_globals::getDefaultSolver();
        MSelectionList sl;
        MObject node;
        if (solver.length() > 0 && sl.add(solver) == MS::kSuccess && sl.getDependNode(0, node) == MS::kSuccess)
            result.append(fem_query::node_name(node, l));
    }
    else
    {
        MSelectionList items;
        adb.getObjects(items);
        bool sceneHasSolver = true;
        const fem_query::Scope scope = fem_query::resolve(items, sceneHasSolver);
        if (!sceneHasSolver)
        {
            MGlobal::displayError(MString(kCommandName)
                                  + ": No FEM nodes found in scene. Has a solver been created for the scene yet?");
            return MS::kSuccess;
        }

        auto appendNodes = [&](const std::vector<MObject>& nodes)
        {
            for (const MObject& n : nodes) result.append(fem_query::node_name(n, l));
        };
        auto appendMesh = [&](const fem_query::Body* b)
        {
            if (!b) return;
            const MString name = fem_query::mesh_name(*b, l);
            if (name.length() > 0) result.append(name);
        };

        // One query runs, by the reference priority: -t > -a > -rtb > -loa > -st > -m > -cm > -em > -as/-at > -bt
        if (t)
        {
            if (m)
                for (const fem_query::Body* b : fem_query::bodies_with_type(scope, type)) appendMesh(b);
            else
                appendNodes(fem_query::nodes_of_type(scope, type));
        }
        else if (a)   appendNodes(fem_query::all_nodes(scope));
        else if (rtb) appendNodes(fem_query::rivets(scope));
        else if (loa) appendNodes(fem_query::lines_of_action(scope));
        else if (st)
        {
            // Direct subtissues of the selected tissues; -mesh gives their meshes
            const std::vector<MObject> subs = fem_query::sub_tissues(scope);
            if (m)
                for (const MObject& n : subs) { const fem_query::Body b = fem_query::body_of_node(n); appendMesh(&b); }
            else
                appendNodes(subs);
        }
        else if (m)
            for (const fem_query::Body& b : scope.bodies) appendMesh(&b);
        else if (cm || em) { /* no collision / additional embedded mesh in FEMSolver */ }
        else if (as || at)
        {
            std::vector<fem_query::Body> storage;
            for (const fem_query::Body* b : fem_query::attachment_bodies(scope, at, storage))
            {
                if (!b) continue;
                if (bt) result.append(fem_query::body_type(*b));
                else    appendMesh(b);
            }
        }
        else if (bt)
            for (const fem_query::Body& b : scope.bodies)
            {
                const MString bodyType = fem_query::body_type(b);
                if (bodyType.length() > 0) result.append(bodyType);
            }
    }

    // Nothing found: no result at all (Python None), as the reference solver
    if (result.length() > 0)
        setResult(result);
    return MS::kSuccess;
}
