#include "MeshToolCommands.h"
#include "MeshTools.h"
#include "OzFatRules.h"
#include "dll_loader/OzGeomLoader.h"
#include "TAttachmentNode.h"
#include "TMaterialNode.h"
#include "GeoData.h"
#include "FemQuery.h"
#include "PartMapping.h"

#include <maya/MArgDatabase.h>
#include <maya/MArgList.h>
#include <maya/MSelectionList.h>
#include <maya/MGlobal.h>
#include <maya/MDagPath.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnMesh.h>
#include "OzMeshSurface.h"
#include <maya/MFnPluginData.h>
#include <maya/MFnSingleIndexedComponent.h>
#include <maya/MPointArray.h>
#include <maya/MIntArray.h>
#include <maya/MItMeshEdge.h>
#include <maya/MPlug.h>
#include <maya/MPxDeformerNode.h>
#include <maya/MString.h>
#include <maya/MStringArray.h>

#include <algorithm>
#include <vector>

// -----------------------------------------------------------------------
// Flags (same names as the reference commands)
// -----------------------------------------------------------------------

#define kFlagHelp            "-h"
#define kFlagHelpLong        "-help"
#define kFlagSelect          "-sel"
#define kFlagSelectLong      "-select"
#define kFlagExcludeSelf     "-xs"
#define kFlagExcludeSelfLong "-excludeSelf"
#define kFlagExcludeOther    "-xo"
#define kFlagExcludeOtherLong "-excludeOthers"
#define kFlagRadius          "-r"
#define kFlagRadiusLong      "-radius"
#define kFlagMin             "-min"
#define kFlagMinLong         "-minThreshold"
#define kFlagMax             "-max"
#define kFlagMaxLong         "-maxThreshold"
#define kFlagMuscles         "-mu"
#define kFlagMusclesLong     "-muscles"
#define kFlagBones           "-bo"
#define kFlagBonesLong       "-bones"
#define kFlagReverse         "-rev"
#define kFlagReverseLong     "-reverse"

namespace
{
    // femMeshCheck flags, in CheckFlag bit order (mesh_tools::check_name gives the long names)
    const char* kCheckShortFlags[mesh_tools::kCheckCount] = {
        "-iso", "-v", "-vb", "-b", "-me", "-mv", "-st", "-sa", "-la", "-oe", "-dd", "-vol"
    };

    MString long_flag(int i) { return MString("-") + mesh_tools::check_name(i); }

    MString num(int n)
    {
        MString s;
        s += n;
        return s;
    }

    // Object list: command arguments, else the active selection
    MSelectionList get_objects(const MArgDatabase& adb)
    {
        MSelectionList sel;
        adb.getObjects(sel);
        if (sel.length() == 0)
            MGlobal::getActiveSelectionList(sel);
        return sel;
    }

    // Mesh shapes of the list (a transform gives its first visible mesh shape), order kept,
    // duplicates removed. Other objects are skipped with a warning.
    std::vector<MDagPath> collect_meshes(const MSelectionList& sel, const MString& cmd)
    {
        std::vector<MDagPath> meshes;
        for (unsigned int i = 0; i < sel.length(); ++i)
        {
            MDagPath path;
            if (sel.getDagPath(i, path) != MS::kSuccess)
            {
                MObject node;
                sel.getDependNode(i, node);
                MGlobal::displayWarning(cmd + ": object " + MFnDependencyNode(node).name()
                                        + " is not a mesh -- skipping it");
                continue;
            }
            if (!path.node().hasFn(MFn::kMesh))
            {
                unsigned int nShapes = 0;
                path.numberOfShapesDirectlyBelow(nShapes);
                bool found = false;
                for (unsigned int s = 0; s < nShapes && !found; ++s)
                {
                    MDagPath shape = path;
                    shape.extendToShapeDirectlyBelow(s);
                    if (shape.node().hasFn(MFn::kMesh) && !MFnDagNode(shape).isIntermediateObject())
                    {
                        path = shape;
                        found = true;
                    }
                }
                if (!found)
                {
                    MGlobal::displayWarning(cmd + ": object " + path.partialPathName()
                                            + " is not a mesh -- skipping it");
                    continue;
                }
            }
            if (std::find(meshes.begin(), meshes.end(), path) == meshes.end())
                meshes.push_back(path);
        }
        return meshes;
    }

