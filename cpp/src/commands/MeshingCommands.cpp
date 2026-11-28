#include "MeshingCommands.h"
#include "MeshingNodes.h"
#include "MeshToolCommands.h"
#include "FemQuery.h"
#include "dll_loader/FEMGeomLoader.h"
#include "dll_loader/OzGeomLoader.h"

#include <maya/MArgDatabase.h>
#include <maya/MArgList.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnMesh.h>
#include "OzMeshSurface.h"
#include <maya/MGlobal.h>
#include <maya/MPlug.h>
#include <maya/MPointArray.h>
#include <maya/MSelectionList.h>
#include <maya/MFnSingleIndexedComponent.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MPlugArray.h>
#include <maya/MMatrix.h>
#include <map>
#include <string>

#include <algorithm>
#include <limits>
#include <vector>

#define kFlagHelp      "-h"
#define kFlagHelpLong  "-help"

namespace
{
    MString num(int n)
    {
        MString s;
        s += n;
        return s;
    }

    MStringArray mel_array(const MString& cmd)
    {
        MStringArray out;
        MGlobal::executeCommand(cmd, out);
        return out;
    }

    MString mel_string(const MString& cmd)
    {
        MString out;
        MGlobal::executeCommand(cmd, out);
        return out;
    }

    bool exists(const MString& name)
    {
        MSelectionList sl;
        return sl.add(name) == MS::kSuccess;
    }

    // base if free, else base1, base2...
    MString unique_name(const MString& base, bool numbered)
    {
        if (!numbered && !exists(base)) return base;
        for (int i = 1;; ++i)
            if (!exists(base + num(i))) return base + num(i);
    }

    std::vector<MDagPath> input_meshes(const MArgDatabase& adb, const char* cmd)
    {
        MSelectionList sel;
        adb.getObjects(sel);
        if (sel.length() == 0)
            MGlobal::getActiveSelectionList(sel);
        return mesh_tool_commands::collectMeshes(sel, cmd);
    }

    MString leaf_name(const MDagPath& shape)
    {
        MDagPath xf = shape;
        xf.pop();
        return MFnDagNode(xf).name();
    }

    MPlug world_mesh_plug(const MDagPath& shape)
    {
        return MFnDagNode(shape).findPlug("worldMesh", false).elementByLogicalIndex(shape.instanceNumber());
    }

    // Node of nodeType + output mesh (transform at the world root, identity, initialShadingGroup) fed by
    // node.outAttr. The caller connects the inputs and sets the attributes in the same modifier.
    MStatus create_node_and_mesh(MDagModifier& mod, const MString& nodeType, const MString& nodeName,
                                 const MString& meshName, const char* outAttr, MObject& node, MObject& shape)
    {
        MStatus s;
        node = mod.MDGModifier::createNode(nodeType, &s);   // DG node: base class creator
        if (!s) return s;
        const MObject xform = mod.createNode("transform", MObject::kNullObj, &s);
        if (!s) return s;
        shape = mod.createNode("mesh", xform, &s);
        if (!s) return s;
        mod.renameNode(node, nodeName);
        mod.renameNode(xform, meshName);
        mod.renameNode(shape, meshName + "Shape");
        s = mod.doIt();
        if (!s) return s;
        mod.connect(MFnDependencyNode(node).findPlug(outAttr, false), MFnDependencyNode(shape).findPlug("inMesh", false));
        MDagPath shapePath;
        MDagPath::getAPathTo(shape, shapePath);
        mod.commandToExecute(MString("sets -e -forceElement initialShadingGroup \"") + shapePath.fullPathName() + "\"");
        return MS::kSuccess;
    }

    double world_longest_side(const MDagPath& shape)
    {
        MPointArray pts;
        MFnMesh(shape).getPoints(pts, MSpace::kWorld);
        std::vector<float> pos(pts.length() * 3);
        for (unsigned int i = 0; i < pts.length(); ++i)
        {
            pos[i * 3] = (float)pts[i].x; pos[i * 3 + 1] = (float)pts[i].y; pos[i * 3 + 2] = (float)pts[i].z;
        }
        return meshing::longest_side(pos);
    }

    MStatus no_mesh_error(const char* cmd)
    {
        MGlobal::displayError(MString(cmd) + ": select or specify at least one mesh");
        return MS::kInvalidParameter;
    }
}

// =======================================================================
// femIsoMesh
// =======================================================================

const char* FemIsoMeshCommand::kCommandName = "femIsoMesh";

void* FemIsoMeshCommand::creator() { return new FemIsoMeshCommand(); }