    // World space triangulation of a mesh shape. polyVerts: vertex indices of all the polygons.
    void read_mesh(const MDagPath& path, mesh_tools::TriMesh& tm, std::vector<int>* polyVerts = nullptr)
    {
        MFnMesh fn(path);
        MPointArray pts;
        fn.getPoints(pts, MSpace::kWorld);
        tm.positions.resize(pts.length() * 3);
        for (unsigned int i = 0; i < pts.length(); ++i)
        {
            tm.positions[i * 3 + 0] = pts[i].x;
            tm.positions[i * 3 + 1] = pts[i].y;
            tm.positions[i * 3 + 2] = pts[i].z;
        }

        // Neutral triangulation law (OzSurfaceRules.h) at the float world positions, like the payload of a tGeo
        tm.tris.clear();
        tm.tri_face.clear();
        oz_mesh_surface::triangles(fn, tm.positions.data(), pts.length(), nullptr, tm.tris, &tm.tri_face);

        if (polyVerts)
        {
            MIntArray counts, verts;
            fn.getVertices(counts, verts);
            polyVerts->assign(verts.length(), 0);
            for (unsigned int i = 0; i < verts.length(); ++i)
                (*polyVerts)[i] = verts[i];
        }
    }

    MString transform_name(const MDagPath& shape)
    {
        MDagPath xf = shape;
        xf.pop();
        return xf.partialPathName();
    }

    // Component object (vertices or faces) of the given indices
    MObject make_component(MFn::Type type, const std::vector<int>& ids)
    {
        MFnSingleIndexedComponent fnComp;
        MObject comp = fnComp.create(type);
        MIntArray arr((unsigned int)ids.size());
        for (size_t i = 0; i < ids.size(); ++i)
            arr[(unsigned int)i] = ids[i];
        fnComp.addElements(arr);
        return comp;
    }

    // Appends the compact selection strings (mesh.vtx[0:3] ...) of the components
    void append_components(const MDagPath& path, MFn::Type type, const std::vector<int>& ids,
                           MStringArray& out, MSelectionList* toSelect = nullptr)
    {
        if (ids.empty()) return;
        const MObject comp = make_component(type, ids);
        MSelectionList sl;
        sl.add(path, comp);
        MStringArray strs;
        sl.getSelectionStrings(strs);
        for (unsigned int i = 0; i < strs.length(); ++i)
            out.append(strs[i]);
        if (toSelect) toSelect->add(path, comp, true);
    }

    // GeoPayload carried by a GeoData plug, nullptr when not connected / not a GeoData
    const GeoPayload* read_payload(const MObject& dataObj)
    {
        if (dataObj.isNull() || dataObj.apiType() != MFn::kPluginData)
            return nullptr;
        MFnPluginData fn(dataObj);
        if (fn.typeId() != GeoData::kTypeId)
            return nullptr;
        const GeoData* gd = static_cast<const GeoData*>(fn.constData());
        return gd ? &gd->payload : nullptr;
    }
}

// =======================================================================
// femMeshCheck
// =======================================================================

const char* FemMeshCheckCommand::kCommandName = "femMeshCheck";

void* FemMeshCheckCommand::creator() { return new FemMeshCheckCommand(); }

MSyntax FemMeshCheckCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp,   kFlagHelpLong);
    syntax.addFlag(kFlagSelect, kFlagSelectLong);
    for (int i = 0; i < mesh_tools::kCheckCount; ++i)
        syntax.addFlag(kCheckShortFlags[i], long_flag(i).asChar());
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemMeshCheckCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;

    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(
            "femMeshCheck [flags] [meshes]\n"
            "-h    -help                  return this message\n"
            "-sel  -select                selects problem areas, in addition to returning them\n"
            "-iso  -isolatedVertices      find vertices that aren't part of any face\n"
            "-v    -nonFiniteVertices     find vertices with NaN or Inf coordinates\n"
            "-vb   -badVertexCoordinates  find vertices with NaN, Inf, or suspiciously large coordinates (>= 1e16)\n"
            "-b    -boundaryEdges         find vertices on the mesh boundary\n"
            "-me   -nonmanifoldEdges      find non-manifold edges - those with more than two adjacent faces\n"
            "-mv   -nonmanifoldVertices   find non-manifold vertices - those with more than one adjacent component\n"
            "-st   -smallTriangles        find very small triangles (2 * area < 1e-10 * max(1, bboxDiagonal * sqrt(3 / numTriangles)))\n"
            "-sa   -smallTriangleAngles   find triangles with an angle <= 1 degree\n"
            "-la   -largeTriangleAngles   find triangles with an angle > 179 degrees\n"
            "-oe   -unorientedEdges       find edges between inconsistently oriented triangles\n"
            "-dd   -degenerateDihedrals   find edges between triangles folded over each other\n"
            "-vol  -negativeVolume        find meshes with non-positive volume, assuming the mesh is closed and manifold\n"
            "\n"
            "Checks meshes (world space) for potential problems.\n"
            "If no check flag is specified, all checks are run.\n"
            "Prints a message per failing mesh and returns the problem vertices (or the mesh itself\n"
            "for -negativeVolume)."));
        return MS::kSuccess;
    }

    unsigned int checks = 0;
    for (int i = 0; i < mesh_tools::kCheckCount; ++i)
        if (adb.isFlagSet(kCheckShortFlags[i]))
            checks |= 1u << i;
    if (checks == 0)
        checks = mesh_tools::kAllChecks;

    const std::vector<MDagPath> meshes = collect_meshes(get_objects(adb), kCommandName);
    if (meshes.empty())
    {
        MGlobal::displayError(MString(kCommandName) + ": no mesh specified or selected");
        return MS::kFailure;
    }

    MStringArray result;
    MSelectionList toSelect;
    for (const MDagPath& path : meshes)
    {
        mesh_tools::TriMesh tm;
        std::vector<int> polyVerts;
        read_mesh(path, tm, &polyVerts);
        const mesh_tools::MeshCheckResult res = mesh_tools::check_mesh(tm, polyVerts, checks);
        if (res.failed == 0)
            continue;

        const MString name = transform_name(path);
        MString msg = name + " failed checks:";
        for (int i = 0; i < mesh_tools::kCheckCount; ++i)
            if (res.failed & (1u << i))
                msg += MString(" ") + long_flag(i);
        MGlobal::displayError(msg);

        // A mesh level failure reports the whole mesh (its components are then redundant)
        if (res.failed & mesh_tools::kNegativeVolume)
        {
            MDagPath xf = path;
            xf.pop();
            result.append(name);
            toSelect.add(xf, MObject::kNullObj, true);
            continue;
        }
        std::vector<int> ids;
        for (int v = 0; v < (int)res.bad_vertex.size(); ++v)
            if (res.bad_vertex[v]) ids.push_back(v);
        append_components(path, MFn::kMeshVertComponent, ids, result, &toSelect);
    }

    if (result.length() > 0)
        setResult(result);
    if (adb.isFlagSet(kFlagSelect) && toSelect.length() > 0)
        MGlobal::setActiveSelectionList(toSelect);
    return MS::kSuccess;
}

// =======================================================================
// femFindIntersections
// =======================================================================

const char* FemFindIntersectionsCommand::kCommandName = "femFindIntersections";

void* FemFindIntersectionsCommand::creator() { return new FemFindIntersectionsCommand(); }

MSyntax FemFindIntersectionsCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp,         kFlagHelpLong);
    syntax.addFlag(kFlagExcludeSelf,  kFlagExcludeSelfLong);
    syntax.addFlag(kFlagExcludeOther, kFlagExcludeOtherLong);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemFindIntersectionsCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;

    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(
            "femFindIntersections [<mesh1> ... <meshN>]\n"
            "  -h   -help           Print this help message.\n"
            "  -xs  -excludeSelf    Do not return self intersections.\n"
            "  -xo  -excludeOthers  Do not return intersections between different meshes.\n"
            "\n"
            "Find all the faces of the specified/selected meshes that intersect other faces in any\n"
            "of the meshes (world space, touching faces count). Faces sharing a vertex are never\n"
            "tested against each other. The faces are returned as selection strings.\n"
            "With both -xs and -xo, this command does nothing."));
        return MS::kSuccess;
    }

    const bool excludeSelf   = adb.isFlagSet(kFlagExcludeSelf);
    const bool excludeOthers = adb.isFlagSet(kFlagExcludeOther);
    if (excludeSelf && excludeOthers)
    {
        MGlobal::displayWarning(MString(kCommandName) + " -excludeSelf -excludeOthers does nothing");
        return MS::kSuccess;
    }

    const std::vector<MDagPath> meshes = collect_meshes(get_objects(adb), kCommandName);
    if (meshes.empty())
    {
        MGlobal::displayError(MString(kCommandName) + ": no meshes specified");
        return MS::kFailure;
    }

    std::vector<mesh_tools::TriMesh> tms(meshes.size());
    std::vector<const mesh_tools::TriMesh*> ptrs;
    for (size_t m = 0; m < meshes.size(); ++m)
    {
        read_mesh(meshes[m], tms[m]);
        ptrs.push_back(&tms[m]);
    }

    const std::vector<std::vector<char>> hits =
        mesh_tools::find_intersecting_triangles(ptrs, !excludeSelf, !excludeOthers);

    MStringArray result;
    for (size_t m = 0; m < meshes.size(); ++m)
    {
        std::vector<int> faces;
        for (int t = 0; t < tms[m].n_tris(); ++t)
            if (hits[m][t]) faces.push_back(tms[m].tri_face[t]);
        std::sort(faces.begin(), faces.end());
        faces.erase(std::unique(faces.begin(), faces.end()), faces.end());
        append_components(meshes[m], MFn::kMeshPolygonComponent, faces, result);
    }
    setResult(result);
    return MS::kSuccess;
}