MSyntax FemIsoMeshCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp, kFlagHelpLong);
    syntax.addFlag("-imv", "-isoMeshIsosurfaceValue",      MSyntax::kDouble);
    syntax.addFlag("-ims", "-isoMeshTriangleSize",         MSyntax::kDouble);
    syntax.addFlag("-imr", "-isoMeshResolution",           MSyntax::kLong);
    syntax.addFlag("-imp", "-isoMeshPrecision",            MSyntax::kLong);
    syntax.addFlag("-img", "-isoMeshInputGeometry",        MSyntax::kLong);
    syntax.addFlag("-imm", "-isoMeshProduceManifoldMesh",  MSyntax::kBoolean);
    syntax.addFlag("-imi", "-isoMeshLimitMaxIterations",   MSyntax::kBoolean);
    syntax.addFlag("-imI", "-isoMeshMaxIterations",        MSyntax::kLong);
    syntax.addFlag("-imt", "-isoMeshLimitMaxTime",         MSyntax::kBoolean);
    syntax.addFlag("-imT", "-isoMeshMaxTime",              MSyntax::kDouble);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemIsoMeshCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;
    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(
            "femIsoMesh [flags] [<mesh>...]\n"
            "  -h     -help                         <n/a>    this message\n"
            "  -imv   -isoMeshIsosurfaceValue       <float>  isosurface value, scene units (default: automatic, 0.05 x longest bbox side)\n"
            "  -ims   -isoMeshTriangleSize          <float>  triangle size, relative to the longest bbox side (default: 2)\n"
            "  -imr   -isoMeshResolution            <int>    distance field resolution (default: 64)\n"
            "  -imp   -isoMeshPrecision             <int>    0: double, 1: exact (default: 0)\n"
            "  -img   -isoMeshInputGeometry         <int>    0: polygon soup, 1: manifold (default: 0)\n"
            "  -imm   -isoMeshProduceManifoldMesh   <bool>   post-process towards a manifold mesh (default: true)\n"
            "  -imi   -isoMeshLimitMaxIterations    <bool>   (default: true)\n"
            "  -imI   -isoMeshMaxIterations         <int>    (default: 10000)\n"
            "  -imt   -isoMeshLimitMaxTime          <bool>   (default: true)\n"
            "  -imT   -isoMeshMaxTime               <float>  seconds (default: 60)\n"
            "\n"
            "Builds a quality isosurface triangle mesh (angles >= 30 degrees) of each selected mesh with a tIsoMesh\n"
            "node (VegaFEM isosurface mesher). Returns the created node(s) and mesh(es)."));
        return MS::kSuccess;
    }

    const std::vector<MDagPath> meshes = input_meshes(adb, kCommandName);
    if (meshes.empty()) return no_mesh_error(kCommandName);

    MStringArray result;
    for (const MDagPath& src : meshes)
    {
        MObject node, shape;
        status = create_node_and_mesh(m_mod, "tIsoMesh", unique_name("tIsoMesh", true),
                                      unique_name(leaf_name(src) + "_isoMesh", false), "oMesh", node, shape);
        if (!status) return status;
        MFnDependencyNode fn(node);
        m_mod.connect(world_mesh_plug(src), fn.findPlug("iMesh", false));

        double iso = 0.0;
        if (adb.isFlagSet("-imv")) adb.getFlagArgument("-imv", 0, iso);
        else                       iso = 0.05 * world_longest_side(src);   // automatic value, written down
        m_mod.newPlugValueDouble(fn.findPlug("isosurfaceValue", false), iso);
        double d; int i; bool b;
        if (adb.isFlagSet("-ims") && adb.getFlagArgument("-ims", 0, d)) m_mod.newPlugValueDouble(fn.findPlug("triangleSize", false), d);
        if (adb.isFlagSet("-imr") && adb.getFlagArgument("-imr", 0, i)) m_mod.newPlugValueInt(fn.findPlug("resolution", false), i);
        if (adb.isFlagSet("-imp") && adb.getFlagArgument("-imp", 0, i)) m_mod.newPlugValueShort(fn.findPlug("precision", false), (short)i);
        if (adb.isFlagSet("-img") && adb.getFlagArgument("-img", 0, i)) m_mod.newPlugValueShort(fn.findPlug("inputGeometry", false), (short)i);
        if (adb.isFlagSet("-imm") && adb.getFlagArgument("-imm", 0, b)) m_mod.newPlugValueBool(fn.findPlug("produceManifoldMesh", false), b);
        if (adb.isFlagSet("-imi") && adb.getFlagArgument("-imi", 0, b)) m_mod.newPlugValueBool(fn.findPlug("limitMaxIterations", false), b);
        if (adb.isFlagSet("-imI") && adb.getFlagArgument("-imI", 0, i)) m_mod.newPlugValueInt(fn.findPlug("maxIterations", false), i);
        if (adb.isFlagSet("-imt") && adb.getFlagArgument("-imt", 0, b)) m_mod.newPlugValueBool(fn.findPlug("limitMaxTime", false), b);
        if (adb.isFlagSet("-imT") && adb.getFlagArgument("-imT", 0, d)) m_mod.newPlugValueDouble(fn.findPlug("maxTimeSeconds", false), d);
        status = m_mod.doIt();
        if (!status) return status;

        MDagPath shapePath;
        MDagPath::getAPathTo(shape, shapePath);
        result.append(fn.name());
        result.append(leaf_name(shapePath));
    }
    setResult(result);
    return MS::kSuccess;
}