// =======================================================================
// femFindVerticesByProximity
// =======================================================================

const char* FemFindVerticesByProximityCommand::kCommandName = "femFindVerticesByProximity";

void* FemFindVerticesByProximityCommand::creator() { return new FemFindVerticesByProximityCommand(); }

MSyntax FemFindVerticesByProximityCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp,   kFlagHelpLong);
    syntax.addFlag(kFlagRadius, kFlagRadiusLong, MSyntax::kDouble);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemFindVerticesByProximityCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;

    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(
            "femFindVerticesByProximity [flags] [<mesh1> <mesh2>]\n"
            "  -h   -help     <n/a>      this message\n"
            "  -r   -radius   <float>    radius used for proximity detection (default 0.25)\n"
            "\n"
            "Select/specify a pair of meshes. The result contains the vertices of the first mesh\n"
            "whose distance to the surface of the second mesh is <= radius (world space). eg:\n"
            "  femFindVerticesByProximity -r 0.5;"));
        return MS::kSuccess;
    }

    double radius = 0.25;
    if (adb.isFlagSet(kFlagRadius))
        adb.getFlagArgument(kFlagRadius, 0, radius);

    const std::vector<MDagPath> meshes = collect_meshes(get_objects(adb), kCommandName);
    if (meshes.size() != 2)
    {
        MGlobal::displayError(MString(kCommandName) + ": exactly two mesh objects must be specified or selected ("
                              + num((int)meshes.size()) + " found)");
        return MS::kInvalidParameter;
    }

    mesh_tools::TriMesh first, second;
    read_mesh(meshes[0], first);
    read_mesh(meshes[1], second);
    const std::vector<double> dist = mesh_tools::closest_distances(first.positions, second);

    std::vector<int> ids;
    for (int v = 0; v < (int)dist.size(); ++v)
        if (dist[v] <= radius) ids.push_back(v);

    MStringArray result;
    append_components(meshes[0], MFn::kMeshVertComponent, ids, result);
    setResult(result);
    return MS::kSuccess;
}

// =======================================================================
// femPaintAttachmentsByProximity
// =======================================================================

const char* FemPaintAttachmentsByProximityCommand::kCommandName = "femPaintAttachmentsByProximity";

void* FemPaintAttachmentsByProximityCommand::creator() { return new FemPaintAttachmentsByProximityCommand(); }

MSyntax FemPaintAttachmentsByProximityCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp, kFlagHelpLong);
    syntax.addFlag(kFlagMin,  kFlagMinLong, MSyntax::kDouble);
    syntax.addFlag(kFlagMax,  kFlagMaxLong, MSyntax::kDouble);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemPaintAttachmentsByProximityCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;

    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(
            "femPaintAttachmentsByProximity [flags] [<tAttachment>]\n"
            "  -h     -help           <n/a>    this message\n"
            "  -min   -minThreshold   <float>  distance up to which the weight is 1 (default 0.5)\n"
            "  -max   -maxThreshold   <float>  distance from which the weight is 0 (default 2.0)\n"
            "\n"
            "Repaints the source weight map of the tAttachment from the distance of each source vertex\n"
            "to the target surface (rest pose, world space): 1 below min, 0 above max, linear in between.\n"
            "The target map is left untouched. eg:\n"
            "  femPaintAttachmentsByProximity -min 0.5 -max 2.0 tAttachment1;"));
        return MS::kSuccess;
    }

    double minD = 0.5, maxD = 2.0;
    if (adb.isFlagSet(kFlagMin)) adb.getFlagArgument(kFlagMin, 0, minD);
    if (adb.isFlagSet(kFlagMax)) adb.getFlagArgument(kFlagMax, 0, maxD);

    const MSelectionList sel = get_objects(adb);
    if (sel.length() != 1)
    {
        MGlobal::displayError(MString(kCommandName) + ": expected exactly 1 tAttachment, found "
                              + num((int)sel.length()));
        return MS::kInvalidParameter;
    }
    MObject node;
    sel.getDependNode(0, node);
    MFnDependencyNode fnNode(node);
    if (node.isNull() || fnNode.typeId() != TAttachmentNode::typeId)
    {
        MGlobal::displayError(MString(kCommandName) + ": the specified node must be a tAttachment");
        return MS::kInvalidParameter;
    }

    // Rest pose world space geometry (cm), as seen by the attachment itself
    const MObject srcObj = MPlug(node, TAttachmentNode::aInGeo1Data).asMObject();
    const MObject tgtObj = MPlug(node, TAttachmentNode::aInGeo2).asMObject();
    const GeoPayload* src = read_payload(srcObj);
    const GeoPayload* tgt = read_payload(tgtObj);
    if (!src || !tgt || src->positions.empty() || tgt->positions.empty())
    {
        MGlobal::displayError(fnNode.name() + ": source (iGeo1Data) or target (iGeo2) geometry is not connected");
        return MS::kFailure;
    }

    const std::vector<double> srcPoints(src->positions.begin(), src->positions.end());
    mesh_tools::TriMesh target;
    target.positions.assign(tgt->positions.begin(), tgt->positions.end());
    target.tris = tgt->surface_tris;
    const std::vector<double> dist = mesh_tools::closest_distances(srcPoints, target);

    MPlug weightsPlug = MPlug(node, MPxDeformerNode::weightList).elementByLogicalIndex(0)
                            .child(MPxDeformerNode::weights);
    int nOne = 0, nZero = 0;
    for (unsigned int v = 0; v < (unsigned int)dist.size(); ++v)
    {
        const double w = mesh_tools::proximity_weight(dist[v], minD, maxD);
        if (w >= 1.0) ++nOne;
        else if (w <= 0.0) ++nZero;
        m_mod.newPlugValueFloat(weightsPlug.elementByLogicalIndex(v), (float)w);
    }

    m_isUndoable = true;
    status = redoIt();
    if (!status) return status;

    MGlobal::displayInfo(MString("[") + kCommandName + "] " + fnNode.name() + ": "
                         + num((int)dist.size()) + " source weights painted (min " + minD + ", max " + maxD
                         + "): " + num(nOne) + " at 1, " + num(nZero) + " at 0, "
                         + num((int)dist.size() - nOne - nZero) + " in between");
    return MS::kSuccess;
}

MStatus FemPaintAttachmentsByProximityCommand::redoIt()
{
    return m_mod.doIt();
}

MStatus FemPaintAttachmentsByProximityCommand::undoIt()
{
    return m_mod.undoIt();
}

// =======================================================================
// femPaintMaterialByProximity
// =======================================================================

const char* FemPaintMaterialByProximityCommand::kCommandName = "femPaintMaterialByProximity";

void* FemPaintMaterialByProximityCommand::creator() { return new FemPaintMaterialByProximityCommand(); }

MSyntax FemPaintMaterialByProximityCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagHelp,    kFlagHelpLong);
    syntax.addFlag(kFlagMin,     kFlagMinLong, MSyntax::kDouble);
    syntax.addFlag(kFlagMax,     kFlagMaxLong, MSyntax::kDouble);
    syntax.addFlag(kFlagMuscles, kFlagMusclesLong);
    syntax.addFlag(kFlagBones,   kFlagBonesLong);
    syntax.addFlag(kFlagReverse, kFlagReverseLong);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemPaintMaterialByProximityCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;

    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(
            "femPaintMaterialByProximity [flags] [<tMaterial> [<target meshes>]]\n"
            "  -h     -help           <n/a>    this message\n"
            "  -min   -minThreshold   <float>  distance up to which the weight is 1 (default 0.5)\n"
            "  -max   -maxThreshold   <float>  distance from which the weight is 0 (default 2.0)\n"
            "  -mu    -muscles        <n/a>    targets = the muscles (tissues other than fats and cloths)\n"
            "  -bo    -bones          <n/a>    targets = the bones (neither flag: muscles and bones)\n"
            "  -rev   -reverse        <n/a>    paint 1 - weight: 1 far from the targets, 0 on them\n"
            "\n"
            "Repaints the weights of the tMaterial on every mesh it deforms (inner and outer of a fat) from the\n"
            "distance of each vertex to the targets (rest pose, world space). Target meshes given after the\n"
            "tMaterial replace the muscles / bones of the scene. eg:\n"
            "  femPaintMaterialByProximity -bones -min 0.5 -max 3.0 -reverse tMaterial2;"));
        return MS::kSuccess;
    }

    double minD = 0.5, maxD = 2.0;
    if (adb.isFlagSet(kFlagMin)) adb.getFlagArgument(kFlagMin, 0, minD);
    if (adb.isFlagSet(kFlagMax)) adb.getFlagArgument(kFlagMax, 0, maxD);
    const bool reverse = adb.isFlagSet(kFlagReverse);
    bool useMuscles = adb.isFlagSet(kFlagMuscles), useBones = adb.isFlagSet(kFlagBones);
    if (!useMuscles && !useBones) useMuscles = useBones = true;

    // First object: the tMaterial; the next ones: explicit targets
    const MSelectionList sel = get_objects(adb);
    MObject node;
    if (sel.length() > 0) sel.getDependNode(0, node);
    MFnDependencyNode fnNode(node);
    if (node.isNull() || fnNode.typeId() != TMaterialNode::typeId)
    {
        MGlobal::displayError(MString(kCommandName) + ": the first object must be a tMaterial");
        return MS::kInvalidParameter;
    }
    const MObject inObj = MPlug(node, TMaterialNode::aInGeo).asMObject();   // keeps the payload alive
    const GeoPayload* pl = read_payload(inObj);
    if (!pl || pl->positions.empty())
    {
        MGlobal::displayError(fnNode.name() + ": no geometry on iGeo");
        return MS::kFailure;
    }
    // The first tMaterial of a body is the base layer: it is not paintable
    if (pl->material_layers.empty())
    {
        MGlobal::displayError(fnNode.name() + " is the base material of its body, it cannot be painted: add a material "
                              "layer (fem -material) and paint that one");
        return MS::kInvalidParameter;
    }

    // Targets: rest payloads of the scene bodies (or of the explicitly given meshes), merged in one surface
    MSelectionList explicitList;
    for (unsigned int i = 1; i < sel.length(); ++i)
    {
        MDagPath p;
        if (sel.getDagPath(i, p) == MS::kSuccess) explicitList.add(p);
    }
    std::vector<MDagPath> explicitMeshes = collect_meshes(explicitList, kCommandName);

    mesh_tools::TriMesh target;
    MStringArray targetNames;
    auto appendSurface = [&](const std::vector<double>& pos, const std::vector<int>& tris)
    {
        const int base = target.n_verts();
        target.positions.insert(target.positions.end(), pos.begin(), pos.end());
        for (int t : tris) target.tris.push_back(t + base);
    };

    bool sceneHasSolver = false;
    const fem_query::Scope scope = fem_query::resolve(MSelectionList(), sceneHasSolver);
    for (const fem_query::Body& body : scope.bodies)
    {
        if (std::find(body.chain.begin(), body.chain.end(), node) != body.chain.end()) continue;   // its own body
        const MString type = fem_query::body_type(body);
        MObject dataNode;
        if (explicitMeshes.empty())
        {
            if (type == "tBone" && useBones) dataNode = body.node;
            else if (type == "tTissue" && useMuscles
                     && !MFnDependencyNode(body.geo).findPlug("iFatData", false).isDestination())
                dataNode = body.geo;
        }
        else
        {
            // a given mesh simulated as a body: its rest payload rather than its current pose
            for (auto it = explicitMeshes.begin(); it != explicitMeshes.end(); ++it)
            {
                MDagPath xf = *it;
                xf.pop();
                if (!(xf == body.mesh)) continue;
                dataNode = (type == "tBone") ? body.node : body.geo;
                explicitMeshes.erase(it);
                break;
            }
        }
        if (dataNode.isNull()) continue;
        const MObject tObj = MFnDependencyNode(dataNode).findPlug("oGeo", false).asMObject();
        const GeoPayload* tp = read_payload(tObj);
        if (!tp || tp->positions.empty()) continue;
        appendSurface(std::vector<double>(tp->positions.begin(), tp->positions.end()), tp->surface_tris);
        targetNames.append(fem_query::mesh_name(body, false));
    }
    for (const MDagPath& m : explicitMeshes)   // plain meshes: their current world pose
    {
        mesh_tools::TriMesh tm;
        read_mesh(m, tm);
        appendSurface(tm.positions, tm.tris);
        targetNames.append(transform_name(m));
    }
    if (target.n_verts() == 0)
    {
        MGlobal::displayError(MString(kCommandName) + ": no target found (" + (useMuscles ? "muscles" : "")
                              + (useMuscles && useBones ? " / " : "") + (useBones ? "bones" : "") + ")");
        return MS::kFailure;
    }

    const std::vector<double> points(pl->positions.begin(), pl->positions.end());
    const std::vector<double> dist = mesh_tools::closest_distances(points, target);
    const int nv = (int)dist.size();
    std::vector<float> w((size_t)nv);
    for (int v = 0; v < nv; ++v)
    {
        const double x = mesh_tools::proximity_weight(dist[v], minD, maxD);
        w[(size_t)v] = (float)(reverse ? 1.0 - x : x);
    }

    // Payload vertices -> weightList[geometry]: geometry 0 = the whole payload (sim mesh)
    MPlug wlPlug(node, MPxDeformerNode::weightList);
    int written = 0, nOne = 0, nZero = 0;
    auto writeGeom = [&](unsigned int geom, int offset, int count)
    {
        MPlug weightsPlug = wlPlug.elementByLogicalIndex(geom).child(MPxDeformerNode::weights);
        for (int i = 0; i < count; ++i)
        {
            const float x = w[(size_t)(offset + i)];
            if (x >= 1.f) ++nOne;
            else if (x <= 0.f) ++nZero;
            m_mod.newPlugValueFloat(weightsPlug.elementByLogicalIndex((unsigned int)i), x);
        }
        written += count;
    };
    writeGeom(0, 0, nv);   // one geometry: the combined sim mesh of a multi-part body is an ordinary mesh
    if (written == 0)
    {
        MGlobal::displayError(fnNode.name() + ": no deformed mesh matches its geometry");
        return MS::kFailure;
    }

    m_isUndoable = true;
    status = redoIt();
    if (!status) return status;

    MGlobal::displayInfo(MString("[") + kCommandName + "] " + fnNode.name() + ": " + num(written)
                         + " weights painted from " + num((int)targetNames.length()) + " targets (min " + minD
                         + ", max " + maxD + (reverse ? ", reversed" : "") + "): " + num(nOne) + " at 1, "
                         + num(nZero) + " at 0, " + num(written - nOne - nZero) + " in between");
    setResult(targetNames);
    return MS::kSuccess;
}