// =======================================================================
// femDelaunayTetMesh
// =======================================================================

const char* FemDelaunayTetMeshCommand::kCommandName = "femDelaunayTetMesh";

void* FemDelaunayTetMeshCommand::creator() { return new FemDelaunayTetMeshCommand(); }

MSyntax FemDelaunayTetMeshCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp, kFlagHelpLong);
    syntax.addFlag("-dtq", "-delaunayTetQuality",      MSyntax::kDouble);
    syntax.addFlag("-dtt", "-delaunayTetLimitMaxTime", MSyntax::kBoolean);
    syntax.addFlag("-dtT", "-delaunayTetMaxTime",      MSyntax::kDouble);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemDelaunayTetMeshCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;
    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(
            "femDelaunayTetMesh [flags] [<mesh>...]\n"
            "  -h     -help                      <n/a>    this message\n"
            "  -dtq   -delaunayTetQuality        <float>  refinement quality in [0, 1] (default: 0.8), 1 = best tets\n"
            "  -dtt   -delaunayTetLimitMaxTime   <bool>   (default: true)\n"
            "  -dtT   -delaunayTetMaxTime        <float>  seconds (default: 60)\n"
            "\n"
            "Builds a constrained Delaunay tet mesh of each selected closed manifold mesh with a tDelaunayTetMesh\n"
            "node (VegaFEM tet mesher), output as a triangle mesh with 4 triangles\n"
            "per tet, usable as a user tet mesh (fem -userTetMesh). Best run on a femIsoMesh output.\n"
            "Returns the created node(s) and mesh(es)."));
        return MS::kSuccess;
    }

    const std::vector<MDagPath> meshes = input_meshes(adb, kCommandName);
    if (meshes.empty()) return no_mesh_error(kCommandName);

    MStringArray result;
    for (const MDagPath& src : meshes)
    {
        MObject node, shape;
        status = create_node_and_mesh(m_mod, "tDelaunayTetMesh", unique_name("tDelaunayTetMesh", true),
                                      unique_name(leaf_name(src) + "_tetMesh", false), "oMesh", node, shape);
        if (!status) return status;
        MFnDependencyNode fn(node);
        m_mod.connect(world_mesh_plug(src), fn.findPlug("iMesh", false));
        double d; bool b;
        if (adb.isFlagSet("-dtq") && adb.getFlagArgument("-dtq", 0, d))
            m_mod.newPlugValueDouble(fn.findPlug("refinementQuality", false), std::clamp(d, 0.0, 1.0));
        if (adb.isFlagSet("-dtt") && adb.getFlagArgument("-dtt", 0, b)) m_mod.newPlugValueBool(fn.findPlug("limitMaxTime", false), b);
        if (adb.isFlagSet("-dtT") && adb.getFlagArgument("-dtT", 0, d)) m_mod.newPlugValueDouble(fn.findPlug("maxTimeSeconds", false), d);
        status = m_mod.doIt();
        if (!status) return status;

        MDagPath shapePath;
        MDagPath::getAPathTo(shape, shapePath);
        result.append(fn.name());
        result.append(leaf_name(shapePath));
    }
    setResult(result);
    return MS::kSuccess;
}

// =======================================================================
// femPolyCombine
// =======================================================================

const char* FemPolyCombineCommand::kCommandName = "femPolyCombine";

void* FemPolyCombineCommand::creator() { return new FemPolyCombineCommand(); }

MSyntax FemPolyCombineCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp, kFlagHelpLong);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemPolyCombineCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;
    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(
            "femPolyCombine [<mesh>...]\n"
            "\n"
            "Combines the specified/selected meshes (world space, selection order, no welding) into a new mesh\n"
            "through a tPolyCombine node (clone of the reference tool). The new mesh stays live: it follows the\n"
            "deformation and topology changes of the inputs. Returns the node and the new mesh."));
        return MS::kSuccess;
    }

    MSelectionList sel;
    adb.getObjects(sel);
    if (sel.length() == 0)
        MGlobal::getActiveSelectionList(sel);
    if (sel.length() == 0)
        return no_mesh_error(kCommandName);
    const std::vector<MDagPath> meshes = mesh_tool_commands::collectMeshes(sel, kCommandName);

    MObject node, shape;
    status = create_node_and_mesh(m_mod, "tPolyCombine", unique_name("tPolyCombine", true),
                                  unique_name("tPolyCombineMesh", true), "output", node, shape);
    if (!status) return status;
    MFnDependencyNode fn(node);
    const MPlug inputs = fn.findPlug("inputPoly", false);
    for (unsigned int i = 0; i < (unsigned int)meshes.size(); ++i)
        m_mod.connect(world_mesh_plug(meshes[i]), inputs.elementByLogicalIndex(i));
    status = m_mod.doIt();
    if (!status) return status;

    MDagPath shapePath;
    MDagPath::getAPathTo(shape, shapePath);
    MStringArray result;
    result.append(fn.name());
    result.append(leaf_name(shapePath));
    setResult(result);
    return MS::kSuccess;
}