MStatus FemPaintMaterialByProximityCommand::redoIt()
{
    return m_mod.doIt();
}

MStatus FemPaintMaterialByProximityCommand::undoIt()
{
    return m_mod.undoIt();
}

std::vector<MDagPath> mesh_tool_commands::collectMeshes(const MSelectionList& sel, const MString& cmd)
{
    return collect_meshes(sel, cmd);
}

// =======================================================================
// fem -restShape -pullBackGeo
// =======================================================================

namespace
{
    MStatus mesh_shape_of(const MString& name, MDagPath& shape)
    {
        MSelectionList sl;
        std::vector<MDagPath> meshes;
        if (sl.add(name) == MS::kSuccess)
            meshes = collect_meshes(sl, "fem -restShape -pullBackGeo");
        if (meshes.empty())
        {
            MGlobal::displayError(MString("[fem] -pullBackGeo: selected DAG object ") + name + " is not a mesh");
            return MS::kInvalidParameter;
        }
        shape = meshes[0];
        return MS::kSuccess;
    }

    MStringArray mel_array(const MString& cmd)
    {
        MStringArray out;
        MGlobal::executeCommand(cmd, out);
        return out;
    }
}

int mesh_tool_commands::cutRegions(const MObject& mesh, const std::vector<int>& cutEdges, std::vector<int>* faceRegion,
                                   std::vector<int>* openEnds)
{
    MObject obj = mesh;
    MFnMesh fn(obj);
    // the regions law of tFat (OzFatRules.h): the edge table of the polygons, the cut edges by their vertex pair. OzFatTools.dll
    // (callable outside Maya); the same mesh_tools code linked in the plugin when it is missing
    oz_fat::RegionFns fns;
    fns.edge_table  = mesh_tools::mesh_edge_table;
    fns.cut_regions = mesh_tools::mesh_cut_regions;
    if (const auto* ft = oz_geom_loader::fat_tools())
    {
        if (ft->mesh_edge_table) fns.edge_table = ft->mesh_edge_table;
        if (ft->mesh_cut_regions) fns.cut_regions = ft->mesh_cut_regions;
    }
    MIntArray faceCounts, faceVerts;
    fn.getVertices(faceCounts, faceVerts);
    std::vector<int> counts((size_t)faceCounts.length()), verts((size_t)faceVerts.length());
    for (unsigned int i = 0; i < faceCounts.length(); ++i) counts[i] = faceCounts[i];
    for (unsigned int i = 0; i < faceVerts.length(); ++i) verts[i] = faceVerts[i];
    std::vector<std::pair<int, int>> pairs;
    for (int e : cutEdges)
    {
        int2 ev;
        if (e >= 0 && e < fn.numEdges() && fn.getEdgeVertices(e, ev) == MS::kSuccess) pairs.push_back({ev[0], ev[1]});
    }
    std::vector<int> regions, ends;
    const int nRegions = oz_fat::cut_regions_of_pairs(fns, counts.data(), (int)counts.size(), verts.data(), fn.numVertices(), pairs, regions, ends);
    if (nRegions < 0) return nRegions;
    if (faceRegion) *faceRegion = std::move(regions);
    if (openEnds) *openEnds = std::move(ends);
    return nRegions;
}