// =======================================================================
// fem -userTetMesh / -removeUserTetMesh
// =======================================================================

namespace
{
    // tTets of a tissue (mesh or FEM node), error when the object is not a tissue
    MStatus tets_of_tissue(const MString& tissue, MObject& tets)
    {
        MSelectionList sl;
        if (sl.add(tissue) != MS::kSuccess)
        {
            MGlobal::displayError(MString("[fem] ") + tissue + " not found");
            return MS::kInvalidParameter;
        }
        bool hasSolver = true;
        const fem_query::Scope scope = fem_query::resolve(sl, hasSolver);
        const std::vector<MObject> found = fem_query::nodes_of_type(scope, "tTets");
        if (found.size() != 1)
        {
            MGlobal::displayError(MString("[fem] ") + tissue + " is not a tissue (select the tissue first, then the tet mesh)");
            return MS::kInvalidParameter;
        }
        tets = found[0];
        return MS::kSuccess;
    }
}

MStatus meshing_commands::setUserTetMesh(const MString& tissue, const MString& tetMesh, MStringArray& undoCmds,
                                         MString& copyName)
{
    MObject tets;
    MStatus s = tets_of_tissue(tissue, tets);
    if (!s) return s;

    MSelectionList sl;
    std::vector<MDagPath> meshes;
    if (sl.add(tetMesh) == MS::kSuccess)
        meshes = mesh_tool_commands::collectMeshes(sl, "fem -userTetMesh");
    if (meshes.empty())
    {
        MGlobal::displayError(MString("[fem] -userTetMesh: ") + tetMesh + " is not a mesh");
        return MS::kInvalidParameter;
    }
    // Checked before anything is changed (the reference solver silently keeps its tets on a bad mesh)
    {
        std::vector<float> verts;
        std::vector<int> ids;
        MString error;
        if (!meshing::read_tet_mesh(meshes[0].node(), verts, ids, error))
        {
            MGlobal::displayError(MString("[fem] -userTetMesh: ") + tetMesh + ": " + error);
            return MS::kInvalidParameter;
        }
    }

    // Static copy at the world root with the world positions baked (no history, so a tet mesh made
    // from the tissue itself makes no cycle)
    MDagPath srcXf = meshes[0];
    srcXf.pop();
    const MStringArray dup = mel_array(MString("duplicate -rr \"") + srcXf.fullPathName() + "\"");
    if (dup.length() == 0)
    {
        MGlobal::displayError(MString("[fem] -userTetMesh: cannot duplicate ") + tetMesh);
        return MS::kFailure;
    }
    MString copy = dup[0];
    if (mel_array(MString("listRelatives -parent \"") + copy + "\"").length() > 0)
    {
        const MStringArray moved = mel_array(MString("parent -world \"") + copy + "\"");
        if (moved.length() > 0) copy = moved[0];
    }
    MGlobal::executeCommand(MString("delete -ch \"") + copy + "\"");
    const MStringArray allShapes = mel_array(MString("listRelatives -shapes -fullPath \"") + copy + "\"");
    const MStringArray visShapes = mel_array(MString("listRelatives -shapes -noIntermediate -fullPath \"") + copy + "\"");
    for (unsigned int i = 0; i < allShapes.length(); ++i)
    {
        bool visible = false;
        for (unsigned int j = 0; j < visShapes.length() && !visible; ++j)
            visible = allShapes[i] == visShapes[j];
        if (!visible) MGlobal::executeCommand(MString("delete \"") + allShapes[i] + "\"");
    }
    MGlobal::executeCommand(MString("makeIdentity -apply true -t 1 -r 1 -s 1 -n 0 -pn 1 \"") + copy + "\"");

    MSelectionList csl;
    MDagPath copyShape;
    if (csl.add(copy) != MS::kSuccess || csl.getDagPath(0, copyShape) != MS::kSuccess
        || copyShape.extendToShape() != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] -userTetMesh: cannot find the shape of ") + copy);
        return MS::kFailure;
    }

    // Replace a previous user tet mesh (reconnected by undo)
    const MString tetsName = MFnDependencyNode(tets).name();
    const MString iTet = tetsName + ".iTet";
    const MString previous = mel_string(MString("connectionInfo -sourceFromDestination \"") + iTet + "\"");
    if (previous.length() > 0)
        undoCmds.append(MString("connectAttr -f \"") + previous + "\" \"" + iTet + "\";");
    MGlobal::executeCommand(MString("connectAttr -f \"") + copyShape.fullPathName() + ".worldMesh[0]\" \"" + iTet + "\"");

    copyShape.pop();
    copyName = MFnDagNode(copyShape).name();
    undoCmds.append(MString("delete \"") + copyShape.fullPathName() + "\";");
    MGlobal::displayInfo(MString("[fem] ") + tissue + " now uses the user tet mesh " + copyName);
    return MS::kSuccess;
}