MStatus mesh_tool_commands::pullBackRestShape(const MString& neutral, const MString& simulated,
                                              const MString& sculpted, int smoothing,
                                              MStringArray& undoCmds, MString& result)
{
    const MString names[3] = { neutral, simulated, sculpted };
    MDagPath paths[3];
    mesh_tools::TriMesh meshes[3];
    for (int i = 0; i < 3; ++i)
    {
        const MStatus s = mesh_shape_of(names[i], paths[i]);
        if (!s) return s;
        read_mesh(paths[i], meshes[i]);
    }
    if (meshes[1].n_tris() != meshes[0].n_tris() || meshes[2].n_tris() != meshes[0].n_tris())
    {
        MGlobal::displayError("[fem] -pullBackGeo: input meshes do not have the same number of triangles");
        return MS::kInvalidParameter;
    }
    if (meshes[1].n_verts() != meshes[0].n_verts() || meshes[2].n_verts() != meshes[0].n_verts())
    {
        MGlobal::displayError("[fem] -pullBackGeo: input meshes do not have the same number of vertices");
        return MS::kInvalidParameter;
    }

    // Triangulation of the neutral mesh only (Maya triangulates a quad according to its shape)
    std::vector<double> out;
    const int skipped = mesh_tools::pull_back_geo(meshes[0].tris, meshes[0].positions, meshes[1].positions,
                                                  meshes[2].positions, smoothing, out);
    if (skipped > 0)
        MGlobal::displayWarning(MString("[fem] -pullBackGeo: ") + num(skipped)
                                + " zero-area simulated triangle(s) ignored");

    // Copy of the sculpted mesh at the world root, identity transform, no history
    MDagPath sculptXf = paths[2];
    sculptXf.pop();
    const MString base = MFnDependencyNode(sculptXf.node()).name();
    MStringArray dup = mel_array(MString("duplicate -rr -name \"") + base + "_rest_shape_corrective\" \""
                                 + sculptXf.fullPathName() + "\"");
    if (dup.length() == 0)
    {
        MGlobal::displayError(MString("[fem] -pullBackGeo: cannot duplicate ") + base);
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

    MSelectionList sl;
    MDagPath copyPath;
    if (sl.add(copy) != MS::kSuccess || sl.getDagPath(0, copyPath) != MS::kSuccess
        || copyPath.extendToShape() != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] -pullBackGeo: cannot find the shape of ") + copy);
        return MS::kFailure;
    }
    MPointArray pts((unsigned int)(out.size() / 3));
    for (unsigned int i = 0; i < pts.length(); ++i)
        pts[i] = MPoint(out[i * 3], out[i * 3 + 1], out[i * 3 + 2]);
    MFnMesh(copyPath).setPoints(pts, MSpace::kObject);

    copyPath.pop();
    result = MFnDependencyNode(copyPath.node()).name();
    undoCmds.append(MString("delete \"") + copyPath.fullPathName() + "\";");
    MGlobal::displayInfo(MString("[fem] Rest shape corrective: ") + result + " (smoothing " + num(smoothing) + ")");
    return MS::kSuccess;
}