MStatus meshing_commands::removeUserTetMesh(const MString& tissue, MStringArray& undoCmds)
{
    MObject tets;
    MStatus s = tets_of_tissue(tissue, tets);
    if (!s) return s;
    const MString iTet = MFnDependencyNode(tets).name() + ".iTet";
    const MString source = mel_string(MString("connectionInfo -sourceFromDestination \"") + iTet + "\"");
    if (source.length() == 0)
    {
        MGlobal::displayWarning(MString("[fem] ") + tissue + " has no user tet mesh");
        return MS::kSuccess;
    }
    MGlobal::executeCommand(MString("disconnectAttr \"") + source + "\" \"" + iTet + "\"");
    undoCmds.append(MString("connectAttr -f \"") + source + "\" \"" + iTet + "\";");
    MGlobal::displayInfo(MString("[fem] ") + tissue + ": user tet mesh disconnected, back to the generated tets ("
                         + source + " kept)");
    return MS::kSuccess;
}

// =======================================================================
// femRetopo
// =======================================================================

const char* FemRetopoCommand::kCommandName = "femRetopo";

void* FemRetopoCommand::creator() { return new FemRetopoCommand(); }

MSyntax FemRetopoCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp, kFlagHelpLong);
    syntax.addFlag("-r",   "-ratio",              MSyntax::kDouble);
    syntax.addFlag("-m",   "-method",             MSyntax::kString);
    syntax.addFlag("-ma",  "-minAngle",           MSyntax::kDouble);
    syntax.addFlag("-sym", "-symmetry",           MSyntax::kString);
    syntax.addFlag("-sc",  "-symmetryCenter",     MSyntax::kDouble);
    syntax.addFlag("-st",  "-symmetryTolerance",  MSyntax::kDouble);
    syntax.addFlag("-kfc", "-keepFatCuts",        MSyntax::kBoolean);
    syntax.addFlag("-kus", "-keepUvSeams",        MSyntax::kBoolean);
    syntax.addFlag("-n",   "-name",               MSyntax::kString);
    syntax.addFlag("-cbk", "-computeBackend",     MSyntax::kString);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

namespace
{
    // Rest shape of a mesh: its Orig (intermediate shape fed by nothing) when it has a deformation history
    MDagPath rest_shape(const MDagPath& shape)
    {
        MDagPath xf = shape;
        xf.pop();
        const unsigned int n = xf.childCount();
        for (unsigned int i = 0; i < n; ++i)
        {
            MObject child = xf.child(i);
            if (!child.hasFn(MFn::kMesh)) continue;
            MFnDagNode fn(child);
            if (!fn.isIntermediateObject()) continue;
            MPlugArray src;
            fn.findPlug("inMesh", false).connectedTo(src, true, false);
            if (src.length() > 0) continue;
            MDagPath p = xf;
            p.push(child);
            return p;
        }
        return shape;
    }

    // UV seams (current UV set): the face-vertex UV ids, oz_uv_seam_edges finds the edges whose two faces disagree
    void uv_seam_edges(const oz_geom_loader::RetopoApi* rt, MFnMesh& fn, std::vector<int>& pairs)
    {
        if (fn.numUVs() == 0) return;
        std::vector<int> counts((size_t)fn.numPolygons()), verts, uvs;
        MIntArray fv;
        for (int f = 0; f < fn.numPolygons(); ++f)
        {
            fn.getPolygonVertices(f, fv);
            const int n = (int)fv.length();
            counts[(size_t)f] = n;
            for (int k = 0; k < n; ++k)
            {
                int uv = -1;
                fn.getPolygonUVid(f, k, uv);
                verts.push_back(fv[k]);
                uvs.push_back(uv);
            }
        }
        std::vector<int> out(2 * verts.size() + 2);
        const int n = rt->uv_seam_edges(counts.data(), (int)counts.size(), verts.data(), uvs.data(), out.data());
        pairs.insert(pairs.end(), out.begin(), out.begin() + n);
    }
}

MStatus FemRetopoCommand::doIt(const MArgList& args)
{
    // The flags and the objects are kept as values: an MArgList kept after the doIt does not parse (redo)
    static const struct { const char* shortName; const char* longName; char type; } kValued[] = {
        {"-r", "-ratio", 'd'}, {"-m", "-method", 's'}, {"-ma", "-minAngle", 'd'}, {"-sym", "-symmetry", 's'},
        {"-sc", "-symmetryCenter", 'd'}, {"-st", "-symmetryTolerance", 'd'}, {"-kfc", "-keepFatCuts", 'b'},
        {"-kus", "-keepUvSeams", 'b'}, {"-n", "-name", 's'}, {"-cbk", "-computeBackend", 's'}};
    m_args.clear();
    for (unsigned int i = 0; i < args.length(); ++i)
    {
        MStatus st;
        const MString a = args.asString(i, &st);
        if (!st || a.length() < 2 || a.asChar()[0] != '-') continue;   // an object
        m_args.push_back({'s', a, 0.0});
        for (const auto& f : kValued)
        {
            if (a != f.shortName && a != f.longName) continue;
            if (i + 1 >= args.length()) break;
            ++i;
            Arg v{f.type, MString(), 0.0};
            if (f.type == 's') v.s = args.asString(i);
            else if (f.type == 'b') v.d = args.asBool(i) ? 1.0 : 0.0;
            else v.d = args.asDouble(i);
            m_args.push_back(v);
            break;
        }
    }
    MSelectionList objects;
    const MSyntax objectSyntax = newSyntax();   // outlives the parser, which keeps a reference to it
    MArgDatabase(objectSyntax, args).getObjects(objects);
    m_selection.clear();
    objects.getSelectionStrings(m_selection);
    return run(args);
}

MStatus FemRetopoCommand::redoIt()
{
    // the objects of the doIt are the selection again (the syntax takes the selection as default objects)
    MSelectionList objects;
    for (unsigned int i = 0; i < m_selection.length(); ++i) objects.add(m_selection[i]);
    MGlobal::setActiveSelectionList(objects);
    MArgList args;
    for (const Arg& a : m_args)
    {
        if (a.type == 's') args.addArg(a.s);
        else if (a.type == 'b') args.addArg(a.d != 0.0);
        else args.addArg(a.d);
    }
    return run(args);
}

MStatus FemRetopoCommand::run(const MArgList& args)
{
    MStatus status;
    const MSyntax runSyntax = newSyntax();   // syntax() lost the object type outside the doIt; kept for the whole run
    MArgDatabase adb(runSyntax, args, &status);
    if (!status)
    {
        MGlobal::displayError(MString("femRetopo: ") + status.errorString());
        return status;
    }
    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(
            "femRetopo [flags] <mesh> [<mesh>.e[...]]\n"
            "  -h    -help               <n/a>     this message\n"
            "  -r    -ratio              <float>   input / output vertices (default 3)\n"
            "  -m    -method             <string>  qem (default) or isotropic\n"
            "  -ma   -minAngle           <float>   qem: smallest face angle a collapse may create (default 15)\n"
            "  -sym  -symmetry           <string>  auto (default: symmetric when the mesh is its own mirror), off, x, y, z\n"
            "  -sc   -symmetryCenter     <float>   plane position on the axis (default 0)\n"
            "  -st   -symmetryTolerance  <float>   cm, mirror vertex matching (default 0.01)\n"
            "  -kfc  -keepFatCuts        <bool>    keep the cut edges of the tFat of the mesh (default true)\n"
            "  -kus  -keepUvSeams        <bool>    keep the UV seams (default false)\n"
            "  -n    -name               <string>  name of the new mesh (default <mesh>_retopo)\n"
            "  -cbk  -computeBackend     <string>  cpu (default: OZ_GEOM_BACKEND, else cpu), gpu or auto\n"
            "\n"
            "A lighter static copy of the mesh at rest (world cm, at the world root, no history): border kept, the\n"
            "selected edges, the fat cuts and the UV seams kept exactly. Returns the new mesh."));
        return MS::kSuccess;
    }
    OzBackend backend = oz_geom_loader::default_backend();
    if (adb.isFlagSet("-cbk"))
    {
        MString name;
        adb.getFlagArgument("-cbk", 0, name);
        bool ok = true;
        backend = oz_geom_loader::backend_from_string(name.asChar(), &ok);
        if (!ok) { MGlobal::displayError("femRetopo: -computeBackend cpu, gpu or auto"); return MS::kInvalidParameter; }
    }

    // the mesh and its selected edges
    MSelectionList sel;
    adb.getObjects(sel);
    if (sel.length() == 0) MGlobal::getActiveSelectionList(sel);
    MDagPath shape;
    std::vector<int> features;
    for (unsigned int i = 0; i < sel.length(); ++i)
    {
        MDagPath p;
        MObject comp;
        if (sel.getDagPath(i, p, comp) != MS::kSuccess) continue;
        if (p.extendToShape() != MS::kSuccess || !p.node().hasFn(MFn::kMesh)) continue;
        if (shape.isValid())
        {
            MDagPath a = shape, b = p;
            a.pop(); b.pop();
            if (!(a == b)) { MGlobal::displayError("femRetopo: give one mesh (and its edges)"); return MS::kInvalidParameter; }
        }
        else
            shape = p;
        if (!comp.isNull() && comp.apiType() == MFn::kMeshEdgeComponent)
        {
            MIntArray ids;
            MFnSingleIndexedComponent(comp).getElements(ids);
            MFnMesh fn(p);
            int2 ev;
            for (unsigned int k = 0; k < ids.length(); ++k)
                if (fn.getEdgeVertices(ids[k], ev) == MS::kSuccess) { features.push_back(ev[0]); features.push_back(ev[1]); }
        }
    }
    if (!shape.isValid()) return no_mesh_error(kCommandName);
    MDagPath xf = shape;
    xf.pop();

    // fat cuts of the tFat this mesh is the outer / inner of
    bool keepCuts = true;
    if (adb.isFlagSet("-kfc")) adb.getFlagArgument("-kfc", 0, keepCuts);
    if (keepCuts)
    {
        for (MItDependencyNodes it; !it.isDone(); it.next())
        {
            MFnDependencyNode fnFat(it.thisNode());
            if (fnFat.typeName() != "tFat") continue;
            const char* side[2][2] = {{"iInner", "cutInnerEdges"}, {"iOuter", "cutOuterEdges"}};
            for (const auto& s : side)
            {
                MPlugArray src;
                fnFat.findPlug(s[0], false).connectedTo(src, true, false);
                if (src.length() == 0 || !src[0].node().hasFn(MFn::kDagNode)) continue;
                MDagPath sp;
                MDagPath::getAPathTo(src[0].node(), sp);
                sp.pop();
                if (!(sp == xf)) continue;
                MPlug cuts = fnFat.findPlug("cut", false);
                MFnMesh fn(shape);
                int2 ev;
                MObject edgesAttr = fnFat.attribute(MString(s[1]));
                for (unsigned int c = 0; c < cuts.numElements(); ++c)
                {
                    MObject obj = cuts.elementByPhysicalIndex(c).child(edgesAttr).asMObject();
                    if (obj.isNull()) continue;
                    const MIntArray ids = MFnIntArrayData(obj).array();
                    for (unsigned int k = 0; k < ids.length(); ++k)
                        if (fn.getEdgeVertices(ids[k], ev) == MS::kSuccess) { features.push_back(ev[0]); features.push_back(ev[1]); }
                }
            }
        }
    }

    // the mesh at rest in world cm
    const MDagPath rest = rest_shape(shape);
    MFnMesh fnRest(rest);
    const auto* rt = oz_geom_loader::retopo(backend, fnRest.numVertices());
    if (!rt)
    {
        MGlobal::displayError("femRetopo: OzRetopo.dll missing");
        return MS::kFailure;
    }
    MPointArray pts;
    fnRest.getPoints(pts, MSpace::kObject);
    const MMatrix m = xf.inclusiveMatrix();
    std::vector<float> pos(3 * (size_t)pts.length());
    for (unsigned int i = 0; i < pts.length(); ++i)
    {
        const MPoint p = pts[i] * m;
        pos[3 * i] = (float)p.x; pos[3 * i + 1] = (float)p.y; pos[3 * i + 2] = (float)p.z;
    }
    std::vector<int> tris;
    oz_mesh_surface::triangles(fnRest, pos.data(), pts.length(), nullptr, tris);
    bool keepUv = false;
    if (adb.isFlagSet("-kus")) adb.getFlagArgument("-kus", 0, keepUv);
    if (keepUv) uv_seam_edges(rt, fnRest, features);

    OzRemeshParams prm;
    rt->default_params(&prm);
    double d = 3.0;
    if (adb.isFlagSet("-r")) adb.getFlagArgument("-r", 0, d);
    prm.vertex_ratio = (float)std::max(1.0, d);
    MString method("qem");
    if (adb.isFlagSet("-m")) adb.getFlagArgument("-m", 0, method);
    prm.method = method == "isotropic" ? OZ_REMESH_ISOTROPIC : OZ_REMESH_QEM;
    if (prm.method == OZ_REMESH_QEM)
    {
        d = 15.0;
        if (adb.isFlagSet("-ma")) adb.getFlagArgument("-ma", 0, d);
        prm.min_angle_deg = (float)d;
        prm.flip_passes = 5;
    }
    prm.lift = 0;   // a surface of its own (no target to stay above)
    prm.feature_edges = features.empty() ? nullptr : features.data();
    prm.n_feature_edges = (int)features.size();
    std::vector<int> sym;
    MString symArg("auto");
    if (adb.isFlagSet("-sym")) adb.getFlagArgument("-sym", 0, symArg);
    double tol = 0.01;
    if (adb.isFlagSet("-st")) adb.getFlagArgument("-st", 0, tol);
    bool autoSym = false;
    if (symArg == "auto")
    {
        // a mesh that is its own mirror gets a symmetric remesh
        int ax = -1;
        float center = 0.f;
        sym.resize(pts.length());
        if (rt->detect_symmetry(pos.data(), (int)sym.size(), (float)tol, &ax, &center, sym.data()))
        {
            prm.symmetry_axis = ax;
            prm.symmetry_center = center;
            prm.symmetry_map = sym.data();
            autoSym = true;
        }
        else
            sym.clear();
    }
    else if (symArg != "off")
    {
        const int ax = symArg == "x" ? 0 : symArg == "y" ? 1 : symArg == "z" ? 2 : -1;
        if (ax < 0) { MGlobal::displayError("femRetopo: -symmetry auto, off, x, y or z"); return MS::kInvalidParameter; }
        double center = 0.0;
        if (adb.isFlagSet("-sc")) adb.getFlagArgument("-sc", 0, center);
        sym.resize(pts.length());
        const int missing = rt->mirror_vertex_map(pos.data(), (int)sym.size(), pos.data(), (int)sym.size(), ax,
                                                  (float)center, (float)tol, sym.data());
        if (missing > 0)
        {
            MGlobal::displayError(MString("femRetopo: ") + missing + " vertices of " + xf.partialPathName()
                                  + " have no mirror vertex (not symmetric, or raise -symmetryTolerance)");
            return MS::kFailure;
        }
        prm.symmetry_axis = ax;
        prm.symmetry_center = (float)center;
        prm.symmetry_map = sym.data();
    }

    OzRemeshResult res = {};
    char err[512] = {};
    OzResult rc = rt->remesh_fixed_border(pos.data(), (int)pos.size(), tris.data(), (int)tris.size(), nullptr, &prm, &res,
                                          err, sizeof(err));
    if (rc == OZ_ERR_INVALID_INPUT && autoSym)
    {
        // symmetric, but no central edge loop (or another symmetric case the remesh refuses): plain remesh
        MGlobal::displayWarning(MString("femRetopo: ") + xf.partialPathName() + " is symmetric (" + MString(std::string(1, "xyz"[prm.symmetry_axis]).c_str())
                                + ") but cannot be remeshed symmetrically: " + err + " - plain remesh");
        rt->free_remesh_result(&res);
        prm.symmetry_axis = -1;
        prm.symmetry_map = nullptr;
        autoSym = false;
        rc = rt->remesh_fixed_border(pos.data(), (int)pos.size(), tris.data(), (int)tris.size(), nullptr, &prm, &res, err,
                                     sizeof(err));
    }
    if (rc != OZ_OK)
    {
        MGlobal::displayError(MString("femRetopo: ") + err);
        rt->free_remesh_result(&res);
        return MS::kFailure;
    }
    const int nOut = res.n_positions / 3, nF = res.n_triangles / 3;
    MPointArray outPts(nOut);
    for (int i = 0; i < nOut; ++i) outPts[i] = MPoint(res.positions[3 * i], res.positions[3 * i + 1], res.positions[3 * i + 2]);
    MIntArray counts(nF, 3), conn(res.triangles, (unsigned int)res.n_triangles);
    rt->free_remesh_result(&res);
    MFnMesh fnNew;
    MObject newXf = fnNew.create(nOut, nF, outPts, counts, conn, MObject::kNullObj, &status);
    if (!status) return status;
    MString name;
    if (adb.isFlagSet("-n")) adb.getFlagArgument("-n", 0, name);
    if (name.length() == 0) name = MFnDagNode(xf).name() + "_retopo";
    MFnDagNode fnXf(newXf);
    m_created = fnXf.setName(unique_name(name, false));
    MDagPath newPath;
    MDagPath::getAPathTo(newXf, newPath);
    MGlobal::executeCommand(MString("sets -e -forceElement initialShadingGroup \"") + newPath.fullPathName() + "\"");
    MGlobal::displayInfo(MString("femRetopo: ") + xf.partialPathName() + " " + (int)pts.length() + " -> " + nOut
                         + " vertices, " + (int)(features.size() / 2) + " feature edges kept"
                         + (prm.symmetry_axis >= 0 ? MString(", symmetric across ") + MString(std::string(1, "xyz"[prm.symmetry_axis]).c_str()) + " = "
                            + prm.symmetry_center : MString()));
    setResult(m_created);
    return MS::kSuccess;
}

MStatus FemRetopoCommand::undoIt()
{
    if (m_created.length() > 0 && exists(m_created)) MGlobal::executeCommand(MString("delete \"") + m_created + "\"");
    return MS::kSuccess;
}
