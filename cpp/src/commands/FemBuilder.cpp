#include "FemBuilder.h"
#include "TRetopoNode.h"
#include "FemGlobals.h"
#include "FemGlobalsNode.h"
#include "FEMLog.h"
#include "FemQuery.h"
#include "TRivetToBoneNode.h"
#include "TEmbedderNode.h"
#include "TGeoNode.h"
#include "SofaSolverShapeNode.h"
#include "TSetNode.h"
#include "OzSetApply.h"
#include "CollisionSets.h"
#include "OzOverrideAttrs.h"
#include "OzBoneAnchor.h"
#include "OzLoaCurveRules.h"
#include "OzTetsRules.h"
#include "TDampingProbeNode.h"
#include "TOverrideControllerNode.h"
#include "TAttributeOverrideNode.h"
#include "TSolverLinkNode.h"
#include "OzSolverDeps.h"
#include "OzOverrideController.h"
#include "dll_loader/FEMGeomLoader.h"
#include "dll_loader/OzGeomLoader.h"

#include <maya/MSelectionList.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnMesh.h>
#include <maya/MFnAttribute.h>
#include <maya/MFnNurbsCurve.h>
#include <maya/MFnGeometryFilter.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MFnMeshData.h>
#include <maya/MFnMatrixData.h>
#include <maya/MPxDeformerNode.h>
#include <maya/MFnPointArrayData.h>
#include <maya/MIntArray.h>
#include <maya/MGlobal.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MObjectHandle.h>
#include <maya/MPlug.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MPlugArray.h>
#include <maya/MDagPath.h>
#include <maya/MBoundingBox.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MDoubleArray.h>
#include <maya/MPointArray.h>
#include <maya/MPoint.h>
#include <maya/MVector.h>
#include <maya/MMatrix.h>
#include <maya/MAnimControl.h>
#include <maya/MTime.h>
#include <maya/MDistance.h>
#include <maya/MMeshIntersector.h>
#include <maya/MAngle.h>

#include <cctype>
#include <climits>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// Trim whitespace + newlines from an MString
static MString trimResult(MString s);
static MStringArray melStrArr(const MString& cmd);

// tRetopo downstream of a tFatProject (oProjected -> inMesh), "" when the inner keeps the topology of the projection
static MString retopoOfFatProject(const MString& fp)
{
    MStringArray r = melStrArr(MString("listConnections -source false -destination true -type tRetopo \"") + fp + ".oProjected\"");
    return r.length() > 0 ? trimResult(r[0]) : MString();
}

// tFatProject feeding a tRetopo (inMesh <- oProjected), "" when none
static MString fatProjectOfRetopo(const MString& retopo)
{
    MStringArray r = melStrArr(MString("listConnections -source true -destination false -type tFatProject \"") + retopo + ".inMesh\"");
    return r.length() > 0 ? trimResult(r[0]) : MString();
}

// Plug whose consumers are the inner of a projected fat (the rest geometry): the light mesh of its tRetopo, else oMesh
static MString fatInnerPlug(const MString& fp)
{
    const MString rt = retopoOfFatProject(fp);
    return rt.length() > 0 ? rt + ".outMesh" : fp + ".oMesh";
}

// Plug at the head of the inner stack (the first deformer of the inner reads it): the output of its tRetopo (a deformer after the
// tFatProject), else outputGeometry[0]
static MString fatStackPlug(const MString& fp)
{
    const MString rt = retopoOfFatProject(fp);
    return (rt.length() > 0 ? rt : fp) + ".outputGeometry[0]";
}

// Undo command deleting a node only when it still exists (it may have gone with another one). A locked node (the
// tFatProject of a projected fat, see lockFatProject) is unlocked first.
static MString deleteIfExists(const MString& node)
{
    return MString("if (`objExists \"") + node + "\"`) { if (`nodeType \"" + node + "\"` == \"tFatProject\" || `nodeType \"" + node
           + "\"` == \"tRetopo\") fem -fatUnlock \"" + node + "\"; delete \"" + node + "\"; }";
}

static MString melQuoted(const MString& cmd);

// One MEL string deleting each node that still exists when it runs, one at a time. Inside an MDGModifier a failed command
// stays pending and every later doIt() replays it first: a node already gone (deleted with the history of another one)
// must never make the delete fail. A node that cannot be deleted is named in a warning and the next ones still go (a MEL
// error would stop the whole string).
static MString deleteEachIfExists(const MStringArray& nodes)
{
    MString cmd;
    for (unsigned int i = 0; i < nodes.length(); ++i)
        cmd += MString("if (catch(eval(") + melQuoted(deleteIfExists(nodes[i])) + "))) warning \"[fem] could not delete "
             + nodes[i] + "\"; ";
    return cmd;
}

// A tFatProject in the stack of its inner is locked: Maya's delete of the inner mesh (cascade over its history) leaves it
// alive and reconnects its oMesh to the tPart / tFat, so that fem -fatInner regenerates the inner. Connections and
// attributes stay editable, only delete and rename are refused (fem -remove, bake, undo unlock it first).
static void lockFatProject(const MString& fatProject, bool lock)
{
    // The API, not the lockNode command: the command is undoable and was run from the undo / redo of other fem commands
    MSelectionList sel;
    MObject node;
    if (sel.add(fatProject) == MS::kSuccess && sel.getDependNode(0, node) == MS::kSuccess)
    {
        MFnDependencyNode fn(node);
        fn.setLocked(lock);
    }
}

static MString trimResult(MString s)
{
    std::string str = s.asChar();
    while (!str.empty() && (str.back() == '\n' || str.back() == '\r' || str.back() == ' '))
        str.pop_back();
    while (!str.empty() && (str.front() == '\n' || str.front() == '\r' || str.front() == ' '))
        str.erase(str.begin());
    return MString(str.c_str());
}

// Execute a single-expression MEL command, return result string (trimmed).
// Cmd must be a single expression (no multiline blocks) — use melExec for side effects.
static MString melStr(const MString& cmd)
{
    MString result;
    MStatus s = MGlobal::executeCommand(cmd, result, false, false);
    if (s != MS::kSuccess)
        FEM_LOG(std::string("[FemBuilder] MEL error in: ") + cmd.asChar());
    return trimResult(result);
}

// Execute a single-expression MEL command returning a string array.
static MStringArray melStrArr(const MString& cmd)
{
    MStringArray results;
    MStatus s = MGlobal::executeCommand(cmd, results, false, false);
    if (s != MS::kSuccess)
        FEM_LOG(std::string("[FemBuilder] MEL error in: ") + cmd.asChar());
    return results;
}

// Modifier of the innermost fem_builder::MelModifierScope (null outside one)
static MDGModifier* s_melModifier = nullptr;

// MEL string literal holding cmd (for eval).
static MString melQuoted(const MString& cmd)
{
    std::string out = "\"";
    for (const char c : std::string(cmd.asChar()))
    {
        if (c == '\\' || c == '"') out += '\\';
        if (c == '\n') { out += "\\n"; continue; }
        out += c;
    }
    return MString((out + "\"").c_str());
}

// Execute MEL (no result needed), return status. Inside a MelModifierScope the command runs through its modifier, which
// can undo it.
// An MDGModifier MEL operation fails when it records nothing undoable (an error, a guard that skips everything), and a
// failed operation stays pending: every later doIt() replays it first and fails again, so nothing after it runs. The
// command is therefore run under catch(), its failure kept in $gOzMelFail, and followed by an undoable selection no-op.
static MStatus melExec(const MString& cmd)
{
    MStatus s;
    if (s_melModifier)
    {
        static bool procDefined = false;
        if (!procDefined)
            procDefined = MGlobal::executeCommand(
                "global proc int ozMelFailed() { global int $gOzMelFail; return $gOzMelFail; }") == MS::kSuccess;
        const MString wrapped = MString("global int $gOzMelFail; $gOzMelFail = catch(eval(") + melQuoted(cmd)
                              + ")); select -r `ls -sl`;";
        s = s_melModifier->commandToExecute(wrapped);
        if (s == MS::kSuccess) s = s_melModifier->doIt();
        int failed = 0;
        if (s == MS::kSuccess && MGlobal::executeCommand("ozMelFailed()", failed) == MS::kSuccess && failed != 0)
            s = MS::kFailure;
    }
    else
        s = MGlobal::executeCommand(cmd);
    if (s != MS::kSuccess)
        FEM_LOG(std::string("[FemBuilder] MEL error in: ") + cmd.asChar());
    return s;
}

// Returns the first free index of an array plug (equivalent of the Python next_free_array_index).
static int nextFreeIndex(const MString& nodeName, const MString& attrName)
{
    MSelectionList sel;
    if (sel.add(nodeName) != MS::kSuccess) return 0;
    MObject obj;
    sel.getDependNode(0, obj);
    MFnDependencyNode fn(obj);
    MPlug arrayPlug = fn.findPlug(attrName, false);
    if (arrayPlug.isNull() || !arrayPlug.isArray()) return 0;
    unsigned int n = arrayPlug.numElements();
    int maxIdx = -1;
    for (unsigned int i = 0; i < n; ++i)
    {
        int idx = (int)arrayPlug.elementByPhysicalIndex(i).logicalIndex();
        if (idx > maxIdx) maxIdx = idx;
    }
    // Right after a file read the array may report no element while some are connected
    for (unsigned int i = 0; i < arrayPlug.numConnectedElements(); ++i)
    {
        int idx = (int)arrayPlug.connectionByPhysicalIndex(i).logicalIndex();
        if (idx > maxIdx) maxIdx = idx;
    }
    return maxIdx + 1;
}

// connects src.attr -> dst.arrayAttr[nextFreeIndex], returns the index used
static MStatus connectNextFree(const MString& srcNode, const MString& srcAttr,
                                const MString& dstNode, const MString& dstArrayAttr,
                                int* outIdx = nullptr)
{
    int idx = nextFreeIndex(dstNode, dstArrayAttr);
    if (outIdx) *outIdx = idx;
    MString cmd = MString("connectAttr -f \"") + srcNode + "." + srcAttr
                + "\" \"" + dstNode + "." + dstArrayAttr + "[" + idx + "]\";";
    return melExec(cmd);
}

// Existing logical indices of an array plug (e.g. the geometries of a deformer), ascending.
static std::vector<int> existingIndices(const MString& nodeName, const MString& attrName)
{
    std::vector<int> out;
    MSelectionList sel;
    if (sel.add(nodeName) != MS::kSuccess) return out;
    MObject obj;
    sel.getDependNode(0, obj);
    MPlug arrayPlug = MFnDependencyNode(obj).findPlug(attrName, false);
    if (arrayPlug.isNull() || !arrayPlug.isArray()) return out;
    MIntArray idx;
    arrayPlug.getExistingArrayAttributeIndices(idx);
    for (unsigned int i = 0; i < idx.length(); ++i) out.push_back(idx[i]);
    std::sort(out.begin(), out.end());
    return out;
}


namespace fem_builder
{

static MString findTGeoOf(const MString& meshXform);
static MString solverOfChain(MString node);
static MString fullDagPath(const MString& name);
static std::vector<MString> allSolverXforms();
static MObject nodeObject(const MString& name);
static MStatus refuseBoneAsBody(const MString& meshTransform, const MString& solverShape, const char* kind);
static MString crossSolverMessage(const MString& mesh, const MString& asWhat, const MString& otherSolver, const MString& isWhat);
static MString chainOriginShape(const MString& meshTransform, MPlug* headSrc = nullptr, MPlug* headDst = nullptr);
static MString origShapeOf(const MString& meshTransform);
static MString tPartOfSource(const MString& meshXform, int* partIndex);
static MString simMeshOfTPart(const MString& tpart);
static MString nodeTypeOf(const MString& node);
static MStringArray meshesOfTGeo(const MString& tgeo);
static void retargetFatProjects(const MString& currentShape, const MString& origShape);
static MString upstreamPlugOf(const MString& plug);
static MString nodeOfPlug(const MString& plug);
static MStatus createMeshCopy(const MString& name, const MObject& meshData, MString& xformOut, MString& shapeOut);
static MString tPartOfTGeo(const MString& tgeo);
static MStringArray sourceMeshesOfTGeo(const MString& tgeo);
static bool splitOutputGeometryPlug(const MString& plug, MString& node, int& index);
static void refreshEmbedderTissueIndices(const MString& solverShape);
static MString femOrigFedByModel(const MString& modelXform);
static MString wireEmbedder(MStringArray& undoCmds, MStringArray& createdNodes,
                            const MString& meshTransform, const MString& currentShape,
                            const MString& solverShape);
// Collision sets (defined with the migration helpers further down)
static void addBodyToMaster(MStringArray& undoCmds, const MString& solverShape, const MString& bodyNode);
static void replaceSetMember(MStringArray* undoCmds, const MString& solverShape, const MString& oldNode, const MString& newNode);
static void removeFromSolverSets(const MString& solverShape, const MString& transform);
static bool rebuildMaster(const MString& xf, const MString& sh, MStringArray& createdNodes, int& nMigrated);
static std::vector<MObject> reachedSetNodes(const MString& sh);

MelModifierScope::MelModifierScope(MDGModifier& mod) : m_previous(s_melModifier) { s_melModifier = &mod; }
MelModifierScope::~MelModifierScope() { s_melModifier = m_previous; }

MString safeName(const MString& meshName)
{
    MString result = meshName;
    MStringArray parts;
    result.split('|', parts);
    if (parts.length() > 0) result = parts[parts.length() - 1];
    MStringArray nsParts;
    result.split(':', nsParts);
    if (nsParts.length() > 0) result = nsParts[nsParts.length() - 1];
    return result;
}

MString getSolverShape(const MString& solverXform)
{
    if (solverXform.length() == 0) return MString();
    // Gets all the child shapes and filters on the C++ side
    MStringArray shapes;
    MGlobal::executeCommand(
        MString("listRelatives -children -shapes \"") + solverXform + "\"",
        shapes, false, false);
    for (unsigned int i = 0; i < shapes.length(); ++i)
    {
        MString t;
        MGlobal::executeCommand(MString("nodeType \"") + shapes[i] + "\"", t, false, false);
        t = trimResult(t);
        if (t == "sofaSolverShape")
            return shapes[i];
    }
    return MString();
}

// Walk this mesh's own payload chain tGeo.oGeo -> tTissue -> tTets -> tMaterial (-> tMaterial|tFiber)*.
// Not listHistory: through the shared embedder and the attachments it reaches every tissue.
// lastMaterial = last tMaterial, lastPayload = last tMaterial or tFiber of the chain.
static void walkPayloadChain(const MString& meshTransform, MString& lastMaterial, MString& lastPayload)
{
    MString node = findTGeoOf(meshTransform);
    for (int guard = 0; guard < 64 && node.length() > 0; ++guard)
    {
        MStringArray dsts = melStrArr(MString("listConnections -source false -destination true \"") + node + ".oGeo\"");
        MString next, nextType;
        for (unsigned int i = 0; i < dsts.length() && next.length() == 0; ++i)
        {
            const MString t = trimResult(melStr(MString("nodeType \"") + dsts[i] + "\""));
            if (t == "tTissue" || t == "tCloth" || t == "tTets" || t == "tMaterial" || t == "tFiber" || t == "tRestShape" || t == "tCollisionMap")
            {
                next = trimResult(dsts[i]);
                nextType = t;
            }
        }
        if (nextType == "tMaterial") { lastMaterial = next; lastPayload = next; }
        else if (nextType == "tFiber" || nextType == "tRestShape" || nextType == "tCollisionMap") lastPayload = next;
        node = next;
    }
}

MString getLastMaterial(const MString& meshTransform, const MString& /*solverShape*/)
{
    MString lastMat, lastPayload;
    walkPayloadChain(meshTransform, lastMat, lastPayload);
    return lastMat;
}

MStatus resolveMesh(const MString& name, MString& outShape, MString& outTransform)
{
    MSelectionList sel;
    if (sel.add(name) != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] Object not found: ") + name);
        return MS::kInvalidParameter;
    }
    MDagPath dagPath;
    sel.getDagPath(0, dagPath);

    if (dagPath.node().hasFn(MFn::kMesh))
    {
        outShape = dagPath.fullPathName();
        dagPath.pop();
        outTransform = dagPath.fullPathName();
    }
    else
    {
        MDagPath shapePath = dagPath;
        shapePath.extendToShape();
        if (!shapePath.node().hasFn(MFn::kMesh))
        {
            MGlobal::displayError(MString("[fem] Not a mesh: ") + name);
            return MS::kInvalidParameter;
        }
        outShape = shapePath.fullPathName();
        outTransform = dagPath.fullPathName();
    }
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// ensureSolverDraw / ensureSolverRunup / repairSolverRigs
// The tSolverDraw and the tSolverRunup of a solver: createSolver and the repair at scene open call the same functions
// (one copy of the wiring). Each one creates its nodes only when the solver lacks them.
// -----------------------------------------------------------------------

// Last component of a DAG path: "grp|crea1:xf" -> "crea1:xf" (a node name, namespace kept)
static MString leafName(const MString& path)
{
    const std::string s = path.asChar();
    const size_t bar = s.rfind('|');
    return MString(bar == std::string::npos ? s.c_str() : s.c_str() + bar + 1);
}

// Namespace prefix of a node, trailing ':' included ("crea1:" for "|grp|crea1:xf"; "" in the root namespace)
static MString namespacePrefixOf(const MString& path)
{
    const std::string leaf = leafName(path).asChar();
    const size_t colon = leaf.rfind(':');
    return MString(colon == std::string::npos ? "" : leaf.substr(0, colon + 1).c_str());
}

// True when the iRunup compound of the solver shape, or one of its children, has a source. A shape that cannot be
// resolved counts as having one: nothing is created for it.
static bool hasRunupSource(const MString& sh)
{
    MSelectionList sel;
    MObject obj;
    if (sel.add(sh) != MS::kSuccess || sel.getDependNode(0, obj) != MS::kSuccess) return true;
    MPlug runup = MFnDependencyNode(obj).findPlug("iRunup", false);
    if (runup.isNull()) return true;
    MPlugArray srcs;
    runup.connectedTo(srcs, true, false);
    for (unsigned int c = 0; srcs.length() == 0 && c < runup.numChildren(); ++c)
        runup.child(c).connectedTo(srcs, true, false);
    return srcs.length() > 0;
}

// Transform <solver>Draw of the tSolverDraw (child of the solver transform): a click on its eye selects the draw alone
// (plugin_main selection swap). Reuses an empty one; created otherwise. Empty string on failure.
static MString solverDrawTransform(const MString& xf, MStringArray* createdNodes)
{
    const MString name = leafName(xf) + "Draw";
    MStringArray kids = melStrArr(MString("listRelatives -children -type transform -fullPath \"") + xf + "\"");
    for (unsigned int i = 0; i < kids.length(); ++i)
    {
        const MString kid = trimResult(kids[i]);
        if (leafName(kid) == name && melStrArr(MString("listRelatives -children -shapes \"") + kid + "\"").length() == 0)
            return kid;
    }
    const MString dxf = trimResult(melStr(MString("createNode -skipSelect transform -name \"") + name + "\" -parent \"" + xf
                                          + "\";"));
    if (dxf.length() > 0 && createdNodes) createdNodes->append(dxf);
    return dxf;
}

bool ensureSolverDraw(const MString& xf, const MString& sh, MStringArray& createdNodes)
{
    // A tSolverDraw of a scene from before its own transform (shape directly under the solver transform) moves under
    // <solver>Draw (parent -shape -relative: same node, same connections)
    MStringArray direct = melStrArr(MString("listRelatives -children -shapes -type tSolverDraw -fullPath \"") + xf + "\"");
    for (unsigned int i = 0; i < direct.length(); ++i)
    {
        const MString dxf = solverDrawTransform(xf, nullptr);
        if (dxf.length() == 0) break;
        melExec(MString("parent -shape -relative \"") + trimResult(direct[i]) + "\" \"" + dxf + "\";");
        MGlobal::displayInfo(MString("[fem] solver ") + xf + ": tSolverDraw moved under " + leafName(dxf));
    }

    MStringArray dsts = melStrArr(MString("listConnections -source false -destination true -shapes true \"") + sh + ".oDraw\"");
    for (unsigned int i = 0; i < dsts.length(); ++i)
        if (nodeTypeOf(trimResult(dsts[i])) == "tSolverDraw") return false;

    // A tSolverDraw of the solver that lost its connection (a reference edit that was not kept, a manual disconnect) is
    // connected again, never doubled
    MStringArray draws = melStrArr(MString("listRelatives -allDescendents -type tSolverDraw -fullPath \"") + xf + "\"");
    for (unsigned int i = 0; i < draws.length(); ++i)
    {
        const MString draw = trimResult(draws[i]);
        if (melStrArr(MString("listConnections -source true -destination false \"") + draw + ".iDraw\"").length() > 0) continue;
        melExec(MString("connectAttr -f \"") + sh + ".oDraw\" \"" + draw + ".iDraw\";");
        return true;
    }

    // Visualisation locator under its own transform, child of the solver transform (named after the solver: in its
    // namespace for a referenced asset)
    const MString dxf = solverDrawTransform(xf, &createdNodes);
    if (dxf.length() == 0) return false;
    MString dr = trimResult(melStr(MString("createNode tSolverDraw -name \"") + leafName(dxf) + "Shape\" -parent \"" + dxf + "\";"));
    if (dr.length() == 0) return false;
    melExec(MString("connectAttr -f \"") + sh + ".oDraw\" \"" + dr + ".iDraw\";");
    // isHistoricallyInteresting 0: kept out of the channel box of the solver (FEM Tools > Select Solver Draw edits it)
    melExec(MString("setAttr \"") + dr + ".isHistoricallyInteresting\" 0;");
    createdNodes.append(dr);
    return true;
}

bool ensureSolverRunup(const MString& xf, const MString& sh, MStringArray& createdNodes)
{
    if (hasRunupSource(sh)) return false;

    // Runup of the solver, under its own transform (child of the solver transform): oRunup -> iRunup.
    // Never doubled: a tSolverRunup of the solver that lost its connection (a reference edit that was not kept, a manual
    // disconnect) is connected again, and the empty <xf>Runup transform of a runup deleted alone is reused.
    const MString ruXfName = leafName(xf) + "Runup";
    MString ruXf;
    bool ruXfCreated = false;
    MStringArray kids = melStrArr(MString("listRelatives -children -type transform -fullPath \"") + xf + "\"");
    for (unsigned int i = 0; i < kids.length() && ruXf.length() == 0; ++i)
    {
        const MString kid = trimResult(kids[i]);
        if (leafName(kid) != ruXfName) continue;
        MStringArray shapes = melStrArr(MString("listRelatives -children -shapes -fullPath \"") + kid + "\"");
        for (unsigned int s = 0; s < shapes.length(); ++s)
        {
            const MString shape = trimResult(shapes[s]);
            if (nodeTypeOf(shape) != "tSolverRunup") continue;
            melExec(MString("connectAttr -f \"") + shape + ".oRunup\" \"" + sh + ".iRunup\";");
            return true;
        }
        if (shapes.length() == 0) ruXf = kid;
    }
    if (ruXf.length() == 0)
    {
        ruXf = trimResult(melStr(MString("createNode transform -name \"") + ruXfName + "\" -parent \"" + xf + "\";"));
        ruXfCreated = true;
    }
    if (ruXf.length() == 0) return false;

    MString ru = trimResult(melStr(MString("createNode tSolverRunup -name \"") + ruXfName + "Shape\" -parent \"" + ruXf + "\";"));
    if (ru.length() > 0)
    {
        melExec(MString("connectAttr -f \"") + ru + ".oRunup\" \"" + sh + ".iRunup\";");
        createdNodes.append(ru);
    }
    if (ruXfCreated) createdNodes.append(ruXf);
    return ru.length() > 0;
}

void repairSolverRigs()
{
    // Collected first: nodes are created while the loop runs
    std::vector<MObjectHandle> shapes;
    for (MItDependencyNodes it(MFn::kPluginLocatorNode); !it.isDone(); it.next())
    {
        const MObject node = it.thisNode();
        if (MFnDependencyNode(node).typeId() == SofaSolverShapeNode::typeId)
            shapes.push_back(MObjectHandle(node));
    }

    for (const MObjectHandle& handle : shapes)
    {
        MDagPath shPath;
        if (!handle.isValid() || MDagPath::getAPathTo(handle.object(), shPath) != MS::kSuccess) continue;
        MDagPath xfPath(shPath);
        if (xfPath.pop() != MS::kSuccess || xfPath.length() == 0) continue;
        const MString sh = shPath.partialPathName();
        const MString xf = xfPath.partialPathName();

        // created grows when a node was created; a node found and connected again counts as repaired only
        MStringArray created;
        unsigned int known = created.length();
        if (ensureSolverDraw(xf, sh, created))
            MGlobal::displayInfo(MString("[fem] solver ") + xf + (created.length() > known ? ": recreated tSolverDraw"
                                                                                           : ": reconnected tSolverDraw"));
        known = created.length();
        if (ensureSolverRunup(xf, sh, created))
            MGlobal::displayInfo(MString("[fem] solver ") + xf + (created.length() > known ? ": recreated tSolverRunup"
                                                                                           : ": reconnected tSolverRunup"));
        // Sets: a master that lost its connection is connected again, the sets reached through it too; a solver without
        // master (a scene from before the sets) gets one, with its bodies, and its collisionSets integers become sets
        // (checked migration: the collisions stay exactly the same). A rule that exists is never rewritten.
        {
            const MasterRepair m = ensureSolverMaster(xf, sh, created, nullptr, false);
            if (m == kMasterReconnected)
                MGlobal::displayInfo(MString("[fem] solver ") + xf + ": reconnected ozMaster");
            else if (m == kMasterMissing)
            {
                int nMigrated = 0;
                if (rebuildMaster(xf, sh, created, nMigrated))
                    MGlobal::displayInfo(MString("[fem] solver ") + xf + ": recreated ozMaster (+ " + nMigrated + " sets migrated)");
            }
            MStringArray ignoredUndo;
            int reconnected = 0;
            repairSets(ignoredUndo, xf, sh, nullptr, reconnected);
            if (reconnected > 0)
                MGlobal::displayInfo(MString("[fem] solver ") + xf + ": reconnected " + reconnected + " set(s) to iSets");
        }
    }
}

// -----------------------------------------------------------------------
// createSolver
// -----------------------------------------------------------------------

MStatus createSolver(MDGModifier& /*mod*/, MStringArray& undoCmds,
                      MString& solverXformOut, MString& solverShapeOut,
                      MStringArray& createdNodes)
{
    // Create tSolverTransform (Maya auto-increments the name)
    MString xf = trimResult(melStr("createNode tSolverTransform;"));
    if (xf.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create tSolverTransform");
        return MS::kFailure;
    }

    // Create the sofaSolverShape as a child
    MString sh = trimResult(melStr(MString("createNode sofaSolverShape -parent \"") + xf + "\";"));
    if (sh.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create sofaSolverShape");
        melExec(MString("delete \"") + xf + "\";");
        return MS::kFailure;
    }

    // Connexions solver
    melExec(MString("connectAttr -f time1.outTime \"") + xf + ".iTime\";");
    melExec(MString("connectAttr -f \"") + xf + ".oSolverParams\" \"" + sh + ".iSolverParams\";");
    // sofaSolverShape simulates in the frame of the solver transform: its worldMatrix drives iSolverMatrix
    // (a DG connection, so the evaluation order is guaranteed)
    melExec(MString("connectAttr -f \"") + xf + ".worldMatrix[0]\" \"" + sh + ".iSolverMatrix\";");
    melExec(MString("setAttr \"") + xf + ".startFrame\" `currentTime -q`;");
    // Reference-like unit: the scale of the solver transform carries the unit (100 = meters), the hidden worldScale is 1.
    // ws = 1 / (scale * worldScale) = 0.01, bit-identical to the historical scale 1 / worldScale 100.
    melExec(MString("setAttr \"") + xf + ".scale\" -type \"double3\" 100 100 100;");
    melExec(MString("setAttr \"") + xf + ".worldScale\" 1;");
    // after the solvers already there (Solver Manager order)
    {
        int maxOrder = 0;
        for (const MString& other : allSolverXforms())
        {
            const MObject o = nodeObject(other);
            if (o.isNull() || other == fullDagPath(xf)) continue;
            const MPlug p = MFnDependencyNode(o).findPlug("simOrder", false);
            if (!p.isNull()) maxOrder = std::max(maxOrder, p.asInt());
        }
        melExec(MString("setAttr \"") + xf + ".simOrder\" " + (maxOrder + 1) + ";");
    }

    // tSolverDraw (visualisation locator) and tSolverRunup (runup of the solver): same code as the scene repair
    ensureSolverDraw(xf, sh, createdNodes);
    ensureSolverRunup(xf, sh, createdNodes);
    // Master collision set "@all" (the reference default {0}), wired to iSets; the bodies join it as they are built
    ensureSolverMaster(xf, sh, createdNodes, &undoCmds, true);

    // femGlobals MPxNode: create if missing, register defaultSolver, connect solverShape
    fem_globals::getOrCreate();
    const MString previousDefault = fem_globals::getStoredDefaultSolver();
    fem_globals::setDefaultSolver(xf);
    fem_globals::connectSolverShape(sh);

    solverXformOut = xf;
    solverShapeOut = sh;

    undoCmds.append(MString("delete \"") + xf + "\";");
    // the default solver goes back to the one before (A default, fem -solver B, undo: A again, not "")
    undoCmds.append(MString("setAttr -type \"string\" \"") + fem_globals::nodeName() + ".defaultSolver\" \"" + previousDefault + "\";");

    createdNodes.append(xf);
    createdNodes.append(sh);

    FEM_LOG(std::string("[FemBuilder] createSolver ") + xf.asChar() + " / " + sh.asChar());
    MGlobal::displayInfo(MString("[fem] Solver created: ") + xf + " / " + sh);
    return MS::kSuccess;
}

MStatus addCache(MStringArray& undoCmds, const MString& solverXform, MString& cacheOut, MStringArray& createdNodes)
{
    const MString sh = getSolverShape(solverXform);
    if (sh.length() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + solverXform + " is not a solver (no sofaSolverShape)");
        return MS::kFailure;
    }
    MStringArray existing = melStrArr(MString("listConnections -s 1 -d 0 -shapes 1 \"") + sh + ".iCache\"");
    if (existing.length() > 0)
    {
        cacheOut = existing[0];
        MGlobal::displayWarning(MString("[fem] ") + solverXform + " already has a cache: " + cacheOut);
        return MS::kSuccess;
    }
    MString cxf = melStr(MString("createNode transform -name \"") + solverXform + "Cache\" -parent \"" + solverXform + "\";");
    if (cxf.length() == 0) return MS::kFailure;
    MString c = melStr(MString("createNode tCache -name \"") + solverXform + "CacheShape\" -parent \"" + cxf + "\";");
    if (c.length() == 0)
    {
        melExec(MString("delete \"") + cxf + "\";");
        return MS::kFailure;
    }
    melExec(MString("connectAttr -f \"") + c + ".oCache\" \"" + sh + ".iCache\";");
    undoCmds.append(MString("delete \"") + cxf + "\";");
    createdNodes.append(cxf);
    createdNodes.append(c);
    cacheOut = c;
    MGlobal::displayInfo(MString("[fem] Cache added to ") + solverXform + ": " + c);
    return MS::kSuccess;
}

MStatus getOrCreateSolver(MDGModifier& mod, MStringArray& undoCmds,
                            MString& solverXformOut, MString& solverShapeOut,
                            MStringArray& createdNodes)
{
    return resolveSolver(mod, undoCmds, MStringArray(), MString(), true, solverXformOut, solverShapeOut, createdNodes);
}

// -----------------------------------------------------------------------
// wireEmbedder — create the solver's tEmbedder on the first mesh, or add a slot to the existing one.
// Used by tissue and cloth chains. tissueIndex[slot] (rank in out.tissues[]) is set for every slot
// by refreshEmbedderTissueIndices, called by the caller afterwards.
// -----------------------------------------------------------------------

static MString wireEmbedder(MStringArray& undoCmds, MStringArray& createdNodes,
                            const MString& meshTransform, const MString& currentShape,
                            const MString& solverShape)
{
    MString emb;
    MStringArray embConns = melStrArr(MString("listConnections -type tEmbedder \"") + solverShape + ".oSolved\"");
    MString embCheck = (embConns.length() > 0) ? trimResult(embConns[0]) : MString();

    if (embCheck.length() == 0)
    {
        // First tissue: create the embedder with its deformer (correct automatic wiring)
        MString embName = safeName(solverShape) + "_tEmbedder";
        MStringArray embArr = melStrArr(MString("deformer -type tEmbedder -name \"") + embName
                                        + "\" \"" + meshTransform + "\"");
        emb = (embArr.length() > 0) ? trimResult(embArr[0]) : MString();
        if (emb.length() > 0)
        {
            melExec(MString("connectAttr -f \"") + solverShape + ".oSolved\" \"" + emb + ".iSolved\";");
            undoCmds.append(MString("delete \"") + emb + "\";");
            createdNodes.append(emb);
        }
    }
    else
    {
        emb = embCheck;
        // Additional tissue: createNode + manual wiring in the stack
        // Find what connects into currentShape.inMesh (= existing embedder or previous mat)
        // and insert in between: upstream -> emb.input[N] -> emb.outputGeometry[N] -> currentShape.inMesh
        MString inMeshPlug = currentShape + ".inMesh";
        MStringArray upSrc = melStrArr(MString("listConnections -plugs true -source true \"") + inMeshPlug + "\"");
        MString upPlug = (upSrc.length() > 0) ? trimResult(upSrc[0]) : MString();

        // Next free logical slot (numElements() counts physical elements, wrong once a slot is removed)
        const int slotIdx = nextFreeIndex(emb, "input");

        if (upPlug.length() > 0)
        {
            melExec(MString("disconnectAttr \"") + upPlug + "\" \"" + inMeshPlug + "\";");
            melExec(MString("connectAttr -f \"") + upPlug + "\" \"" + emb + ".input[" + slotIdx + "].inputGeometry\";");
        }
        melExec(MString("connectAttr -f \"") + emb + ".outputGeometry[" + slotIdx + "]\" \"" + inMeshPlug + "\";");
        // Undo: the slot goes (an orphan slot kept its rank in the embedder). Run after the chain nodes are deleted and
        // before the mesh gets its history back.
        const MString slot = MString("[") + slotIdx + "]";
        undoCmds.append(MString("if (`objExists \"") + emb + "\"`) { removeMultiInstance -break true \"" + emb + ".input" + slot
                        + "\"; removeMultiInstance -break true \"" + emb + ".outputGeometry" + slot
                        + "\"; catchQuiet(`removeMultiInstance -break true \"" + emb + ".tissueIndex" + slot + "\"`); catchQuiet(`removeMultiInstance -break true \""
                        + emb + ".tissueOzId" + slot + "\"`); }");

        MGlobal::displayInfo(MString("[fem] Reusing embedder: ") + emb
                             + " slotIdx=" + slotIdx + " on " + meshTransform);
    }
    return emb;
}

// -----------------------------------------------------------------------
// buildTissueChain
// -----------------------------------------------------------------------

// Undo command putting a mesh back as it was before its chain was built: the Orig created for it goes, the mesh gets its
// geometry (or its construction history, upBefore) back
static MString origRestoreCmd(const MString& visShape, const MString& orig, const MString& upBefore)
{
    const MString vis = visShape + ".inMesh";
    MString cmd = MString("if (`objExists \"") + orig + "\"`) { string $u[] = `listConnections -plugs 1 -source 1 "
                  "-destination 0 \"" + vis + "\"`; if (size($u) > 0) disconnectAttr $u[0] \"" + vis + "\"; ";
    if (upBefore.length() > 0)
        cmd += MString("connectAttr -f \"") + upBefore + "\" \"" + vis + "\"; ";
    cmd += MString("delete \"") + orig + "\"; }";
    return cmd;
}

// One tissue body from one mesh: tGeo, tTissue, one tTets and one base tMaterial deforming the mesh, one embedder slot.
// A multi-mesh body (parts, fat) is built on its sim mesh by buildPartsChainImpl.
static MStatus buildTissueChainImpl(MStringArray& undoCmds,
                                    const MString& meshShape, const MString& meshTransform,
                                    const MString& solverXform, const MString& solverShape,
                                    MStringArray& createdNodes)
{
    // Undo restores the mesh as it was: the Orig created by tTets is removed and the history reconnected
    const unsigned int undoStart = undoCmds.length();
    MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshTransform + "\"");
    const MString upBefore = vis.length() > 0 ? upstreamPlugOf(trimResult(vis[0]) + ".inMesh") : MString();
    const MString origBefore = origShapeOf(meshTransform);

    if (refuseBoneAsBody(meshTransform, solverShape, "a tissue") != MS::kSuccess) return MS::kFailure;
    // Duplicate check on this mesh's own tGeo (listHistory would also reach the tGeo of every
    // mesh sharing an attachment or the embedder with it).
    if (findTGeoOf(meshTransform).length() > 0)
    {
        MGlobal::displayWarning(MString("[fem] tGeo already exists for ") + meshTransform + " — skipping");
        return MS::kSuccess;
    }

    MString safe     = safeName(meshTransform);
    MString geoName  = safe + "_tGeo";
    MString tisName  = safe + "_tTissue";
    MString tetsName = safe + "_tTets";
    MString matName  = safe + "_tMaterial";

    // Failure half way: the nodes created so far go and the mesh gets its geometry (or history) back
    MString tissue, tets, geo, currentShape;
    auto fail = [&](const char* what) {
        MGlobal::displayError(MString("[fem] Failed to create ") + what + " on " + meshTransform);
        const MString orig = origShapeOf(meshTransform);
        if (origBefore.length() == 0 && orig.length() > 0 && currentShape.length() > 0)
            melExec(origRestoreCmd(currentShape, orig, upBefore));
        const MString nodes[3] = {geo, tets, tissue};
        for (const MString& n : nodes)
            if (n.length() > 0) melExec(deleteIfExists(n));
        return MStatus(MS::kFailure);
    };

    // 1. tTissue (DG pur)
    tissue = trimResult(melStr(MString("createNode tTissue -name \"") + tisName + "\";"));
    if (tissue.length() == 0) return fail("tTissue");

    // 2. tTets: deformer to create the origShape (needed for tGeo without a cycle)
    MStringArray tetsArr = melStrArr(MString("deformer -type tTets -name \"") + tetsName + "\" \"" + meshTransform + "\"");
    if (tetsArr.length() == 0) return fail("tTets");
    tets = trimResult(tetsArr[0]);

    // Native tet mesher = reference-compatible BCC lattice.
    // Set explicitly rather than through the attribute default so existing scenes keep their mesher.
    melExec(MString("setAttr \"") + tets + ".tetType\" 2;");

    // Auto tetSize: oz_tets::auto_tet_size (OzTetsRules.h), the law a host without Maya calls through oz_law_auto_tet_size.
    {
        MDagPath meshDag;
        MSelectionList msl; msl.add(meshShape);
        msl.getDagPath(0, meshDag);
        MFnMesh fnMesh(meshDag);
        MPointArray worldPts;
        fnMesh.getPoints(worldPts, MSpace::kWorld);
        std::vector<double> flat(3 * (size_t)worldPts.length());
        for (unsigned int i = 0; i < worldPts.length(); ++i)
        {
            flat[3 * i] = worldPts[i].x; flat[3 * i + 1] = worldPts[i].y; flat[3 * i + 2] = worldPts[i].z;
        }
        const int nVerts = fnMesh.numVertices();
        float sides[3];
        const float autoTetSize = oz_tets::auto_tet_size(flat.data(), worldPts.length(), sides);
        melExec(MString("setAttr \"") + tets + ".tetSize\" " + autoTetSize + ";");
        FEM_LOG(std::string("[FemBuilder] tTets auto tetSize=") + std::to_string(autoTetSize)
                + " bbox=" + std::to_string(sides[0]) + "x" + std::to_string(sides[1]) + "x" + std::to_string(sides[2]));

        // Refinement map stored at 0 on every vertex: no refinement at creation, and Artisan shows and paints
        // from 0 (an unstored element reads as the Maya default 1 as soon as one value is painted).
        if (nVerts > 0)
        {
            MString cmd = MString("setAttr -s ") + nVerts + " \"" + tets + ".weightList[0].weights[0:" + (nVerts - 1) + "]\"";
            std::string zeros;
            zeros.reserve((size_t)nVerts * 2);
            for (int i = 0; i < nVerts; ++i) zeros += " 0";
            cmd += zeros.c_str();
            melExec(cmd + ";");
        }
    }

    // 3. Find origShape (origin of the chain, else created by tTets) and currentShape (visible shape)
    MStringArray visibleShapes = melStrArr(MString("listRelatives -shapes -noIntermediate \"") + meshTransform + "\"");
    if (visibleShapes.length() > 0) currentShape = trimResult(visibleShapes[0]);
    const MString origShape = origShapeOf(meshTransform);
    const MString geoInMesh = (origShape.length() > 0) ? origShape : currentShape;
    retargetFatProjects(currentShape, origShape);

    // 4. tGeo plugged on origShape (avoids the cycle)
    geo = trimResult(melStr(MString("createNode tGeo -name \"") + geoName + "\";"));
    if (geo.length() == 0) return fail("tGeo");
    melExec(MString("connectAttr -f \"") + meshTransform + ".worldMatrix[0]\" \"" + geo + ".iNeutralMesh\";");
    melExec(MString("connectAttr -f \"") + geoInMesh + ".outMesh\" \"" + geo + ".iInMesh\";");

    // 5. tMaterial: createNode + manual wiring in the mesh stack
    // Find what connects into currentShape.inMesh (= tTets.outputGeometry[0])
    // and insert in between: tTets.outputGeometry[0] -> mat.input[0] -> mat.outputGeometry[0] -> currentShape.inMesh
    MString mat = trimResult(melStr(MString("createNode tMaterial -name \"") + matName + "\";"));
    if (mat.length() == 0) return fail("tMaterial");
    {
        MString inMeshPlug = currentShape + ".inMesh";
        MStringArray upSrc = melStrArr(MString("listConnections -plugs true -source true \"") + inMeshPlug + "\"");
        if (upSrc.length() > 0)
        {
            MString up = trimResult(upSrc[0]);
            melExec(MString("disconnectAttr \"") + up + "\" \"" + inMeshPlug + "\";");
            melExec(MString("connectAttr -f \"") + up + "\" \"" + mat + ".input[0].inputGeometry\";");
        }
        melExec(MString("connectAttr -f \"") + mat + ".outputGeometry[0]\" \"" + inMeshPlug + "\";");
    }
    // Base material rule (as the reference solver locks the base material weights): its weights and envelope are always 1 and locked;
    // spatial variation goes through layers (fem -material). tMaterial ignores the base weights anyway.
    melExec(MString("setAttr -lock true \"") + mat + ".weightList\";");
    melExec(MString("setAttr -lock true \"") + mat + ".envelope\";");

    // 6. Chaine GeoData : tGeo -> tTissue -> tTets -> tMaterial
    melExec(MString("connectAttr -f \"") + geo    + ".oGeo\" \"" + tissue + ".iGeo\";");
    melExec(MString("connectAttr -f \"") + tissue + ".oGeo\" \"" + tets   + ".iGeo\";");
    melExec(MString("connectAttr -f \"") + tets   + ".oGeo\" \"" + mat    + ".iGeo\";");

    // 7. tMaterial → solver
    connectNextFree(mat, "oGeo", solverShape, "iGeo");

    // 8. Embedder (shared by tissue and cloth chains)
    const MString emb = wireEmbedder(undoCmds, createdNodes, meshTransform, currentShape, solverShape);
    refreshEmbedderTissueIndices(solverShape);

    // 9. The body joins the master set of the solver by its tTissue (a fat: replaced by its tFat in buildFatChain)
    addBodyToMaster(undoCmds, solverShape, tissue);

    // Undo (run in reverse order): consumers first, tGeo last (deleted first, it was pulled with no mesh); a node may
    // already be gone with another one
    undoCmds.append(deleteIfExists(geo));
    undoCmds.append(deleteIfExists(tissue));
    undoCmds.append(deleteIfExists(tets));
    undoCmds.append(deleteIfExists(mat));
    // Run last: the Orig created by tTets goes, the mesh gets its geometry (or its construction history) back
    const MString orig = origShapeOf(meshTransform);
    if (origBefore.length() == 0 && orig.length() > 0 && currentShape.length() > 0)
        undoCmds.insert(origRestoreCmd(currentShape, orig, upBefore), undoStart);

    createdNodes.append(geo);
    createdNodes.append(tissue);
    createdNodes.append(tets);
    createdNodes.append(mat);

    FEM_LOG(std::string("[FemBuilder] tissue chain built for ") + meshTransform.asChar() + " embedder=" + emb.asChar());
    MGlobal::displayInfo(MString("[fem] Tissue chain: ") + geo + " " + tissue + " " + tets + " " + mat
                         + (emb.length() ? MString(" emb=") + emb : MString("")));
    return MS::kSuccess;
}

MStatus buildTissueChain(MDGModifier& /*mod*/, MStringArray& undoCmds,
                          const MString& meshShape, const MString& meshTransform,
                          const MString& solverXform, const MString& solverShape,
                          MStringArray& createdNodes)
{
    return buildTissueChainImpl(undoCmds, meshShape, meshTransform, solverXform, solverShape, createdNodes);
}

// -----------------------------------------------------------------------
// Multi-mesh body (docs/theory/fat.rst): the source meshes (fem -tissue -parts, fat inner / outer)
// stay as they are and each one gets a tSplit as its only deformer. A tPart combines their rest shapes (Orig) into the
// Orig of ONE sim mesh, which carries an ordinary tissue chain (tGeo, tTissue, tTets, tMaterial, embedder slot). The
// tSplit of each source copies its range of the deformed sim mesh (sim shape worldMesh) back onto the source mesh.
// -----------------------------------------------------------------------

// Builds the body of several source meshes. simName: name of the sim mesh; simXformOut: its transform.
static MStatus buildPartsChainImpl(MStringArray& undoCmds,
                                   const MStringArray& meshShapes, const MStringArray& meshTransforms,
                                   const MString& solverXform, const MString& solverShape,
                                   MStringArray& createdNodes, const MString& simName, MString& simXformOut)
{
    const unsigned int nParts = meshTransforms.length();
    if (nParts < 2 || meshShapes.length() != nParts) return MS::kInvalidParameter;
    for (unsigned int k = 0; k < nParts; ++k)
        if (refuseBoneAsBody(meshTransforms[k], solverShape, "a part of a tissue or fat") != MS::kSuccess) return MS::kFailure;
    for (unsigned int k = 0; k < nParts; ++k)
        if (findTGeoOf(meshTransforms[k]).length() > 0)
        {
            MGlobal::displayWarning(MString("[fem] tGeo already exists for ") + meshTransforms[k] + " - skipping");
            return MS::kSuccess;
        }

    const unsigned int undoStart = undoCmds.length();

    // 1. A tSplit on every source: the deformer creates the Orig (rest shape) the tPart reads
    MStringArray visShapes, upBefore, origBefore, splits, origs;
    MString tpart;
    // Failure half way: the sim mesh, the tPart and the tSplits go, each source gets its geometry (or history) back
    auto fail = [&](const MString& msg) {
        MGlobal::displayError(msg);
        if (simXformOut.length() > 0) melExec(deleteIfExists(simXformOut));
        if (tpart.length() > 0) melExec(deleteIfExists(tpart));
        for (unsigned int j = 0; j < splits.length(); ++j) melExec(deleteIfExists(splits[j]));
        for (unsigned int j = 0; j < origs.length(); ++j)
            if (origBefore[j].length() == 0 && origs[j].length() > 0)
                melExec(origRestoreCmd(visShapes[j], origs[j], upBefore[j]));
        return MStatus(MS::kFailure);
    };
    for (unsigned int k = 0; k < nParts; ++k)
    {
        MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshTransforms[k] + "\"");
        const MString visShape = vis.length() > 0 ? trimResult(vis[0]) : meshShapes[k];
        visShapes.append(visShape);
        upBefore.append(upstreamPlugOf(visShape + ".inMesh"));
        origBefore.append(origShapeOf(meshTransforms[k]));
    }
    for (unsigned int k = 0; k < nParts; ++k)
    {
        MStringArray sArr = melStrArr(MString("deformer -type tSplit -name \"") + safeName(meshTransforms[k]) + "_tSplit\" \""
                                      + meshTransforms[k] + "\"");
        if (sArr.length() == 0) return fail(MString("[fem] Failed to create tSplit on ") + meshTransforms[k]);
        splits.append(trimResult(sArr[0]));
        melExec(MString("setAttr \"") + splits[k] + ".partIndex\" " + (int)k + ";");
        origs.append(origShapeOf(meshTransforms[k]));
        retargetFatProjects(visShapes[k], origs[k]);
    }

    // 2. tPart on the rest shapes
    tpart = trimResult(melStr(MString("createNode tPart -name \"") + safeName(meshTransforms[0]) + "_tPart\";"));
    if (tpart.length() == 0) return fail("[fem] Failed to create tPart");
    MString countsCmd = MString("setAttr \"") + tpart + ".partCounts\" -type \"Int32Array\" " + (int)nParts;
    for (unsigned int k = 0; k < nParts; ++k)
    {
        MSelectionList sl;
        MDagPath dp;
        int n = 0;
        if (sl.add(visShapes[k]) == MS::kSuccess && sl.getDagPath(0, dp) == MS::kSuccess) n = MFnMesh(dp).numVertices();
        countsCmd += MString(" ") + n;
        melExec(MString("connectAttr -f \"") + origs[k] + ".outMesh\" \"" + tpart + ".iPart[" + (int)k + "].iPartMesh\";");
        melExec(MString("connectAttr -f \"") + meshTransforms[k] + ".worldMatrix[0]\" \"" + tpart + ".iPart[" + (int)k + "].iPartMatrix\";");
    }
    melExec(countsCmd + ";");

    // 3. The sim mesh: a static copy of the combined mesh at the root (identity transform: the combined mesh is in world)
    MSelectionList tsl;
    MObject tpartObj;
    tsl.add(tpart);
    tsl.getDependNode(0, tpartObj);
    const MObject combined = MFnDependencyNode(tpartObj).findPlug("outMesh", false).asMObject();
    MString simShape;
    if (combined.isNull() || MFnMesh(combined).numVertices() == 0
        || createMeshCopy(simName, combined, simXformOut, simShape) != MS::kSuccess)
        return fail("[fem] Failed to build the combined sim mesh of the parts");

    // The sim mesh takes the shading group of the first source (the UVs come from the tPart)
    {
        MStringArray sgs = melStrArr(MString("listConnections -type shadingEngine \"") + visShapes[0] + "\"");
        if (sgs.length() > 0)
            melExec(MString("sets -edit -forceElement \"") + trimResult(sgs[0]) + "\" \"" + simShape + "\";");
    }

    // 4. The sim mesh is an ordinary tissue
    // (a failed chain removed its own nodes; a chain built without its tGeo / Orig is removed by the undo of the command)
    MStatus s = buildTissueChainImpl(undoCmds, simShape, simXformOut, solverXform, solverShape, createdNodes);
    if (s != MS::kSuccess) return fail("[fem] parts: the sim mesh chain was not built");
    const MString geo = findTGeoOf(simXformOut);
    const MString simOrig = origShapeOf(simXformOut);
    if (geo.length() == 0 || simOrig.length() == 0) return fail("[fem] parts: the sim mesh chain was not built");

    // 5. Wiring: tPart.outMesh -> sim Orig (rest shape of the sim mesh), ranges -> tGeo, sim mesh -> tSplit of each source
    melExec(MString("connectAttr -f \"") + tpart + ".outMesh\" \"" + simOrig + ".inMesh\";");
    melExec(MString("connectAttr -f \"") + tpart + ".oPartInfo\" \"" + geo + ".iPartInfo\";");
    for (unsigned int k = 0; k < nParts; ++k)
    {
        melExec(MString("connectAttr -f \"") + tpart + ".oPartInfo\" \"" + splits[k] + ".iPartInfo\";");
        melExec(MString("connectAttr -f \"") + simShape + ".worldMesh[0]\" \"" + splits[k] + ".iSimMesh\";");
        melExec(MString("setAttr \"") + meshTransforms[k] + ".visibility\" 0;");
    }

    // Undo: the commands are run from the last to the first, and each insert at undoStart goes in front of the previous
    // ones, so they are inserted in the reverse of their run order. Run order: the sim mesh chain, the sim mesh, the tPart,
    // the tSplits, the sources shown again, the Orig of each source goes (last: nothing reads it anymore).
    undoCmds.insert(deleteIfExists(simXformOut), undoStart);
    undoCmds.insert(deleteIfExists(tpart), undoStart);
    for (unsigned int k = 0; k < nParts; ++k) undoCmds.insert(deleteIfExists(splits[k]), undoStart);
    for (unsigned int k = 0; k < nParts; ++k)
        undoCmds.insert(MString("if (`objExists \"") + meshTransforms[k] + "\"`) setAttr \"" + meshTransforms[k]
                        + ".visibility\" 1;", undoStart);
    for (unsigned int k = 0; k < nParts; ++k)
        if (origBefore[k].length() == 0 && origs[k].length() > 0)
            undoCmds.insert(origRestoreCmd(visShapes[k], origs[k], upBefore[k]), undoStart);

    createdNodes.append(simXformOut);
    createdNodes.append(tpart);
    for (unsigned int k = 0; k < nParts; ++k) createdNodes.append(splits[k]);
    MGlobal::displayInfo(MString("[fem] Parts: ") + tpart + " combines " + (int)nParts + " meshes into " + simXformOut);
    return MS::kSuccess;
}

MStatus buildTissueChainParts(MDGModifier& /*mod*/, MStringArray& undoCmds,
                               const MStringArray& meshShapes, const MStringArray& meshTransforms,
                               const MString& solverXform, const MString& solverShape,
                               MStringArray& createdNodes)
{
    if (meshTransforms.length() < 2)
        return buildTissueChainImpl(undoCmds, meshShapes[0], meshTransforms[0], solverXform, solverShape, createdNodes);
    MString simXform;
    return buildPartsChainImpl(undoCmds, meshShapes, meshTransforms, solverXform, solverShape, createdNodes,
                               safeName(meshTransforms[0]) + "_partsSim", simXform);
}

// Median distance between the two surfaces (cm, world), 0 when unavailable: the default tet size of a fat layer.
static double medianFatThickness(const MString& innerShape, const MString& outerShape)
{
    if (!femgeom_loader::fat_geometry) return 0.0;
    std::vector<float> pos;
    std::vector<int> tris;
    int nInner = 0;
    const MString shapes[2] = {innerShape, outerShape};
    for (int s = 0; s < 2; ++s)
    {
        MSelectionList sl;
        MDagPath path;
        if (sl.add(shapes[s]) != MS::kSuccess || sl.getDagPath(0, path) != MS::kSuccess) return 0.0;
        MFnMesh fn(path);
        const int base = (int)pos.size() / 3;
        MPointArray pts;
        fn.getPoints(pts, MSpace::kWorld);
        for (unsigned int i = 0; i < pts.length(); ++i)
        {
            pos.push_back((float)pts[i].x); pos.push_back((float)pts[i].y); pos.push_back((float)pts[i].z);
        }
        std::vector<int> local;
        oz_mesh_surface::triangles(fn, pos.data() + 3 * (size_t)base, pts.length(), nullptr, local);
        for (size_t i = 0; i < local.size(); ++i) tris.push_back(local[i] + base);
        if (s == 0) nInner = (int)pos.size() / 3;
    }
    std::vector<float> thick(pos.size() / 3, 0.f);
    char err[256] = {};
    if (femgeom_loader::fat_geometry(pos.data(), (int)pos.size(), tris.data(), (int)tris.size(), nInner,
                                     thick.data(), nullptr, nullptr, err, sizeof(err)) != FEM_OK || thick.empty())
        return 0.0;
    std::nth_element(thick.begin(), thick.begin() + thick.size() / 2, thick.end());
    return thick[thick.size() / 2];
}

MStatus buildFatChain(MDGModifier& /*mod*/, MStringArray& undoCmds,
                      const MString& innerShape, const MString& innerTransform,
                      const MString& outerShape, const MString& outerTransform,
                      const MString& solverXform, const MString& solverShape,
                      MStringArray& createdNodes)
{
    if (findTGeoOf(innerTransform).length() > 0 || findTGeoOf(outerTransform).length() > 0)
    {
        MGlobal::displayWarning(MString("[fem] -fat: ") + innerTransform + " or " + outerTransform
                                + " is already simulated — skipping");
        return MS::kSuccess;
    }

    // 1. The body: the sim mesh <outer>_fatSim combines part 0 = inner and part 1 = outer (tPart), an ordinary tissue
    MStringArray shapes, xforms, chain;
    shapes.append(innerShape);  xforms.append(innerTransform);
    shapes.append(outerShape);  xforms.append(outerTransform);
    MString simXform;
    MStatus s = buildPartsChainImpl(undoCmds, shapes, xforms, solverXform, solverShape, chain,
                                    safeName(outerTransform) + "_fatSim", simXform);
    if (s != MS::kSuccess) return s;
    const MString geo = simXform.length() > 0 ? findTGeoOf(simXform) : MString();
    if (geo.length() == 0) { MGlobal::displayError("[fem] -fat: tissue chain not built"); return MS::kFailure; }
    MString tets;
    for (unsigned int i = 0; i < chain.length(); ++i)
        if (nodeTypeOf(chain[i]) == "tTets") tets = chain[i];

    // 2. Tets that embed both surfaces (no caps, no cell through the thickness): tet size = 2 x median thickness,
    //    what the reference fats of the gorilla use (chest 1.57 cm thick -> 3.2, groin 0.79 -> 1.6).
    //    Set before tFat is wired, so that the first fat build already uses it.
    if (tets.length() > 0)
    {
        const double median = medianFatThickness(innerShape, outerShape);
        if (median > 0.0)
            melExec(MString("setAttr \"") + tets + ".tetSize\" " + std::max(2.0 * median, 0.01) + ";");
        FEM_LOG(std::string("[FemBuilder] fat ") + innerTransform.asChar() + " median thickness=" + std::to_string(median));
    }

    // 3. tFat on the rest shapes (Orig) of both meshes -> tGeo.iFatData
    const MString fat = trimResult(melStr(MString("createNode tFat -name \"") + safeName(innerTransform) + "_tFat\";"));
    if (fat.length() == 0) { MGlobal::displayError("[fem] Failed to create tFat"); return MS::kFailure; }
    const MString origs[2] = {origShapeOf(innerTransform), origShapeOf(outerTransform)};
    const char* side[2] = {"iInner", "iOuter"};
    for (int k = 0; k < 2; ++k)
    {
        melExec(MString("connectAttr -f \"") + origs[k] + ".outMesh\" \"" + fat + "." + side[k] + "\";");
        melExec(MString("connectAttr -f \"") + xforms[k] + ".worldMatrix[0]\" \"" + fat + "." + side[k] + "Matrix\";");
    }
    melExec(MString("connectAttr -f \"") + fat + ".oFat\" \"" + geo + ".iFatData\";");

    undoCmds.append(deleteIfExists(fat));
    // the fat stands in the collision sets by its tFat (fat icon), not by its tTissue
    for (unsigned int i = 0; i < chain.length(); ++i)
        if (nodeTypeOf(chain[i]) == "tTissue") replaceSetMember(&undoCmds, solverShape, chain[i], fat);
    for (unsigned int i = 0; i < chain.length(); ++i) createdNodes.append(chain[i]);
    createdNodes.append(fat);
    MGlobal::displayInfo(MString("[fem] Fat: ") + fat + " (inner " + innerTransform + ", outer " + outerTransform + ")");
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Fat without a modelled inner: tFatProject (docs/theory/fat.rst)
// -----------------------------------------------------------------------

// Rest geometry plug of a target: its chain origin (Orig) when it is deformed, else its shape
static MString restMeshPlugOf(const MString& targetTransform, const MString& targetShape)
{
    const MString orig = origShapeOf(targetTransform);
    return (orig.length() > 0 ? orig : targetShape) + ".outMesh";
}

// MEL value of a world matrix: 16 numbers for setAttr -type "matrix"
static MString worldMatrixValues(const MString& transform)
{
    MSelectionList sel;
    MDagPath path;
    if (sel.add(transform) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return MString();
    const MMatrix m = path.inclusiveMatrix();
    std::ostringstream os;
    os << std::setprecision(17);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) os << " " << m(r, c);
    return MString(os.str().c_str());
}

// Matrices are captured at rest: warn when the current time is not the solver start frame
static void warnIfNotStartFrame(const MString& solverXform, const char* what)
{
    MSelectionList sel;
    MObject node;
    if (solverXform.length() == 0 || sel.add(solverXform) != MS::kSuccess || sel.getDependNode(0, node) != MS::kSuccess)
        return;
    const MPlug startPlug = MFnDependencyNode(node).findPlug("startFrame", false);
    if (startPlug.isNull()) return;
    const int start = startPlug.asInt();
    const double now = MAnimControl::currentTime().value();
    if (std::abs((double)start - now) > 1e-6)
        MGlobal::displayWarning(MString("[fem] ") + what + ": the target matrices are captured at frame " + now
                                + ", not at the solver start frame " + start);
}

// The transform owning the node of a plug "shape.attr" ("" when it is not a DAG node)
static MString transformOfPlug(const MString& plug)
{
    const std::string s = plug.asChar();
    const MString node(s.substr(0, s.find('.')).c_str());
    MStringArray parents = melStrArr(MString("listRelatives -parent -fullPath \"") + node + "\"");
    return parents.length() > 0 ? trimResult(parents[0]) : MString();
}

static bool sameDagNode(const MString& a, const MString& b)
{
    MSelectionList sa, sb;
    MObject oa, ob;
    if (sa.add(a) != MS::kSuccess || sb.add(b) != MS::kSuccess) return false;
    sa.getDependNode(0, oa);
    sb.getDependNode(0, ob);
    return oa == ob;
}

MString findFatProject(const MString& name)
{
    const MString type = nodeTypeOf(name);
    if (type == "tFatProject") return name;
    if (type == "tRetopo") return fatProjectOfRetopo(name);
    if (type == "tFat")
    {
        // through its inner rest mesh
        const MString src = upstreamPlugOf(name + ".iInner");
        return src.length() > 0 && nodeTypeOf(nodeOfPlug(src)) == "mesh" ? findFatProject(transformOfPlug(src)) : MString();
    }
    MSelectionList sel;
    MDagPath path;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return MString();
    if (path.node().hasFn(MFn::kMesh)) path.pop();
    const MString xform = path.fullPathName();

    // The inner: its Orig is fed by tFatProject.oMesh
    const MString orig = origShapeOf(xform);
    if (orig.length() > 0)
    {
        MStringArray src = melStrArr(MString("listConnections -type tFatProject -source true -destination false \"")
                                     + orig + ".inMesh\"");
        if (src.length() > 0) return trimResult(src[0]);
        // the inner of a fat with a tRetopo: the light mesh feeds the Orig
        src = melStrArr(MString("listConnections -type tRetopo -source true -destination false \"") + orig + ".inMesh\"");
        if (src.length() > 0) return fatProjectOfRetopo(trimResult(src[0]));
        // The outer: its Orig feeds tFatProject.input[0] (a target Orig feeds iTarget, not input)
        MStringArray dsts = melStrArr(MString("listConnections -plugs true -type tFatProject -source false -destination true \"")
                                      + orig + "\"");
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            const MString d = trimResult(dsts[i]);
            if (std::string(d.asChar()).find(".input[") != std::string::npos) return nodeOfPlug(d);
        }
    }
    MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + xform + "\"");
    if (vis.length() == 0) return MString();
    // A sculpt mesh: its shape feeds tRetopo.iSculpt
    MStringArray dsts = melStrArr(MString("listConnections -plugs true -type tRetopo -source false -destination true \"")
                                  + trimResult(vis[0]) + ".outMesh\"");
    for (unsigned int i = 0; i < dsts.length(); ++i)
    {
        const MString d = trimResult(dsts[i]);
        const std::string ds = d.asChar();
        if (ds.size() > 8 && ds.compare(ds.size() - 8, 8, ".iSculpt") == 0) return fatProjectOfRetopo(nodeOfPlug(d));
    }
    return MString();
}

// -----------------------------------------------------------------------
// Rest proxies of an inner model's tFatProject (docs/theory/fat.rst). Delete History on a mesh
// deletes every node upstream of it down to the non intermediate shapes: an intermediate shape (Orig) read by the
// tFatProject goes, and with it the whole FEM graph and the solver (tested 2026-10-18). The tFatProject of a model reads
// such a shape through a hidden proxy mesh (non intermediate, ozRestProxy attribute: Maya stops there), grouped under
// <tFatProject>_inputs. Readers resolve the real mesh through fatProjectInputSource.
// -----------------------------------------------------------------------

static bool isRestProxy(const MString& meshShape)
{
    int exists = 0;
    MGlobal::executeCommand(MString("attributeQuery -exists -node \"") + meshShape + "\" ozRestProxy", exists);
    return exists != 0;
}

// Source plug of a tFatProject input (input[0] / iTargetMesh), the real mesh behind a rest proxy, "" when unconnected
static MString fatProjectInputSource(const MString& plug)
{
    const MString src = upstreamPlugOf(plug);
    if (src.length() == 0 || nodeTypeOf(nodeOfPlug(src)) != "mesh" || !isRestProxy(nodeOfPlug(src))) return src;
    return upstreamPlugOf(nodeOfPlug(src) + ".inMesh");
}

// tFatProject feeding a model mesh (oMesh -> a non intermediate shape)
static bool fatProjectFeedsModel(const MString& fatProject)
{
    MStringArray dsts = melStrArr(MString("listConnections -shapes true -source false -destination true -type mesh \"")
                                  + fatInnerPlug(fatProject) + "\"");
    for (unsigned int i = 0; i < dsts.length(); ++i)
    {
        int intermediate = 0;
        MGlobal::executeCommand(MString("getAttr \"") + trimResult(dsts[i]) + ".intermediateObject\"", intermediate);
        if (!intermediate) return true;
    }
    return false;
}

// Every input of the tFatProject read from an intermediate shape goes through a rest proxy. undoCmds may be null (the
// caller deletes the proxies otherwise).
static void protectFatProjectInputs(MStringArray* undoCmds, const MString& fatProject)
{
    MStringArray plugs;
    plugs.append(fatProject + ".input[0].inputGeometry");
    MIntArray indices;
    MGlobal::executeCommand(MString("getAttr -multiIndices \"") + fatProject + ".iTarget\"", indices);
    for (unsigned int i = 0; i < indices.length(); ++i)
        plugs.append(fatProject + ".iTarget[" + indices[i] + "].iTargetMesh");
    const MString group = safeName(fatProject) + "_inputs";
    for (unsigned int i = 0; i < plugs.length(); ++i)
    {
        const MString src = upstreamPlugOf(plugs[i]);
        const MString node = nodeOfPlug(src);
        if (src.length() == 0 || nodeTypeOf(node) != "mesh") continue;
        int intermediate = 0;
        MGlobal::executeCommand(MString("getAttr \"") + node + ".intermediateObject\"", intermediate);
        if (!intermediate) continue;
        int exists = 0;
        MGlobal::executeCommand(MString("objExists \"") + group + "\"", exists);
        if (!exists)
        {
            melExec(MString("createNode -skipSelect transform -name \"") + group + "\";");
            melExec(MString("setAttr \"") + group + ".visibility\" 0;");
            if (undoCmds) undoCmds->append(deleteIfExists(group));
        }
        const MString px = trimResult(melStr(MString("createNode -skipSelect transform -parent \"") + group
                                             + "\" -name \"" + safeName(transformOfPlug(src)) + "_restProxy\";"));
        const MString ps = trimResult(melStr(MString("createNode -skipSelect mesh -parent \"") + group + "|" + px
                                             + "\" -name \"" + px + "Shape\";"));
        const MString psPath = group + "|" + px + "|" + ps;
        melExec(MString("addAttr -longName ozRestProxy -attributeType bool -defaultValue 1 \"") + psPath + "\";");
        melExec(MString("connectAttr -f \"") + node + ".outMesh\" \"" + psPath + ".inMesh\";");
        melExec(MString("connectAttr -f \"") + psPath + ".outMesh\" \"" + plugs[i] + "\";");
        if (undoCmds)
        {
            undoCmds->append(deleteIfExists(group + "|" + px));
            undoCmds->append(MString("connectAttr -f \"") + src + "\" \"" + plugs[i] + "\";");
        }
    }
    // the rest shape of its tRetopo is the one of input[0] (through the same proxy)
    const MString rt = retopoOfFatProject(fatProject);
    if (rt.length() > 0)
    {
        const MString outer = upstreamPlugOf(fatProject + ".input[0].inputGeometry");
        const MString cur = upstreamPlugOf(rt + ".inRest");
        if (outer.length() > 0 && outer != cur)
        {
            melExec(MString("connectAttr -f \"") + outer + "\" \"" + rt + ".inRest\";");
            if (undoCmds && cur.length() > 0) undoCmds->append(MString("connectAttr -f \"") + cur + "\" \"" + rt + ".inRest\";");
        }
    }
}

// The 4 maps of a new tFatProject: 1 on each of the `count` vertices (unpainted). Artisan shows a missing value as 0 while the
// node reads it as 1, and a flood of 0 on an empty array writes nothing: a map is never left empty
static void fillProjectMaps(const MString& fp, int count)
{
    if (count <= 0) return;
    std::string ones;
    ones.reserve(2 * (size_t)count);
    for (int i = 0; i < count; ++i) ones += " 1";
    for (const char* map : {"depthMap", "tensionMap", "offsetMap", "relaxMap"})
        melExec(MString("setAttr \"") + fp + "." + map + "\" -type doubleArray " + count + ones.c_str() + ";");
}

// Outer and inner transforms of a tFatProject ("" when not wired)
static void fatProjectMeshes(const MString& fatProject, MString& outerXform, MString& innerXform)
{
    outerXform = innerXform = MString();
    MStringArray dst = melStrArr(MString("listConnections -plugs true -source false -destination true \"")
                                 + fatInnerPlug(fatProject) + "\"");
    for (unsigned int i = 0; i < dst.length() && innerXform.length() == 0; ++i)
        if (nodeTypeOf(nodeOfPlug(trimResult(dst[i]))) == "mesh") innerXform = transformOfPlug(trimResult(dst[i]));
    // The outer: its rest (Orig) feeds input[0]
    const MString src = fatProjectInputSource(fatProject + ".input[0].inputGeometry");
    if (src.length() > 0 && nodeTypeOf(nodeOfPlug(src)) == "mesh") outerXform = transformOfPlug(src);
}

void fatProjectMeshesPublic(const MString& fatProject, MString& outerXform, MString& innerXform)
{
    fatProjectMeshes(fatProject, outerXform, innerXform);
}

// -----------------------------------------------------------------------
// tRetopo (docs/theory/fat.rst "Retopo"): the light mesh of a projected fat inner, or of any mesh
// -----------------------------------------------------------------------

// A matrix as the values of setAttr -type "matrix"
static MString matrixValues(const MMatrix& m)
{
    std::ostringstream os;
    os << std::setprecision(17);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) os << " " << m(r, c);
    return MString(os.str().c_str());
}

MString findRetopo(const MString& name)
{
    const MString type = nodeTypeOf(name);
    if (type == "tRetopo") return name;
    if (type == "tFatProject") return retopoOfFatProject(name);
    if (type == "tFat" || type == "tFatProject") return retopoOfFatProject(findFatProject(name));
    // a mesh: the tRetopo it feeds (live input), the one that feeds it (its light mesh), else its fat's
    MSelectionList sel;
    MDagPath path;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return MString();
    if (path.node().hasFn(MFn::kMesh)) path.pop();
    const MString xform = path.fullPathName();
    MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + xform + "\"");
    if (vis.length() > 0)
    {
        const MString shape = trimResult(vis[0]);
        MStringArray rt = melStrArr(MString("listConnections -type tRetopo -source true -destination false \"") + shape + ".inMesh\"");
        if (rt.length() > 0) return trimResult(rt[0]);
        rt = melStrArr(MString("listConnections -type tRetopo -source false -destination true \"") + shape + ".outMesh\"");
        if (rt.length() > 0) return trimResult(rt[0]);
    }
    const MString fp = findFatProject(name);
    return fp.length() > 0 ? retopoOfFatProject(fp) : MString();
}

MString retopoFatProject(const MString& retopo)
{
    return fatProjectOfRetopo(retopo);
}

MStatus insertFatRetopo(MDGModifier& mod, const MString& fatProject, MString& retopoOut)
{
    const MString existing = retopoOfFatProject(fatProject);
    if (existing.length() > 0)
    {
        retopoOut = existing;
        return MS::kSuccess;
    }
    MSelectionList sel;
    MObject fpObj;
    if (sel.add(fatProject) != MS::kSuccess || sel.getDependNode(0, fpObj) != MS::kSuccess) return MS::kFailure;
    MFnDependencyNode fnFp(fpObj);
    if (fnFp.findPlug("iSource", false).isConnected())
    {
        MGlobal::displayError(MString("[fem] -retopo: ") + fatProject + " is projected from a modelled inner (source mode): retopo "
                              "the model before it is projected");
        return MS::kInvalidParameter;
    }
    MString outerXform, innerXform;
    fatProjectMeshes(fatProject, outerXform, innerXform);
    const MString base = safeName(innerXform.length() > 0 ? innerXform : outerXform.length() > 0 ? outerXform : fatProject);
    // the node and its wiring in one modifier: one undo takes everything back
    MStatus status;
    MObject rtObj = mod.createNode(MTypeId(0x00127751), &status);
    if (!status || rtObj.isNull())
    {
        MGlobal::displayError("[fem] Failed to create tRetopo");
        return MS::kFailure;
    }
    status = mod.doIt();
    if (!status) return status;
    MFnDependencyNode fnRt(rtObj);
    fnRt.setName(base + "_tRetopo");
    auto plug = [&](const MFnDependencyNode& fn, const char* name) { return fn.findPlug(name, false); };
    mod.newPlugValueBool(plug(fnRt, "reverseNormals"), fnFp.findPlug("reverseNormals", false).asBool());
    mod.newPlugValueShort(plug(fnRt, "computeBackend"), fnFp.findPlug("computeBackend", false).asShort());
    mod.connect(plug(fnFp, "oProjected"), plug(fnRt, "inMesh"));
    mod.connect(plug(fnFp, "oLiftLimit"), plug(fnRt, "inLiftLimit"));
    mod.connect(plug(fnFp, "oHitKind"), plug(fnRt, "inHitKind"));
    // the outer at rest: the same source as the projection (through its rest proxy when it has one)
    {
        MObject inGeoAttr = fnFp.attribute(MString("inputGeometry"));
        MPlug geom = fnFp.findPlug("input", false).elementByLogicalIndex(0).child(inGeoAttr);
        MPlugArray src;
        geom.connectedTo(src, true, false);
        if (src.length() > 0) mod.connect(src[0], plug(fnRt, "inRest"));
        MObject mo = fnFp.findPlug("outerRestMatrix", false).asMObject();
        if (!mo.isNull()) mod.newPlugValue(plug(fnRt, "restMatrix"), mo);
    }
    // the consumers of the inner rest (inner Orig, tPart, model) move to outMesh, the head of the inner stack to outputGeometry[0]:
    // the tRetopo is the deformer after the tFatProject (input[0] <- its outputGeometry[0])
    const MPlug fpOut = fnFp.findPlug("outputGeometry", false).elementByLogicalIndex(0);
    const MPlug rtOut = fnRt.findPlug("outputGeometry", false).elementByLogicalIndex(0);
    MObject rtInGeoAttr = fnRt.attribute(MString("inputGeometry"));
    const MPlug rtIn = fnRt.findPlug("input", false).elementByLogicalIndex(0).child(rtInGeoAttr);
    const std::pair<MPlug, MPlug> moves[2] = {{fnFp.findPlug("oMesh", false), plug(fnRt, "outMesh")}, {fpOut, rtOut}};
    for (const auto& m : moves)
    {
        MPlugArray dsts;
        m.first.connectedTo(dsts, false, true);
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            mod.disconnect(m.first, dsts[i]);
            mod.connect(m.second, dsts[i]);
        }
    }
    status = mod.doIt();
    if (status)
    {
        mod.connect(fpOut, rtIn);
        status = mod.doIt();
    }
    if (status)
    {
        // the maps of the tFatProject are painted on the tRetopo from now on (no topology yet: copied as they are), and driven back
        std::string mapWarning;
        TRetopoNode::adoptMaps(mod, rtObj, MIntArray(), MDoubleArray(), mapWarning);
        if (!mapWarning.empty()) MGlobal::displayWarning(MString("[fem] -retopo:") + mapWarning.c_str());
        status = mod.doIt();
    }
    if (!status)
    {
        MGlobal::displayError(MString("[fem] -retopo: the wiring of the tRetopo of ") + fatProject + " failed");
        return status;
    }
    retopoOut = fnRt.name();
    return MS::kSuccess;
}

MStatus createMeshRetopo(MStringArray& undoCmds, const MString& meshName, MString& retopoOut, MString& outXformOut)
{
    MSelectionList sel;
    MDagPath path;
    if (sel.add(meshName) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return MS::kInvalidParameter;
    if (path.node().hasFn(MFn::kMesh)) path.pop();
    const MString xform = path.fullPathName();
    MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath -type mesh \"") + xform + "\"");
    if (vis.length() == 0)
    {
        MGlobal::displayError(MString("[fem] -retopo: ") + meshName + " is not a mesh");
        return MS::kInvalidParameter;
    }
    const MString shape = trimResult(vis[0]);
    const MString orig = chainOriginShape(xform);
    const MString base = safeName(xform);
    const MString rt = trimResult(melStr(MString("createNode -skipSelect tRetopo -name \"") + base + "_tRetopo\";"));
    if (rt.length() == 0) return MS::kFailure;
    undoCmds.append(deleteIfExists(rt));
    // the live mesh (world cm) and its rest shape (the Orig of its history, captured at its world matrix)
    melExec(MString("connectAttr -f \"") + shape + ".outMesh\" \"" + rt + ".input[0].inputGeometry\";");
    melExec(MString("connectAttr -f \"") + xform + ".worldMatrix[0]\" \"" + rt + ".inMatrix\";");
    if (orig.length() > 0 && !sameDagNode(orig, shape))
    {
        melExec(MString("connectAttr -f \"") + orig + ".outMesh\" \"" + rt + ".inRest\";");
        melExec(MString("setAttr \"") + rt + ".restMatrix\" -type \"matrix\"" + worldMatrixValues(xform) + ";");
    }
    // the light mesh: a new mesh at the root, world cm, fed live
    const MString xName = trimResult(melStr(MString("createNode -skipSelect transform -name \"") + base + "_retopo\";"));
    const MString shapeName = xName.length() > 0
        ? trimResult(melStr(MString("createNode -skipSelect mesh -parent \"") + xName + "\" -name \"" + safeName(xName) + "Shape\";"))
        : MString();
    if (shapeName.length() == 0)
    {
        melExec(MString("delete \"") + rt + "\";");
        return MS::kFailure;
    }
    undoCmds.append(deleteIfExists(xName));
    melExec(MString("sets -edit -forceElement initialShadingGroup \"") + xName + "|" + shapeName + "\";");
    melExec(MString("connectAttr -f \"") + rt + ".outputGeometry[0]\" \"" + xName + "|" + shapeName + ".inMesh\";");
    retopoOut = rt;
    outXformOut = xName;
    return MS::kSuccess;
}

// The FEM inner a model mesh feeds (fem -fatInnerModel / fem -fat model outer), "" when none
static MString femInnerOfModel(const MString& modelXform)
{
    if (modelXform.length() == 0) return MString();
    const MString orig = femOrigFedByModel(modelXform);
    return orig.length() > 0 ? transformOfPlug(orig + ".inMesh") : MString();
}

void setFatProjectLock(const MString& fatProject, bool lock)
{
    lockFatProject(fatProject, lock);
}

void setFatProjectLocks(bool lock)
{
    for (MItDependencyNodes it; !it.isDone(); it.next())
    {
        MFnDependencyNode fn(it.thisNode());
        if (fn.typeName() != "tFatProject") continue;
        // only the nodes of an inner stack are locked (a tFatProject that is the history of a model is not)
        if (lock && !fn.findPlug("outputGeometry", false).elementByLogicalIndex(0).isConnected()) continue;
        fn.setLocked(lock);
    }
}

MStatus addFatTargets(MStringArray& undoCmds, const MString& fatProject, const MStringArray& targetTransforms)
{
    MString outerXform, innerXform;
    fatProjectMeshes(fatProject, outerXform, innerXform);
    const MString femInner = femInnerOfModel(innerXform);
    int added = 0;
    for (unsigned int t = 0; t < targetTransforms.length(); ++t)
    {
        MString shape, xform;
        if (resolveMesh(targetTransforms[t], shape, xform) != MS::kSuccess) return MS::kInvalidParameter;
        if ((outerXform.length() > 0 && sameDagNode(xform, outerXform))
            || (innerXform.length() > 0 && sameDagNode(xform, innerXform))
            || (femInner.length() > 0 && sameDagNode(xform, femInner)))
        {
            MGlobal::displayWarning(MString("[fem] ") + xform + " is the fat itself, not a target — skipped");
            continue;
        }
        bool known = false;
        MIntArray indices;
        MGlobal::executeCommand(MString("getAttr -multiIndices \"") + fatProject + ".iTarget\"", indices);
        for (unsigned int i = 0; i < indices.length() && !known; ++i)
        {
            const MString src = fatProjectInputSource(fatProject + ".iTarget[" + indices[i] + "].iTargetMesh");
            known = src.length() > 0 && sameDagNode(transformOfPlug(src), xform);
        }
        if (known) continue;

        const int idx = nextFreeIndex(fatProject, "iTarget");
        const MString elem = fatProject + ".iTarget[" + idx + "]";
        melExec(MString("connectAttr -f \"") + restMeshPlugOf(xform, shape) + "\" \"" + elem + ".iTargetMesh\";");
        melExec(MString("setAttr \"") + elem + ".targetRestMatrix\" -type \"matrix\"" + worldMatrixValues(xform) + ";");
        undoCmds.append(MString("removeMultiInstance -break true \"") + elem + "\";");
        ++added;
    }
    // the tFatProject of a model: the new targets read through rest proxies (Delete History safe)
    if (added > 0 && fatProjectFeedsModel(fatProject)) protectFatProjectInputs(&undoCmds, fatProject);
    MGlobal::displayInfo(MString("[fem] ") + fatProject + ": " + added + " target(s) added");
    return MS::kSuccess;
}

// Removes the iTarget element `elem` ("fp.iTarget[i]"), its connection, matrix and enable restored on undo
static void removeFatTargetElement(MStringArray& undoCmds, const MString& elem)
{
    const MString src = upstreamPlugOf(elem + ".iTargetMesh");
    MDoubleArray m;
    MGlobal::executeCommand(MString("getAttr \"") + elem + ".targetRestMatrix\"", m);
    MString values;
    for (unsigned int k = 0; k < m.length(); ++k) values += MString(" ") + m[k];
    int enabled = 1;
    MGlobal::executeCommand(MString("getAttr \"") + elem + ".targetEnable\"", enabled);
    if (src.length() > 0) undoCmds.append(MString("connectAttr -f \"") + src + "\" \"" + elem + ".iTargetMesh\";");
    undoCmds.append(MString("setAttr \"") + elem + ".targetRestMatrix\" -type \"matrix\"" + values + ";");
    undoCmds.append(MString("setAttr \"") + elem + ".targetEnable\" " + enabled + ";");
    melExec(MString("removeMultiInstance -break true \"") + elem + "\";");
}

MStatus pruneFatTargets(MStringArray& undoCmds, const MString& fatProject, int minHits, int& removed, int& kept)
{
    removed = kept = 0;
    MSelectionList sel;
    MObject fpObj;
    if (sel.add(fatProject) != MS::kSuccess || sel.getDependNode(0, fpObj) != MS::kSuccess) return MS::kFailure;
    MFnDependencyNode fnFp(fpObj);
    // evaluates the projection: hits per iTarget logical index
    MIntArray hits;
    {
        MObject obj = fnFp.findPlug("oTargetHits", false).asMObject();
        if (!obj.isNull()) hits = MFnIntArrayData(obj).array();
    }
    MIntArray indices;
    MGlobal::executeCommand(MString("getAttr -multiIndices \"") + fatProject + ".iTarget\"", indices);
    MStringArray gone;
    for (unsigned int i = 0; i < indices.length(); ++i)
    {
        const MString elem = fatProject + ".iTarget[" + indices[i] + "]";
        int enabled = 1;
        MGlobal::executeCommand(MString("getAttr \"") + elem + ".targetEnable\"", enabled);
        const int n = (indices[i] >= 0 && (unsigned int)indices[i] < hits.length()) ? hits[(unsigned int)indices[i]] : 0;
        if (!enabled || n >= minHits) { ++kept; continue; }
        gone.append(elem);
    }
    for (unsigned int i = 0; i < gone.length(); ++i)
    {
        removeFatTargetElement(undoCmds, gone[i]);
        ++removed;
    }
    MGlobal::displayInfo(MString("[fem] ") + fatProject + ": " + kept + " target(s) kept, " + removed
                         + " removed (fewer than " + minHits + " projected vertices)");
    return MS::kSuccess;
}

MStatus removeFatTargets(MStringArray& undoCmds, const MString& fatProject, const MStringArray& targetTransforms)
{
    MIntArray indices;
    MGlobal::executeCommand(MString("getAttr -multiIndices \"") + fatProject + ".iTarget\"", indices);
    int removed = 0;
    for (unsigned int t = 0; t < targetTransforms.length(); ++t)
    {
        MString shape, xform;
        if (resolveMesh(targetTransforms[t], shape, xform) != MS::kSuccess) return MS::kInvalidParameter;
        for (unsigned int i = 0; i < indices.length(); ++i)
        {
            const MString elem = fatProject + ".iTarget[" + indices[i] + "]";
            const MString src = fatProjectInputSource(elem + ".iTargetMesh");
            if (src.length() == 0 || !sameDagNode(transformOfPlug(src), xform)) continue;
            removeFatTargetElement(undoCmds, elem);
            ++removed;
        }
    }
    MGlobal::displayInfo(MString("[fem] ") + fatProject + ": " + removed + " target(s) removed");
    return MS::kSuccess;
}

// The light mesh of the tRetopo of a projected fat (outMesh: the sculpt acts on it, included while one is connected), null when the
// fat has no tRetopo or it does not evaluate
static MObject fatLightData(const MString& fatProject)
{
    const MString rt = retopoOfFatProject(fatProject);
    MSelectionList sel;
    MObject node;
    if (rt.length() == 0 || sel.add(rt) != MS::kSuccess || sel.getDependNode(0, node) != MS::kSuccess) return MObject();
    return MFnDependencyNode(node).findPlug("outMesh", false).asMObject();
}

// The current inner of a tFatProject (the light mesh of its tRetopo, sculpt included, else oMesh), null when it does not evaluate
static MObject fatProjectInnerData(const MString& fatProject)
{
    MSelectionList sel;
    MObject node;
    if (sel.add(fatProject) != MS::kSuccess || sel.getDependNode(0, node) != MS::kSuccess) return MObject();
    // the light mesh of its tRetopo when it has one
    const MString rt = retopoOfFatProject(fatProject);
    MObject rtNode;
    if (rt.length() > 0 && sel.add(rt) == MS::kSuccess && sel.getDependNode(1, rtNode) == MS::kSuccess)
        return MFnDependencyNode(rtNode).findPlug("outMesh", false).asMObject();
    return MFnDependencyNode(node).findPlug("oMesh", false).asMObject();
}

// -----------------------------------------------------------------------
// Automatic attachments of a projected fat (docs/theory/fat.rst)
// -----------------------------------------------------------------------

// Payload node (tGeo of a tissue, tBone of a bone) feeding a FEM body of this mesh, "" when the mesh is not simulated
static MString bodyDataNodeOf(const MString& xform)
{
    MStringArray shapes = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + xform + "\"");
    if (shapes.length() > 0)
    {
        MStringArray bones = melStrArr(MString("listConnections -type tBone \"") + trimResult(shapes[0]) + ".worldMesh[0]\"");
        if (bones.length() > 0) return trimResult(bones[0]);
    }
    return findTGeoOf(xform);
}

// tAttachment of this solver whose source data comes from srcData and target data from tgtData, "" when none
static MString findAttachmentBetween(const MString& solverShape, const MString& srcData, const MString& tgtData)
{
    MStringArray atts = melStrArr(MString("listConnections -type tAttachment -source true -destination false \"")
                                  + solverShape + ".iAttachment\"");
    for (unsigned int i = 0; i < atts.length(); ++i)
    {
        const MString att = trimResult(atts[i]);
        if (sameDagNode(nodeOfPlug(upstreamPlugOf(att + ".iGeo1Data")), srcData)
            && sameDagNode(nodeOfPlug(upstreamPlugOf(att + ".iGeo2")), tgtData))
            return att;
    }
    return MString();
}

static MIntArray intArrayOf(const MFnDependencyNode& fn, const char* attr)
{
    MObject obj = fn.findPlug(attr, false).asMObject();
    return obj.isNull() ? MIntArray() : MFnIntArrayData(obj).array();
}

static MDoubleArray doubleArrayOf(const MFnDependencyNode& fn, const char* attr)
{
    MObject obj = fn.findPlug(attr, false).asMObject();
    return obj.isNull() ? MDoubleArray() : MFnDoubleArrayData(obj).array();
}

MStatus autoAttachFat(MStringArray& undoCmds, const MString& fatProject, const MString& solverShape, int minHits,
                      MStringArray& createdNodes, int& attached)
{
    attached = 0;
    MSelectionList sel;
    MObject fpObj;
    if (sel.add(fatProject) != MS::kSuccess || sel.getDependNode(0, fpObj) != MS::kSuccess) return MS::kFailure;
    MFnDependencyNode fnFp(fpObj);
    MString outerXform, innerXform;
    fatProjectMeshes(fatProject, outerXform, innerXform);
    // a model mesh (fem -fatInnerModel): the simulated inner is the one it feeds, same topology and vertex order
    const MString femInner = femInnerOfModel(innerXform);
    if (femInner.length() > 0) innerXform = femInner;
    const MString srcData = findTGeoOf(innerXform);
    if (innerXform.length() == 0 || srcData.length() == 0)
    {
        MGlobal::displayError(MString("[fem] -fatAutoAttach: ") + fatProject + " has no simulated inner");
        return MS::kFailure;
    }

    // Projection outputs (evaluate it) and the inner as projected (world cm, the inner transform is the identity)
    MObject innerData = fatProjectInnerData(fatProject);
    MIntArray hitTarget = intArrayOf(fnFp, "oHitTarget");
    MIntArray hitKind = intArrayOf(fnFp, "oHitKind");
    if (innerData.isNull() || hitTarget.length() == 0 || hitKind.length() != hitTarget.length())
    {
        MGlobal::displayError(MString("[fem] -fatAutoAttach: ") + fatProject + " has no projection (no target hit)");
        return MS::kFailure;
    }
    const unsigned int nOuter = hitTarget.length();
    MPointArray innerPts;
    MFnMesh(innerData).getPoints(innerPts, MSpace::kObject);
    const unsigned int nv = innerPts.length();
    // the geometry runs in OzFatTools / OzRetopo (docs/theory/fat.rst), on the backend of the tFatProject
    const OzBackend backend = (OzBackend)fnFp.findPlug("computeBackend", false).asShort();
    const auto* ft = oz_geom_loader::fat_tools(backend, nv);
    const auto* rt = oz_geom_loader::retopo(backend, nv);
    if (!ft)
    {
        MGlobal::displayError("[fem] -fatAutoAttach: OzFatTools.dll missing");
        return MS::kFailure;
    }
    auto toVector = [](const MDoubleArray& a) {
        std::vector<double> v(a.length());
        for (unsigned int i = 0; i < a.length(); ++i) v[i] = a[i];
        return v;
    };
    std::vector<int> hitT(hitTarget.length()), hitK(hitKind.length());
    for (unsigned int i = 0; i < hitTarget.length(); ++i) { hitT[i] = hitTarget[i]; hitK[i] = hitKind[i]; }
    // The maps as the projection reads them (TFatProjectNode): envelope x map, a map is 1 where unpainted (also past the end of a
    // short array), envelope 0 = no effect (empty), at the projection resolution (a tRetopo drives them there). depthMap = blend towards
    // the outer (0 = the projection); the kernels take the projection depth (1 = projection). The offset map is the map alone, its
    // envelope is the cm of prm.offset.
    auto effective = [&](const char* mapName, const char* envName, bool scale) {
        const double env = fnFp.findPlug(envName, false).asDouble();
        if (env <= 0.0) return std::vector<double>();
        std::vector<double> m = toVector(doubleArrayOf(fnFp, mapName));
        if (m.size() > nOuter) m.clear();
        m.resize(nOuter, 1.0);
        for (double& v : m)
        {
            v = std::min(1.0, std::max(0.0, v));
            if (scale) v = std::min(1.0, env * v);
        }
        return m;
    };
    std::vector<double> depth = effective("depthMap", "depthEnvelope", true);
    for (double& d : depth) d = 1.0 - d;
    std::vector<double> offsetMap = effective("offsetMap", "offsetEnvelope", false);
    // Retopo (tRetopo): the per outer vertex projection outputs and maps go to the light inner through the
    // anchors (heaviest anchor for the hit, interpolated maps)
    std::vector<int> anchors;
    std::vector<double> anchorW;
    if (nv != nOuter)
    {
        MSelectionList rsel;
        MObject rtObj;
        const MString rtName = retopoOfFatProject(fatProject);
        MIntArray a;
        if (rtName.length() > 0 && rsel.add(rtName) == MS::kSuccess && rsel.getDependNode(0, rtObj) == MS::kSuccess)
        {
            MFnDependencyNode fnRt(rtObj);
            a = intArrayOf(fnRt, "retopoAnchors");
            anchorW = toVector(doubleArrayOf(fnRt, "retopoWeights"));
        }
        anchors.assign(a.length(), 0);
        for (unsigned int i = 0; i < a.length(); ++i) anchors[i] = a[i];
        bool valid = anchors.size() == 3 * (size_t)nv && anchorW.size() == 3 * (size_t)nv;
        for (size_t i = 0; valid && i < anchors.size(); ++i) valid = anchors[i] >= 0 && anchors[i] < (int)nOuter;
        if (!valid || !rt)
        {
            MGlobal::displayError(MString("[fem] -fatAutoAttach: ") + fatProject + ": the inner (" + (int)nv
                                  + " vertices) matches neither the outer nor the stored retopo"
                                  + (rt ? "" : " (OzRetopo.dll missing)"));
            return MS::kFailure;
        }
        std::vector<int> heaviest(nv), lt(nv), lk(nv);
        rt->anchor_heaviest(anchors.data(), anchorW.data(), (int)nv, heaviest.data());
        for (unsigned int i = 0; i < nv; ++i) { lt[i] = hitT[(size_t)heaviest[i]]; lk[i] = hitK[(size_t)heaviest[i]]; }
        hitT.swap(lt);
        hitK.swap(lk);
        for (std::vector<double>* m : {&depth, &offsetMap})
        {
            if (m->size() == nv) continue;   // painted on the light inner
            std::vector<double> light(m->size() == nOuter ? nv : 0);
            if (!light.empty()) rt->anchor_interpolate(anchors.data(), anchorW.data(), (int)nv, m->data(), 1, light.data());
            m->swap(light);
        }
    }
    // a map shorter than the inner reads 1 past its end
    for (std::vector<double>* m : {&depth, &offsetMap})
        if (!m->empty() && m->size() < nv) m->resize(nv, 1.0);
    // The attachment acts on the sim mesh (inner then outer): its map covers every vertex, the outer ones explicitly at 0
    int simTotal = (int)nv, innerOffset = 0;
    {
        int part = -1;
        const MString tpart = tPartOfSource(innerXform, &part);
        MSelectionList psl;
        MObject pObj;
        if (tpart.length() > 0 && psl.add(tpart) == MS::kSuccess && psl.getDependNode(0, pObj) == MS::kSuccess)
        {
            const MIntArray counts = intArrayOf(MFnDependencyNode(pObj), "partCounts");
            int total = 0, offset = 0;
            for (unsigned int i = 0; i < counts.length(); ++i)
            {
                if ((int)i < part) offset += counts[i];
                total += counts[i];
            }
            if (part >= 0 && (unsigned int)part < counts.length() && counts[(unsigned int)part] == (int)nv)
            {
                simTotal = total;
                innerOffset = offset;
            }
        }
    }
    OzAutoAttachParams prm;
    ft->auto_attach_default_params(&prm);
    prm.offset = std::max(0.0, fnFp.findPlug("offsetEnvelope", false).asDouble());
    MObject aEnable = fnFp.attribute("targetEnable"), aMesh = fnFp.attribute("iTargetMesh"),
            aMatrix = fnFp.attribute("targetRestMatrix");
    // Outer at rest in world cm (the projection's input[0]): a vertex painted below depth 1 is meant to stay off the
    // target, the valley ramp starts from where its depth puts it
    std::vector<double> outerPos;
    {
        MObject outerObj = fnFp.findPlug("input", false).elementByLogicalIndex(0).child(MPxDeformerNode::inputGeom).asMObject();
        MObject mObj = fnFp.findPlug("outerRestMatrix", false).asMObject();
        if (!outerObj.isNull() && !mObj.isNull())
        {
            MPointArray outerPts;
            MFnMesh(outerObj).getPoints(outerPts, MSpace::kObject);
            const MMatrix m = MFnMatrixData(mObj).matrix();
            outerPos.resize(3 * (size_t)outerPts.length());
            for (unsigned int i = 0; i < outerPts.length(); ++i)
            {
                const MPoint p = outerPts[i] * m;
                outerPos[3 * i] = p.x; outerPos[3 * i + 1] = p.y; outerPos[3 * i + 2] = p.z;
            }
        }
        if (anchors.size() == 3 * (size_t)nv && outerPos.size() == 3 * (size_t)nOuter)
        {
            std::vector<double> light(3 * (size_t)nv);
            rt->anchor_interpolate(anchors.data(), anchorW.data(), (int)nv, outerPos.data(), 3, light.data());
            outerPos.swap(light);
        }
    }
    const bool hasOuter = outerPos.size() == 3 * (size_t)nv;
    std::vector<double> innerPos(3 * (size_t)nv);
    for (unsigned int i = 0; i < nv; ++i)
    {
        innerPos[3 * i] = innerPts[i].x; innerPos[3 * i + 1] = innerPts[i].y; innerPos[3 * i + 2] = innerPts[i].z;
    }

    MIntArray indices;
    MGlobal::executeCommand(MString("getAttr -multiIndices \"") + fatProject + ".iTarget\"", indices);
    MStringArray skipped;
    for (unsigned int t = 0; t < indices.length(); ++t)
    {
        const int idx = indices[t];
        const MString elem = fatProject + ".iTarget[" + idx + "]";
        MPlug elemPlug = fnFp.findPlug("iTarget", false).elementByLogicalIndex((unsigned int)idx);
        if (!elemPlug.child(aEnable).asBool()) continue;   // targetEnable

        // Projected vertices on this target (ray / closest)
        if (ft->target_hit_count(hitT.data(), hitK.data(), (int)nv, idx) < minHits) continue;

        const MString src = fatProjectInputSource(elem + ".iTargetMesh");
        const MString xform = src.length() > 0 ? transformOfPlug(src) : MString();
        const MString tgtData = xform.length() > 0 ? bodyDataNodeOf(xform) : MString();
        if (tgtData.length() == 0)
        {
            skipped.append(xform.length() > 0 ? xform : elem);
            continue;
        }

        // Target rest surface in world cm (the projection's own input)
        std::vector<double> tPos;
        std::vector<int> tTris;
        {
            MObject meshObj = elemPlug.child(aMesh).asMObject();
            if (meshObj.isNull()) continue;
            const MMatrix m = MFnMatrixData(elemPlug.child(aMatrix).asMObject()).matrix();
            MFnMesh fnT(meshObj);
            MPointArray pts;
            fnT.getPoints(pts, MSpace::kObject);
            tPos.resize(3 * (size_t)pts.length());
            for (unsigned int i = 0; i < pts.length(); ++i)
            {
                const MPoint p = pts[i] * m;
                tPos[3 * i] = p.x; tPos[3 * i + 1] = p.y; tPos[3 * i + 2] = p.z;
            }
            oz_mesh_surface::triangles(fnT, tPos.data(), pts.length(), nullptr, tTris);
        }
        // Weight = hit x (1 - depthMap) x valley ramp (oz_fat_auto_attach_weights, which takes the projection depth)
        std::vector<float> w(nv, 0.f);
        int nHits = 0, nAttached = 0;
        char err[256] = {};
        if (ft->auto_attach_weights(innerPos.data(), hasOuter ? outerPos.data() : nullptr, (int)nv, hitT.data(),
                                    hitK.data(), depth.empty() ? nullptr : depth.data(),
                                    offsetMap.empty() ? nullptr : offsetMap.data(), idx, tPos.data(), (int)tPos.size(),
                                    tTris.data(), (int)tTris.size(), &prm, w.data(), &nHits, &nAttached, err,
                                    sizeof(err)) != OZ_OK)
        {
            MGlobal::displayWarning(MString("[fem] -fatAutoAttach: ") + xform + ": " + err);
            continue;
        }
        if (nAttached < minHits) continue;

        // One attachment per (inner, target): created sliding, or repainted when it exists
        MString att = findAttachmentBetween(solverShape, srcData, tgtData);
        MString oldWeights;
        if (att.length() == 0)
        {
            MDGModifier mod;
            MStringArray created;
            if (addAttachment(mod, undoCmds, innerXform, xform, solverShape, created) != MS::kSuccess
                || created.length() == 0)
            {
                skipped.append(xform);
                continue;
            }
            att = created[created.length() - 1];
            melExec(MString("setAttr \"") + att + ".attachmentMode\" 1;");
            melExec(MString("setAttr \"") + att + ".stiffness\" 5;");
            melExec(MString("setAttr \"") + att + ".stiffnessExp\" 6;");
            for (unsigned int i = 0; i < created.length(); ++i) createdNodes.append(created[i]);
        }
        else
        {
            MDoubleArray old;
            MGlobal::executeCommand(MString("getAttr \"") + att + ".weightList[0].weights[0:" + (simTotal - 1) + "]\"", old);
            if ((int)old.length() == simTotal)
            {
                oldWeights = MString("setAttr -s ") + simTotal + " \"" + att + ".weightList[0].weights[0:" + (simTotal - 1) + "]\"";
                for (unsigned int i = 0; i < old.length(); ++i) oldWeights += MString(" ") + old[i];
                oldWeights += ";";
            }
            else
                oldWeights = MString("removeMultiInstance -break true \"") + att + ".weightList[0]\";";
        }

        // Every vertex of the sim mesh is written (the inner from the projection, the outer at 0): an unstored weight reads 1
        MSelectionList asl;
        MObject attObj;
        if (asl.add(att) != MS::kSuccess || asl.getDependNode(0, attObj) != MS::kSuccess) continue;
        MPlug weights = MPlug(attObj, MPxDeformerNode::weightList).elementByLogicalIndex(0).child(MPxDeformerNode::weights);
        for (int v = 0; v < simTotal; ++v)
        {
            const int local = v - innerOffset;
            weights.elementByLogicalIndex((unsigned int)v).setFloat(local >= 0 && local < (int)nv ? w[(size_t)local] : 0.f);
        }
        if (oldWeights.length() > 0) undoCmds.append(oldWeights);

        ++attached;
        FEM_LOG(std::string("[FemBuilder] fat auto attachment ") + att.asChar() + ": " + std::to_string(nHits)
                + " projected vertices, " + std::to_string(nAttached) + " weighted");
    }
    if (skipped.length() > 0)
    {
        MString list;
        for (unsigned int i = 0; i < skipped.length(); ++i) list += (i > 0 ? MString(", ") : MString()) + skipped[i];
        MGlobal::displayWarning(MString("[fem] -fatAutoAttach: ") + (int)skipped.length()
                                + " target(s) hit but not simulated (make them a tissue or a bone first): " + list);
    }
    MGlobal::displayInfo(MString("[fem] ") + fatProject + ": " + attached + " attachment(s) (targets with at least "
                         + minHits + " projected vertices)");
    return MS::kSuccess;
}

MStatus extractFatSculpt(MStringArray& undoCmds, const MString& fatProject, MString& meshOut)
{
    MObject data = fatLightData(fatProject);
    if (data.isNull() || MFnMesh(data).numVertices() == 0)
    {
        MGlobal::displayError(MString("[fem] -fatExtract: ") + fatProject + " has no light mesh to extract (no tRetopo, or it does not evaluate)");
        return MS::kFailure;
    }
    MString outerXform, innerXform;
    fatProjectMeshes(fatProject, outerXform, innerXform);
    const MString base = outerXform.length() > 0 ? safeName(outerXform) : safeName(fatProject);

    // world cm (oMesh): identity transform at the root, no history
    const MString xName = trimResult(melStr(MString("createNode transform -name \"") + base + "_fatInnerSculpt\";"));
    MSelectionList xs;
    MObject xObj;
    if (xName.length() == 0 || xs.add(xName) != MS::kSuccess || xs.getDependNode(0, xObj) != MS::kSuccess)
    {
        MGlobal::displayError("[fem] -fatExtract: failed to create the sculpt mesh");
        return MS::kFailure;
    }
    MFnMesh fnNew;
    MStatus cs;
    MObject shapeObj = fnNew.copy(data, xObj, &cs);
    if (!cs)
    {
        melExec(MString("delete \"") + xName + "\";");
        MGlobal::displayError("[fem] -fatExtract: failed to create the sculpt mesh");
        return MS::kFailure;
    }
    MDagPath shapePath;
    MDagPath::getAPathTo(shapeObj, shapePath);
    melExec(MString("rename \"") + shapePath.fullPathName() + "\" \"" + xName + "Shape\";");
    MDagPath::getAPathTo(shapeObj, shapePath);
    melExec(MString("sets -edit -forceElement initialShadingGroup \"") + shapePath.fullPathName() + "\";");
    shapePath.pop();
    meshOut = shapePath.partialPathName();
    undoCmds.append(deleteIfExists(shapePath.fullPathName()));
    MGlobal::displayInfo(MString("[fem] ") + fatProject + ": light mesh extracted to " + meshOut
                         + " (sculpt it, then fem -fatSculpt " + fatProject + " " + meshOut + ")");
    return MS::kSuccess;
}

// Source of iSculptMatrix with its element index (listConnections gives "shape.worldMatrix" for worldMatrix[0])
static MString sculptMatrixSource(const MString& retopo)
{
    MSelectionList sel;
    MObject node;
    if (sel.add(retopo) != MS::kSuccess || sel.getDependNode(0, node) != MS::kSuccess) return MString();
    MPlugArray src;
    MFnDependencyNode(node).findPlug("iSculptMatrix", false).connectedTo(src, true, false);
    return src.length() > 0 ? src[0].partialName(true, false, false, false, true, true) : MString();
}

// MEL value of a pointArray plug for setAttr -type "pointArray", read while its data object is alive (a copy of
// MFnPointArrayData::array() taken out of that scope crashed intermittently)
static MString pointArrayValues(const MPlug& plug)
{
    std::ostringstream os;
    os << std::setprecision(17);
    MObject obj = plug.asMObject();
    if (obj.isNull() || !obj.hasFn(MFn::kPointArrayData))
    {
        os << " 0";
        return MString(os.str().c_str());
    }
    MFnPointArrayData fn(obj);
    const unsigned int n = fn.length();
    os << " " << n;
    for (unsigned int i = 0; i < n; ++i)
    {
        const MPoint p = fn[i];
        os << " " << p.x << " " << p.y << " " << p.z << " " << p.w;
    }
    return MString(os.str().c_str());
}

MStatus connectFatSculpt(MStringArray& undoCmds, const MString& fatProject, const MString& mesh)
{
    MString shape, xform;
    if (resolveMesh(mesh, shape, xform) != MS::kSuccess) return MS::kInvalidParameter;
    MString outerXform, innerXform;
    fatProjectMeshes(fatProject, outerXform, innerXform);
    const MString femInner = femInnerOfModel(innerXform);
    if ((outerXform.length() > 0 && sameDagNode(xform, outerXform)) || (innerXform.length() > 0 && sameDagNode(xform, innerXform))
        || (femInner.length() > 0 && sameDagNode(xform, femInner)))
    {
        MGlobal::displayError(MString("[fem] -fatSculpt: ") + mesh + " is the fat itself; extract a sculpt mesh with "
                              "fem -fatExtract");
        return MS::kInvalidParameter;
    }

    // the sculpt acts on the light mesh of the tRetopo of the fat
    const MString rt = retopoOfFatProject(fatProject);
    if (rt.length() == 0)
    {
        MGlobal::displayError(MString("[fem] -fatSculpt: ") + fatProject + " has no tRetopo (the sculpt acts on its light mesh)");
        return MS::kInvalidParameter;
    }
    MSelectionList sel;
    MObject fpObj;
    sel.add(rt);
    sel.getDependNode(0, fpObj);
    MFnDependencyNode fnFp(fpObj);

    // 1. The previous sculpt is disconnected, so outMesh is the light mesh alone: captured for the offset mode
    const MString prevMesh = upstreamPlugOf(rt + ".iSculpt");
    const MString prevMatrix = sculptMatrixSource(rt);
    if (prevMesh.length() > 0)
        melExec(MString("disconnectAttr \"") + prevMesh + "\" \"" + rt + ".iSculpt\";");
    if (prevMatrix.length() > 0)
        melExec(MString("disconnectAttr \"") + prevMatrix + "\" \"" + rt + ".iSculptMatrix\";");

    MObject data = fatLightData(fatProject);
    const int nInner = data.isNull() ? 0 : MFnMesh(data).numVertices();
    MSelectionList ss;
    MDagPath sculptPath;
    ss.add(shape);
    ss.getDagPath(0, sculptPath);
    const int nSculpt = MFnMesh(sculptPath).numVertices();
    if (nInner == 0 || nSculpt != nInner)
    {
        if (prevMesh.length() > 0) melExec(MString("connectAttr -f \"") + prevMesh + "\" \"" + rt + ".iSculpt\";");
        if (prevMatrix.length() > 0) melExec(MString("connectAttr -f \"") + prevMatrix + "\" \"" + rt + ".iSculptMatrix\";");
        MGlobal::displayError(MString("[fem] -fatSculpt: ") + mesh + " has " + nSculpt + " vertices, the light mesh of "
                              + rt + " has " + nInner + ": not connected");
        return MS::kInvalidParameter;
    }

    MPlug capPlug = fnFp.findPlug("sculptCapture", false);
    const MString prevCapture = pointArrayValues(capPlug);
    MPointArray capture;
    MFnMesh(data).getPoints(capture, MSpace::kObject);
    MFnPointArrayData fnCap;
    capPlug.setMObject(fnCap.create(capture));

    // 2. Live connection
    melExec(MString("connectAttr -f \"") + shape + ".outMesh\" \"" + rt + ".iSculpt\";");
    melExec(MString("connectAttr -f \"") + shape + ".worldMatrix[0]\" \"" + rt + ".iSculptMatrix\";");

    // undo (replayed in reverse): disconnect, then the previous capture and connections
    if (prevMatrix.length() > 0)
        undoCmds.append(MString("connectAttr -f \"") + prevMatrix + "\" \"" + rt + ".iSculptMatrix\";");
    if (prevMesh.length() > 0)
        undoCmds.append(MString("connectAttr -f \"") + prevMesh + "\" \"" + rt + ".iSculpt\";");
    undoCmds.append(MString("setAttr \"") + rt + ".sculptCapture\" -type \"pointArray\"" + prevCapture + ";");
    undoCmds.append(MString("disconnectAttr \"") + shape + ".worldMatrix[0]\" \"" + rt + ".iSculptMatrix\";");
    undoCmds.append(MString("disconnectAttr \"") + shape + ".outMesh\" \"" + rt + ".iSculpt\";");

    if (fnFp.findPlug("sculptMode", false).asShort() == 0)
        MGlobal::displayWarning(MString("[fem] ") + rt + ".sculptMode is off: the sculpt is connected but not applied");
    MGlobal::displayInfo(MString("[fem] ") + rt + ": sculpt " + mesh + " connected");
    return MS::kSuccess;
}

MStatus removeFatSculpt(MStringArray& undoCmds, const MString& fatProject)
{
    const MString rt = retopoOfFatProject(fatProject);
    if (rt.length() == 0)
    {
        MGlobal::displayWarning(MString("[fem] -fatSculptRemove: ") + fatProject + " has no tRetopo, so no sculpt");
        return MS::kSuccess;
    }
    const MString srcs[2] = {upstreamPlugOf(rt + ".iSculpt"), sculptMatrixSource(rt)};
    const char* dsts[2] = {".iSculpt", ".iSculptMatrix"};
    int removed = 0;
    for (int k = 0; k < 2; ++k)
    {
        if (srcs[k].length() == 0) continue;
        melExec(MString("disconnectAttr \"") + srcs[k] + "\" \"" + rt + dsts[k] + "\";");
        undoCmds.append(MString("connectAttr -f \"") + srcs[k] + "\" \"" + rt + dsts[k] + "\";");
        ++removed;
    }
    if (removed == 0)
        MGlobal::displayWarning(MString("[fem] -fatSculptRemove: ") + rt + " has no sculpt connected");
    else
        MGlobal::displayInfo(MString("[fem] ") + rt + ": sculpt disconnected");
    return MS::kSuccess;
}

MStatus setFatInnerGeometry(const MObject& innerOrig, const MObject& meshData)
{
    if (innerOrig.isNull() || meshData.isNull()) return MS::kFailure;
    MFnMesh fn(innerOrig);
    return fn.copyInPlace(meshData);
}

MStatus bakeFatProject(MDGModifier& wireMod, MDGModifier& deleteMod, const MString& fatProject,
                       MObject& innerOrig, MObject& meshData)
{
    MSelectionList sel;
    MObject fpObj;
    if (sel.add(fatProject) != MS::kSuccess || sel.getDependNode(0, fpObj) != MS::kSuccess) return MS::kFailure;
    MFnDependencyNode fnFp(fpObj);

    // 1. The current inner (sculpt included) and the inner Orig it feeds
    MObject data = fatProjectInnerData(fatProject);
    // the light mesh of a tRetopo when the fat has one: its rest consumers (the Orig, the tPart) and the first inner deformer
    // (an inputGeometry) are told apart
    const MString rtName = retopoOfFatProject(fatProject);
    MObject rtObj;
    {
        MSelectionList rs;
        if (rtName.length() > 0) { rs.add(rtName); rs.getDependNode(0, rtObj); }
    }
    MPlug outMesh = rtObj.isNull() ? fnFp.findPlug("oMesh", false) : MFnDependencyNode(rtObj).findPlug("outMesh", false);
    MPlug rtOutGeo = rtObj.isNull() ? MPlug() : MFnDependencyNode(rtObj).findPlug("outputGeometry", false).elementByLogicalIndex(0);
    MPlugArray dsts, rtNext;
    outMesh.connectedTo(dsts, false, true);
    if (!rtObj.isNull()) rtOutGeo.connectedTo(rtNext, false, true);
    MPlug origIn;
    for (unsigned int i = 0; i < dsts.length() && origIn.isNull(); ++i)
        if (dsts[i].node().hasFn(MFn::kMesh)) origIn = dsts[i];
    if (data.isNull() || origIn.isNull())
    {
        MGlobal::displayError(MString("[fem] -fatBake: ") + fatProject + " does not drive an inner mesh");
        return MS::kFailure;
    }
    MFnMeshData fnData;
    meshData = fnData.create();
    MFnMesh().copy(data, meshData);
    innerOrig = origIn.node();

    // 2. Out of the inner stack: the inner Orig heads it again (the outer stack never held the node)
    MObject inGeoAttr = fnFp.attribute(MString("inputGeometry"));
    MPlug inGeo = fnFp.findPlug("input", false).elementByLogicalIndex(0).child(inGeoAttr);
    MPlug outGeo = fnFp.findPlug("outputGeometry", false).elementByLogicalIndex(0);
    MPlugArray src, next;
    inGeo.connectedTo(src, true, false);
    if (rtObj.isNull()) outGeo.connectedTo(next, false, true);
    else next = rtNext;
    MPlug innerHead = MFnDependencyNode(origIn.node()).findPlug("worldMesh", false).elementByLogicalIndex(0);

    for (unsigned int i = 0; i < dsts.length(); ++i) wireMod.disconnect(outMesh, dsts[i]);
    if (src.length() > 0) wireMod.disconnect(src[0], inGeo);
    for (unsigned int i = 0; i < next.length(); ++i) wireMod.disconnect(rtObj.isNull() ? outGeo : rtOutGeo, next[i]);
    for (unsigned int i = 0; i < next.length(); ++i) wireMod.connect(innerHead, next[i]);
    // the two nodes go together: the plugs between them are cut first (a modifier deleting both with the plugs connected fails)
    if (!rtObj.isNull())
    {
        const struct { const char* name; bool fromProject; } between[] = {{"oProjected", true}, {"oLiftLimit", true}, {"oHitKind", true},
                                                                         {"oDepthMap", false}, {"oTensionMap", false}, {"oOffsetMap", false},
                                                                         {"oRelaxMap", false}};
        {
            // the stack link fp.outputGeometry[0] -> tRetopo.input[0]
            MPlugArray to;
            outGeo.connectedTo(to, false, true);
            for (unsigned int i = 0; i < to.length(); ++i)
                if (to[i].node() == rtObj) wireMod.disconnect(outGeo, to[i]);
        }
        for (const auto& b : between)
        {
            MFnDependencyNode fnRtBake(rtObj);
            const MPlug from = (b.fromProject ? fnFp : fnRtBake).findPlug(b.name, false);
            MPlugArray to;
            from.connectedTo(to, false, true);
            for (unsigned int i = 0; i < to.length(); ++i)
                if (to[i].node() == (b.fromProject ? rtObj : fpObj)) wireMod.disconnect(from, to[i]);
        }
    }
    MStatus s = wireMod.doIt();
    if (s)
    {
        lockFatProject(fatProject, false);
        if (!rtObj.isNull()) deleteMod.deleteNode(rtObj);
        deleteMod.deleteNode(fpObj);
        s = deleteMod.doIt();
        if (!s) { lockFatProject(fatProject, true); wireMod.undoIt(); }
    }
    if (!s)
    {
        MGlobal::displayError(MString("[fem] -fatBake: failed on ") + fatProject + " (" + s.errorString() + ")");
        return s;
    }
    // 3. The inner Orig, now without input, holds the geometry (saved with the scene)
    s = setFatInnerGeometry(innerOrig, meshData);
    MGlobal::displayInfo(MString("[fem] Fat baked: ") + MFnDependencyNode(innerOrig).name() + " keeps its geometry");
    return s;
}

// A target wired to a visible shape that becomes simulated (tissue / cloth chain) moves to its new Orig: the visible
// shape now carries the simulated result (per-frame compute, cycle through the solver)
static void retargetFatProjects(const MString& currentShape, const MString& origShape)
{
    if (currentShape.length() == 0 || origShape.length() == 0 || sameDagNode(currentShape, origShape)) return;
    MStringArray dsts = melStrArr(MString("listConnections -plugs true -type tFatProject -source false -destination true \"")
                                  + currentShape + ".outMesh\"");
    for (unsigned int i = 0; i < dsts.length(); ++i)
    {
        const MString dst = trimResult(dsts[i]);
        melExec(MString("connectAttr -f \"") + origShape + ".outMesh\" \"" + dst + "\";");
        FEM_LOG(std::string("[FemBuilder] fat target ") + dst.asChar() + " moved to the rest shape " + origShape.asChar());
        // an inner model's tFatProject reads an Orig through a rest proxy only (Delete History safe)
        if (fatProjectFeedsModel(nodeOfPlug(dst))) protectFatProjectInputs(nullptr, nodeOfPlug(dst));
    }
}

// Rest shape of a mesh (original shape when it has a deformer stack, else the visible one)
static bool restMeshDagPath(const MString& meshTransform, MDagPath& dp)
{
    MStringArray visibleShapes = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshTransform + "\"");
    MString visShape;
    if (visibleShapes.length() > 0) visShape = trimResult(visibleShapes[0]);
    const MString origShape = origShapeOf(meshTransform);
    const MString candidates[2] = {origShape, visShape};
    for (const MString& c : candidates)
    {
        MSelectionList sl;
        if (c.length() == 0 || sl.add(c) != MS::kSuccess || sl.getDagPath(0, dp) != MS::kSuccess) continue;
        if (MFnMesh(dp).numVertices() > 0) return true;
    }
    return false;
}

// World-space points of the rest shape of a mesh.
static bool restMeshWorldPoints(const MString& meshTransform, MPointArray& pts)
{
    MDagPath dp;
    if (!restMeshDagPath(meshTransform, dp)) return false;
    MFnMesh(dp).getPoints(pts, MSpace::kWorld);
    return pts.length() > 0;
}

// True when the surface of `targetXform` carries the outer itself: at least 20 % of the outer rest vertices lie on it
// (an old fat volume kept as a plain tissue, the outer extracted from it) — projecting onto it gives a null thickness
static bool targetCarriesOuter(const MPointArray& outerPts, const MBoundingBox& outerBox, const MString& targetXform)
{
    MDagPath dp;
    if (!restMeshDagPath(targetXform, dp)) return false;
    const double tol = 5e-4 * (outerBox.max() - outerBox.min()).length();
    const MMatrix toWorld = dp.inclusiveMatrix();
    MBoundingBox targetBox = MFnDagNode(dp).boundingBox();
    targetBox.transformUsing(toWorld);
    MBoundingBox grown = outerBox;
    grown.expand(outerBox.min() - MVector(tol, tol, tol));
    grown.expand(outerBox.max() + MVector(tol, tol, tol));
    if (!grown.intersects(targetBox)) return false;

    // Object-space queries (identity matrix), distances measured back in world space
    MMeshIntersector intersector;
    MObject meshObj = dp.node();
    if (!intersector.create(meshObj, MMatrix::identity)) return false;
    const MMatrix toObject = toWorld.inverse();
    const unsigned int n = outerPts.length();
    const unsigned int stride = std::max(1u, n / 4000u);
    unsigned int tested = 0, on = 0;
    MPointOnMesh hit;
    for (unsigned int i = 0; i < n; i += stride)
    {
        ++tested;
        if (!targetBox.contains(outerPts[i])) continue;
        MPoint query = outerPts[i] * toObject;
        if (intersector.getClosestPoint(query, hit)
            && outerPts[i].distanceTo(MPoint(hit.getPoint()) * toWorld) <= tol)
            ++on;
    }
    return tested > 0 && on * 5 >= tested;
}

// Meshes of every tissue (not a fat) and every bone declared in the scene (femQuery bodies of the whole scene, every
// part of a multi-part tissue): default targets of a projected fat created from its outer alone. Disabled bodies and
// a tissue whose surface carries the outer (old fat volume) are left out.
static MStringArray sceneFatTargets(const MString& outerTransform)
{
    MStringArray out;
    MPointArray outerPts;
    MBoundingBox outerBox;
    if (restMeshWorldPoints(outerTransform, outerPts))
        for (unsigned int i = 0; i < outerPts.length(); ++i) outerBox.expand(outerPts[i]);
    bool sceneHasSolver = false;
    const fem_query::Scope scope = fem_query::resolve(MSelectionList(), sceneHasSolver);
    for (const fem_query::Body& body : scope.bodies)
    {
        const MString type = fem_query::body_type(body);
        if (type != "tTissue" && type != "tBone") continue;
        const MString geo = MFnDependencyNode(body.geo).name();
        if (upstreamPlugOf(geo + ".iFatData").length() > 0) continue;   // a fat
        const MPlug enablePlug = MFnDependencyNode(body.node).findPlug("enable", false);
        if (!enablePlug.isNull() && !enablePlug.asBool()) continue;     // disabled tissue / bone
        const MStringArray meshes = sourceMeshesOfTGeo(geo);
        for (unsigned int m = 0; m < meshes.length(); ++m)
        {
            if (outerPts.length() > 0 && targetCarriesOuter(outerPts, outerBox, meshes[m]))
            {
                MGlobal::displayInfo(MString("[fem] -fatProject: ") + meshes[m] + " carries the outer "
                                     + outerTransform + " on its surface (old fat volume?) — not a target");
                continue;
            }
            out.append(meshes[m]);
        }
    }
    return out;
}

// tFatProject at the head of the inner stack: input[0] <- the outer rest (head of the outer chain, left unchanged),
// outputGeometry[0] -> the first inner deformer (instead of the inner Orig), oMesh -> inner Orig.inMesh (rest geometry).
// undoCmds: the inner head back on its Orig.
static MStatus insertFatProject(MStringArray& undoCmds, const MString& fp, const MString& outerXform,
                                const MString& innerXform, const char* flag)
{
    MPlug oSrc, oDst, iSrc, iDst;
    const MString outerOrig = chainOriginShape(outerXform, &oSrc, &oDst);
    const MString innerOrig = chainOriginShape(innerXform, &iSrc, &iDst);
    if (outerOrig.length() == 0 || oSrc.isNull() || innerOrig.length() == 0 || iSrc.isNull() || iDst.isNull())
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": deformation chains of the fat not found, tFatProject not inserted");
        return MS::kFailure;
    }
    const MString outerHead = oSrc.partialName(true, false, false, false, true, true);
    const MString innerHead = iSrc.partialName(true, false, false, false, true, true);
    const MString innerFirst = iDst.partialName(true, false, false, false, true, true);
    // input[0] and oMesh may be wired already (scene upgrade, modelled inner)
    const MString curIn = upstreamPlugOf(fp + ".input[0].inputGeometry");
    if (curIn.length() == 0 || !sameDagNode(transformOfPlug(curIn), outerXform))
        melExec(MString("connectAttr -f \"") + outerHead + "\" \"" + fp + ".input[0].inputGeometry\";");
    melExec(MString("disconnectAttr \"") + innerHead + "\" \"" + innerFirst + "\";");
    melExec(MString("connectAttr -f \"") + fp + ".outputGeometry[0]\" \"" + innerFirst + "\";");
    if (nodeOfPlug(upstreamPlugOf(innerOrig + ".inMesh")) != fp)
        melExec(MString("connectAttr -f \"") + fp + ".oMesh\" \"" + innerOrig + ".inMesh\";");
    undoCmds.append(MString("connectAttr -f \"") + innerHead + "\" \"" + innerFirst + "\";");
    lockFatProject(fp, true);   // a deleted inner must not take the projection with it (fem -fatInner regenerates it)
    return MS::kSuccess;
}

// A tFatProject reading the outer rest (its Orig when it is deformed already, input[0] left connected) and the targets
// (none = every tissue and bone of the scene the projection reaches), projected once. solverXform "" = no solver
// (Create Inner): the node is never frozen by the simulation. Deleted again on failure. `flag`: messages.
static MStatus createFatProjectNode(const MString& outerShape, const MString& outerTransform,
                                    const MStringArray& givenTargets, const MString& solverXform, const char* flag,
                                    MString& fp, MString& outerRest, MObject& meshData, int& nTargets)
{
    // No target given: every tissue (muscles) and bone declared in the scene
    MStringArray targetTransforms = givenTargets;
    if (targetTransforms.length() == 0)
    {
        targetTransforms = sceneFatTargets(outerTransform);
        if (targetTransforms.length() == 0)
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": no target given and no tissue or bone in the scene: give "
                                  "the outer then the target meshes (muscles, bones)");
            return MS::kInvalidParameter;
        }
        MGlobal::displayInfo(MString("[fem] ") + flag + ": no target given, " + (int)targetTransforms.length()
                             + " tissue / bone meshes of the scene used as targets");
    }
    if (!oz_geom_loader::fat_project())
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": OzFatProject.dll missing");
        return MS::kFailure;
    }
    if (solverXform.length() > 0) warnIfNotStartFrame(solverXform, flag);

    fp = trimResult(melStr(MString("createNode -skipSelect tFatProject -name \"") + safeName(outerTransform)
                           + "_tFatProject\";"));
    if (fp.length() == 0) { MGlobal::displayError("[fem] Failed to create tFatProject"); return MS::kFailure; }
    melExec(MString("setAttr \"") + fp + ".outerRestMatrix\" -type \"matrix\"" + worldMatrixValues(outerTransform) + ";");
    // frozen while the simulation runs (time != start frame)
    if (solverXform.length() > 0)
        melExec(MString("connectAttr -f \"") + solverXform + ".startFrame\" \"" + fp + ".startFrame\";");
    outerRest = restMeshPlugOf(outerTransform, outerShape);
    melExec(MString("connectAttr -f \"") + outerRest + "\" \"" + fp + ".input[0].inputGeometry\";");
    {
        MIntArray count;
        MGlobal::executeCommand(MString("polyEvaluate -vertex \"") + outerTransform + "\"", count);
        fillProjectMaps(fp, count.length() > 0 ? count[0] : 0);
    }
    MStringArray targetUndo;
    MIntArray targetIds;
    if (addFatTargets(targetUndo, fp, targetTransforms) == MS::kSuccess)
        MGlobal::executeCommand(MString("getAttr -multiIndices \"") + fp + ".iTarget\"", targetIds);
    if (targetIds.length() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": no valid target mesh");
        melExec(MString("delete \"") + fp + "\";");
        return MS::kInvalidParameter;
    }
    // Targets taken from the scene: only the ones the projection reaches are kept (fem -fatTarget adds one back)
    nTargets = (int)targetIds.length();
    if (givenTargets.length() == 0)
    {
        int removed = 0, kept = 0;
        MStringArray pruneUndo;   // the whole node goes on undo
        pruneFatTargets(pruneUndo, fp, 1, removed, kept);
        if (kept == 0)
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": no tissue or bone of the scene is reached by the "
                                  "projection of " + outerTransform + ": give the targets");
            melExec(MString("delete \"") + fp + "\";");
            return MS::kInvalidParameter;
        }
        nTargets = kept;
    }
    MSelectionList sel;
    MObject fpObj;
    sel.add(fp);
    sel.getDependNode(0, fpObj);
    meshData = MFnDependencyNode(fpObj).findPlug("oMesh", false).asMObject();
    if (meshData.isNull() || MFnMesh(meshData).numVertices() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": the projection failed (see the tFatProject warning)");
        melExec(MString("delete \"") + fp + "\";");
        return MS::kFailure;
    }
    return MS::kSuccess;
}

// A plain mesh <name> (shape <name>Shape, initialShadingGroup) at the root holding a copy of meshData, "" on failure.
// xformOut / shapeOut: full paths.
static MStatus createMeshCopy(const MString& name, const MObject& meshData, MString& xformOut, MString& shapeOut)
{
    const MString xName = trimResult(melStr(MString("createNode -skipSelect transform -name \"") + name + "\";"));
    MSelectionList xs;
    MObject xObj;
    if (xName.length() == 0 || xs.add(xName) != MS::kSuccess || xs.getDependNode(0, xObj) != MS::kSuccess)
        return MS::kFailure;
    MStatus cs;
    MObject shapeObj = MFnMesh().copy(meshData, xObj, &cs);
    if (!cs)
    {
        melExec(MString("delete \"") + xName + "\";");
        return MS::kFailure;
    }
    MDagPath shapePath;
    MDagPath::getAPathTo(shapeObj, shapePath);
    melExec(MString("rename \"") + shapePath.fullPathName() + "\" \"" + safeName(xName) + "Shape\";");
    MDagPath::getAPathTo(shapeObj, shapePath);
    shapeOut = shapePath.fullPathName();
    shapePath.pop();
    xformOut = shapePath.fullPathName();
    melExec(MString("sets -edit -forceElement initialShadingGroup \"") + shapeOut + "\";");
    return MS::kSuccess;
}

MStatus buildProjectedFatChain(MDGModifier& mod, MStringArray& undoCmds,
                               const MString& outerShape, const MString& outerTransform,
                               const MStringArray& givenTargets,
                               const MString& solverXform, const MString& solverShape,
                               MStringArray& createdNodes)
{
    if (findTGeoOf(outerTransform).length() > 0)
    {
        MGlobal::displayWarning(MString("[fem] -fatProject: ") + outerTransform + " is already simulated — skipping");
        return MS::kSuccess;
    }
    const MString safe = safeName(outerTransform);

    // 1. tFatProject reading the outer rest (its Orig when it is deformed already) and the targets
    MString fp, outerRest;
    MObject meshData;
    int nTargets = 0;
    MStatus s = createFatProjectNode(outerShape, outerTransform, givenTargets, solverXform, "-fatProject", fp, outerRest,
                                     meshData, nTargets);
    if (s != MS::kSuccess) return s;

    // 2. Initial projection: the inner <outer>_fatInner without history (a mesh holding the oMesh result), at the
    //    root with an identity transform (oMesh is in world cm)
    MString innerXform, innerShape;
    if (createMeshCopy(safe + "_fatInner", meshData, innerXform, innerShape) != MS::kSuccess)
    {
        MGlobal::displayError("[fem] -fatProject: failed to create the inner mesh");
        melExec(MString("delete \"") + fp + "\";");
        return MS::kFailure;
    }
    melExec(MString("disconnectAttr \"") + outerRest + "\" \"" + fp + ".input[0].inputGeometry\";");
    undoCmds.append(deleteIfExists(innerXform));

    // 3. The fat chain, unchanged (tet size from the projected thickness)
    // (on failure the tFatProject goes here, the inner and the chain with the undo of the command)
    s = buildFatChain(mod, undoCmds, innerShape, innerXform, outerShape, outerTransform,
                      solverXform, solverShape, createdNodes);
    if (s != MS::kSuccess) { melExec(deleteIfExists(fp)); return s; }

    // 4. tFatProject at the head of the INNER stack (inserted by hand, never deformer -after): input[0] <- the outer
    //    rest, outputGeometry[0] -> the first inner deformer, oMesh -> inner Orig (rest geometry). In the inner stack,
    //    its maps show in Maya's Paint menu of the inner (docs/theory/fat.rst)
    s = insertFatProject(undoCmds, fp, outerTransform, innerXform, "-fatProject");
    undoCmds.append(deleteIfExists(fp));
    if (s != MS::kSuccess) return s;

    createdNodes.append(innerXform);
    createdNodes.append(fp);
    MGlobal::displayInfo(MString("[fem] Fat projected: ") + fp + " (outer " + outerTransform + ", inner " + innerXform
                         + ", " + nTargets + " target(s))");
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Inner model (docs/theory/fat.rst): the inner of a fat is a modelling step, out of the simulation
// asset. A model mesh (no FEM node; optionally a tFatProject as history, oMesh -> its inMesh) feeds the inner Orig
// (outMesh -> Orig.inMesh, the head of the FEM chain). Delete History on the model deletes the tFatProject and freezes
// the mesh; Maya keeps the downstream link to the Orig. Never Delete History on the FEM inner (its deformers go).
// -----------------------------------------------------------------------

static MString visibleMeshShape(const MString& xform)
{
    MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath -type mesh \"") + xform + "\"");
    return vis.length() > 0 ? trimResult(vis[0]) : MString();
}

// tFatProject feeding the visible shape of a mesh directly (oMesh -> inMesh: a model with its history), "" when none
static MString modelFatProject(const MString& xform)
{
    const MString shape = visibleMeshShape(xform);
    const MString src = shape.length() > 0 ? upstreamPlugOf(shape + ".inMesh") : MString();
    if (src.length() == 0) return MString();
    const MString type = nodeTypeOf(nodeOfPlug(src));
    // a model fed by the light mesh of a tRetopo: the tFatProject upstream is its history too
    return type == "tFatProject" ? nodeOfPlug(src) : type == "tRetopo" ? fatProjectOfRetopo(nodeOfPlug(src)) : MString();
}

// FEM inner Orig fed by a model mesh (an intermediate shape of a simulated mesh), "" when none
static MString femOrigFedByModel(const MString& modelXform)
{
    const MString shape = visibleMeshShape(modelXform);
    if (shape.length() == 0) return MString();
    MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true -type mesh \"")
                                  + shape + ".outMesh\"");
    for (unsigned int i = 0; i < dsts.length(); ++i)
    {
        const MString d = trimResult(dsts[i]);
        const std::string ds = d.asChar();
        if (ds.size() < 7 || ds.compare(ds.size() - 7, 7, ".inMesh") != 0) continue;
        const MString node = nodeOfPlug(d);
        int intermediate = 0;
        MGlobal::executeCommand(MString("getAttr \"") + node + ".intermediateObject\"", intermediate);
        if (intermediate) return node;
    }
    return MString();
}

bool isFatInnerModel(const MString& meshTransform)
{
    if (findTGeoOf(meshTransform).length() > 0) return false;
    if (modelFatProject(meshTransform).length() > 0) return true;
    const std::string name = safeName(meshTransform).asChar();
    return name.size() > 6 && name.compare(name.size() - 6, 6, "_model") == 0;
}

MString fatProjectFemInner(const MString& fatProject)
{
    MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true -type mesh \"")
                                  + fatInnerPlug(fatProject) + "\"");
    for (unsigned int i = 0; i < dsts.length(); ++i)
    {
        const MString node = nodeOfPlug(trimResult(dsts[i]));
        int intermediate = 0;
        MGlobal::executeCommand(MString("getAttr \"") + node + ".intermediateObject\"", intermediate);
        if (intermediate) continue;   // the inner Orig of a projected fat
        const MString orig = femOrigFedByModel(transformOfPlug(trimResult(dsts[i])));
        if (orig.length() > 0) return orig;
    }
    return MString();
}

MStatus extractFatInnerModel(MStringArray& undoCmds, const MString& fatProject, MString& modelOut)
{
    // 1. The inner Orig fed by oMesh (intermediate shape at the head of the FEM inner chain)
    MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true -type mesh \"")
                                  + fatInnerPlug(fatProject) + "\"");
    MString origPlug;
    for (unsigned int i = 0; i < dsts.length() && origPlug.length() == 0; ++i)
    {
        const MString d = trimResult(dsts[i]);
        int intermediate = 0;
        MGlobal::executeCommand(MString("getAttr \"") + nodeOfPlug(d) + ".intermediateObject\"", intermediate);
        if (intermediate) origPlug = d;
    }
    if (origPlug.length() == 0)
    {
        MGlobal::displayError(MString("[fem] -fatInnerModel: ") + fatProject + (dsts.length() > 0
            ? " feeds a model mesh already (its inner is out of the simulation asset)"
            : " does not drive a fat inner"));
        return MS::kInvalidParameter;
    }
    const MString innerOrig = nodeOfPlug(origPlug);
    const MString innerXform = transformOfPlug(origPlug);

    // 2. <inner>_model at the inner's world placement (oMesh is in the inner object space: world cm for a generated
    //    inner, the modelled inner's space in source mode), its shape fed by oMesh: the tFatProject is its history
    const MString xName = trimResult(melStr(MString("createNode -skipSelect transform -name \"") + safeName(innerXform)
                                            + "_model\";"));
    if (xName.length() == 0)
    {
        MGlobal::displayError("[fem] -fatInnerModel: failed to create the model mesh");
        return MS::kFailure;
    }
    melExec(MString("xform -worldSpace -matrix") + worldMatrixValues(innerXform) + " \"" + xName + "\";");
    const MString shape = trimResult(melStr(MString("createNode -skipSelect mesh -parent \"") + xName + "\" -name \""
                                            + safeName(xName) + "Shape\";"));
    if (shape.length() == 0)
    {
        melExec(MString("delete \"") + xName + "\";");
        MGlobal::displayError("[fem] -fatInnerModel: failed to create the model mesh");
        return MS::kFailure;
    }
    undoCmds.append(deleteIfExists(xName));
    melExec(MString("sets -edit -forceElement initialShadingGroup \"") + xName + "|" + shape + "\";");
    melExec(MString("connectAttr -f \"") + fatInnerPlug(fatProject) + "\" \"" + xName + "|" + shape + ".inMesh\";");

    // 3. The tFatProject leaves the inner stack: the inner Orig heads it again (input[0] stays: the outer rest). It is the
    //    history of the model now (Delete History on the model deletes it): no more lock
    lockFatProject(fatProject, false);
    undoCmds.append(MString("fem -fatLock \"") + fatProject + "\";");
    const MString outGeo = fatStackPlug(fatProject);
    const bool viaRetopo = outGeo != fatProject + ".outputGeometry[0]";
    MStringArray next = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + outGeo + "\"");
    for (unsigned int i = 0; i < next.length(); ++i)
    {
        const MString d = trimResult(next[i]);
        // the light mesh also feeds the model and the Orig: only the first deformer of the inner stack leaves it
        if (viaRetopo && (d.length() < 14 || std::string(d.asChar()).compare(d.length() - 14, 14, ".inputGeometry") != 0)) continue;
        melExec(MString("disconnectAttr \"") + outGeo + "\" \"" + d + "\";");
        melExec(MString("connectAttr -f \"") + innerOrig + ".worldMesh[0]\" \"" + d + "\";");
        undoCmds.append(MString("connectAttr -f \"") + outGeo + "\" \"" + d + "\";");
    }

    // 4. The model feeds the inner rest (replaces oMesh -> Orig.inMesh)
    melExec(MString("connectAttr -f \"") + xName + "|" + shape + ".outMesh\" \"" + origPlug + "\";");
    undoCmds.append(MString("connectAttr -f \"") + fatInnerPlug(fatProject) + "\" \"" + origPlug + "\";");

    // 5. Delete History on the model must stop before the Origs the tFatProject reads (outer, simulated targets)
    protectFatProjectInputs(&undoCmds, fatProject);

    modelOut = xName;
    MGlobal::displayInfo(MString("[fem] ") + innerXform + ": inner extracted to " + xName + " (history: " + fatProject
                         + "). Model it, mirror it or Delete History on it; never Delete History on " + innerXform
                         + " (its FEM deformers)");
    return MS::kSuccess;
}

MStatus createFatInnerFromModel(MStringArray& undoCmds, const MString& modelXform, MString& innerShape,
                                MString& innerXform)
{
    const MString shape = visibleMeshShape(modelXform);
    MSelectionList sel;
    MObject shapeObj;
    if (shape.length() == 0 || sel.add(shape) != MS::kSuccess || sel.getDependNode(0, shapeObj) != MS::kSuccess)
        return MS::kInvalidParameter;
    MObject data = MFnDependencyNode(shapeObj).findPlug("outMesh", false).asMObject();
    if (data.isNull() || MFnMesh(data).numVertices() == 0)
    {
        MGlobal::displayError(MString("[fem] -fat: the model ") + modelXform + " is empty");
        return MS::kFailure;
    }
    std::string name = safeName(modelXform).asChar();
    if (name.size() > 6 && name.compare(name.size() - 6, 6, "_model") == 0) name.resize(name.size() - 6);
    else name += "_fem";
    if (createMeshCopy(MString(name.c_str()), data, innerXform, innerShape) != MS::kSuccess)
    {
        MGlobal::displayError("[fem] -fat: failed to create the inner mesh");
        return MS::kFailure;
    }
    // the model's placement (its points are in its object space)
    melExec(MString("xform -worldSpace -matrix") + worldMatrixValues(modelXform) + " \"" + innerXform + "\";");
    undoCmds.append(deleteIfExists(innerXform));
    return MS::kSuccess;
}

MStatus linkFatInnerModel(const MString& modelXform, const MString& innerXform)
{
    const MString shape = visibleMeshShape(modelXform);
    const MString orig = origShapeOf(innerXform);
    if (shape.length() == 0 || orig.length() == 0) return MS::kFailure;
    // undo: the inner (and its Orig) are deleted by the command undo
    return melExec(MString("connectAttr -f \"") + shape + ".outMesh\" \"" + orig + ".inMesh\";");
}

MStatus createFatInner(MStringArray& undoCmds, const MString& outerShape, const MString& outerTransform,
                       const MStringArray& targetTransforms, bool history, int backend, MString& meshOut,
                       MString& fatProjectOut)
{
    MString fp, outerRest;
    MObject meshData;
    int nTargets = 0;
    // no solver: a modelling node, never frozen by a simulation
    MStatus s = createFatProjectNode(outerShape, outerTransform, targetTransforms, MString(), "-fatCreateInner", fp,
                                     outerRest, meshData, nTargets);
    if (s != MS::kSuccess) return s;
    if (backend != OZ_BACKEND_CPU)
    {
        melExec(MString("setAttr \"") + fp + ".computeBackend\" " + backend + ";");
        MSelectionList sel;
        MObject fpObj;
        sel.add(fp);
        sel.getDependNode(0, fpObj);
        meshData = MFnDependencyNode(fpObj).findPlug("oMesh", false).asMObject();
    }
    const MString safe = safeName(outerTransform);
    MString xform, shape;
    if (history)
    {
        // <outer>_fatInner_model fed live by the tFatProject (oMesh is in world cm: identity transform)
        xform = trimResult(melStr(MString("createNode -skipSelect transform -name \"") + safe + "_fatInner_model\";"));
        shape = xform.length() > 0
            ? trimResult(melStr(MString("createNode -skipSelect mesh -parent \"") + xform + "\" -name \""
                                + safeName(xform) + "Shape\";"))
            : MString();
        if (shape.length() == 0)
        {
            MGlobal::displayError("[fem] -fatCreateInner: failed to create the inner mesh");
            melExec(MString("delete \"") + fp + "\";");
            if (xform.length() > 0) melExec(MString("delete \"") + xform + "\";");
            return MS::kFailure;
        }
        melExec(MString("sets -edit -forceElement initialShadingGroup \"") + xform + "|" + shape + "\";");
        melExec(MString("connectAttr -f \"") + fp + ".oMesh\" \"" + xform + "|" + shape + ".inMesh\";");
        undoCmds.append(deleteIfExists(xform));
        undoCmds.append(deleteIfExists(fp));
        // Delete History on the model must stop before the Origs the tFatProject reads (outer, simulated targets)
        protectFatProjectInputs(&undoCmds, fp);
        fatProjectOut = fp;
    }
    else
    {
        // a plain mesh: the projection copied, the tFatProject deleted
        s = createMeshCopy(safe + "_fatInner", meshData, xform, shape);
        melExec(MString("delete \"") + fp + "\";");
        if (s != MS::kSuccess)
        {
            MGlobal::displayError("[fem] -fatCreateInner: failed to create the inner mesh");
            return MS::kFailure;
        }
        undoCmds.append(deleteIfExists(xform));
        fatProjectOut = MString();
    }
    meshOut = xform;
    MGlobal::displayInfo(MString("[fem] Inner created: ") + xform + " (" + nTargets + " target(s)"
                         + (history ? MString(", history ") + fp + ": settings, Retopo Inner, paint maps on it"
                                    : MString(", no history")) + "). Then Create Fat: " + xform + " + "
                         + outerTransform);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// projectModelledFatInner (fem -fatProjectInner): a fat with a modelled inner gets a tFatProject whose source
// is a hidden copy of the inner (object space): the inner Orig is fed by the projection of its own geometry, so its
// topology, UVs and paints stay. The tFatProject sits at the head of the outer stack like a projected fat.
// -----------------------------------------------------------------------

MStatus projectModelledFatInner(MStringArray& undoCmds, const MString& fatOrMesh, const MStringArray& targetTransforms,
                                const MString& solverXform, MStringArray& createdNodes)
{
    // the tFat: given, or the one whose inner / outer is this mesh
    MString fat = nodeTypeOf(fatOrMesh) == "tFat" ? fatOrMesh : MString();
    if (fat.length() == 0)
    {
        MSelectionList sel;
        MDagPath path;
        if (sel.add(fatOrMesh) == MS::kSuccess && sel.getDagPath(0, path) == MS::kSuccess)
        {
            if (path.node().hasFn(MFn::kMesh)) path.pop();
            for (MItDependencyNodes it; !it.isDone() && fat.length() == 0; it.next())
            {
                MFnDependencyNode fn(it.thisNode());
                if (fn.typeName() != "tFat") continue;
                for (const char* side : {"iInner", "iOuter"})
                {
                    const MString src = upstreamPlugOf(fn.name() + "." + side);
                    if (src.length() > 0 && sameDagNode(transformOfPlug(src), path.fullPathName())) fat = fn.name();
                }
            }
        }
    }
    if (fat.length() == 0)
    {
        MGlobal::displayError(MString("[fem] -fatProjectInner: ") + fatOrMesh + " is not a fat (fem -fat inner outer first)");
        return MS::kInvalidParameter;
    }
    const MString innerSrc = upstreamPlugOf(fat + ".iInner"), outerSrc = upstreamPlugOf(fat + ".iOuter");
    const MString innerXform = innerSrc.length() > 0 ? transformOfPlug(innerSrc) : MString();
    const MString outerXform = outerSrc.length() > 0 ? transformOfPlug(outerSrc) : MString();
    if (innerXform.length() == 0 || outerXform.length() == 0)
    {
        MGlobal::displayError(MString("[fem] -fatProjectInner: ") + fat + " has no inner or outer mesh");
        return MS::kInvalidParameter;
    }
    if (findFatProject(innerXform).length() > 0 || findFatProject(outerXform).length() > 0)
    {
        MGlobal::displayError(MString("[fem] -fatProjectInner: ") + fat + " is projected already");
        return MS::kInvalidParameter;
    }
    if (targetTransforms.length() == 0)
    {
        MGlobal::displayError("[fem] -fatProjectInner: give the target meshes (muscles, bones)");
        return MS::kInvalidParameter;
    }
    const MString innerOrig = origShapeOf(innerXform);
    MPlug headSrc, headDst;
    const MString outerOrig = chainOriginShape(outerXform, &headSrc, &headDst);
    if (innerOrig.length() == 0 || outerOrig.length() == 0 || headSrc.isNull() || headDst.isNull())
    {
        MGlobal::displayError(MString("[fem] -fatProjectInner: deformation chains of ") + fat + " not found");
        return MS::kFailure;
    }
    warnIfNotStartFrame(solverXform, "-fatProjectInner");
    const MString safe = safeName(innerXform);

    // 1. Hidden source: a copy of the modelled inner rest geometry (object space)
    MString sourceXform, sourceShape;
    {
        MSelectionList os;
        MObject origObj;
        os.add(innerOrig);
        os.getDependNode(0, origObj);
        MObject data = MFnDependencyNode(origObj).findPlug("outMesh", false).asMObject();
        const MString xName = trimResult(melStr(MString("createNode -skipSelect transform -name \"") + safe + "_fatSource\";"));
        MSelectionList xs;
        MObject xObj;
        xs.add(xName);
        xs.getDependNode(0, xObj);
        MStatus cs;
        MObject shapeObj = MFnMesh().copy(data, xObj, &cs);
        if (!cs)
        {
            MGlobal::displayError("[fem] -fatProjectInner: failed to copy the inner");
            melExec(MString("delete \"") + xName + "\";");
            return MS::kFailure;
        }
        MDagPath sp;
        MDagPath::getAPathTo(shapeObj, sp);
        sourceShape = sp.fullPathName();
        sp.pop();
        sourceXform = sp.fullPathName();
        melExec(MString("setAttr \"") + sourceXform + ".visibility\" 0;");
    }

    // 2. tFatProject on the source, targets, matrices
    const MString fp = trimResult(melStr(MString("createNode -skipSelect tFatProject -name \"") + safe + "_tFatProject\";"));
    if (fp.length() == 0) { MGlobal::displayError("[fem] Failed to create tFatProject"); return MS::kFailure; }
    melExec(MString("setAttr \"") + fp + ".outerRestMatrix\" -type \"matrix\"" + worldMatrixValues(outerXform) + ";");
    melExec(MString("setAttr \"") + fp + ".sourceMatrix\" -type \"matrix\"" + worldMatrixValues(innerXform) + ";");
    if (solverXform.length() > 0)
        melExec(MString("connectAttr -f \"") + solverXform + ".startFrame\" \"" + fp + ".startFrame\";");
    melExec(MString("connectAttr -f \"") + sourceShape + ".outMesh\" \"" + fp + ".iSource\";");
    {
        MIntArray count;
        MGlobal::executeCommand(MString("polyEvaluate -vertex \"") + sourceXform + "\"", count);
        fillProjectMaps(fp, count.length() > 0 ? count[0] : 0);
    }
    MStringArray targetUndo;
    MIntArray targetIds;
    if (addFatTargets(targetUndo, fp, targetTransforms) == MS::kSuccess)
        MGlobal::executeCommand(MString("getAttr -multiIndices \"") + fp + ".iTarget\"", targetIds);
    if (targetIds.length() == 0)
    {
        MGlobal::displayError("[fem] -fatProjectInner: no valid target mesh");
        melExec(MString("delete \"") + fp + "\" \"" + sourceXform + "\";");
        return MS::kInvalidParameter;
    }

    // 3. At the head of the inner stack, oMesh -> inner Orig (same topology: the paints stay)
    const MString src = headSrc.partialName(true, false, false, false, true, true);
    melExec(MString("connectAttr -f \"") + src + "\" \"" + fp + ".input[0].inputGeometry\";");
    {
        MSelectionList fs;
        MObject fpObj;
        fs.add(fp);
        fs.getDependNode(0, fpObj);
        MObject meshData = MFnDependencyNode(fpObj).findPlug("oMesh", false).asMObject();
        if (meshData.isNull() || MFnMesh(meshData).numVertices() == 0)
        {
            MGlobal::displayError("[fem] -fatProjectInner: the projection failed (see the tFatProject warning)");
            melExec(MString("delete \"") + fp + "\" \"" + sourceXform + "\";");
            return MS::kFailure;
        }
    }
    MStringArray insertUndo;   // undo / redo: by the caller (fem -fatProjectInnerRemove / the same command)
    if (insertFatProject(insertUndo, fp, outerXform, innerXform, "-fatProjectInner") != MS::kSuccess)
    {
        melExec(MString("delete \"") + fp + "\" \"" + sourceXform + "\";");
        return MS::kFailure;
    }
    // undo / redo: by the caller (fem -fatProjectInnerRemove / the same command)
    (void)undoCmds;
    createdNodes.append(fp);
    createdNodes.append(sourceXform);
    MGlobal::displayInfo(MString("[fem] Modelled inner projected: ") + fp + " (inner " + innerXform + ", source "
                         + sourceXform + ", " + (int)targetIds.length() + " target(s))");
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// buildClothChain
// Graph (like buildTissueChain without tTets):
//   mesh -> tGeo -> tCloth -> tMaterial (deformer on the mesh) -> solverShape.iGeo[i]
//   tMaterial.outputGeometry -> tEmbedder.input[i] (identity mode) -> mesh shape
// -----------------------------------------------------------------------

MStatus buildClothChain(MDGModifier& /*mod*/, MStringArray& undoCmds,
                         const MString& /*meshShape*/, const MString& meshTransform,
                         const MString& solverXform, const MString& solverShape,
                         MStringArray& createdNodes)
{
    if (refuseBoneAsBody(meshTransform, solverShape, "a cloth") != MS::kSuccess) return MS::kFailure;
    if (findTGeoOf(meshTransform).length() > 0)
    {
        MGlobal::displayWarning(MString("[fem] tGeo already exists for ") + meshTransform + " — skipping");
        return MS::kSuccess;
    }

    // Undo restores the mesh as it was: the Orig created by the tMaterial deformer is removed and the history reconnected
    const unsigned int undoStart = undoCmds.length();
    MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshTransform + "\"");
    const MString upBefore = vis.length() > 0 ? upstreamPlugOf(trimResult(vis[0]) + ".inMesh") : MString();
    const MString origBefore = origShapeOf(meshTransform);

    MString safe      = safeName(meshTransform);
    MString geoName   = safe + "_tGeo";
    MString clothName = safe + "_tCloth";
    MString matName   = safe + "_tMaterial";

    // Failure half way: the nodes created so far go and the mesh gets its geometry (or history) back
    MString cloth, mat, currentShape;
    auto fail = [&](const char* what) {
        MGlobal::displayError(MString("[fem] Failed to create ") + what + " on " + meshTransform);
        const MString orig = origShapeOf(meshTransform);
        if (origBefore.length() == 0 && orig.length() > 0 && currentShape.length() > 0)
            melExec(origRestoreCmd(currentShape, orig, upBefore));
        const MString nodes[2] = {mat, cloth};
        for (const MString& n : nodes)
            if (n.length() > 0) melExec(deleteIfExists(n));
        return MStatus(MS::kFailure);
    };

    // 1. tCloth (DG only)
    cloth = trimResult(melStr(MString("createNode tCloth -name \"") + clothName + "\";"));
    if (cloth.length() == 0) return fail("tCloth");

    // 2. Base tMaterial as a real deformer on the mesh: it creates the original shape tGeo reads
    //    (no tTets here to do it) and sits in the deformation stack. The embedder is added after it.
    MStringArray matArr = melStrArr(MString("deformer -type tMaterial -name \"") + matName + "\" \"" + meshTransform + "\"");
    if (matArr.length() == 0) return fail("tMaterial");
    mat = trimResult(matArr[0]);
    // Base material rule (as the reference solver locks the base material weights): weights and envelope always 1, locked; layers via fem -material
    melExec(MString("setAttr -lock true \"") + mat + ".weightList\";");
    melExec(MString("setAttr -lock true \"") + mat + ".envelope\";");

    // 3. Original shape (created by the deformer) and visible shape
    MString origShape;
    {
        MStringArray visibleShapes = melStrArr(MString("listRelatives -shapes -noIntermediate \"") + meshTransform + "\"");
        if (visibleShapes.length() > 0) currentShape = trimResult(visibleShapes[0]);
        origShape = origShapeOf(meshTransform);
    }
    retargetFatProjects(currentShape, origShape);
    MString geoInMesh = (origShape.length() > 0) ? origShape : currentShape;

    // 4. tGeo on the original shape (avoids a cycle with the simulated output)
    MString geo = trimResult(melStr(MString("createNode tGeo -name \"") + geoName + "\";"));
    if (geo.length() == 0) return fail("tGeo");
    melExec(MString("connectAttr -f \"") + meshTransform + ".worldMatrix[0]\" \"" + geo + ".iNeutralMesh\";");
    melExec(MString("connectAttr -f \"") + geoInMesh + ".outMesh\" \"" + geo + ".iInMesh\";");

    // 5. Payload chain: tGeo -> tCloth -> tMaterial
    melExec(MString("connectAttr -f \"") + geo   + ".oGeo\" \"" + cloth + ".iGeo\";");
    melExec(MString("connectAttr -f \"") + cloth + ".oGeo\" \"" + mat   + ".iGeo\";");

    // 6. tMaterial -> solver
    connectNextFree(mat, "oGeo", solverShape, "iGeo");

    // 7. Embedder (identity mode: the solver emits the simulated vertices, written back as they are)
    MString emb = wireEmbedder(undoCmds, createdNodes, meshTransform, currentShape, solverShape);
    refreshEmbedderTissueIndices(solverShape);

    // 8. The body joins the master set of the solver
    addBodyToMaster(undoCmds, solverShape, cloth);

    undoCmds.append(deleteIfExists(mat));
    undoCmds.append(deleteIfExists(cloth));
    undoCmds.append(deleteIfExists(geo));
    // Run last: the Orig created by the tMaterial goes, the mesh gets its geometry (or its construction history) back
    if (origBefore.length() == 0 && origShape.length() > 0 && currentShape.length() > 0)
        undoCmds.insert(origRestoreCmd(currentShape, origShape, upBefore), undoStart);

    createdNodes.append(geo);
    createdNodes.append(cloth);
    createdNodes.append(mat);

    FEM_LOG(std::string("[FemBuilder] cloth chain built for ") + meshTransform.asChar()
            + " embedder=" + emb.asChar());
    MGlobal::displayInfo(MString("[fem] Cloth chain: ") + geo + " " + cloth + " " + mat
                         + (emb.length() ? MString(" emb=") + emb : MString("")));
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// buildBone
// -----------------------------------------------------------------------

MStatus buildBone(MDGModifier& /*mod*/, MStringArray& undoCmds,
                   const MString& meshShape, const MString& meshTransform,
                   const MString& solverXform, const MString& solverShape,
                   MStringArray& createdNodes)
{
    // A mesh can be a bone of several solvers (ground, set, shared bones), once per solver; a simulated body of any solver
    // cannot be a bone
    {
        MStringArray sim, bones;
        solversOfBody(meshTransform, sim, bones);
        if (sim.length() > 0)
        {
            MGlobal::displayError(crossSolverMessage(meshTransform, "a bone", sim[0], "a simulated body (tissue, cloth or fat)"));
            return MS::kFailure;
        }
        const MString xf = solverXform.length() > 0 ? fullDagPath(solverXform) : MString();
        for (unsigned int i = 0; i < bones.length(); ++i)
            if (bones[i] == xf)
            {
                MGlobal::displayWarning(MString("[fem] tBone already exists for ") + meshTransform + " in " + solverXform + " — skipping");
                return MS::kSuccess;
            }
    }

    MString safe    = safeName(meshTransform);
    MString geoName  = safe + "_tGeo";
    MString boneName = safe + "_tBone";

    MString geo = trimResult(melStr(MString("createNode tGeo -name \"") + geoName + "\";"));
    if (geo.length() == 0) { MGlobal::displayError("[fem] Failed to create tGeo for bone"); return MS::kFailure; }
    melExec(MString("connectAttr -f \"") + meshTransform + ".worldMatrix[0]\" \"" + geo + ".iNeutralMesh\";");
    melExec(MString("connectAttr -f \"") + meshShape + ".outMesh\" \"" + geo + ".iInMesh\";");

    MString bone = trimResult(melStr(MString("createNode tBone -name \"") + boneName + "\";"));
    if (bone.length() == 0) { MGlobal::displayError("[fem] Failed to create tBone"); return MS::kFailure; }
    melExec(MString("connectAttr -f \"") + geo + ".oGeo\" \"" + bone + ".iGeo\";");
    melExec(MString("connectAttr -f \"") + meshShape + ".worldMesh[0]\" \"" + bone + ".animatedMesh\";");
    connectNextFree(bone, "oGeo", solverShape, "iGeo");

    // The body joins the master set of the solver
    addBodyToMaster(undoCmds, solverShape, bone);

    undoCmds.append(deleteIfExists(bone));
    undoCmds.append(deleteIfExists(geo));

    createdNodes.append(geo);
    createdNodes.append(bone);

    FEM_LOG(std::string("[FemBuilder] bone built for ") + meshTransform.asChar());
    MGlobal::displayInfo(MString("[fem] Bone chain: ") + geo + " " + bone);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// addMaterial
// Inserts after the last tMaterial.
// To reorder manually: use the Node Editor or reorderDeformers.
// -----------------------------------------------------------------------

MStatus addMaterial(MDGModifier& /*mod*/, MStringArray& undoCmds,
                     const MString& /*meshShape*/, const MString& meshTransformIn,
                     const MString& solverShape,
                     MStringArray& createdNodes)
{
    // A source mesh of a multi-mesh body (fat inner / outer, -parts) stands for its sim mesh: the maps are painted there
    const MString meshTransform = simMeshOf(meshTransformIn);
    MString lastMat = getLastMaterial(meshTransform, solverShape);
    if (lastMat.length() == 0)
    {
        MGlobal::displayError(MString("[fem] No existing tMaterial found for ") + meshTransform
                              + " — run 'fem -tissue' or 'fem -cloth' first");
        return MS::kInvalidParameter;
    }

    MString safe    = safeName(meshTransform);
    MString matName = safe + "_tMaterial";

    // Downstream de lastMat.oGeo
    MStringArray downArr = melStrArr(MString("listConnections -plugs true -source false \"") + lastMat + ".oGeo\"");
    MString downstreamPlug = (downArr.length() > 0) ? trimResult(downArr[0]) : MString();

    // createNode + manual insertion right after lastMat in the geometry chain (like the base material
    // and tAttachment). `deformer -after` does not see the hand-wired base material as part of the
    // history: Maya then created a new visible "<shape>Deformed" fed by the old shape, which left the
    // layer after the embedder and stopped `fem -remove` at that shape. Painting only needs
    // input[0].inputGeometry to be connected (weightList), not a deformer set.
    MString mat = trimResult(melStr(MString("createNode tMaterial -name \"") + matName + "\";"));
    if (mat.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create tMaterial");
        return MS::kFailure;
    }
    // Every geometry of lastMat (one per mesh of a multi-part body, index k kept)
    std::vector<int> geoms = existingIndices(lastMat, "outputGeometry");
    if (geoms.empty()) geoms.push_back(0);
    for (int k : geoms)
    {
        const MString lastOut = lastMat + ".outputGeometry[" + k + "]";
        const MString matIn   = mat + ".input[" + k + "].inputGeometry";
        MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + lastOut + "\"");
        melExec(MString("connectAttr -f \"") + lastOut + "\" \"" + matIn + "\";");
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            const MString dst = trimResult(dsts[i]);
            if (dst == matIn) continue;
            melExec(MString("connectAttr -f \"") + mat + ".outputGeometry[" + k + "]\" \"" + dst + "\";");
        }
    }

    // Connecter payload
    melExec(MString("connectAttr -f \"") + lastMat + ".oGeo\" \"" + mat + ".iGeo\";");

    if (downstreamPlug.length() > 0)
    {
        melExec(MString("disconnectAttr \"") + lastMat + ".oGeo\" \"" + downstreamPlug + "\";");
        melExec(MString("connectAttr -f \"") + mat + ".oGeo\" \"" + downstreamPlug + "\";");
        // undo (run after the node is deleted): the payload goes on from the previous node again (solver iGeo[k] kept)
        undoCmds.append(MString("connectAttr -f \"") + lastMat + ".oGeo\" \"" + downstreamPlug + "\";");
    }
    else
    {
        connectNextFree(mat, "oGeo", solverShape, "iGeo");
    }

    undoCmds.append(MString("delete \"") + mat + "\";");
    createdNodes.append(mat);

    FEM_LOG(std::string("[FemBuilder] addMaterial for ") + meshTransform.asChar());
    MGlobal::displayInfo(MString("[fem] Material added: ") + mat);
    return MS::kSuccess;
}

void initGlueLayer(const MString& layer, const MString& meshTransformIn)
{
    const MString meshTransform = simMeshOf(meshTransformIn);
    // the tMaterial this layer follows in the payload chain
    MStringArray src = melStrArr(MString("listConnections -source true -destination false \"") + layer + ".iGeo\"");
    const MString prev = src.length() > 0 ? trimResult(src[0]) : MString();
    if (prev.length() > 0 && trimResult(melStr(MString("nodeType \"") + prev + "\"")) == "tMaterial")
    {
        // keyable and channel-box values (the elastic ones are channel-box only); only the glue itself differs
        MStringArray attrs = melStrArr(MString("listAttr -keyable -scalar \"") + prev + "\"");
        MStringArray cb = melStrArr(MString("listAttr -channelBox -scalar \"") + prev + "\"");
        for (unsigned int i = 0; i < cb.length(); ++i) attrs.append(cb[i]);
        MSelectionList sl;
        MObject srcObj, dstObj;
        if (sl.add(prev) == MS::kSuccess && sl.add(layer) == MS::kSuccess && sl.getDependNode(0, srcObj) == MS::kSuccess
            && sl.getDependNode(1, dstObj) == MS::kSuccess)
        {
            MFnDependencyNode srcFn(srcObj), dstFn(dstObj);
            for (unsigned int i = 0; i < attrs.length(); ++i)
            {
                const MString a = trimResult(attrs[i]);
                if (a == "envelope" || a == "glue" || a == "glueExp") continue;
                MStatus st;
                MPlug sp = srcFn.findPlug(a, true, &st);
                if (st != MS::kSuccess) continue;
                MPlug dp = dstFn.findPlug(a, true, &st);
                if (st != MS::kSuccess || dp.isConnected() || dp.isLocked()) continue;
                // float / double values as doubles, enums, ints and booleans as ints (exact, no text round trip)
                const MObject attr = sp.attribute();
                bool real = false;
                if (attr.hasFn(MFn::kNumericAttribute))
                {
                    const MFnNumericData::Type t = MFnNumericAttribute(attr).unitType();
                    real = t == MFnNumericData::kFloat || t == MFnNumericData::kDouble;
                }
                if (real) dp.setDouble(sp.asDouble());
                else dp.setInt(sp.asInt());
            }
        }
    }
    melExec(MString("setAttr \"") + layer + ".glue\" 1;");
    melExec(MString("setAttr \"") + layer + ".glueExp\" 3;");
    // weights at 0 on every vertex of every geometry of the layer
    MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshTransform + "\"");
    int nVerts = 0;
    MSelectionList msl;
    MDagPath meshDag;
    if (vis.length() > 0 && msl.add(trimResult(vis[0])) == MS::kSuccess && msl.getDagPath(0, meshDag) == MS::kSuccess)
        nVerts = MFnMesh(meshDag).numVertices();
    if (nVerts <= 0) return;
    std::string zeros;
    zeros.reserve((size_t)nVerts * 2);
    for (int i = 0; i < nVerts; ++i) zeros += " 0";
    std::vector<int> geoms = existingIndices(layer, "outputGeometry");
    if (geoms.empty()) geoms.push_back(0);
    for (int k : geoms)
        melExec(MString("setAttr -s ") + nVerts + " \"" + layer + ".weightList[" + k + "].weights[0:" + (nVerts - 1) + "]\""
                + zeros.c_str() + ";");
    MGlobal::displayInfo(MString("[fem] Glue layer: ") + layer + " (weights 0, paint 1 where it sticks)");
}

// -----------------------------------------------------------------------
// addCollisionMap
// Inserts a tCollisionMap after the last payload node of the tissue, both in the geometry stack (for painting) and in
// the payload chain, for every geometry of that node. The map is stored at 0 on every vertex of every geometry
// (0 = collides, painted 1 = no contact): Artisan shows and paints from 0.
// -----------------------------------------------------------------------

MStatus addCollisionMap(MDGModifier& /*mod*/, MStringArray& undoCmds,
                         const MString& /*meshShape*/, const MString& meshTransformIn,
                         const MString& solverShape,
                         MStringArray& createdNodes)
{
    const MString meshTransform = simMeshOf(meshTransformIn);   // sim mesh of a multi-mesh body
    MString lastMat, last;
    walkPayloadChain(meshTransform, lastMat, last);
    if (last.length() == 0)
    {
        MGlobal::displayError(MString("[fem] No existing tMaterial found for ") + meshTransform
                              + " — run 'fem -tissue' first");
        return MS::kInvalidParameter;
    }
    const MString tgeo = findTGeoOf(meshTransform);
    {
        // A collision map needs a tissue: refuse a cloth (tGeo -> tCloth)
        MStringArray geoDsts = melStrArr(MString("listConnections -type tCloth -source false -destination true \"") + tgeo + ".oGeo\"");
        if (tgeo.length() > 0 && geoDsts.length() > 0)
        {
            MGlobal::displayError(MString("[fem] ") + meshTransform + " is a cloth: a collision map applies to a tissue only");
            return MS::kInvalidParameter;
        }
    }

    const MString mapName = safeName(meshTransform) + "_tCollisionMap";
    const MString map = trimResult(melStr(MString("createNode tCollisionMap -name \"") + mapName + "\";"));
    if (map.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create tCollisionMap");
        return MS::kFailure;
    }

    // Geometry stack: every geometry of `last`
    std::vector<int> geoms = existingIndices(last, "outputGeometry");
    if (geoms.empty()) geoms.push_back(0);
    for (int k : geoms)
    {
        const MString lastOut = last + ".outputGeometry[" + k + "]";
        const MString mapIn   = map + ".input[" + k + "].inputGeometry";
        MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + lastOut + "\"");
        melExec(MString("connectAttr -f \"") + lastOut + "\" \"" + mapIn + "\";");
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            const MString dst = trimResult(dsts[i]);
            if (dst == mapIn) continue;
            melExec(MString("connectAttr -f \"") + map + ".outputGeometry[" + k + "]\" \"" + dst + "\";");
        }

        // Map stored at 0 on every vertex of this geometry
        MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshTransform + "\"");
        int nVerts = 0;
        MSelectionList msl;
        MDagPath meshDag;
        if (vis.length() > 0 && msl.add(trimResult(vis[0])) == MS::kSuccess && msl.getDagPath(0, meshDag) == MS::kSuccess)
            nVerts = MFnMesh(meshDag).numVertices();
        if (nVerts > 0)
        {
            MString cmd = MString("setAttr -s ") + nVerts + " \"" + map + ".weightList[" + k + "].weights[0:" + (nVerts - 1) + "]\"";
            std::string zeros;
            zeros.reserve((size_t)nVerts * 2);
            for (int i = 0; i < nVerts; ++i) zeros += " 0";
            cmd += zeros.c_str();
            melExec(cmd + ";");
        }
    }

    // Payload chain
    MStringArray downArr = melStrArr(MString("listConnections -plugs true -source false \"") + last + ".oGeo\"");
    const MString downstreamPlug = (downArr.length() > 0) ? trimResult(downArr[0]) : MString();
    melExec(MString("connectAttr -f \"") + last + ".oGeo\" \"" + map + ".iGeo\";");
    if (downstreamPlug.length() > 0)
    {
        melExec(MString("disconnectAttr \"") + last + ".oGeo\" \"" + downstreamPlug + "\";");
        melExec(MString("connectAttr -f \"") + map + ".oGeo\" \"" + downstreamPlug + "\";");
        // undo (run after the node is deleted): the payload goes on from the previous node again (solver iGeo[k] kept)
        undoCmds.append(MString("connectAttr -f \"") + last + ".oGeo\" \"" + downstreamPlug + "\";");
    }
    else
    {
        connectNextFree(map, "oGeo", solverShape, "iGeo");
    }

    undoCmds.append(MString("delete \"") + map + "\";");
    createdNodes.append(map);

    FEM_LOG(std::string("[FemBuilder] addCollisionMap for ") + meshTransform.asChar());
    MGlobal::displayInfo(MString("[fem] Collision map added: ") + map);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// addFiber
// Inserts a tFiber after the last payload node of the tissue (tMaterial or tFiber), both in the
// geometry stack (for painting) and in the payload chain: last.oGeo -> fiber.iGeo -> (downstream | solver.iGeo).
// endPoints are initialised like the reference solver: 0.5 everywhere, 0 and 1 on the farthest pair of vertices.
// -----------------------------------------------------------------------

// Farthest pair of points (squared distance, ties resolved on the lowest indices: deterministic).
// Exact O(N^2) up to 5000 points, else the "two sweeps" heuristic repeated from 3 seeds.
static void farthestPair(const std::vector<double>& p, int& outA, int& outB)
{
    const int n = (int)(p.size() / 3);
    outA = 0; outB = (n > 1) ? 1 : 0;
    if (n < 2) return;

    auto dist2 = [&](int i, int j)
    {
        const double dx = p[3 * i] - p[3 * j], dy = p[3 * i + 1] - p[3 * j + 1], dz = p[3 * i + 2] - p[3 * j + 2];
        return dx * dx + dy * dy + dz * dz;
    };

    if (n <= 5000)
    {
        double best = -1.0;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j)
            {
                const double d = dist2(i, j);
                if (d > best) { best = d; outA = i; outB = j; }
            }
        return;
    }

    auto farthestFrom = [&](int from)
    {
        int arg = from;
        double best = -1.0;
        for (int i = 0; i < n; ++i)
        {
            const double d = dist2(from, i);
            if (d > best) { best = d; arg = i; }
        }
        return arg;
    };
    double best = -1.0;
    for (int s = 0; s < 3; ++s)
    {
        int a = (int)(((long long)n * s) / 3);
        int b = farthestFrom(a);
        a = farthestFrom(b);
        b = farthestFrom(a);
        const double d = dist2(a, b);
        if (d > best) { best = d; outA = std::min(a, b); outB = std::max(a, b); }
    }
}

MStatus addFiber(MDGModifier& /*mod*/, MStringArray& undoCmds,
                  const MString& /*meshShape*/, const MString& meshTransformIn,
                  const MString& solverShape,
                  MStringArray& createdNodes)
{
    const MString meshTransform = simMeshOf(meshTransformIn);   // sim mesh of a multi-mesh body
    MString lastMat, last;
    walkPayloadChain(meshTransform, lastMat, last);
    if (last.length() == 0)
    {
        MGlobal::displayError(MString("[fem] No existing tMaterial found for ") + meshTransform
                              + " — run 'fem -tissue' first");
        return MS::kInvalidParameter;
    }
    {
        // Fibers need tets: refuse a cloth (tGeo -> tCloth)
        const MString tgeo = findTGeoOf(meshTransform);
        MStringArray geoDsts = melStrArr(MString("listConnections -type tCloth -source false -destination true \"") + tgeo + ".oGeo\"");
        if (tgeo.length() > 0 && geoDsts.length() > 0)
        {
            MGlobal::displayError(MString("[fem] ") + meshTransform + " is a cloth: fibers need a tissue");
            return MS::kInvalidParameter;
        }
    }

    MString fiberName = safeName(meshTransform) + "_tFiber";
    MString fiber = trimResult(melStr(MString("createNode tFiber -name \"") + fiberName + "\";"));
    if (fiber.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create tFiber");
        return MS::kFailure;
    }

    // Geometry stack: fiber.input[0] <- last.outputGeometry[0], last's former consumers <- fiber.outputGeometry[0]
    {
        const MString lastOut = last + ".outputGeometry[0]";
        MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + lastOut + "\"");
        melExec(MString("connectAttr -f \"") + lastOut + "\" \"" + fiber + ".input[0].inputGeometry\";");
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            const MString dst = trimResult(dsts[i]);
            if (dst == fiber + ".input[0].inputGeometry") continue;
            melExec(MString("connectAttr -f \"") + fiber + ".outputGeometry[0]\" \"" + dst + "\";");
        }
    }

    // Payload chain
    MStringArray downArr = melStrArr(MString("listConnections -plugs true -source false \"") + last + ".oGeo\"");
    const MString downstreamPlug = (downArr.length() > 0) ? trimResult(downArr[0]) : MString();
    melExec(MString("connectAttr -f \"") + last + ".oGeo\" \"" + fiber + ".iGeo\";");
    if (downstreamPlug.length() > 0)
    {
        melExec(MString("disconnectAttr \"") + last + ".oGeo\" \"" + downstreamPlug + "\";");
        melExec(MString("connectAttr -f \"") + fiber + ".oGeo\" \"" + downstreamPlug + "\";");
        // undo (run after the node is deleted): the payload goes on from the previous node again (solver iGeo[k] kept)
        undoCmds.append(MString("connectAttr -f \"") + last + ".oGeo\" \"" + downstreamPlug + "\";");
    }
    else
    {
        connectNextFree(fiber, "oGeo", solverShape, "iGeo");
    }

    // Automatic endPoints on the rest shape (original shape when the mesh has a deformer stack)
    {
        MStringArray visibleShapes = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshTransform + "\"");
        MString visShape;
        if (visibleShapes.length() > 0) visShape = trimResult(visibleShapes[0]);
        const MString origShape = origShapeOf(meshTransform);

        MPointArray pts;
        MSelectionList sl;
        if (origShape.length() > 0 && sl.add(origShape) == MS::kSuccess)
        {
            MDagPath dp; sl.getDagPath(0, dp);
            MFnMesh(dp).getPoints(pts, MSpace::kObject);
        }
        if (pts.length() == 0 && visShape.length() > 0)
        {
            MSelectionList sl2;
            if (sl2.add(visShape) == MS::kSuccess)
            {
                MDagPath dp; sl2.getDagPath(0, dp);
                MFnMesh(dp).getPoints(pts, MSpace::kObject);
            }
        }

        const unsigned int n = pts.length();
        if (n >= 2)
        {
            std::vector<double> p(3 * (size_t)n);
            for (unsigned int i = 0; i < n; ++i)
            {
                p[3 * i] = pts[i].x; p[3 * i + 1] = pts[i].y; p[3 * i + 2] = pts[i].z;
            }
            int a = 0, b = 1;
            farthestPair(p, a, b);

            MDoubleArray ep(n, 0.5);
            ep[a] = 0.0;
            ep[b] = 1.0;
            MSelectionList fsl;
            fsl.add(fiber);
            MObject fobj;
            fsl.getDependNode(0, fobj);
            MPlug epPlug = MFnDependencyNode(fobj).findPlug("endPoints", false);
            MFnDoubleArrayData fnEp;
            epPlug.setMObject(fnEp.create(ep));
            FEM_LOG(std::string("[FemBuilder] tFiber auto endPoints: in=") + std::to_string(a)
                    + " out=" + std::to_string(b) + " nVerts=" + std::to_string(n));
        }
        else
        {
            MGlobal::displayWarning(MString("[fem] tFiber ") + fiber + ": could not read mesh points, endPoints left empty");
        }
    }

    undoCmds.append(MString("delete \"") + fiber + "\";");
    createdNodes.append(fiber);

    FEM_LOG(std::string("[FemBuilder] addFiber for ") + meshTransform.asChar());
    MGlobal::displayInfo(MString("[fem] Fiber added: ") + fiber);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// findTGeoOf: returns the tGeo in the history of a mesh transform/shape
// -----------------------------------------------------------------------

// First mesh shape found walking up a mesh's deformation chain from its visible shape's inMesh (the shape the
// chain really starts from), "" when the chain does not start from a mesh (creation node, no input).
// headSrc / headDst (optional): the head connection of the chain, origin mesh plug -> first node input plug.
static MString chainOriginShape(const MString& meshTransform, MPlug* headSrc, MPlug* headDst)
{
    MStringArray visible = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath -type mesh \"") + meshTransform + "\"");
    if (visible.length() == 0) return MString();

    MSelectionList sel;
    MDagPath visPath, xformPath;
    if (sel.add(trimResult(visible[0])) != MS::kSuccess || sel.getDagPath(0, visPath) != MS::kSuccess) return MString();
    xformPath = visPath;
    xformPath.pop();

    MPlug plug = MFnDependencyNode(visPath.node()).findPlug("inMesh", false);
    for (int guard = 0; guard < 256 && !plug.isNull(); ++guard)
    {
        MPlugArray src;
        plug.connectedTo(src, true, false);
        if (src.length() == 0) return MString();

        MPlug up = src[0];
        MObject node = up.node();
        MFnDependencyNode fn(node);
        if (node.hasFn(MFn::kMesh))
        {
            // Covers both <shape>.outMesh and <shape>.worldMesh[k] sources
            MDagPath found;
            if (MDagPath::getAPathTo(node, found) != MS::kSuccess) return MString();
            MDagPath foundXform = found;
            foundXform.pop();
            if (!(foundXform == xformPath))
            {
                MGlobal::displayWarning(MString("[fem] Deformation chain of ") + meshTransform
                                        + " starts from another object (" + found.fullPathName() + "), ignored");
                return MString();
            }
            if (headSrc) *headSrc = up;
            if (headDst) *headDst = plug;
            return found.fullPathName();
        }

        // A projected fat inner: the chain starts at its tFatProject, whose oMesh holds the rest geometry in the inner
        // Orig (the projection reads the OUTER rest through input[0])
        if (fn.typeName() == "tFatProject" || fn.typeName() == "tRetopo")
        {
            MPlugArray dsts;
            fn.findPlug(fn.typeName() == "tRetopo" ? "outMesh" : "oMesh", false).connectedTo(dsts, false, true);
            for (unsigned int i = 0; i < dsts.length(); ++i)
            {
                MDagPath found;
                if (!dsts[i].node().hasFn(MFn::kMesh) || MDagPath::getAPathTo(dsts[i].node(), found) != MS::kSuccess)
                    continue;
                MDagPath foundXform = found;
                foundXform.pop();
                if (!(foundXform == xformPath)) continue;
                if (headSrc) *headSrc = up;
                if (headDst) *headDst = plug;
                return found.fullPathName();
            }
        }

        // Multi-geometry deformer: outputGeometry[k] continues through input[k].inputGeometry
        MPlug next;
        if (up.isElement() && MFnAttribute(up.attribute()).name() == "outputGeometry")
        {
            MPlug inputArr = fn.findPlug("input", false);
            MObject inGeoAttr = fn.attribute("inputGeometry");
            if (!inputArr.isNull() && !inGeoAttr.isNull())
                next = inputArr.elementByLogicalIndex(up.logicalIndex()).child(inGeoAttr);
        }
        else
        {
            const char* names[3] = {"inputGeometry", "inputPolymesh", "inMesh"};
            for (const char* n : names)
            {
                next = fn.findPlug(n, false);
                if (!next.isNull() && !next.isArray()) break;
                next = MPlug();
            }
        }
        plug = next;
    }
    return MString();
}

// Rest shape read by a tissue / cloth chain: the chain origin, else the first intermediate shape (legacy), else "".
static MString origShapeOf(const MString& meshTransform)
{
    MString origin = chainOriginShape(meshTransform);
    if (origin.length() > 0) return origin;

    MStringArray allShapes     = melStrArr(MString("listRelatives -shapes -fullPath \"") + meshTransform + "\"");
    MStringArray visibleShapes = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshTransform + "\"");
    MString legacy;
    unsigned int nIntermediate = 0;
    for (unsigned int i = 0; i < allShapes.length(); ++i)
    {
        bool isVis = false;
        for (unsigned int j = 0; j < visibleShapes.length(); ++j)
            if (allShapes[i] == visibleShapes[j]) { isVis = true; break; }
        if (isVis) continue;
        ++nIntermediate;
        if (legacy.length() == 0) legacy = trimResult(allShapes[i]);
    }
    if (nIntermediate > 1)
        MGlobal::displayWarning(MString("[fem] ") + meshTransform + " has " + (int)nIntermediate
                                + " intermediate shapes and no traceable chain origin: rest shape is ambiguous, using "
                                + legacy);
    return legacy;
}

// tPart fed by the rest shape of a source mesh (Orig.outMesh -> tPart.iPart[k].iPartMesh), "" when there is none.
// partIndex (optional): k.
static MString tPartOfSource(const MString& meshXform, int* partIndex)
{
    const MString orig = origShapeOf(meshXform);
    if (orig.length() == 0) return MString();
    MStringArray dsts = melStrArr(MString("listConnections -plugs true -type tPart -source false -destination true \"")
                                  + orig + ".outMesh\"");
    for (unsigned int i = 0; i < dsts.length(); ++i)
    {
        const std::string d = trimResult(dsts[i]).asChar();
        const auto p = d.find(".iPart[");
        if (p == std::string::npos) continue;
        if (partIndex) *partIndex = std::atoi(d.c_str() + p + 7);
        return MString(d.substr(0, p).c_str());
    }
    return MString();
}

// Transform of the sim mesh a tPart feeds (tPart.outMesh -> sim Orig.inMesh), "" when none
static MString simMeshOfTPart(const MString& tpart)
{
    MStringArray dsts = melStrArr(MString("listConnections -plugs true -type mesh -source false -destination true \"")
                                  + tpart + ".outMesh\"");
    for (unsigned int i = 0; i < dsts.length(); ++i)
    {
        const std::string d = trimResult(dsts[i]).asChar();
        const MString node(d.substr(0, d.find('.')).c_str());
        MStringArray parent = melStrArr(MString("listRelatives -parent -fullPath \"") + node + "\"");
        if (parent.length() > 0) return trimResult(parent[0]);
    }
    return MString();
}

MString simMeshOf(const MString& meshXform)
{
    const MString tpart = tPartOfSource(meshXform, nullptr);
    if (tpart.length() == 0) return meshXform;
    const MString sim = simMeshOfTPart(tpart);
    return sim.length() > 0 ? sim : meshXform;
}

static MString findTGeoOf(const MString& meshXform)
{
    // Walk up from the origShape (intermediateObject) of the mesh to find
    // the tGeo specifically connected to it via iInMesh.
    // Avoids returning the tGeo of another mesh sharing the same history.
    MStringArray allShapes = melStrArr(MString("listRelatives -shapes \"") + meshXform + "\"");
    MStringArray visShapes = melStrArr(MString("listRelatives -shapes -noIntermediate \"") + meshXform + "\"");

    // Chain origin first (the shape tGeo is wired to since the mirror fix)
    {
        const MString origin = origShapeOf(meshXform);
        if (origin.length() > 0)
        {
            MStringArray conns = melStrArr(MString("listConnections -type tGeo -destination true \"") + origin + ".outMesh\"");
            if (conns.length() > 0) return trimResult(conns[0]);
        }
    }

    // Look first from the origShape (outMesh -> tGeo.iInMesh)
    for (unsigned int i = 0; i < allShapes.length(); ++i)
    {
        MString s = trimResult(allShapes[i]);
        bool isVis = false;
        for (unsigned int j = 0; j < visShapes.length(); ++j)
            if (s == trimResult(visShapes[j])) { isVis = true; break; }
        if (isVis) continue; // skip shape visible, on veut l'origShape

        MStringArray conns = melStrArr(MString("listConnections -type tGeo -destination true \"") + s + ".outMesh\"");
        if (conns.length() > 0) return trimResult(conns[0]);
    }

    // A source mesh of a multi-mesh body (fem -tissue -parts, fat): its Orig feeds a tPart whose combined mesh is the
    // Orig of the sim mesh, which carries the tGeo
    {
        const MString tpart = tPartOfSource(meshXform, nullptr);
        if (tpart.length() > 0)
        {
            const MString sim = simMeshOfTPart(tpart);
            if (sim.length() > 0 && sim != meshXform) return findTGeoOf(sim);
        }
    }

    // Fallback: tGeo connected on worldMesh (bone) or outMesh of the visible shape
    if (visShapes.length() > 0)
    {
        MString vis = trimResult(visShapes[0]);
        MStringArray conns = melStrArr(MString("listConnections -type tGeo -destination true \"") + vis + ".outMesh\"");
        if (conns.length() > 0) return trimResult(conns[0]);
        // bone : worldMesh → tBone → tGeo via iGeo
        MStringArray boneConn = melStrArr(MString("listConnections -type tBone \"") + vis + ".worldMesh[0]\"");
        if (boneConn.length() > 0)
        {
            MString bone = trimResult(boneConn[0]);
            MStringArray geoConn = melStrArr(MString("listConnections -type tGeo \"") + bone + ".iGeo\"");
            if (geoConn.length() > 0) return trimResult(geoConn[0]);
        }
    }
    return MString();
}

// -----------------------------------------------------------------------
// Graph walking helpers — every lookup follows explicit connections of one mesh,
// never listHistory (which crosses the shared embedder and the attachments).
// -----------------------------------------------------------------------

static MString nodeTypeOf(const MString& node)
{
    return trimResult(melStr(MString("nodeType \"") + node + "\""));
}

static MString upstreamPlugOf(const MString& plug)
{
    MStringArray up = melStrArr(MString("listConnections -plugs true -source true -destination false \"") + plug + "\"");
    return up.length() > 0 ? trimResult(up[0]) : MString();
}

// "node.outputGeometry[3]" -> node="node", index=3. False for any other plug (orig shape, mesh...).
static bool splitOutputGeometryPlug(const MString& plug, MString& node, int& index)
{
    const std::string s = plug.asChar();
    const std::string tag = ".outputGeometry[";
    const auto p = s.find(tag);
    if (p == std::string::npos) return false;
    node  = MString(s.substr(0, p).c_str());
    index = std::atoi(s.c_str() + p + tag.size());
    return true;
}

// Walk a GeoData payload chain upstream (x.iGeo <- y.oGeo) to its tGeo root.
static MString payloadRootTGeo(MString node)
{
    for (int guard = 0; guard < 64 && node.length() > 0; ++guard)
    {
        if (nodeTypeOf(node) == "tGeo") return node;
        MStringArray up = melStrArr(MString("listConnections -source true -destination false \"") + node + ".iGeo\"");
        node = up.length() > 0 ? trimResult(up[0]) : MString();
    }
    return MString();
}

// Transform of the mesh a tGeo was built from (tGeo.iInMesh <- origShape/shape.outMesh).
static MString meshOfTGeo(const MString& tgeo)
{
    MString up = upstreamPlugOf(tgeo + ".iInMesh");
    if (up.length() == 0) return MString();
    std::string s = up.asChar();
    MStringArray parent = melStrArr(MString("listRelatives -parent -fullPath \"") + s.substr(0, s.find('.')).c_str() + "\"");
    return parent.length() > 0 ? trimResult(parent[0]) : MString();
}

// tPart feeding the ranges of a tGeo (tGeo.iPartInfo), "" for a body of one mesh.
static MString tPartOfTGeo(const MString& tgeo)
{
    const MString up = upstreamPlugOf(tgeo + ".iPartInfo");
    return up.length() > 0 && nodeTypeOf(nodeOfPlug(up)) == "tPart" ? nodeOfPlug(up) : MString();
}

// Source meshes of a body (transforms, part order): the parts of its tPart, else the mesh of the tGeo itself.
static MStringArray sourceMeshesOfTGeo(const MString& tgeo)
{
    MStringArray out;
    const MString tpart = tPartOfTGeo(tgeo);
    if (tpart.length() == 0)
    {
        const MString m = meshOfTGeo(tgeo);
        if (m.length() > 0) out.append(m);
        return out;
    }
    for (int k : existingIndices(tpart, "iPart"))
    {
        MString up = upstreamPlugOf(tpart + ".iPart[" + k + "].iPartMesh");
        if (up.length() == 0) continue;
        std::string s = up.asChar();
        MStringArray parent = melStrArr(MString("listRelatives -parent -fullPath \"") + s.substr(0, s.find('.')).c_str() + "\"");
        if (parent.length() > 0) out.append(trimResult(parent[0]));
    }
    return out;
}

// Every mesh of a body: its sim mesh (iInMesh), then its source meshes when it has a tPart.
static MStringArray meshesOfTGeo(const MString& tgeo)
{
    MStringArray out;
    const MString sim = meshOfTGeo(tgeo);
    if (sim.length() > 0) out.append(sim);
    if (tPartOfTGeo(tgeo).length() > 0)
    {
        const MStringArray srcs = sourceMeshesOfTGeo(tgeo);
        for (unsigned int i = 0; i < srcs.length(); ++i) out.append(srcs[i]);
    }
    return out;
}

// -----------------------------------------------------------------------
// Collision sets (docs/theory/overrides_and_probes.rst): the master of a solver, the membership of its
// bodies, fem -set, fem -setRepair and fem -setFromCollisionSets. The sets are tSet nodes (Maya object sets) wired flat,
// one oSet -> sofaSolverShape.iSets[k] per set; the rules are compiled by OzSetRules through OzSetApply.
// -----------------------------------------------------------------------

static MObject nodeObject(const MString& name)
{
    MSelectionList sel;
    MObject obj;
    if (name.length() == 0 || sel.add(name) != MS::kSuccess || sel.getDependNode(0, obj) != MS::kSuccess)
        return MObject::kNullObj;
    return obj;
}

static bool isTSetNode(const MObject& o)
{
    return !o.isNull() && MFnDependencyNode(o).typeId() == TSetNode::typeId;
}

static bool isMasterNode(const MObject& o)
{
    const MPlug p = MFnDependencyNode(o).findPlug("master", false);
    return !p.isNull() && p.asBool();
}

static void pushUniqueNode(std::vector<MObject>& v, const MObject& o)
{
    const MObjectHandle h(o);
    for (const MObject& x : v)
        if (MObjectHandle(x) == h) return;
    v.push_back(o);
}

// tSets wired to sh.iSets, in plug order
static std::vector<MObject> connectedSetNodes(const MString& sh)
{
    std::vector<MObject> out;
    const MObject shape = nodeObject(sh);
    if (shape.isNull()) return out;
    const MPlug arr = MFnDependencyNode(shape).findPlug("iSets", false);
    if (arr.isNull() || !arr.isArray()) return out;
    // The connected elements, not numElements(): right after a file read the array may report no element yet
    for (unsigned int i = 0; i < arr.numConnectedElements(); ++i)
    {
        MPlugArray srcs;
        arr.connectionByPhysicalIndex(i).connectedTo(srcs, true, false);
        for (unsigned int k = 0; k < srcs.length(); ++k)
            if (isTSetNode(srcs[k].node())) pushUniqueNode(out, srcs[k].node());
    }
    return out;
}

// tSets nested in `set` (its DN members) ...
static void childSetNodes(const MObject& set, std::vector<MObject>& out)
{
    const MPlug dn(set, MPxObjectSet::DNSetMembers);
    for (unsigned int i = 0; i < dn.numConnectedElements(); ++i)
    {
        MPlugArray srcs;
        dn.connectionByPhysicalIndex(i).connectedTo(srcs, true, false);
        for (unsigned int k = 0; k < srcs.length(); ++k)
            if (isTSetNode(srcs[k].node())) pushUniqueNode(out, srcs[k].node());
    }
}

// ... and the sets `set` is nested in
static void parentSetNodes(const MObject& set, std::vector<MObject>& out)
{
    MPlugArray dsts;
    MFnDependencyNode(set).findPlug("message", false).connectedTo(dsts, false, true);
    for (unsigned int k = 0; k < dsts.length(); ++k)
        if (isTSetNode(dsts[k].node()) && dsts[k].attribute() == MPxObjectSet::DNSetMembers)
            pushUniqueNode(out, dsts[k].node());
}

// The sets wired to the solver, then every set reached through children (wired or not): what the compiler walks
static std::vector<MObject> reachedSetNodes(const MString& sh)
{
    std::vector<MObject> out = connectedSetNodes(sh);
    for (size_t i = 0; i < out.size(); ++i)
        childSetNodes(out[i], out);   // the list grows while it is walked; pushUniqueNode ends cycles
    return out;
}

MString findMaster(const MString& solverShape)
{
    for (const MObject& s : connectedSetNodes(solverShape))
        if (isMasterNode(s)) return MFnDependencyNode(s).name();
    return MString();
}

// Escapes a string for a MEL string literal
static MString melQuoted(const std::string& s)
{
    std::string r = "\"";
    for (char c : s)
    {
        if (c == '\n') { r += "\\n"; continue; }
        if (c == '"' || c == '\\') r += '\\';
        r += c;
    }
    return MString((r + "\"").c_str());
}

// set.oSet -> sh.iSets[next free]; undoCmds (when given) gets the removal of the array element
static void connectSetToSolver(MStringArray* undoCmds, const MString& set, const MString& sh)
{
    int idx = 0;
    connectNextFree(set, "oSet", sh, "iSets", &idx);
    if (undoCmds)
        undoCmds->append(MString("catchQuiet(`removeMultiInstance -break true \"") + sh + ".iSets[" + idx + "]\"`);");
}

static void addMemberToSet(MStringArray* undoCmds, const MString& set, const MString& member)
{
    melExec(MString("sets -add \"") + set + "\" \"" + member + "\";");
    if (undoCmds)
        undoCmds->append(MString("if (`objExists \"") + set + "\"` && `objExists \"" + member + "\"`) sets -remove \""
                         + set + "\" \"" + member + "\";");
}

// The node standing for a body in a collision set: a fat its tFat, else its tTissue / tCloth / tBone. Takes a mesh
// (transform or shape, any part of the body) or a body node; empty when the object is not a simulated body.
static MString bodySetNodeOf(const MString& object)
{
    const MString type = nodeTypeOf(object);
    if (type == "tFat" || type == "tCloth" || type == "tBone") return object;
    MString tgeo;
    if (type == "tTissue")
        tgeo = payloadRootTGeo(object);
    else
    {
        MSelectionList sel;
        MDagPath dp;
        if (sel.add(object) != MS::kSuccess || sel.getDagPath(0, dp) != MS::kSuccess) return MString();
        if (!dp.node().hasFn(MFn::kTransform)) dp.pop();   // a shape stands for its transform
        unsigned int nShapes = 0;
        dp.numberOfShapesDirectlyBelow(nShapes);
        bool mesh = false;
        for (unsigned int k = 0; k < nShapes && !mesh; ++k)
        {
            MDagPath shape(dp);
            mesh = shape.extendToShapeDirectlyBelow(k) == MS::kSuccess && shape.node().hasFn(MFn::kMesh);
        }
        if (!mesh) return MString();
        tgeo = findTGeoOf(dp.fullPathName());
    }
    if (tgeo.length() == 0) return type == "tTissue" ? object : MString();
    MStringArray fats = melStrArr(MString("listConnections -type tFat -source true -destination false \"") + tgeo + ".iFatData\"");
    if (fats.length() > 0) return trimResult(fats[0]);   // the tTissue of a fat stands for its tFat
    if (type == "tTissue") return object;
    MStringArray dsts = melStrArr(MString("listConnections -source false -destination true \"") + tgeo + ".oGeo\"");
    for (unsigned int d = 0; d < dsts.length(); ++d)
    {
        const MString t = nodeTypeOf(trimResult(dsts[d]));
        if (t == "tTissue" || t == "tCloth" || t == "tBone") return trimResult(dsts[d]);
    }
    return MString();
}

static bool isSetMember(const MString& set, const MString& member)
{
    int m = 0;
    MGlobal::executeCommand(MString("sets -isMember \"") + set + "\" \"" + member + "\"", m, false, false);
    return m != 0;
}

// oldNode leaves every set of the solver it is in, newNode takes its place (a fat: its tTissue gives way to its tFat)
static void replaceSetMember(MStringArray* undoCmds, const MString& solverShape, const MString& oldNode, const MString& newNode)
{
    for (const MObject& s : reachedSetNodes(solverShape))
    {
        const MString set = MFnDependencyNode(s).name();
        if (!isSetMember(set, oldNode)) continue;
        melExec(MString("sets -remove \"") + set + "\" \"" + oldNode + "\";");
        if (undoCmds)
            undoCmds->append(MString("if (`objExists \"") + set + "\"` && `objExists \"" + oldNode + "\"`) sets -add \""
                             + set + "\" \"" + oldNode + "\";");
        if (!isSetMember(set, newNode)) addMemberToSet(undoCmds, set, newNode);
    }
}

// Sets of a scene of before the body nodes hold meshes: each mesh gives way to its body node, a mesh that is no body
// leaves the set. Not undoable (a mesh can no longer join a tSet). Returns the number of meshes converted or removed.
static int convertLegacySetMembers(const MString& solverShape)
{
    int n = 0;
    for (const MObject& s : reachedSetNodes(solverShape))
    {
        const MString set = MFnDependencyNode(s).name();
        MStringArray xforms = melStrArr(MString("listConnections -source true -destination false \"") + set + ".dagSetMembers\"");
        std::vector<MString> done;
        for (unsigned int i = 0; i < xforms.length(); ++i)
        {
            const MString xform = trimResult(xforms[i]);
            bool seen = false;
            for (const MString& d : done) seen = seen || d == xform;
            if (seen) continue;
            done.push_back(xform);
            const MString body = bodySetNodeOf(xform);
            melExec(MString("sets -remove \"") + set + "\" \"" + xform + "\";");
            if (body.length() > 0 && !isSetMember(set, body))
                melExec(MString("sets -add \"") + set + "\" \"" + body + "\";");
            if (body.length() == 0)
                MGlobal::displayWarning(MString("[fem] set ") + set + ": " + xform + " is not a simulated body, removed from the set");
            ++n;
        }
    }
    return n;
}

// A body has no use for its collisionSets attribute while a master rules the solver: out of the channel box
static void hideCollisionSets(const MString& bodyNode)
{
    melExec(MString("setAttr -channelBox 0 \"") + bodyNode + ".collisionSets\";");
}

// fem -tissue / -cloth / -bone / -fat: the body node joins the master of the solver (a solver without master keeps the
// legacy path). A fat joins with its tTissue, replaced by its tFat once buildFatChain has created it.
static void addBodyToMaster(MStringArray& undoCmds, const MString& solverShape, const MString& bodyNode)
{
    const MString master = findMaster(solverShape);
    if (master.length() > 0 && bodyNode.length() > 0)
    {
        addMemberToSet(&undoCmds, master, bodyNode);
        hideCollisionSets(bodyNode);
    }
}

// fem -remove: a legacy mesh member leaves every set of the solver (the master and the sets reached through it); the
// body nodes leave them when they are deleted
static void removeFromSolverSets(const MString& solverShape, const MString& transform)
{
    for (const MObject& s : reachedSetNodes(solverShape))
    {
        const MString set = MFnDependencyNode(s).name();
        if (isSetMember(set, transform))
            melExec(MString("sets -remove \"") + set + "\" \"" + transform + "\";");
    }
}

static MString masterNameOf(const MString& xf) { return leafName(xf) + "_ozMaster"; }

// The master is a non-editable container: its overrideRule / dampingRule stay empty and locked (the solver ignores them
// anyway). Plug API, no MEL: not an undoable step of the command that called, and cheap enough to run on every repair.
static void lockMasterRules(const MString& master)
{
    const MObject node = nodeObject(master);
    if (node.isNull()) return;
    const MFnDependencyNode fn(node);
    for (const char* attr : {"overrideRule", "dampingRule"})
    {
        MPlug p = fn.findPlug(attr, false);
        if (!p.isNull() && !p.isLocked()) p.setLocked(true);
    }
}

MasterRepair ensureSolverMaster(const MString& xf, const MString& sh, MStringArray& createdNodes,
                                MStringArray* undoCmds, bool createIfMissing)
{
    {
        const MString present = findMaster(sh);
        if (present.length() > 0)
        {
            lockMasterRules(present);
            return kMasterPresent;
        }
    }

    // A master that lost its connection: reached from a connected set (its parent), else named after the solver
    MObject found;
    for (const MObject& s : connectedSetNodes(sh))
    {
        std::vector<MObject> up(1, s);
        for (size_t i = 0; i < up.size() && found.isNull(); ++i)
        {
            const MObject cur = up[i];
            if (isMasterNode(cur)) found = cur;
            else parentSetNodes(cur, up);
        }
        if (!found.isNull()) break;
    }
    if (found.isNull())
    {
        const MObject byName = nodeObject(masterNameOf(xf));
        if (isTSetNode(byName) && isMasterNode(byName)) found = byName;
    }
    if (!found.isNull())
    {
        connectSetToSolver(nullptr, MFnDependencyNode(found).name(), sh);
        lockMasterRules(MFnDependencyNode(found).name());
        return kMasterReconnected;
    }
    if (!createIfMissing) return kMasterMissing;

    // The master is the reference default {0}: everybody collides with everybody
    const MString master = trimResult(melStr(MString("createNode tSet -name \"") + masterNameOf(xf) + "\";"));
    if (master.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create the master tSet");
        return kMasterMissing;
    }
    melExec(MString("setAttr \"") + master + ".master\" 1;");
    melExec(MString("setAttr -type \"string\" \"") + master + ".collisionRule\" \"@all\";");
    melExec(MString("setAttr -lock 1 \"") + master + ".master\";");
    lockMasterRules(master);
    connectSetToSolver(nullptr, master, sh);
    createdNodes.append(master);
    if (undoCmds) undoCmds->append(deleteIfExists(master));   // a DG node: `delete xf` does not take it
    return kMasterCreated;
}

// ---- Migration of the integer collisionSets ----

namespace {
    struct MigBody
    {
        MString node, type;        // tTissue / tCloth / tBone
        MString setNode;           // the node standing for the body in the collision sets (a fat: its tFat)
        MString transform;         // full DAG path of the transform standing for the body (fat: the inner)
        std::vector<int> ints;
        std::string text;          // the attribute as written
        bool subtissue = false;    // iParentTissue connected
    };
}

// Body nodes of the solver (tissue, cloth, bone), one per iGeo source chain, in iGeo order
static std::vector<MigBody> solverBodyNodes(const MString& sh)
{
    std::vector<MigBody> out;
    MStringArray srcs = melStrArr(MString("listConnections -source true -destination false \"") + sh + ".iGeo\"");
    std::vector<MString> seenNodes;
    for (unsigned int i = 0; i < srcs.length(); ++i)
    {
        const MString src = trimResult(srcs[i]);
        MigBody b;
        if (nodeTypeOf(src) == "tBone")
        {
            b.node = src;
            b.type = "tBone";
            const MString up = upstreamPlugOf(src + ".animatedMesh");
            if (up.length() > 0) b.transform = transformOfPlug(up);
        }
        else
        {
            const MString tgeo = payloadRootTGeo(src);
            if (tgeo.length() == 0) continue;
            MStringArray dsts = melStrArr(MString("listConnections -source false -destination true \"") + tgeo + ".oGeo\"");
            for (unsigned int d = 0; d < dsts.length() && b.node.length() == 0; ++d)
            {
                const MString t = nodeTypeOf(dsts[d]);
                if (t == "tTissue" || t == "tCloth") { b.node = trimResult(dsts[d]); b.type = t; }
            }
            b.transform = meshOfTGeo(tgeo);   // part 0: the fat inner
            if (b.type == "tTissue")
                b.subtissue = melStrArr(MString("listConnections -source true -destination false \"") + b.node + ".iParentTissue\"").length() > 0;
        }
        if (b.node.length() == 0 || b.transform.length() == 0) continue;
        b.setNode = bodySetNodeOf(b.node);
        if (b.setNode.length() == 0) b.setNode = b.node;
        bool seen = false;
        for (const MString& n : seenNodes) seen = seen || n == b.node;
        if (seen) continue;
        seenNodes.push_back(b.node);
        const MObject nodeObj = nodeObject(b.node);
        if (nodeObj.isNull()) continue;
        const MPlug cs = MFnDependencyNode(nodeObj).findPlug("collisionSets", false);
        if (cs.isNull()) continue;
        b.text = cs.asString().asChar();
        collision_sets::parse(b.text, b.ints);   // an invalid text parses to the empty set, as the node does
        out.push_back(b);
    }
    return out;
}

MStatus resolveSetSolver(const MStringArray& objects, MString& xf, MString& sh, const MString& useSolver)
{
    // resolveSolver without creating a solver: kNotFound (nothing printed) when there is none
    MDGModifier mod;
    MStringArray undoCmds, created;
    return resolveSolver(mod, undoCmds, objects, useSolver, false, xf, sh, created);
}

// -----------------------------------------------------------------------
// Solver of a command (several solvers in a scene, docs/theory/solver_links.rst). Solvers are compared by
// their full DAG path (two references of one asset: rA:tSolverTransform1 and rB:tSolverTransform1), shown with namespace.
// -----------------------------------------------------------------------

static MString fullDagPath(const MString& name)
{
    MSelectionList sel;
    MDagPath p;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, p) != MS::kSuccess) return MString();
    return p.fullPathName();
}

static MString partialDagPath(const MString& name)
{
    MSelectionList sel;
    MDagPath p;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, p) != MS::kSuccess) return name;
    return p.partialPathName();
}

// every tSolverTransform of the scene, all namespaces (full paths)
static std::vector<MString> allSolverXforms()
{
    std::vector<MString> out;
    for (MItDependencyNodes it(MFn::kPluginTransformNode); !it.isDone(); it.next())
        if (MFnDependencyNode(it.thisNode()).typeName() == "tSolverTransform")
        {
            MDagPath p;
            if (MDagPath::getAPathTo(it.thisNode(), p) == MS::kSuccess) out.push_back(p.fullPathName());
        }
    return out;
}

static void addUnique(std::vector<MString>& v, const MString& x)
{
    if (x.length() == 0) return;
    for (const MString& e : v) if (e == x) return;
    v.push_back(x);
}

static MString listSolvers(const std::vector<MString>& v)
{
    MString s;
    for (size_t i = 0; i < v.size(); ++i) s += (i ? ", " : "") + partialDagPath(v[i]);
    return s;
}

// The solver transform (full path) a solver node stands for: the transform itself, its sofaSolverShape, its tCache, and the
// tSolverDraw / tSolverRunup / tOverrideController (and their transforms) that live under it. "" for any other node.
static MString solverOfSolverNode(const MString& name)
{
    const MString t = nodeTypeOf(name);
    if (t == "tSolverTransform") return fullDagPath(name);
    if (t == "sofaSolverShape")
    {
        MStringArray p = melStrArr(MString("listRelatives -parent -fullPath \"") + name + "\"");
        return p.length() > 0 ? trimResult(p[0]) : MString();
    }
    if (t == "tCache")
    {
        MStringArray sh = melStrArr(MString("listConnections -source false -destination true -type sofaSolverShape \"") + name + ".oCache\"");
        return sh.length() > 0 ? solverOfSolverNode(trimResult(sh[0])) : MString();
    }
    if (t == "tSolverDraw" || t == "tSolverRunup" || t == "tOverrideController")
    {
        MSelectionList sel;
        MDagPath p;
        if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, p) != MS::kSuccess) return MString();
        while (p.length() > 0)
        {
            p.pop();
            if (MFnDependencyNode(p.node()).typeName() == "tSolverTransform") return p.fullPathName();
        }
        return MString();
    }
    if (t == "transform")
    {
        MStringArray shapes = melStrArr(MString("listRelatives -shapes -fullPath \"") + name + "\"");
        for (unsigned int i = 0; i < shapes.length(); ++i)
        {
            const MString st = nodeTypeOf(shapes[i]);
            if (st == "tCache" || st == "tSolverDraw" || st == "tSolverRunup" || st == "tOverrideController")
                return solverOfSolverNode(trimResult(shapes[i]));
        }
    }
    return MString();
}

void solversOfBody(const MString& object, MStringArray& simXforms, MStringArray& boneXforms)
{
    simXforms.clear();
    boneXforms.clear();
    MString obj = object;
    if (nodeTypeOf(obj) == "mesh")
    {
        MStringArray p = melStrArr(MString("listRelatives -parent -fullPath \"") + obj + "\"");
        if (p.length() > 0) obj = trimResult(p[0]);
    }
    const MString t = nodeTypeOf(obj);
    std::vector<MString> sim, bone;
    // FEM nodes of a payload chain (x.oGeo -> ... -> sofaSolverShape.iGeo) and attachments
    if (t == "tMaterial" || t == "tTets" || t == "tFiber" || t == "tGeo" || t == "tRestShape" || t == "tCollisionMap")
    {
        const MString sh = solverOfChain(obj);
        if (sh.length() > 0) addUnique(sim, solverOfSolverNode(sh));
    }
    else if (t == "tAttachment")
    {
        MStringArray sh = melStrArr(MString("listConnections -source false -destination true -type sofaSolverShape \"") + obj + ".oAttachment\"");
        for (unsigned int i = 0; i < sh.length(); ++i) addUnique(sim, solverOfSolverNode(trimResult(sh[i])));
    }
    else
    {
        // a body (its transform, its body node or its set node), a fat / multi-mesh body through its sim mesh
        const MObjectHandle h(nodeObject(obj));
        const MObjectHandle hs(nodeObject(t == "transform" ? simMeshOf(obj) : obj));
        if (h.isValid())
            for (const MString& xf : allSolverXforms())
            {
                const MString sh = getSolverShape(xf);
                if (sh.length() == 0) continue;
                for (const MigBody& b : solverBodyNodes(sh))
                {
                    const MObjectHandle bt(nodeObject(b.transform));
                    if (!(bt == h || bt == hs || MObjectHandle(nodeObject(b.node)) == h || MObjectHandle(nodeObject(b.setNode)) == h))
                        continue;
                    addUnique(b.type == "tBone" ? bone : sim, xf);
                }
            }
    }
    for (const MString& x : sim) simXforms.append(x);
    for (const MString& x : bone) boneXforms.append(x);
}

MStatus resolveSolver(MDGModifier& mod, MStringArray& undoCmds, const MStringArray& objects, const MString& useSolver,
                      bool createIfNone, MString& solverXformOut, MString& solverShapeOut, MStringArray& createdNodes)
{
    auto done = [&](const MString& xf) {
        solverXformOut = partialDagPath(xf);
        solverShapeOut = getSolverShape(solverXformOut);
        if (solverShapeOut.length() == 0)
        {
            MGlobal::displayError(MString("[fem] solver ") + solverXformOut + " has no sofaSolverShape");
            return MStatus(MS::kFailure);
        }
        return MStatus(MS::kSuccess);
    };
    // 1. -useSolver
    if (useSolver.length() > 0)
    {
        const MString xf = solverOfSolverNode(useSolver);
        if (xf.length() == 0)
        {
            MGlobal::displayError(MString("[fem] -useSolver: ") + useSolver + " is not a solver (tSolverTransform or sofaSolverShape)");
            return MS::kInvalidParameter;
        }
        return done(xf);
    }
    // 2. solver nodes among the objects
    std::vector<MString> picked;
    for (unsigned int i = 0; i < objects.length(); ++i) addUnique(picked, solverOfSolverNode(objects[i]));
    if (picked.size() > 1)
    {
        MGlobal::displayError(MString("[fem] several solvers selected: ") + listSolvers(picked) + " (select one, or use -useSolver)");
        return MS::kFailure;
    }
    if (picked.size() == 1) return done(picked[0]);
    // 3. the solvers of the FEM objects: each object belongs to one or more solvers (a bone can be in several), the command
    // acts on the solver they all share
    bool constrained = false;
    std::vector<MString> common;
    std::vector<MString> seen;   // every solver of the objects, for the message
    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MStringArray sim, bone;
        solversOfBody(objects[i], sim, bone);
        std::vector<MString> mine;
        for (unsigned int k = 0; k < sim.length(); ++k) addUnique(mine, sim[k]);
        for (unsigned int k = 0; k < bone.length(); ++k) addUnique(mine, bone[k]);
        if (mine.empty()) continue;
        for (const MString& x : mine) addUnique(seen, x);
        if (!constrained) { common = mine; constrained = true; continue; }
        std::vector<MString> kept;
        for (const MString& x : common)
            for (const MString& y : mine) if (x == y) addUnique(kept, x);
        common.swap(kept);
    }
    if (constrained && common.empty())
    {
        MGlobal::displayError(MString("[fem] the objects belong to different solvers (") + listSolvers(seen)
                              + "): a command acts on one solver, select it or use -useSolver");
        return MS::kFailure;
    }
    const MString def = fullDagPath(fem_globals::getDefaultSolver());
    if (common.size() == 1) return done(common[0]);
    if (common.size() > 1)
    {
        for (const MString& x : common) if (x == def) return done(x);
        MGlobal::displayError(MString("[fem] the objects belong to several solvers (") + listSolvers(common)
                              + "): select the solver or use -useSolver");
        return MS::kFailure;
    }
    // 4. default solver, 5. the only solver of the scene
    if (def.length() > 0 && getSolverShape(def).length() > 0) return done(def);
    const std::vector<MString> all = allSolverXforms();
    if (all.size() == 1) return done(all[0]);
    if (all.size() > 1)
    {
        MGlobal::displayError(MString("[fem] several solvers and no default solver (") + listSolvers(all)
                              + "): select a solver, use -useSolver or fem -defaultSolver");
        return MS::kFailure;
    }
    // 6. no solver
    if (!createIfNone) return MS::kNotFound;
    MGlobal::displayInfo("[fem] No solver in the scene — creating one");
    return createSolver(mod, undoCmds, solverXformOut, solverShapeOut, createdNodes);
}

// The bone / body rules between solvers (decision of 2026-10-18): a mesh may be a bone of several solvers, but a simulated
// body (tissue, cloth, fat) of one solver is never a bone of another, nor the reverse. The creator duplicates it.
static MString crossSolverMessage(const MString& mesh, const MString& asWhat, const MString& otherSolver, const MString& isWhat)
{
    return MString("[fem] ") + mesh + " is " + isWhat + " of solver " + partialDagPath(otherSolver) + ": it cannot also be " + asWhat
           + ". Duplicate the mesh (" + mesh + " -> " + mesh + "_drv), drive the copy with a blendShape from " + mesh
           + ", and use the copy";
}

// kFailure (error shown) when meshTransform is a bone of any solver: it cannot become a simulated body
static MStatus refuseBoneAsBody(const MString& meshTransform, const MString& solverShape, const char* kind)
{
    MStringArray sim, bone;
    solversOfBody(meshTransform, sim, bone);
    if (bone.length() == 0) return MS::kSuccess;
    MStringArray p = melStrArr(MString("listRelatives -parent -fullPath \"") + solverShape + "\"");
    const bool same = p.length() > 0 && trimResult(p[0]) == bone[0];
    MGlobal::displayError(same ? MString("[fem] ") + meshTransform + " is a bone of this solver: it cannot also be " + kind
                               : crossSolverMessage(meshTransform, MString(kind), bone[0], "a bone"));
    return MS::kFailure;
}

// Name without namespace and DAG path ("crea1:a" -> "a")
static std::string bareName(const MString& n)
{
    std::string s = n.asChar();
    const size_t bar = s.rfind('|');
    if (bar != std::string::npos) s.erase(0, bar + 1);
    const size_t colon = s.rfind(':');
    if (colon != std::string::npos) s.erase(0, colon + 1);
    return s;
}

// Index in `bodies` of the body whose transform is one of those of a payload, -1 when none. A fat has several: its source
// meshes (inner / outer) and its combined sim mesh, which is the one the tGeo of the body reads (MigBody.transform).
static int bodyIndexOfPayload(const std::vector<MigBody>& bodies, const std::vector<MObjectHandle>& xforms, const GeoPayload& g)
{
    for (const std::string& path : oz_set_apply::bodyTransformPathList(g))
    {
        const MObjectHandle h(nodeObject(MString(path.c_str())));
        if (!h.isValid()) continue;
        for (size_t i = 0; i < bodies.size(); ++i)
            if (xforms[i] == h) return (int)i;
    }
    return -1;
}

MStatus migrateCollisionSets(MStringArray& undoCmds, const MString& xf, const MString& sh, int& nSetsOut,
                             MStringArray& createdNodes)
{
    nSetsOut = 0;
    const MString master = findMaster(sh);
    if (master.length() == 0)
    {
        MGlobal::displayError(MString("[fem] -setFromCollisionSets: ") + xf + " has no master set (fem -setRepair)");
        return MS::kFailure;
    }
    std::vector<MigBody> bodies = solverBodyNodes(sh);
    std::vector<MObjectHandle> xforms;
    for (const MigBody& b : bodies) xforms.push_back(MObjectHandle(nodeObject(b.transform)));
    const MObject shapeObj = nodeObject(sh);

    // Bodies whose integers matter: every body but the resolved subtissues (carried by their parent, never a body)
    std::vector<char> body(bodies.size(), 1);
    {
        oz_set_apply::SolverSnapshot before;
        oz_set_apply::snapshotSolver(shapeObj, before);
        std::vector<char> compiled(bodies.size(), 0);
        for (const GeoPayload* g : before.bodies)
        {
            const int i = bodyIndexOfPayload(bodies, xforms, *g);
            if (i >= 0) compiled[(size_t)i] = 1;
        }
        for (size_t i = 0; i < bodies.size(); ++i)
            if (bodies[i].subtissue && !compiled[i]) body[i] = 0;   // a subtissue simulated standalone stays a body
    }
    // Re-runnable: the sets of an earlier migration are the children of the master named <xf>_collisionSet_<k1>[_<k2>...]
    // (k, or n<|k|>): one set per combination of integers. They are reused (their rule rewritten), the missing ones
    // created, the ones nobody needs any more deleted. A set of the old layout (one set per integer, "+<itself>") is read
    // the same way: the combination of one integer.
    const std::string leafPrefix = bareName(leafName(xf)) + "_collisionSet_";
    auto parseKey = [&](const std::string& bare, std::vector<int>& key) {
        key.clear();
        if (bare.compare(0, leafPrefix.size(), leafPrefix) != 0) return false;
        std::string rest = bare.substr(leafPrefix.size());
        while (true)
        {
            const size_t cut = rest.find('_');
            const std::string part = rest.substr(0, cut);
            const bool neg = !part.empty() && part[0] == 'n';
            const std::string digits = neg ? part.substr(1) : part;
            if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos) return false;
            const long long v = std::atoll(digits.c_str());
            key.push_back(neg ? -(int)v : (int)v);
            if (cut == std::string::npos) break;
            rest = rest.substr(cut + 1);
        }
        std::sort(key.begin(), key.end());
        key.erase(std::unique(key.begin(), key.end()), key.end());
        return true;
    };
    auto keyName = [&](const std::vector<int>& key) {
        std::string s = leafPrefix;
        for (size_t i = 0; i < key.size(); ++i)
            s += (i ? "_" : "") + (key[i] < 0 ? "n" + std::to_string(-(long long)key[i]) : std::to_string(key[i]));
        return s;
    };
    std::map<std::vector<int>, MString> migrated;   // combination -> set name
    {
        std::vector<MObject> kids;
        childSetNodes(nodeObject(master), kids);
        for (const MObject& kid : kids)
        {
            const MString kidName = MFnDependencyNode(kid).name();
            std::vector<int> key;
            if (parseKey(bareName(kidName), key)) migrated[key] = kidName;
        }
    }

    bool any = false;
    for (size_t i = 0; i < bodies.size(); ++i)
        if (body[i] && bodies[i].text != "0") any = true;
    if (!any && migrated.empty())
    {
        MGlobal::displayInfo(MString("[fem] ") + xf + ": every collisionSets is {0}, nothing to migrate (the master stays \"@all\")");
        return MS::kSuccess;
    }

    // Integers of every body: the attribute when it holds something (new authority), else what the migrated sets say
    // (a body of the old layout is in one set per integer)
    for (size_t i = 0; i < bodies.size(); ++i)
    {
        if (!body[i]) continue;
        std::vector<int>& ints = bodies[i].ints;
        if (bodies[i].text == "0" && !migrated.empty())
        {
            ints.clear();
            for (const auto& kv : migrated)
                if (isSetMember(kv.second, bodies[i].setNode)) ints.insert(ints.end(), kv.first.begin(), kv.first.end());
        }
        std::sort(ints.begin(), ints.end());
        ints.erase(std::unique(ints.begin(), ints.end()), ints.end());
    }
    // One class per combination: a body goes to the set of its combination, a body without integer stays in the master
    std::set<std::vector<int>> classes;
    for (size_t i = 0; i < bodies.size(); ++i)
        if (body[i] && !bodies[i].ints.empty()) classes.insert(bodies[i].ints);

    // Checks before any change: the master rule and the migrated sets must be ours (rule made of "+<migrated set>" only)
    const std::string oldRule = MFnDependencyNode(nodeObject(master)).findPlug("collisionRule", false).asString().asChar();
    if (!oldRule.empty() && oldRule != "@all")
    {
        MGlobal::displayError(MString("[fem] -setFromCollisionSets: the master ") + master + " has its own rule (" + oldRule.c_str() + "), nothing changed");
        return MS::kFailure;
    }
    std::map<std::vector<int>, std::string> oldRules;
    for (const auto& kv : migrated)
    {
        const std::string rule = MFnDependencyNode(nodeObject(kv.second)).findPlug("collisionRule", false).asString().asChar();
        oldRules[kv.first] = rule;
        bool ours = !rule.empty();
        size_t pos = 0;
        while (ours && pos < rule.size())
        {
            const size_t start = rule.find_first_not_of(' ', pos);
            if (start == std::string::npos) break;
            const size_t end = std::min(rule.find(' ', start), rule.size());
            std::vector<int> key;
            ours = rule[start] == '+' && parseKey(rule.substr(start + 1, end - start - 1), key);
            pos = end;
        }
        if (!ours)
        {
            MGlobal::displayError(MString("[fem] -setFromCollisionSets: the set ") + kv.second + " is named like a migrated set but has another rule ("
                                  + rule.c_str() + "), rename it; nothing changed");
            return MS::kFailure;
        }
    }

    MStringArray mu;   // undo of this migration, run in reverse
    auto rollback = [&]() { for (int u = (int)mu.length() - 1; u >= 0; --u) MGlobal::executeCommand(mu[u]); };

    // 1. The master stops being the default: nobody collides unless a set says so
    if (!oldRule.empty())
    {
        melExec(MString("setAttr -type \"string\" \"") + master + ".collisionRule\" \"\";");
        mu.append(MString("if (`objExists \"") + master + "\"`) setAttr -type \"string\" \"" + master + ".collisionRule\" " + melQuoted(oldRule) + ";");
    }

    // 2. One set per combination, child of the master
    std::map<std::vector<int>, MString> sets;
    for (const std::vector<int>& key : classes)
    {
        const auto found = migrated.find(key);
        if (found != migrated.end()) { sets[key] = found->second; continue; }
        const MString set = trimResult(melStr(MString("createNode tSet -name \"") + namespacePrefixOf(xf) + keyName(key).c_str() + "\";"));
        if (set.length() == 0)
        {
            rollback();
            MGlobal::displayError("[fem] -setFromCollisionSets: failed to create a tSet");
            return MS::kFailure;
        }
        mu.append(deleteIfExists(set));
        melExec(MString("sets -add \"") + master + "\" \"" + set + "\";");
        connectSetToSolver(&mu, set, sh);
        createdNodes.append(set);
        sets[key] = set;
    }
    // its rule lets it collide with every combination sharing an integer with it (itself included): two bodies collide
    // iff they share an integer, both sides say the same at the same depth
    for (const auto& kv : sets)
    {
        std::string rule;
        for (const auto& other : sets)
            if (collision_sets::share(kv.first, other.first))
                rule += (rule.empty() ? "+" : " +") + bareName(other.second);
        const auto old = oldRules.find(kv.first);
        if (old != oldRules.end() && old->second == rule) continue;
        melExec(MString("setAttr -type \"string\" \"") + kv.second + ".collisionRule\" " + melQuoted(rule) + ";");
        if (old != oldRules.end())
            mu.append(MString("if (`objExists \"") + kv.second + "\"`) setAttr -type \"string\" \"" + kv.second + ".collisionRule\" "
                      + melQuoted(old->second) + ";");
    }
    // memberships: a body is in one set only, the set of its combination (no integer: the master). It leaves the other
    // sets first, so the move never holds it in two sets.
    for (size_t i = 0; i < bodies.size(); ++i)
    {
        if (!body[i]) continue;
        const MString& node = bodies[i].setNode;
        // every tSet holding the body, whatever its tree (a set of the user included)
        std::vector<MObject> holderNodes;
        parentSetNodes(nodeObject(node), holderNodes);
        std::vector<MString> holders;
        for (const MObject& h : holderNodes) holders.push_back(MFnDependencyNode(h).name());
        if (bodies[i].ints.empty())
        {
            // no integer: the master, unless the user put the body in a set of their own (left where it is)
            bool userSet = false;
            for (const MString& h : holders)
            {
                bool known = h == master;
                for (const auto& kv : migrated) known = known || h == kv.second;
                userSet = userSet || !known;
            }
            if (userSet) continue;
        }
        const MString target = bodies[i].ints.empty() ? master : sets[bodies[i].ints];
        for (const MString& h : holders)
        {
            if (h == target) continue;
            melExec(MString("sets -remove \"") + h + "\" \"" + node + "\";");
            mu.append(MString("if (`objExists \"") + h + "\"` && `objExists \"" + node + "\"`) sets -add \"" + h + "\" \"" + node + "\";");
        }
        if (!isSetMember(target, node))
            addMemberToSet(&mu, target, node);
    }
    // a migrated set no combination needs any more is deleted (its undo creates it again, nested and wired)
    for (const auto& kv : migrated)
    {
        if (classes.count(kv.first)) continue;
        const MString set = kv.second;
        // the iSets element the set is wired to: the undo connects it again to the same one (-nextAvailable does not work on oSet)
        MStringArray wiredTo = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + set + ".oSet\"");
        MString connectBack;
        for (unsigned int w = 0; w < wiredTo.length(); ++w)
            if (trimResult(wiredTo[w]).indexW(MString(".iSets[")) >= 0)
                connectBack = MString(" connectAttr \"") + set + ".oSet\" \"" + trimResult(wiredTo[w]) + "\";";
        melExec(deleteIfExists(set));
        mu.append(MString("if (!`objExists \"") + set + "\"`) { createNode tSet -name \"" + set + "\"; setAttr -type \"string\" \"" + set
                  + ".collisionRule\" " + melQuoted(oldRules[kv.first]) + "; sets -add \"" + master + "\" \"" + set + "\";" + connectBack + " }");
    }
    nSetsOut = (int)sets.size();

    // 3. The old attribute is spent: back to "0", out of the channel box
    for (size_t i = 0; i < bodies.size(); ++i)
    {
        const MString plug = bodies[i].node + ".collisionSets";
        if (bodies[i].text != "0")
        {
            melExec(MString("setAttr -type \"string\" \"") + plug + "\" \"0\";");
            mu.append(MString("if (`objExists \"") + bodies[i].node + "\"`) setAttr -type \"string\" \"" + plug + "\" " + melQuoted(bodies[i].text) + ";");
        }
        int inBox = 0;
        MGlobal::executeCommand(MString("getAttr -channelBox \"") + plug + "\"", inBox, false, false);
        if (inBox)
        {
            hideCollisionSets(bodies[i].node);
            mu.append(MString("if (`objExists \"") + bodies[i].node + "\"`) setAttr -channelBox 1 \"" + plug + "\";");
        }
    }

    // 4. Check: the compiled pair matrix must be the sharing matrix of the old integers, for every pair of bodies
    std::string why;
    {
        oz_set_apply::SolverSnapshot after;
        oz_set_apply::snapshotSolver(shapeObj, after);
        if (!after.sets.active)
            why = "the sets do not compile (no active master)";
        else
        {
            const int n = after.sets.result.nBodies;
            std::vector<int> idx((size_t)n, -1);
            for (int a = 0; a < n; ++a)
            {
                idx[(size_t)a] = bodyIndexOfPayload(bodies, xforms, *after.bodies[(size_t)a]);
                if (idx[(size_t)a] < 0) { why = "body " + after.bodies[(size_t)a]->name + " is not a body node of the solver"; break; }
            }
            for (int a = 0; a < n && why.empty(); ++a)
                for (int b = 0; b < n && why.empty(); ++b)
                {
                    if (a == b) continue;
                    const bool expect = collision_sets::share(bodies[(size_t)idx[(size_t)a]].ints, bodies[(size_t)idx[(size_t)b]].ints);
                    const bool got = after.sets.result.pair[(size_t)a * n + b] != 0;
                    if (expect != got)
                        why = "pair " + after.bodies[(size_t)a]->name + " / " + after.bodies[(size_t)b]->name
                              + (expect ? " collides with the integers, not with the sets" : " does not collide with the integers, does with the sets");
                }
        }
    }
    if (!why.empty())
    {
        rollback();
        nSetsOut = 0;
        MGlobal::displayError(MString("[fem] -setFromCollisionSets: check failed (") + why.c_str() + "), nothing changed");
        return MS::kFailure;
    }
    for (unsigned int u = 0; u < mu.length(); ++u) undoCmds.append(mu[u]);
    MGlobal::displayInfo(MString("[fem] ") + xf + ": collisionSets migrated to " + nSetsOut + " set(s) under " + master);
    return MS::kSuccess;
}

// A solver that has no master (a scene from before the sets): the master is created and its bodies put in it. A master
// that only lost its connection is connected again. undoCmds null: file callback, nothing recorded.
MasterRepair createMasterWithBodies(const MString& xf, const MString& sh, MStringArray& createdNodes, MStringArray* undoCmds)
{
    const MasterRepair r = ensureSolverMaster(xf, sh, createdNodes, undoCmds, true);
    if (r != kMasterCreated) return r;
    const MString master = findMaster(sh);
    for (const MigBody& b : solverBodyNodes(sh))
        if (!b.subtissue)
            addMemberToSet(undoCmds, master, b.setNode);
    return r;
}

static bool rebuildMaster(const MString& xf, const MString& sh, MStringArray& createdNodes, int& nMigrated)
{
    nMigrated = 0;
    if (createMasterWithBodies(xf, sh, createdNodes, nullptr) != kMasterCreated) return false;
    MStringArray ignoredUndo;
    migrateCollisionSets(ignoredUndo, xf, sh, nMigrated, createdNodes);
    return true;
}

MStatus repairSets(MStringArray& undoCmds, const MString& solverXform, const MString& solverShape,
                   MStringArray* diagnostics, int& reconnected)
{
    reconnected = 0;
    MStringArray created;
    if (ensureSolverMaster(solverXform, solverShape, created, nullptr, false) == kMasterReconnected)
        ++reconnected;
    // Every set reached through the wired ones and not wired itself joins iSets
    const std::vector<MObject> wired = connectedSetNodes(solverShape);
    std::vector<MObject> all = wired;
    for (size_t i = 0; i < all.size(); ++i)
        childSetNodes(all[i], all);
    for (const MObject& s : all)
    {
        bool isWired = false;
        for (const MObject& w : wired) isWired = isWired || MObjectHandle(w) == MObjectHandle(s);
        if (isWired) continue;
        connectSetToSolver(&undoCmds, MFnDependencyNode(s).name(), solverShape);
        ++reconnected;
    }
    // Meshes of a scene of before the body nodes give way to their body nodes (a mesh could be in several sets)
    TSetNode::s_allowSharedBodies = true;
    const int converted = convertLegacySetMembers(solverShape);
    TSetNode::s_allowSharedBodies = false;
    if (converted > 0)
        MGlobal::displayInfo(MString("[fem] solver ") + solverXform + ": " + converted + " mesh member(s) of the collision sets replaced by their body nodes");
    // One set per body. A body of an old scene in several sets leaves those that are ancestors of another of its sets
    // (the compiler ignored them: same collisions). Still in several sets: the old migration (one set per integer), run
    // again it gives each body the set of its combination of integers (checked, nothing changed if the check fails).
    {
        const std::vector<MObject> sets = reachedSetNodes(solverShape);
        auto isAncestor = [](const MObject& anc, const MObject& s) {
            std::vector<MObject> up;
            parentSetNodes(s, up);
            for (size_t i = 0; i < up.size(); ++i)
            {
                if (MObjectHandle(up[i]) == MObjectHandle(anc)) return true;
                parentSetNodes(up[i], up);
            }
            return false;
        };
        bool shared = false;
        int dropped = 0;
        for (const MigBody& b : solverBodyNodes(solverShape))
        {
            std::vector<MObject> holders;
            for (const MObject& s : sets)
                if (isSetMember(MFnDependencyNode(s).name(), b.setNode)) holders.push_back(s);
            if (holders.size() < 2) continue;
            std::vector<MObject> kept;
            for (const MObject& h : holders)
            {
                bool ancestor = false;
                for (const MObject& g : holders)
                    ancestor = ancestor || (MObjectHandle(g) != MObjectHandle(h) && isAncestor(h, g));
                if (!ancestor) { kept.push_back(h); continue; }
                const MString hName = MFnDependencyNode(h).name();
                melExec(MString("sets -remove \"") + hName + "\" \"" + b.setNode + "\";");
                // the undo lifts the one-set-per-body rule while it runs (FemCommand::undoIt)
                undoCmds.append(MString("if (`objExists \"") + hName + "\"` && `objExists \"" + b.setNode + "\"`) sets -add \""
                                + hName + "\" \"" + b.setNode + "\";");
                ++dropped;
            }
            shared = shared || kept.size() > 1;
        }
        if (dropped > 0)
            MGlobal::displayInfo(MString("[fem] solver ") + solverXform + ": " + dropped + " redundant membership(s) of a parent set removed (one set per body)");
        if (shared)
        {
            int nSets = 0;
            MStringArray created;
            TSetNode::s_allowSharedBodies = true;   // a failed check rolls back to the shared memberships
            migrateCollisionSets(undoCmds, solverXform, solverShape, nSets, created);
            TSetNode::s_allowSharedBodies = false;
        }
    }
    // A body in no set (its set deleted with a plain `delete`) goes back to the master
    const MString master = findMaster(solverShape);
    if (master.length() > 0)
    {
        int orphans = 0;
        for (const MigBody& b : solverBodyNodes(solverShape))
        {
            if (b.subtissue) continue;
            std::vector<MObject> holders;   // any tSet, in the solver tree or not
            parentSetNodes(nodeObject(b.setNode), holders);
            if (!holders.empty()) continue;
            addMemberToSet(&undoCmds, master, b.setNode);
            ++orphans;
        }
        if (orphans > 0)
            MGlobal::displayInfo(MString("[fem] solver ") + solverXform + ": " + orphans + " body(ies) in no collision set put back in " + master);
    }

    if (diagnostics)   // evaluates the bodies: not done by the file callbacks
    {
        oz_set_apply::SolverSnapshot snap;
        oz_set_apply::snapshotSolver(nodeObject(solverShape), snap);
        for (const oz_set_apply::Message& m : snap.sets.messages)
            diagnostics->append(MString(m.severity >= 2 ? "error: " : m.severity == 1 ? "warning: " : "info: ") + m.text.c_str());
    }
    return MS::kSuccess;
}

MStatus createSet(MStringArray& undoCmds, const MString& solverShape, const MString& name, const MString& parent,
                  const MStringArray& objects, MString& setOut, MStringArray& createdNodes)
{
    MString parentSet = parent;
    if (parentSet.length() == 0)
        parentSet = findMaster(solverShape);
    else if (!isTSetNode(nodeObject(parentSet)))
    {
        MGlobal::displayError(MString("[fem] -set: ") + parent + " is not a tSet");
        return MS::kInvalidParameter;
    }

    const std::string given = name.length() > 0 ? name.asChar() : "collisionSet";
    const MString full = given.find(':') == std::string::npos ? namespacePrefixOf(solverShape) + given.c_str() : MString(given.c_str());
    const MString set = trimResult(melStr(MString("createNode tSet -name \"") + full + "\";"));
    if (set.length() == 0)
    {
        MGlobal::displayError("[fem] -set: failed to create the tSet");
        return MS::kFailure;
    }
    undoCmds.append(deleteIfExists(set));
    if (parentSet.length() > 0)
        melExec(MString("sets -add \"") + parentSet + "\" \"" + set + "\";");

    // A mesh stands in the set by its body node; whatever is no simulated body is left out (a solver given to pick the
    // solver silently)
    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        const MString type = nodeTypeOf(objects[i]);
        if (type == "tSolverTransform" || type == "sofaSolverShape") continue;
        const MString body = bodySetNodeOf(objects[i]);
        if (body.length() == 0)
        {
            MGlobal::displayWarning(MString("[fem] -set: ") + objects[i] + " is not a simulated body, not added to " + set);
            continue;
        }
        if (isSetMember(set, body)) continue;
        // a body is in one set only: it moves out of every other set of the solver (the master included)
        for (const MObject& s : reachedSetNodes(solverShape))
        {
            const MString other = MFnDependencyNode(s).name();
            if (other == set || !isSetMember(other, body)) continue;
            melExec(MString("sets -remove \"") + other + "\" \"" + body + "\";");
            undoCmds.append(MString("if (`objExists \"") + other + "\"` && `objExists \"" + body + "\"`) sets -add \""
                            + other + "\" \"" + body + "\";");
        }
        addMemberToSet(&undoCmds, set, body);   // undone first: the body leaves the new set before going back
    }
    connectSetToSolver(&undoCmds, set, solverShape);
    createdNodes.append(set);
    setOut = set;
    return MS::kSuccess;
}

// ---- tAttributeOverride (docs/theory/overrides_and_probes.rst) ----

MStatus createAttributeOverride(MStringArray& undoCmds, const MString& solverShape, const MString& name,
                                MString& nodeOut, MStringArray& createdNodes)
{
    const std::string given = name.length() > 0 ? name.asChar() : "attributeOverride";
    const MString full = given.find(':') == std::string::npos ? namespacePrefixOf(solverShape) + given.c_str() : MString(given.c_str());
    const MString node = trimResult(melStr(MString("createNode tAttributeOverride -name \"") + full + "\";"));
    if (node.length() == 0)
    {
        MGlobal::displayError("[fem] -attributeOverride: failed to create the tAttributeOverride");
        return MS::kFailure;
    }
    undoCmds.append(deleteIfExists(node));
    int idx = 0;
    connectNextFree(node, "oOverride", solverShape, "iOverrides", &idx);
    undoCmds.append(MString("catchQuiet(`removeMultiInstance -break true \"") + solverShape + ".iOverrides[" + idx + "]\"`);");
    createdNodes.append(node);
    nodeOut = node;
    return MS::kSuccess;
}

static MStatus checkOverrideNode(const MString& node, const MString& spec, int& id)
{
    if (!nodeObject(node).isNull() && nodeTypeOf(node) == "tAttributeOverride")
    {
        id = oz_override::attrIdFromSpec(spec.asChar());
        if (id >= 0) return MS::kSuccess;
        std::string valid;
        for (int i = 0; i < oz_override::kAttrCount; ++i)
            valid += std::string(i ? ", " : "") + oz_override::attrInfo(i).nodeType + "." + oz_override::attrInfo(i).longName;
        MGlobal::displayError(MString("[fem] -attr: '") + spec + "' is not an overridable attribute. Valid: " + valid.c_str());
        return MS::kInvalidParameter;
    }
    MGlobal::displayError(MString("[fem] ") + node + " is not a tAttributeOverride");
    return MS::kInvalidParameter;
}

// addAttr command of the dynamic attribute of a row: a lower bound at 0 or above is hard (the node attribute has it), the
// others and the upper bound of a soft row are soft limits (slider range only)
static MString addOverrideAttrCmd(const oz_override::AttrInfo& info, const MString& dyn, const MString& node)
{
    MString cmd = MString("addAttr -ln \"") + dyn + "\" -at double -k true -dv " + info.def;
    if (info.lo >= 0.0) cmd += MString(" -min ") + info.lo;
    else                cmd += MString(" -smn ") + info.lo;
    if (info.hard)      cmd += MString(" -max ") + info.hi;
    else                cmd += MString(" -smx ") + info.hi;
    return cmd + " \"" + node + "\";";
}

MStatus setOverrideAttr(MStringArray& undoCmds, const MString& node, const MString& spec, bool hasValue, double value,
                        double& finalValue)
{
    int id = -1;
    MStatus s = checkOverrideNode(node, spec, id);
    if (s != MS::kSuccess) return s;
    const oz_override::AttrInfo& info = oz_override::attrInfo(id);
    const MString dyn = oz_override::dynamicName(id).c_str();
    const MString plug = node + "." + dyn;
    const MObject nodeObj = nodeObject(node);
    const MFnDependencyNode fn(nodeObj);
    const bool exists = fn.hasAttribute(dyn);
    double oldValue = info.def;
    if (!exists)
    {
        melExec(addOverrideAttrCmd(info, dyn, node));
        melExec(MString("setAttr -e -channelBox true \"") + plug + "\";");
        undoCmds.append(MString("if (`objExists \"") + plug + "\"`) { deleteAttr \"" + plug + "\"; dgdirty \"" + node + "\"; }");
        melExec(MString("dgdirty \"") + node + "\";");
    }
    else
        oldValue = MPlug(nodeObj, fn.attribute(dyn)).asDouble();
    finalValue = hasValue ? value : oldValue;
    if (hasValue || !exists)
    {
        melExec(MString("setAttr \"") + plug + "\" " + finalValue + ";");
        if (exists)
            undoCmds.append(MString("if (`objExists \"") + plug + "\"`) setAttr \"" + plug + "\" " + oldValue + ";");
    }
    return MS::kSuccess;
}

MStatus removeOverrideAttr(MStringArray& undoCmds, const MString& node, const MString& spec)
{
    int id = -1;
    MStatus s = checkOverrideNode(node, spec, id);
    if (s != MS::kSuccess) return s;
    const oz_override::AttrInfo& info = oz_override::attrInfo(id);
    const MString dyn = oz_override::dynamicName(id).c_str();
    const MObject nodeObj = nodeObject(node);
    const MFnDependencyNode fn(nodeObj);
    if (!fn.hasAttribute(dyn))
    {
        MGlobal::displayWarning(MString("[fem] ") + node + " has no " + dyn + ": nothing to remove");
        return MS::kSuccess;
    }
    const MString plug = node + "." + dyn;
    const double oldValue = MPlug(nodeObj, fn.attribute(dyn)).asDouble();
    melExec(MString("deleteAttr \"") + plug + "\";");
    melExec(MString("dgdirty \"") + node + "\";");
    // undo: the same attribute again, with its value (the animation on it is not restored)
    undoCmds.append(MString("if (`objExists \"") + node + "\"` && !`attributeExists \"" + dyn + "\" \"" + node + "\"`) { "
                    + addOverrideAttrCmd(info, dyn, node) + " setAttr -e -channelBox true \"" + plug + "\"; setAttr \"" + plug + "\" "
                    + oldValue + "; dgdirty \"" + node + "\"; }");
    return MS::kSuccess;
}

// ---- tOverrideController (docs/theory/overrides_and_probes.rst) ----

static MString fullPathOf(const MObject& o)
{
    return o.hasFn(MFn::kDagNode) ? MFnDagNode(o).fullPathName() : MFnDependencyNode(o).name();
}

// The tOverrideController under the solver transform, null when none
static MObject overrideControllerOf(const MString& xf)
{
    MStringArray c = melStrArr(MString("listRelatives -allDescendents -type tOverrideController -fullPath \"") + xf + "\"");
    return c.length() > 0 ? nodeObject(trimResult(c[0])) : MObject::kNullObj;
}

// Transform of the tSolverRunup of the solver (full path), "" when none
static MString runupTransformOf(const MString& xf)
{
    MStringArray r = melStrArr(MString("listRelatives -allDescendents -type tSolverRunup -fullPath \"") + xf + "\"");
    if (r.length() == 0) return MString();
    MStringArray p = melStrArr(MString("listRelatives -parent -fullPath \"") + trimResult(r[0]) + "\"");
    return p.length() > 0 ? trimResult(p[0]) : MString();
}

MStatus ensureOverrideController(MStringArray& undoCmds, const MString& solverXform, const MString& solverShape,
                                 MString& ctrlOut, MStringArray& createdNodes)
{
    const MObject existing = overrideControllerOf(solverXform);
    if (!existing.isNull())
    {
        ctrlOut = fullPathOf(existing);
        return MS::kSuccess;
    }
    // Under the transform of the tSolverRunup (recreated when the solver lost it), else under the solver transform
    MString parent = runupTransformOf(solverXform);
    if (parent.length() == 0)
    {
        // undo: the runup created here goes; one connected again is disconnected
        const unsigned int before = createdNodes.length();
        const bool changed = ensureSolverRunup(solverXform, solverShape, createdNodes);
        for (unsigned int i = before; i < createdNodes.length(); ++i) undoCmds.append(deleteIfExists(createdNodes[i]));
        if (changed && createdNodes.length() == before)
            undoCmds.append(MString("string $u[] = `listConnections -plugs 1 -source 1 -destination 0 \"") + solverShape
                            + ".iRunup\"`; if (size($u) > 0) disconnectAttr $u[0] \"" + solverShape + ".iRunup\";");
        parent = runupTransformOf(solverXform);
    }
    if (parent.length() == 0) parent = solverXform;
    const MString name = leafName(solverXform) + "OverrideCtrl";
    MString cxf = trimResult(melStr(MString("createNode transform -name \"") + name + "\" -parent \"" + parent + "\";"));
    if (cxf.length() == 0)
    {
        MGlobal::displayError("[fem] -overrideController: failed to create the controller transform");
        return MS::kFailure;
    }
    MStringArray longName = melStrArr(MString("ls -long \"") + cxf + "\"");
    if (longName.length() > 0) cxf = trimResult(longName[0]);
    undoCmds.append(deleteIfExists(cxf));
    const MString shape = trimResult(melStr(MString("createNode tOverrideController -name \"") + name + "Shape\" -parent \"" + cxf + "\";"));
    if (shape.length() == 0)
    {
        MGlobal::displayError("[fem] -overrideController: failed to create the tOverrideController");
        return MS::kFailure;
    }
    createdNodes.append(cxf);
    ctrlOut = cxf + "|" + shape;
    return MS::kSuccess;
}

// Solver (transform, shape) an override is wired to (oOverride -> iOverrides[k])
static bool solverOfOverride(const MString& node, MString& xf, MString& sh)
{
    MStringArray d = melStrArr(MString("listConnections -source false -destination true -shapes true -type sofaSolverShape \"") + node + ".oOverride\"");
    if (d.length() == 0) return false;
    MStringArray s = melStrArr(MString("ls -long \"") + trimResult(d[0]) + "\"");
    sh = s.length() > 0 ? trimResult(s[0]) : trimResult(d[0]);
    MStringArray p = melStrArr(MString("listRelatives -parent -fullPath \"") + sh + "\"");
    if (p.length() == 0) return false;
    xf = trimResult(p[0]);
    return true;
}

// First source of a plug (null plug when none)
static MPlug sourceOf(const MPlug& plug)
{
    MPlugArray srcs;
    plug.connectedTo(srcs, true, false);
    return srcs.length() > 0 ? srcs[0] : MPlug();
}

MStatus connectOverride(MStringArray& undoCmds, const MString& node, MString& aliasOut, MStringArray& createdNodes)
{
    const MObject ov = nodeObject(node);
    if (ov.isNull() || MFnDependencyNode(ov).typeId() != TAttributeOverrideNode::typeId)
    {
        MGlobal::displayError(MString("[fem] -overrideConnect: ") + node + " is not a tAttributeOverride");
        return MS::kInvalidParameter;
    }
    MString xf, sh;
    if (!solverOfOverride(node, xf, sh))
    {
        MGlobal::displayError(MString("[fem] -overrideConnect: ") + node + " is not wired to a solver (iOverrides)");
        return MS::kInvalidParameter;
    }
    MPlug weight(ov, TAttributeOverrideNode::aWeight);

    // What drives the weight now: nothing, a curve (moved to the controller), the controller (reconnect), else refused
    const MPlug src = sourceOf(weight);
    const bool hasCurve = !src.isNull() && src.node().hasFn(MFn::kAnimCurve);
    MObject ctrlObj = overrideControllerOf(xf);
    int idx = ctrlObj.isNull() ? -1 : oz_override_controller::elementOf(ctrlObj, ov);
    if (!src.isNull() && !hasCurve)
    {
        const bool fromController = !ctrlObj.isNull() && src.node() == ctrlObj && src.attribute() == TOverrideControllerNode::aOverrideWeight;
        if (fromController)
        {
            aliasOut = idx >= 0 ? MString(oz_override_controller::aliasOf(ctrlObj, (unsigned int)idx).c_str()) : MString();
            return MS::kSuccess;   // already driven by the controller
        }
        MGlobal::displayError(MString("[fem] -overrideConnect: ") + node + ".weight is already driven by " + src.name() + ": break that connection first");
        return MS::kInvalidParameter;
    }
    if (hasCurve && idx >= 0)
    {
        const MPlug el = MPlug(ctrlObj, TOverrideControllerNode::aOverrideWeight).elementByLogicalIndex((unsigned int)idx);
        if (!sourceOf(el).isNull())
        {
            MGlobal::displayError(MString("[fem] -overrideConnect: ") + node + ".weight and its controller element both have animation: delete one of them");
            return MS::kInvalidParameter;
        }
    }

    MString ctrl;
    MStatus st = ensureOverrideController(undoCmds, xf, sh, ctrl, createdNodes);
    if (st != MS::kSuccess) return st;
    ctrlObj = nodeObject(ctrl);

    if (idx < 0)
    {
        // New element: value of the weight, owner (message), alias. The animation of the weight moves onto it below.
        idx = nextFreeIndex(ctrl, "overrideWeight");
        const MString el = ctrl + ".overrideWeight[" + idx + "]";
        const MString owner = ctrl + ".overrideNode[" + idx + "]";
        melExec(MString("setAttr \"") + el + "\" " + weight.asDouble() + ";");
        melExec(MString("connectAttr -f \"") + node + ".message\" \"" + owner + "\";");
        undoCmds.append(MString("catchQuiet(`removeMultiInstance -break true \"") + owner + "\"`); catchQuiet(`removeMultiInstance -break true \""
                        + el + "\"`);");
        const std::string alias = oz_override_controller::uniqueAlias(
            ctrlObj, oz_override_controller::aliasBase(MFnDependencyNode(ov).name().asChar()), UINT_MAX);
        melExec(MString("aliasAttr \"") + alias.c_str() + "\" \"" + el + "\";");
        undoCmds.append(MString("catchQuiet(`aliasAttr -remove \"") + ctrl + "." + alias.c_str() + "\"`);");
    }
    const MString el = ctrl + ".overrideWeight[" + idx + "]";

    if (hasCurve)
    {
        // The animation of the weight moves to the element: nothing is lost, and the keys are edited on the controller
        const MString curve = src.name();
        melExec(MString("disconnectAttr \"") + curve + "\" \"" + node + ".weight\";");
        melExec(MString("connectAttr \"") + curve + "\" \"" + el + "\";");
        undoCmds.append(MString("if (`objExists \"") + node + "\"`) { catchQuiet(`disconnectAttr \"" + curve + "\" \"" + el
                        + "\"`); catchQuiet(`connectAttr \"" + curve + "\" \"" + node + ".weight\"`); }");
    }
    melExec(MString("connectAttr -f \"") + el + "\" \"" + node + ".weight\";");
    undoCmds.append(MString("if (`objExists \"") + node + "\"`) catchQuiet(`disconnectAttr \"" + el + "\" \"" + node + ".weight\"`);");
    aliasOut = oz_override_controller::aliasOf(ctrlObj, (unsigned int)idx).c_str();
    return MS::kSuccess;
}

MStatus disconnectOverride(MStringArray& undoCmds, const MString& node)
{
    const MObject ov = nodeObject(node);
    if (ov.isNull() || MFnDependencyNode(ov).typeId() != TAttributeOverrideNode::typeId)
    {
        MGlobal::displayError(MString("[fem] -overrideDisconnect: ") + node + " is not a tAttributeOverride");
        return MS::kInvalidParameter;
    }
    MPlug weight(ov, TAttributeOverrideNode::aWeight);
    const MPlug src = sourceOf(weight);
    if (src.isNull() || src.attribute() != TOverrideControllerNode::aOverrideWeight)
    {
        MGlobal::displayWarning(MString("[fem] -overrideDisconnect: ") + node + ".weight is not driven by a controller");
        return MS::kSuccess;
    }
    const MString el = fullPathOf(src.node()) + ".overrideWeight[" + src.logicalIndex() + "]";
    // The element keeps its value, alias and animation; the weight keeps the value it has now
    const double value = weight.asDouble();
    melExec(MString("disconnectAttr \"") + el + "\" \"" + node + ".weight\";");
    melExec(MString("setAttr \"") + node + ".weight\" " + value + ";");
    undoCmds.append(MString("if (`objExists \"") + node + "\"`) catchQuiet(`connectAttr -f \"" + el + "\" \"" + node + ".weight\"`);");
    return MS::kSuccess;
}

// A double as MEL text with every digit (a setAttr of a bind must round trip)
static std::string melNum(double v)
{
    std::ostringstream os;
    os << std::setprecision(17) << v;
    return os.str();
}

// ---- tDampingProbe (docs/theory/overrides_and_probes.rst) ----

// The tDampingProbe shape of a probe name (its transform, or the shape itself)
static MObject probeShapeOf(const MString& name)
{
    const MObject obj = nodeObject(name);
    if (obj.isNull()) return MObject::kNullObj;
    if (MFnDependencyNode(obj).typeId() == TDampingProbeNode::typeId) return obj;
    if (obj.hasFn(MFn::kDagNode))
    {
        MFnDagNode dag(obj);
        for (unsigned int i = 0; i < dag.childCount(); ++i)
        {
            const MObject c = dag.child(i);
            if (MFnDependencyNode(c).typeId() == TDampingProbeNode::typeId) return c;
        }
    }
    return MObject::kNullObj;
}

// Closest point of the bone to a world position, as the bind of a probe (the three vertices of the triangle, barycentric)
static bool bindOnBone(const MDagPath& meshShape, const MPoint& worldPoint, int verts[3], double bary[3])
{
    MFnMesh fn(meshShape);
    MPointArray pts;
    if (fn.getPoints(pts, MSpace::kWorld) != MS::kSuccess || pts.length() == 0) return false;
    std::vector<double>  flatPts;
    std::vector<int32_t> flatTris;
    oz_bone_anchor::flattenPoints(pts, flatPts);
    if (!oz_bone_anchor::boneTriangles(fn, flatPts, nullptr, flatTris)) return false;
    int32_t v[3];
    if (!oz_bone_anchor::closest(flatPts, flatTris, worldPoint, v, bary)) return false;
    for (int i = 0; i < 3; ++i) verts[i] = v[i];
    return true;
}

// The bind of a probe: the vertices of the bound triangle (the legacy index is cleared), barycentric point, offset
static void setProbeBind(const MString& shape, const int verts[3], const double bary[3], const double off[3])
{
    melExec(MString("setAttr \"") + shape + ".bindTriangle\" -1;");
    melExec(MString("setAttr \"") + shape + ".bindTriangleVertices\" " + verts[0] + " " + verts[1] + " " + verts[2] + ";");
    melExec(MString("setAttr \"") + shape + ".bindBary\" -type double3 " + melNum(bary[0]).c_str() + " " + melNum(bary[1]).c_str() + " "
            + melNum(bary[2]).c_str() + ";");
    melExec(MString("setAttr \"") + shape + ".bindOffset\" -type double3 " + melNum(off[0]).c_str() + " " + melNum(off[1]).c_str() + " "
            + melNum(off[2]).c_str() + ";");
}

MStatus createDampingProbe(MStringArray& undoCmds, const MString& solverXform, const MString& solverShape, const MString& name,
                           const MDagPath& boneMesh, const MPoint& worldPoint, MString& nodeOut, MStringArray& createdNodes)
{
    MDagPath meshShape = boneMesh;
    if (!meshShape.node().hasFn(MFn::kMesh)) meshShape.extendToShape();
    if (!meshShape.node().hasFn(MFn::kMesh))
    {
        MGlobal::displayError("[fem] -dampingProbe: the bone is not a polygon mesh");
        return MS::kInvalidParameter;
    }
    int verts[3] = {-1, -1, -1};
    double bary[3] = {1.0, 0.0, 0.0};
    if (!oz_bone_anchor::available())
    {
        MGlobal::displayError("[fem] -dampingProbe: OzSim.dll 0.29 is required (not loaded)");
        return MS::kFailure;
    }
    if (!bindOnBone(meshShape, worldPoint, verts, bary))
    {
        MGlobal::displayError("[fem] -dampingProbe: no bone point found");
        return MS::kFailure;
    }

    const std::string given = name.length() > 0 ? name.asChar() : "dampingProbe";
    const MString full = given.find(':') == std::string::npos ? namespacePrefixOf(solverShape) + given.c_str() : MString(given.c_str());
    // Like the tRivetLocator: the transform at the world root follows the bone point through oAnchorMatrix -> offsetParentMatrix
    const MString xf = trimResult(melStr(MString("createNode transform -name \"") + full + "\";"));
    if (xf.length() == 0)
    {
        MGlobal::displayError("[fem] -dampingProbe: failed to create the transform");
        return MS::kFailure;
    }
    const MString shape = trimResult(melStr(MString("createNode tDampingProbe -name \"") + xf + "Shape\" -parent \"" + xf + "\";"));
    if (shape.length() == 0)
    {
        melExec(MString("delete \"") + xf + "\";");
        MGlobal::displayError("[fem] -dampingProbe: failed to create the tDampingProbe");
        return MS::kFailure;
    }
    undoCmds.append(deleteIfExists(xf));

    melExec(MString("connectAttr -f \"") + meshShape.fullPathName() + ".worldMesh[0]\" \"" + shape + ".boneMesh\";");
    melExec(MString("connectAttr -f time1.outTime \"") + shape + ".time\";");
    melExec(MString("connectAttr -f \"") + solverXform + ".startFrame\" \"" + shape + ".startFrame\";");
    melExec(MString("connectAttr -f \"") + solverXform + ".worldMatrix[0]\" \"" + shape + ".iSolverMatrix\";");
    melExec(MString("connectAttr -f \"") + solverXform + ".worldScale\" \"" + shape + ".iWorldScale\";");
    const double off[3] = {0.0, 0.0, 0.0};
    setProbeBind(shape, verts, bary, off);
    melExec(MString("connectAttr -f \"") + shape + ".oAnchorMatrix\" \"" + xf + ".offsetParentMatrix\";");
    int idx = 0;
    connectNextFree(shape, "oProbe", solverShape, "iProbes", &idx);
    undoCmds.append(MString("catchQuiet(`removeMultiInstance -break true \"") + solverShape + ".iProbes[" + idx + "]\"`);");

    createdNodes.append(xf);
    nodeOut = xf;
    FEM_LOG(std::string("[FemBuilder] damping probe ") + xf.asChar() + " tri=" + std::to_string(verts[0]) + "," + std::to_string(verts[1]) + "," + std::to_string(verts[2]));
    return MS::kSuccess;
}

MStatus bindDampingProbe(MStringArray& undoCmds, const MString& probe, const MDagPath* boneMesh, const MPoint* worldPoint)
{
    const MObject shapeObj = probeShapeOf(probe);
    if (shapeObj.isNull())
    {
        MGlobal::displayError(MString("[fem] ") + probe + " is not a tDampingProbe");
        return MS::kInvalidParameter;
    }
    MFnDependencyNode fn(shapeObj);
    const MString shape = MFnDagNode(shapeObj).fullPathName();

    // The bone: the one given, else the one wired
    MDagPath meshShape;
    MString oldSrc;
    {
        MPlugArray src;
        fn.findPlug("boneMesh", false).connectedTo(src, true, false);
        if (src.length() > 0)
        {
            MDagPath::getAPathTo(src[0].node(), meshShape);
            oldSrc = meshShape.fullPathName() + ".worldMesh[0]";
        }
    }
    if (boneMesh)
    {
        meshShape = *boneMesh;
        if (!meshShape.node().hasFn(MFn::kMesh)) meshShape.extendToShape();
    }
    if (!meshShape.isValid() || !meshShape.node().hasFn(MFn::kMesh))
    {
        MGlobal::displayError(MString("[fem] -probeBind: no bone mesh for ") + probe);
        return MS::kInvalidParameter;
    }

    // The point: the one given, else where the probe is now
    MPoint wp;
    if (worldPoint) wp = *worldPoint;
    else
    {
        const MPlug am = fn.findPlug("oAnchorMatrix", false);
        MFnMatrixData fm(am.asMObject());
        const MMatrix m = fm.matrix();
        wp = MPoint(m[3][0], m[3][1], m[3][2]);
    }
    int verts[3] = {-1, -1, -1};
    double bary[3] = {1.0, 0.0, 0.0};
    if (!oz_bone_anchor::available())
    {
        MGlobal::displayError("[fem] -probeBind: OzSim.dll 0.29 is required (not loaded)");
        return MS::kFailure;
    }
    if (!bindOnBone(meshShape, wp, verts, bary))
    {
        MGlobal::displayError("[fem] -probeBind: no bone point found");
        return MS::kFailure;
    }

    // undo: the previous bind and bone
    {
        const int oldTri = fn.findPlug("bindTriangle", false).asInt();
        MPlug pv = fn.findPlug("bindTriangleVertices", false);
        MPlug pb = fn.findPlug("bindBary", false), po = fn.findPlug("bindOffset", false);
        MString cmd = MString("if (`objExists \"") + shape + "\"`) { ";
        if (oldSrc.length() > 0)
            cmd += MString("connectAttr -f \"") + oldSrc + "\" \"" + shape + ".boneMesh\"; ";
        else   // no bone before: the one wired below goes
            cmd += MString("string $u[] = `listConnections -plugs 1 -source 1 -destination 0 \"") + shape + ".boneMesh\"`; "
                   "if (size($u) > 0) disconnectAttr $u[0] \"" + shape + ".boneMesh\"; ";
        cmd += MString("setAttr \"") + shape + ".bindTriangle\" " + oldTri + "; "
             + "setAttr \"" + shape + ".bindTriangleVertices\" " + pv.child(0).asInt() + " " + pv.child(1).asInt() + " " + pv.child(2).asInt() + "; "
             + "setAttr \"" + shape + ".bindBary\" -type double3 " + melNum(pb.child(0).asDouble()).c_str() + " " + melNum(pb.child(1).asDouble()).c_str() + " " + melNum(pb.child(2).asDouble()).c_str() + "; "
             + "setAttr \"" + shape + ".bindOffset\" -type double3 " + melNum(po.child(0).asDouble()).c_str() + " " + melNum(po.child(1).asDouble()).c_str() + " " + melNum(po.child(2).asDouble()).c_str() + "; }";
        undoCmds.append(cmd);
    }
    if (boneMesh)
        melExec(MString("connectAttr -f \"") + meshShape.fullPathName() + ".worldMesh[0]\" \"" + shape + ".boneMesh\";");
    const double off[3] = {0.0, 0.0, 0.0};
    setProbeBind(shape, verts, bary, off);
    if (TDampingProbeNode* node = dynamic_cast<TDampingProbeNode*>(fn.userNode())) node->flushCache();
    return MS::kSuccess;
}

MStatus calibrateDampingProbe(MStringArray& undoCmds, const MString& probe, int first, int last, MDoubleArray& result)
{
    const MObject shapeObj = probeShapeOf(probe);
    if (shapeObj.isNull())
    {
        MGlobal::displayError(MString("[fem] ") + probe + " is not a tDampingProbe");
        return MS::kInvalidParameter;
    }
    MFnDependencyNode fn(shapeObj);
    TDampingProbeNode* node = dynamic_cast<TDampingProbeNode*>(fn.userNode());
    std::vector<double> m;
    if (!node || !node->sampleMeasure(first, last, m) || m.empty())
    {
        if (last < first)
            MGlobal::displayError(MString("[fem] -probeCalibrate: empty frame range ") + first + " - " + last);
        else
            MGlobal::displayError(MString("[fem] -probeCalibrate: no measure over frames ") + first + " - " + last
                                  + " (the OzSim.dll control tool is unavailable)");
        return MS::kInvalidParameter;
    }
    std::vector<double> sorted = m;
    std::sort(sorted.begin(), sorted.end());
    const double mn = sorted.front(), mx = sorted.back();
    const double med = sorted.size() % 2 ? sorted[sorted.size() / 2] : 0.5 * (sorted[sorted.size() / 2 - 1] + sorted[sorted.size() / 2]);

    const MString shape = MFnDagNode(shapeObj).fullPathName();
    const double oldMin = fn.findPlug("thresholdMin", false).asDouble();
    const double oldMax = fn.findPlug("thresholdMax", false).asDouble();
    undoCmds.append(MString("if (`objExists \"") + shape + "\"`) { setAttr \"" + shape + ".thresholdMin\" " + oldMin
                    + "; setAttr \"" + shape + ".thresholdMax\" " + oldMax + "; }");
    melExec(MString("setAttr \"") + shape + ".thresholdMax\" " + mx + ";");
    melExec(MString("setAttr \"") + shape + ".thresholdMin\" " + med + ";");

    const int mode = fn.findPlug("mode", false).asShort();
    MGlobal::displayInfo(MString("[fem] ") + probe + " calibrated on frames " + first + "-" + last + " (" + (mode == 1 ? "velocity m/s" : "acceleration m/s^2")
                         + "): min " + mn + ", median " + med + ", max " + mx + " -> thresholdMin " + med + ", thresholdMax " + mx);
    result.clear();
    result.append(mn); result.append(med); result.append(mx);
    return MS::kSuccess;
}

// Disconnect what drives a tRestShape (weights, envelope, penalty): remapValue / animCurve / tLineOfAction
// outputs must survive the deletion of the node.
static void freeRestShapeDrivers(const MString& node)
{
    std::vector<MString> dstPlugs;
    dstPlugs.push_back(node + ".envelope");
    dstPlugs.push_back(node + ".surfacePenalty");
    dstPlugs.push_back(node + ".surfacePenaltyExp");
    MSelectionList sl;
    if (sl.add(node) == MS::kSuccess)
    {
        MObject obj;
        sl.getDependNode(0, obj);
        MPlug wArr = MFnDependencyNode(obj).findPlug("targetWeight", false);
        for (unsigned int i = 0; i < wArr.numElements(); ++i)
            dstPlugs.push_back(node + ".targetWeight[" + (int)wArr.elementByPhysicalIndex(i).logicalIndex() + "]");
    }
    for (const MString& dst : dstPlugs)
    {
        const MString src = melStr(MString("connectionInfo -sourceFromDestination \"") + dst + "\"");
        if (src.length() > 0)
            melExec(MString("disconnectAttr \"") + src + "\" \"" + dst + "\";");
    }
}

// Set tEmbedder.tissueIndex[slot] for every slot of every embedder of this solver (the fallback of tissueOzId[slot], connected
// by the Oz id pass at the end of the command: embedderIdLinksToMake).
// Solver shapes emit SolverOutput::tissues in solverShape.iGeo order, colliders (tBone) skipped:
// the rank of a tissue is recomputed from that order, so it stays right after a removal.
static void refreshEmbedderTissueIndices(const MString& solverShape)
{
    MSelectionList sl;
    if (sl.add(solverShape) != MS::kSuccess) return;
    MObject solverObj;
    sl.getDependNode(0, solverObj);

    std::map<std::string, int> rankOfTGeo;
    {
        MPlug arr = MFnDependencyNode(solverObj).findPlug("iGeo", false);
        int rank = 0;
        for (unsigned int i = 0; i < arr.numElements(); ++i)
        {
            MPlugArray src;
            arr.elementByPhysicalIndex(i).connectedTo(src, true, false);
            if (src.length() == 0) continue;
            MFnDependencyNode fnSrc(src[0].node());
            if (fnSrc.typeName() == "tBone") continue;
            rankOfTGeo[payloadRootTGeo(fnSrc.name()).asChar()] = rank++;
        }
    }

    MStringArray embs = melStrArr(MString("listConnections -type tEmbedder -source false -destination true \"") + solverShape + ".oSolved\"");
    for (unsigned int e = 0; e < embs.length(); ++e)
    {
        const MString emb = trimResult(embs[e]);
        MSelectionList esl;
        if (esl.add(emb) != MS::kSuccess) continue;
        MObject embObj;
        esl.getDependNode(0, embObj);
        MPlug outArr = MFnDependencyNode(embObj).findPlug("outputGeometry", false);
        for (unsigned int i = 0; i < outArr.numElements(); ++i)
        {
            MPlug outPlug = outArr.elementByPhysicalIndex(i);
            MPlugArray dsts;
            outPlug.connectedTo(dsts, false, true);
            if (dsts.length() == 0 || !dsts[0].node().hasFn(MFn::kDagNode)) continue;
            MFnDagNode fnShape(dsts[0].node());
            MFnDagNode fnXform(fnShape.parent(0));
            const auto it = rankOfTGeo.find(findTGeoOf(fnXform.fullPathName()).asChar());
            if (it == rankOfTGeo.end())
            {
                MGlobal::displayWarning(MString("[fem] embedder slot without tissue: ") + outPlug.name());
                continue;
            }
            melExec(MString("setAttr \"") + emb + ".tissueIndex[" + (int)outPlug.logicalIndex() + "]\" " + it->second + ";");
        }
    }
}

// (tGeo.ozId, tEmbedder.tissueOzId[slot]) connections missing on the embedders of the scene: every slot with a mesh whose
// tissueOzId is not connected yet (new slot, scene saved before the ids). A connected slot is left as it is (made by this pass,
// broken with its slot). A referenced embedder is skipped (the connection would be a reference edit): it keeps tissueIndex until
// its asset is repaired in its own file.
std::vector<std::pair<MPlug, MPlug>> embedderIdLinksToMake()
{
    std::vector<std::pair<MPlug, MPlug>> links;
    for (MItDependencyNodes it(MFn::kPluginDeformerNode); !it.isDone(); it.next())
    {
        MFnDependencyNode fnEmb(it.thisNode());
        if (fnEmb.typeId() != TEmbedderNode::typeId || fnEmb.isFromReferencedFile()) continue;
        MPlug outArr = fnEmb.findPlug("outputGeometry", false);
        MPlug idArr  = fnEmb.findPlug(TEmbedderNode::aTissueOzId, false);
        for (unsigned int i = 0; i < outArr.numElements(); ++i)
        {
            const MPlug outPlug = outArr.elementByPhysicalIndex(i);
            const MPlug dst = idArr.elementByLogicalIndex(outPlug.logicalIndex());
            MPlugArray up, dsts;
            if (dst.connectedTo(up, true, false) && up.length() > 0) continue;
            outPlug.connectedTo(dsts, false, true);
            if (dsts.length() == 0 || !dsts[0].node().hasFn(MFn::kDagNode)) continue;
            MFnDagNode fnShape(dsts[0].node());
            MFnDagNode fnXform(fnShape.parent(0));
            const MString tgeo = findTGeoOf(fnXform.fullPathName());
            MSelectionList sl;
            MObject geo;
            if (tgeo.length() == 0 || sl.add(tgeo) != MS::kSuccess || sl.getDependNode(0, geo) != MS::kSuccess) continue;
            links.emplace_back(MPlug(geo, TGeoNode::aOzId), dst);
        }
    }
    return links;
}

// -----------------------------------------------------------------------
// addAttachment
// Multi-mesh architecture: tAttachment applied on src AND tgt simultaneously.
// iGeo1Data = tGeo_src.oGeo (rest pose source)
// iGeo2     = tGeo_tgt.oGeo (rest pose target)
// outputGeometry[0] → chain tail source (or inMesh for a bone)
// outputGeometry[1] → chain tail target (or inMesh for a bone)
// -----------------------------------------------------------------------

// An attachment given a SOURCE mesh of a multi-mesh body (fat inner / outer, fem -tissue -parts) acts on the sim mesh,
// with its map initialised to 1 on the range of that source and 0 on the others (the other meshes of the body are not
// attached / refuse). The map can then be repainted on the sim mesh.
static void restrictAttachmentToPart(const MString& att, int geometry, const MString& tpart, int partIndex)
{
    MSelectionList sl;
    MObject obj;
    if (sl.add(tpart) != MS::kSuccess || sl.getDependNode(0, obj) != MS::kSuccess) return;
    const MIntArray counts = intArrayOf(MFnDependencyNode(obj), "partCounts");
    if (partIndex < 0 || (unsigned int)partIndex >= counts.length()) return;
    int total = 0, offset = 0;
    for (unsigned int i = 0; i < counts.length(); ++i)
    {
        if ((int)i < partIndex) offset += counts[i];
        total += counts[i];
    }
    if (total <= 0) return;
    std::string values;
    values.reserve((size_t)total * 2);
    for (int v = 0; v < total; ++v) values += (v >= offset && v < offset + counts[(unsigned int)partIndex]) ? " 1" : " 0";
    melExec(MString("setAttr -s ") + total + " \"" + att + ".weightList[" + geometry + "].weights[0:" + (total - 1) + "]\""
            + values.c_str() + ";");
}

// The tBone fed by a mesh shape (shape.worldMesh[0]) that feeds this solver shape: a mesh can be a bone of several solvers.
// `others` is set when the mesh has tBones but none of this solver. listConnections -shapes true: without it the
// transform of the solver shape comes back.
static MString boneOfSolver(const MString& meshShape, const MString& solverShape, bool* others = nullptr)
{
    auto longOf = [](const MString& n)
    {
        MStringArray l = melStrArr(MString("ls -long \"") + n + "\"");
        return l.length() > 0 ? trimResult(l[0]) : n;
    };
    const MString solverLong = longOf(solverShape);
    MStringArray bones = melStrArr(MString("listConnections -type tBone -source false -destination true \"") + meshShape
                                   + ".worldMesh[0]\"");
    for (unsigned int i = 0; i < bones.length(); ++i)
    {
        MStringArray d = melStrArr(MString("listConnections -shapes true -type sofaSolverShape -source false -destination true \"")
                                   + trimResult(bones[i]) + "\"");
        for (unsigned int k = 0; k < d.length(); ++k)
            if (longOf(trimResult(d[k])) == solverLong) return trimResult(bones[i]);
    }
    if (others && bones.length() > 0) *others = true;
    return MString();
}

// tGeo wired to tBone.iGeo
static MString tGeoOfBone(const MString& bone)
{
    MStringArray g = melStrArr(MString("listConnections -type tGeo -source true -destination false \"") + bone + ".iGeo\"");
    return g.length() > 0 ? trimResult(g[0]) : MString();
}

MStatus addAttachment(MDGModifier& /*mod*/, MStringArray& undoCmds,
                       const MString& srcMeshTransform,
                       const MString& tgtNode,
                       const MString& solverShape,
                       MStringArray& createdNodes)
{
    // --- Resolve src ---
    MString srcShape, srcXform;
    if (resolveMesh(srcMeshTransform, srcShape, srcXform) != MS::kSuccess)
        return MS::kInvalidParameter;
    // A source mesh of a multi-mesh body: the attachment acts on the sim mesh, restricted to that source
    int srcPart = -1, tgtPart = -1;
    MString srcTPart = tPartOfSource(srcXform, &srcPart), tgtTPart;
    if (srcTPart.length() > 0)
    {
        const MString sim = simMeshOfTPart(srcTPart);
        const MString simShape = sim.length() > 0 ? visibleMeshShape(sim) : MString();
        if (simShape.length() > 0) { srcXform = sim; srcShape = simShape; }
        else srcTPart = MString();
    }

    // --- Resolve tgt ---
    MString tgtShape, tgtXform;
    // tgtNode can be a mesh transform/shape or directly a tMaterial/tBone
    MString tgtNodeType = trimResult(melStr(MString("nodeType \"") + tgtNode + "\";"));
    bool tgtIsMesh = (tgtNodeType != "tMaterial" && tgtNodeType != "tBone" && tgtNodeType != "tGeo");
    if (tgtIsMesh)
    {
        if (resolveMesh(tgtNode, tgtShape, tgtXform) != MS::kSuccess)
            return MS::kInvalidParameter;
        tgtTPart = tPartOfSource(tgtXform, &tgtPart);
        if (tgtTPart.length() > 0)
        {
            const MString sim = simMeshOfTPart(tgtTPart);
            const MString simShape = sim.length() > 0 ? visibleMeshShape(sim) : MString();
            if (simShape.length() > 0) { tgtXform = sim; tgtShape = simShape; }
            else tgtTPart = MString();
        }
    }
    else
    {
        tgtXform = tgtNode;
        tgtShape = tgtNode;
    }

    // The tBone of THIS solver (a mesh can be a bone of several solvers): its oGeo carries kind=Collider
    bool srcOther = false, tgtOther = false;
    MString srcBoneNode = boneOfSolver(srcShape, solverShape, &srcOther);
    MString tgtBoneNode;
    if (tgtIsMesh) tgtBoneNode = boneOfSolver(tgtShape, solverShape, &tgtOther);
    else if (tgtNodeType == "tBone") tgtBoneNode = tgtNode;
    if (srcOther || tgtOther)
    {
        MGlobal::displayError(MString("[fem] ") + (srcOther ? srcXform : tgtXform) + " is a bone of another solver only: "
                              "add it as a bone of " + solverShape + " first");
        return MS::kInvalidParameter;
    }

    // --- Trouver tGeo source ---
    MString srcGeoNode = srcBoneNode.length() > 0 ? tGeoOfBone(srcBoneNode) : findTGeoOf(srcXform);
    if (srcGeoNode.length() == 0)
    {
        MGlobal::displayError(MString("[fem] Cannot find tGeo for source: ") + srcXform);
        return MS::kInvalidParameter;
    }

    // --- Trouver tGeo target ---
    MString tgtGeoNode;
    if (tgtBoneNode.length() > 0)
    {
        tgtGeoNode = tGeoOfBone(tgtBoneNode);
    }
    else if (tgtIsMesh)
    {
        tgtGeoNode = findTGeoOf(tgtXform);
    }
    else if (tgtNodeType == "tGeo")
    {
        tgtGeoNode = tgtNode;
    }
    else if (tgtNodeType == "tMaterial")
    {
        // Up the payload chain (x.iGeo <- y.oGeo) to the tGeo
        MString node = tgtNode;
        for (int guard = 0; guard < 64 && node.length() > 0 && tgtGeoNode.length() == 0; ++guard)
        {
            MStringArray up = melStrArr(MString("listConnections -source true -destination false \"") + node + ".iGeo\"");
            node = up.length() > 0 ? trimResult(up[0]) : MString();
            if (node.length() > 0 && nodeTypeOf(node) == "tGeo") tgtGeoNode = node;
        }
    }

    if (tgtGeoNode.length() == 0)
    {
        MGlobal::displayError(MString("[fem] Cannot find tGeo for target: ") + tgtNode);
        return MS::kInvalidParameter;
    }

    bool srcIsBone = srcBoneNode.length() > 0;
    bool tgtIsBone = tgtBoneNode.length() > 0;

    MString safe    = safeName(srcXform);
    MString attName = safe + "_" + safeName(tgtIsMesh ? tgtXform : tgtNode) + "_tAttachment";

    // --- bare createNode: the geo wiring is fully controlled here ---
    // The deformer set does not matter here; what counts is weightList (paint) and the data.
    // weightList[i] is fed by Maya through the input[i].inputGeometry connections.
    MString att = trimResult(melStr(MString("createNode tAttachment -name \"") + attName + "\";"));
    if (att.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create tAttachment node");
        return MS::kFailure;
    }

    // Insert the attachment at the tail of a mesh's deformation chain, reference-style: input[slotIdx]
    // takes the chain tail and outputGeometry[slotIdx] feeds the mesh's final consumer.
    // The consumer is identified from the mesh itself, never from history: once two meshes share
    // an attachment, listHistory of either chain reaches both tGeo nodes.
    //   tissue : visShape.inMesh <- tEmbedder.outputGeometry[N]  => consumer = embedder.input[N]
    //   bone   : visShape.inMesh <- skinCluster / previous tAttachment / nothing
    auto wireSlot = [&](const MString& xform, int slotIdx) -> MStatus
    {
        MStringArray visShapes = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + xform + "\"");
        if (visShapes.length() == 0)
        {
            MGlobal::displayWarning(MString("[fem] wireSlot: no visible shape under ") + xform);
            return MS::kSuccess;
        }
        const MString inMeshPlug = trimResult(visShapes[0]) + ".inMesh";

        MString downstreamPlug = inMeshPlug;
        MStringArray up = melStrArr(MString("listConnections -plugs true -source true -destination false \"") + inMeshPlug + "\"");
        if (up.length() > 0)
        {
            const std::string upStr = trimResult(up[0]).asChar();
            const std::string upNode = upStr.substr(0, upStr.find('.'));
            const std::string tag = ".outputGeometry[";
            const auto p = upStr.find(tag);
            if (p != std::string::npos
                && trimResult(melStr(MString("nodeType \"") + upNode.c_str() + "\"")) == "tEmbedder")
            {
                const std::string idx = upStr.substr(p + tag.size(), upStr.find(']', p) - p - tag.size());
                downstreamPlug = MString(upNode.c_str()) + ".input[" + idx.c_str() + "].inputGeometry";
            }
        }

        MString upstreamPlug;
        if (downstreamPlug == inMeshPlug)
            upstreamPlug = up.length() > 0 ? trimResult(up[0]) : MString();
        else
        {
            MStringArray up2 = melStrArr(MString("listConnections -plugs true -source true -destination false \"") + downstreamPlug + "\"");
            if (up2.length() > 0) upstreamPlug = trimResult(up2[0]);
        }

        if (upstreamPlug.length() == 0)
        {
            // Mesh without history (static or transform-animated bone): give the deformer an
            // input like `deformer` would, through an intermediate original shape. Maya wires
            // <shape>Orig.worldMesh -> inMesh itself (the returned plug is .outMesh): re-query.
            melStrArr(MString("deformableShape -createOriginalGeometry \"") + trimResult(visShapes[0]) + "\"");
            MStringArray up3 = melStrArr(MString("listConnections -plugs true -source true -destination false \"") + inMeshPlug + "\"");
            if (up3.length() > 0)
            {
                upstreamPlug = trimResult(up3[0]);
                // undo (run after the attachment is deleted): the Orig created here goes, the mesh keeps its geometry
                undoCmds.append(origRestoreCmd(trimResult(visShapes[0]), nodeOfPlug(upstreamPlug), MString()));
            }
        }
        if (upstreamPlug.length() == 0)
        {
            MGlobal::displayWarning(MString("[fem] wireSlot: no input geometry for ") + xform);
            return MS::kFailure;
        }

        melExec(MString("disconnectAttr \"") + upstreamPlug + "\" \"" + downstreamPlug + "\";");
        melExec(MString("connectAttr -f \"") + upstreamPlug  + "\" \"" + att + ".input[" + slotIdx + "].inputGeometry\";");
        melExec(MString("connectAttr -f \"") + att + ".outputGeometry[" + slotIdx + "]\" \"" + downstreamPlug + "\";");
        return MS::kSuccess;
    };

    wireSlot(srcXform, 0);
    if (tgtIsMesh)
        wireSlot(tgtXform, 1);
    if (srcTPart.length() > 0) restrictAttachmentToPart(att, 0, srcTPart, srcPart);
    if (tgtTPart.length() > 0) restrictAttachmentToPart(att, 1, tgtTPart, tgtPart);

    // --- Data: iGeo1Data and iGeo2 ---
    // For a bone: connect tBone.oGeo (kind=Collider), not tGeo.oGeo (kind=Tissue)
    // For a tissue: connect tGeo.oGeo (rest pose)
    MString src1DataSrc = srcIsBone ? (srcBoneNode + ".oGeo") : (srcGeoNode + ".oGeo");
    MString tgt2DataSrc = tgtIsBone ? (tgtBoneNode + ".oGeo") : (tgtGeoNode + ".oGeo");
    melExec(MString("connectAttr -f \"") + src1DataSrc + "\" \"" + att + ".iGeo1Data\";");
    melExec(MString("connectAttr -f \"") + tgt2DataSrc + "\" \"" + att + ".iGeo2\";");

    // --- oAttachment → solver ---
    connectNextFree(att, "oAttachment", solverShape, "iAttachment");

    // Solver params (startFrame...) for the rest-pose anchor refresh; only when tAttachment has the attribute
    {
        MSelectionList attSl;
        MObject attObj;
        MStringArray solverParent = melStrArr(MString("listRelatives -parent -fullPath \"") + solverShape + "\"");
        if (solverParent.length() > 0 && attSl.add(att) == MS::kSuccess && attSl.getDependNode(0, attObj) == MS::kSuccess
            && MFnDependencyNode(attObj).hasAttribute("iSolverParams"))
            melExec(MString("connectAttr -f \"") + trimResult(solverParent[0]) + ".oSolverParams\" \"" + att + ".iSolverParams\";");
    }

    undoCmds.append(MString("delete \"") + att + "\";");
    createdNodes.append(att);

    FEM_LOG(std::string("[FemBuilder] attachment: ") + att.asChar()
            + " src=" + srcGeoNode.asChar() + " tgt=" + tgtGeoNode.asChar());
    MGlobal::displayInfo(MString("[fem] Attachment: ") + att);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// addEmbedder
// -----------------------------------------------------------------------

MStatus addEmbedder(MDGModifier& /*mod*/, MStringArray& undoCmds,
                     const MString& meshTransform,
                     const MString& solverShape,
                     MStringArray& createdNodes)
{
    // Check for duplicates
    {
        MStringArray hist = melStrArr(MString("listHistory \"") + meshTransform + "\"");
        MString histStr;
        for (unsigned int i = 0; i < hist.length(); ++i) { if (i > 0) histStr += " "; histStr += "\"" + hist[i] + "\""; }
        if (histStr.length() > 0)
        {
            MStringArray embs = melStrArr(MString("ls -type tEmbedder ") + histStr);
            if (embs.length() > 0)
            {
                MGlobal::displayError(MString("[fem] tEmbedder already exists for ") + meshTransform);
                return MS::kInvalidParameter;
            }
        }
    }

    MString embName = safeName(solverShape) + "_tEmbedder";

    MStringArray embArr2 = melStrArr(MString("deformer -type tEmbedder -name \"") + embName
                                     + "\" \"" + meshTransform + "\"");
    MString emb = (embArr2.length() > 0) ? trimResult(embArr2[0]) : MString();
    if (emb.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create tEmbedder deformer");
        return MS::kFailure;
    }

    melExec(MString("connectAttr -f \"") + solverShape + ".oSolved\" \"" + emb + ".iSolved\";");

    undoCmds.append(MString("delete \"") + emb + "\";");
    createdNodes.append(emb);

    FEM_LOG(std::string("[FemBuilder] embedder created for ") + meshTransform.asChar());
    MGlobal::displayInfo(MString("[fem] Embedder: ") + emb);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// removeMesh
// Removes only the nodes of this mesh: its deformation chain (walked by geometry index from the
// shape), its payload nodes and every attachment referencing it. Deleting a deformer in the
// middle of a chain is safe: Maya reroutes input[k] -> outputGeometry[k] destinations.
// The shared embedder only loses this mesh's slot.
// -----------------------------------------------------------------------

// The driver nodes (tSolverRunup, tLineOfAction, tOverrideController) reset the plugs they drive from their about-to-delete
// callback (OzDeleteReset.h), inside the delete: such a delete run through a MelModifierScope modifier cannot be undone
// (MDGModifier::undoIt fails and gives back nothing done before it). Their outputs are disconnected first, as plain
// operations of the modifier, so that the callback has nothing left to edit. Other node types in `nodes` are skipped.
static void disconnectDriverOutputs(const MStringArray& nodes)
{
    for (unsigned int i = 0; i < nodes.length(); ++i)
    {
        const MString node = trimResult(nodes[i]);
        const MString t = nodeTypeOf(node);
        if (t != "tSolverRunup" && t != "tLineOfAction" && t != "tOverrideController") continue;
        MStringArray pairs = melStrArr(MString("listConnections -source false -destination true -plugs true -connections true \"")
                                       + node + "\"");
        for (unsigned int p = 0; p + 1 < pairs.length(); p += 2)
            melExec(MString("disconnectAttr \"") + trimResult(pairs[p]) + "\" \"" + trimResult(pairs[p + 1]) + "\";");
    }
}

MStatus removeMesh(MDGModifier& mod, MStringArray& /*undoCmds*/,
                    const MString& meshShape, const MString& meshTransform,
                    const MString& solverShape)
{
    const MelModifierScope undoable(mod);
    MStringArray toDelete;
    auto addUnique = [&](const MString& n)
    {
        if (n.length() == 0) return;
        for (unsigned int i = 0; i < toDelete.length(); ++i)
            if (toDelete[i] == n) return;
        toDelete.append(n);
    };

    MStringArray visShapes = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshTransform + "\"");
    const MString visShape = visShapes.length() > 0 ? trimResult(visShapes[0]) : meshShape;

    // A mesh can be a bone of several solvers: only the tBone (and its own tGeo) that feeds THIS solver goes
    auto longOf = [](const MString& n)
    {
        MStringArray l = melStrArr(MString("ls -long \"") + n + "\"");
        return l.length() > 0 ? trimResult(l[0]) : n;
    };
    const MString solverLong = longOf(solverShape);
    auto feedsSolver = [&](const MString& node)
    {
        MStringArray d = melStrArr(MString("listConnections -shapes true -type sofaSolverShape -source false -destination true \"")
                                   + node + "\"");
        for (unsigned int i = 0; i < d.length(); ++i)
            if (longOf(trimResult(d[i])) == solverLong) return true;
        return false;
    };
    MStringArray allBones = melStrArr(MString("listConnections -type tBone -source false -destination true \"") + visShape + ".worldMesh[0]\"");
    MStringArray bones;
    for (unsigned int i = 0; i < allBones.length(); ++i)
        if (feedsSolver(trimResult(allBones[i]))) bones.append(trimResult(allBones[i]));
    MString boneGeo;
    if (bones.length() > 0)
    {
        MStringArray g = melStrArr(MString("listConnections -type tGeo -source true -destination false \"") + bones[0] + ".iGeo\"");
        if (g.length() > 0) boneGeo = trimResult(g[0]);
    }

    // Every mesh of the body: its sim mesh and its source meshes (multi-mesh body) all go with it. A bone mesh takes the
    // tGeo of its tBone in this solver (findTGeoOf may return the tGeo of another solver's tBone).
    const MString tgeo = allBones.length() > 0 ? boneGeo : findTGeoOf(meshTransform);
    if (allBones.length() > 0 && bones.length() == 0)
    {
        MGlobal::displayWarning(MString("[fem] ") + meshTransform + " is a bone of another solver only: nothing removed from "
                                + solverShape);
        return MS::kSuccess;
    }
    MStringArray partXforms = tgeo.length() > 0 ? meshesOfTGeo(tgeo) : MStringArray();
    if (partXforms.length() == 0) partXforms.append(meshTransform);
    const MString tpart = tgeo.length() > 0 ? tPartOfTGeo(tgeo) : MString();
    const MString simXform = tpart.length() > 0 && partXforms.length() > 0 ? partXforms[0] : MString();
    MStringArray sourceXforms;   // source meshes of a multi-mesh body: shown again afterwards
    for (unsigned int m = 1; m < partXforms.length() && tpart.length() > 0; ++m) sourceXforms.append(partXforms[m]);

    // The meshes of the body leave every collision set of the solver (the master and the sets reached through it)
    for (unsigned int m = 0; m < partXforms.length(); ++m)
        removeFromSolverSets(solverShape, partXforms[m]);

    // 1. Deformation chain of each mesh: shape.inMesh <- D.outputGeometry[k], D.input[k] <- ... until a non-deformer.
    struct EmbedderSlot { MString node; int slot; MString inMeshPlug; };
    std::vector<EmbedderSlot> embSlots;
    for (unsigned int m = 0; m < partXforms.length(); ++m)
    {
        MString partShape = visShape;
        if (partXforms[m] != meshTransform)
        {
            MStringArray vs = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + partXforms[m] + "\"");
            if (vs.length() == 0) continue;
            partShape = trimResult(vs[0]);
        }
        const MString inMeshPlug = partShape + ".inMesh";
        MString plug = upstreamPlugOf(inMeshPlug);
        MString node;
        int k = 0;
        for (int guard = 0; guard < 512 && splitOutputGeometryPlug(plug, node, k); ++guard)
        {
            const MString t = nodeTypeOf(node);
            if (t == "tEmbedder")
            {
                bool known = false;   // part 0 may be listed twice (short and full path)
                for (const EmbedderSlot& es : embSlots) known = known || (es.node == node && es.slot == k);
                if (!known) embSlots.push_back({node, k, inMeshPlug});
            }
            else if (t == "tTets" || t == "tMaterial" || t == "tFiber" || t == "tRestShape" || t == "tCollisionMap"
                     || t == "tFatProject" || t == "tSplit") addUnique(node);
            // an attachment also deforms its target mesh (weights painted on both): on a bone shared by two solvers,
            // only the attachments of this solver go
            else if (t == "tAttachment" && feedsSolver(node)) addUnique(node);
            plug = upstreamPlugOf(node + ".input[" + k + "].inputGeometry");
        }
    }
    // The embedder slots paired with the body (tGeo.ozId -> tissueOzId[slot]): also found when a non-deformer node (a
    // polyNormalPerVertex, a polySoftEdge...) sits between the embedder and the shape and stops the walk above.
    if (tgeo.length() > 0)
    {
        MStringArray paired = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + tgeo + ".ozId\"");
        for (unsigned int i = 0; i < paired.length(); ++i)
        {
            const std::string p = trimResult(paired[i]).asChar();
            const size_t dot = p.find(".tissueOzId[");
            if (dot == std::string::npos) continue;
            const MString node(p.substr(0, dot).c_str());
            if (nodeTypeOf(node) != "tEmbedder") continue;
            const int k = std::atoi(p.c_str() + dot + 12);
            bool known = false;
            for (const EmbedderSlot& es : embSlots) known = known || (es.node == node && es.slot == k);
            if (known) continue;
            MStringArray outs = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + node
                                          + ".outputGeometry[" + k + "]\"");
            embSlots.push_back({node, k, outs.length() > 0 ? trimResult(outs[0]) : MString()});
        }
    }

    // 2. Payload nodes and attachments referencing this mesh through iGeo1Data / iGeo2.
    MStringArray payloadRoots;
    if (tgeo.length() > 0)
    {
        addUnique(tgeo);
        addUnique(tpart);
        MStringArray fats = melStrArr(MString("listConnections -type tFat -source true -destination false \"") + tgeo + ".iFatData\"");
        for (unsigned int i = 0; i < fats.length(); ++i) addUnique(trimResult(fats[i]));
        payloadRoots.append(tgeo);
    }
    for (unsigned int i = 0; i < bones.length(); ++i)
    {
        addUnique(bones[i]);
        payloadRoots.append(bones[i]);
    }
    for (unsigned int r = 0; r < payloadRoots.length(); ++r)
    {
        MStringArray dsts = melStrArr(MString("listConnections -source false -destination true \"") + payloadRoots[r] + ".oGeo\"");
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            const MString t = nodeTypeOf(dsts[i]);
            if (t == "tTissue" || t == "tCloth" || t == "tAttachment") addUnique(trimResult(dsts[i]));
        }
    }
    // Materials added by addMaterial are in the chain already; this also catches a chain cut by hand.
    const MString lastMat = getLastMaterial(meshTransform, solverShape);
    addUnique(lastMat);

    // 2a. A projected fat: the inner generated by its tFatProject goes with it (never the targets nor a sculpt mesh).
    //     The tFatProject is found through the rest input of the tPart too: it stays alive when the inner mesh was deleted
    //     (it is locked), then it is no longer in the stack of any mesh.
    if (tpart.length() > 0)
    {
        const MString up = upstreamPlugOf(tpart + ".iPart[0].iPartMesh");
        if (up.length() > 0 && nodeTypeOf(nodeOfPlug(up)) == "tFatProject") addUnique(nodeOfPlug(up));
    }
    {
        const unsigned int nBefore = toDelete.length();
        for (unsigned int i = 0; i < nBefore; ++i)
        {
            if (nodeTypeOf(toDelete[i]) != "tFatProject") continue;
            MString outerXform, innerXform;
            fatProjectMeshes(toDelete[i], outerXform, innerXform);
            addUnique(innerXform);
        }
    }

    // 2b. The line of action of a deleted fiber goes with it when it drives nothing else (shared by several fibers:
    //     kept until its last fiber goes). Its curves and rivets belong to the rig and stay.
    {
        const unsigned int nBefore = toDelete.length();
        for (unsigned int i = 0; i < nBefore; ++i)
        {
            if (nodeTypeOf(toDelete[i]) != "tFiber") continue;
            MStringArray loas = melStrArr(MString("listConnections -type tLineOfAction -source true -destination false \"")
                                          + toDelete[i] + ".iLineOfActionData\"");
            for (unsigned int l = 0; l < loas.length(); ++l)
            {
                const MString loa = trimResult(loas[l]);
                MStringArray driven = melStrArr(MString("listConnections -source false -destination true \"") + loa
                                                + ".oLineOfActionData\" \"" + loa + ".oExcitation\"");
                bool orphan = true;
                for (unsigned int d = 0; d < driven.length() && orphan; ++d)
                {
                    bool deleted = false;
                    for (unsigned int k = 0; k < nBefore && !deleted; ++k)
                        deleted = toDelete[k] == trimResult(driven[d]);
                    orphan = deleted;
                }
                if (orphan) addUnique(loa);
            }
        }
    }

    // 3. Solver array elements fed by the deleted nodes: removed after the delete so the solver
    //    does not keep a disconnected element holding stale data.
    MStringArray solverPlugs;
    for (unsigned int i = 0; i < toDelete.length(); ++i)
    {
        const MString t = nodeTypeOf(toDelete[i]);
        const MString out = (t == "tAttachment") ? MString(".oAttachment")
                          : (t == "tMaterial" || t == "tFiber" || t == "tRestShape" || t == "tCollisionMap" || t == "tBone") ? MString(".oGeo") : MString();
        if (out.length() == 0) continue;
        MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + toDelete[i] + out + "\"");
        for (unsigned int d = 0; d < dsts.length(); ++d)
        {
            const std::string s = trimResult(dsts[d]).asChar();
            if (MString(s.substr(0, s.find('.')).c_str()) == safeName(solverShape))
                solverPlugs.append(MString(s.c_str()));
        }
    }

    // 4. Embedder slot of each mesh: plug its upstream straight into the shape, then drop the slot.
    for (const EmbedderSlot& es : embSlots)
    {
        const MString inSlot = es.node + ".input[" + es.slot + "]";
        const MString up = upstreamPlugOf(inSlot + ".inputGeometry");
        if (up.length() > 0 && es.inMeshPlug.length() > 0)
            melExec(MString("connectAttr -f \"") + up + "\" \"" + es.inMeshPlug + "\";");
        melExec(MString("removeMultiInstance -break true \"") + inSlot + "\";");
        melExec(MString("removeMultiInstance -break true \"") + es.node + ".outputGeometry[" + es.slot + "]\";");
        melExec(MString("removeMultiInstance -break true \"") + es.node + ".tissueIndex[" + es.slot + "]\";");
        melExec(MString("catchQuiet(`removeMultiInstance -break true \"") + es.node + ".tissueOzId[" + es.slot + "]\"`);");
        if (nextFreeIndex(es.node, "input") == 0)
            addUnique(es.node);
    }

    // 4b. Free what drives a fiber (remapValue, animCurve...) so that Maya
    //     does not delete those utility nodes together with the fiber.
    for (unsigned int i = 0; i < toDelete.length(); ++i)
    {
        if (nodeTypeOf(toDelete[i]) != "tFiber") continue;
        const char* driven[] = {"excitation", "strength", "strengthExp", "contractionLimit",
                                "muscleGrowthScale", "enableMuscleGrowth", "useLoaForMuscleGrowth", "envelope"};
        for (const char* attr : driven)
        {
            const MString dstPlug = toDelete[i] + "." + attr;
            const MString srcPlug = melStr(MString("connectionInfo -sourceFromDestination \"") + dstPlug + "\"");
            if (srcPlug.length() > 0)
                melExec(MString("disconnectAttr \"") + srcPlug + "\" \"" + dstPlug + "\";");
        }
    }

    //     Same for the weights of a tRestShape (LOA / remapValue / animCurve).
    for (unsigned int i = 0; i < toDelete.length(); ++i)
        if (nodeTypeOf(toDelete[i]) == "tRestShape") freeRestShapeDrivers(toDelete[i]);

    // 4c. tFieldAdaptors feeding the deleted bodies: removed below once they feed no body anymore (Maya fields stay).
    MStringArray adaptors;
    for (unsigned int i = 0; i < toDelete.length(); ++i)
    {
        const MString t = nodeTypeOf(toDelete[i]);
        if (t != "tTissue" && t != "tCloth") continue;
        MStringArray ads = melStrArr(MString("listConnections -type tFieldAdaptor -source true -destination false \"")
                                     + toDelete[i] + ".fields\"");
        for (unsigned int a = 0; a < ads.length(); ++a)
        {
            bool known = false;
            for (unsigned int k = 0; k < adaptors.length() && !known; ++k) known = (adaptors[k] == trimResult(ads[a]));
            if (!known) adaptors.append(trimResult(ads[a]));
        }
    }

    // 5. Delete (existing nodes only: a single missing name makes `delete` fail as a whole).
    //    The sim mesh of a multi-mesh body goes after its nodes, the source meshes are shown again.
    for (unsigned int i = 0; i < toDelete.length(); ++i)
        if (nodeTypeOf(toDelete[i]) == "tFatProject") lockFatProject(toDelete[i], false);
    // The tPart stops feeding the sim mesh first: its parts leave one by one while the nodes go (no error message)
    if (tpart.length() > 0)
    {
        MStringArray combinedDsts = melStrArr(MString("listConnections -plugs true -source false -destination true \"")
                                              + tpart + ".outMesh\"");
        for (unsigned int i = 0; i < combinedDsts.length(); ++i)
            melExec(MString("disconnectAttr \"") + tpart + ".outMesh\" \"" + trimResult(combinedDsts[i]) + "\";");
    }
    if (simXform.length() > 0) addUnique(simXform);
    MStringArray existing;
    for (unsigned int i = 0; i < toDelete.length(); ++i)
    {
        MSelectionList exists;
        if (exists.add(toDelete[i]) == MS::kSuccess) existing.append(toDelete[i]);
    }
    int nDel = (int)existing.length();
    disconnectDriverOutputs(existing);
    // The payload links go together: their oGeo is cut first, so that the delete guard of each (OzPayloadChain.h) finds no
    // consumer to reconnect
    for (unsigned int i = 0; i < existing.length(); ++i)
    {
        const MString t = nodeTypeOf(existing[i]);
        if (t != "tMaterial" && t != "tFiber" && t != "tRestShape" && t != "tCollisionMap") continue;
        MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + existing[i]
                                      + ".oGeo\"");
        for (unsigned int d = 0; d < dsts.length(); ++d)
            melExec(MString("disconnectAttr \"") + existing[i] + ".oGeo\" \"" + trimResult(dsts[d]) + "\";");
    }
    if (nDel > 0)
        melExec(deleteEachIfExists(existing));
    for (unsigned int m = 0; m < sourceXforms.length(); ++m)
    {
        MSelectionList exists;
        if (exists.add(sourceXforms[m]) == MS::kSuccess)
            melExec(MString("setAttr \"") + sourceXforms[m] + ".visibility\" 1;");
    }

    for (unsigned int i = 0; i < adaptors.length(); ++i)
    {
        MSelectionList exists;
        if (exists.add(adaptors[i]) != MS::kSuccess) continue;
        MStringArray still = melStrArr(MString("listConnections -source false -destination true \"") + adaptors[i] + ".outField\"");
        if (still.length() == 0)
        {
            melExec(deleteIfExists(adaptors[i]));
            ++nDel;
        }
    }

    // (an iGeo element is already gone with its connection: kDelete disconnect behavior)
    for (unsigned int i = 0; i < solverPlugs.length(); ++i)
        melExec(MString("catchQuiet(`removeMultiInstance -break true \"") + solverPlugs[i] + "\"`);");

    refreshEmbedderTissueIndices(solverShape);

    FEM_LOG(std::string("[FemBuilder] removeMesh: ") + meshTransform.asChar()
            + " deleted=" + std::to_string(nDel));
    MGlobal::displayInfo(MString("[fem] Removed ") + nDel + " node(s) of " + meshTransform);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// removeAll
// removeMesh on every mesh of the solver (tissues + bones), then the solver itself.
// -----------------------------------------------------------------------

static void deleteRivetAndLocator(const MString& rivet);   // defined with the rivet helpers

MStatus removeAll(MDGModifier& mod, MStringArray& undoCmds,
                   const MString& solverXform, const MString& solverShape)
{
    const MelModifierScope undoable(mod);
    MStringArray meshes;
    {
        MStringArray srcs = melStrArr(MString("listConnections -source true -destination false \"") + solverShape + ".iGeo\"");
        for (unsigned int i = 0; i < srcs.length(); ++i)
        {
            const MString src = trimResult(srcs[i]);
            MString mesh;
            if (nodeTypeOf(src) == "tBone")
            {
                const MString up = upstreamPlugOf(src + ".animatedMesh");
                const std::string s = up.asChar();
                MStringArray p = melStrArr(MString("listRelatives -parent -fullPath \"") + s.substr(0, s.find('.')).c_str() + "\"");
                if (p.length() > 0) mesh = trimResult(p[0]);
            }
            else
                mesh = meshOfTGeo(payloadRootTGeo(src));
            bool seen = (mesh.length() == 0);
            for (unsigned int m = 0; m < meshes.length() && !seen; ++m) seen = (meshes[m] == mesh);
            if (!seen) meshes.append(mesh);
        }
    }
    // Is this solver the default one? Read before it goes (by connection / name, never by position)
    bool wasDefault = false;
    {
        const MString stored = fem_globals::getStoredDefaultSolver();
        const MObject storedObj = stored.length() > 0 ? nodeObject(stored) : MObject::kNullObj;
        wasDefault = !storedObj.isNull() && MObjectHandle(storedObj) == MObjectHandle(nodeObject(solverXform));
    }
    // The tSolverLink of this solver go first, through removeSolverLink: the other solver gets its own runup and substeps back
    {
        MStringArray links = melStrArr(MString("listConnections -type tSolverLink -source true -destination false \"") + solverShape
                                       + ".iLinks\"");
        for (unsigned int i = 0; i < links.length(); ++i)
        {
            MStringArray one;
            one.append(trimResult(links[i]));
            MString removed;
            removeSolverLink(mod, one, removed);
        }
    }
    // Tools tied to the bodies of this solver, read before the meshes go: the field adaptors of the bodies, the cut planes of
    // their tTets / tFat
    MStringArray adaptors, planeXforms;
    auto addName = [](MStringArray& list, const MString& n)
    {
        for (unsigned int i = 0; i < list.length(); ++i)
            if (list[i] == n) return;
        list.append(n);
    };
    for (unsigned int m = 0; m < meshes.length(); ++m)
    {
        const MString body = findBodyNode(meshes[m]);
        if (body.length() > 0)
        {
            MStringArray fed = melStrArr(MString("listConnections -type tFieldAdaptor -source true -destination false \"") + body
                                         + ".fields\"");
            for (unsigned int k = 0; k < fed.length(); ++k) addName(adaptors, trimResult(fed[k]));
        }
        MString cutBody = findFat(meshes[m]);
        if (cutBody.length() == 0) cutBody = findTets(meshes[m]);
        if (cutBody.length() == 0) continue;
        MStringArray planes = melStrArr(MString("listConnections -shapes true -type tCutPlane -source false -destination true \"")
                                        + cutBody + ".message\"");
        for (unsigned int k = 0; k < planes.length(); ++k)
        {
            MStringArray par = melStrArr(MString("listRelatives -parent -fullPath \"") + trimResult(planes[k]) + "\"");
            if (par.length() > 0) addName(planeXforms, trimResult(par[0]));
        }
    }
    // The tSets of the solver (master included) go with it: read before the meshes leave them
    MStringArray setNodes;
    for (const MObject& so : reachedSetNodes(solverShape))
        setNodes.append(MFnDependencyNode(so).name());
    for (unsigned int m = 0; m < meshes.length(); ++m)
    {
        MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + meshes[m] + "\"");
        removeMesh(mod, undoCmds, vis.length() > 0 ? trimResult(vis[0]) : MString(), meshes[m], solverShape);
    }
    for (unsigned int i = 0; i < setNodes.length(); ++i)
        melExec(deleteIfExists(setNodes[i]));

    // Leftovers (nodes wired by hand): attachments, embedders, then the solver (shape + tSolverDraw).
    MStringArray leftovers;
    auto queue = [&](const MStringArray& nodes)
    {
        for (unsigned int i = 0; i < nodes.length(); ++i) leftovers.append(trimResult(nodes[i]));
    };
    queue(melStrArr(MString("listConnections -source true -destination false \"") + solverShape + ".iAttachment\""));
    queue(melStrArr(MString("listConnections -source true -destination false \"") + solverShape + ".iOverrides\""));
    {
        // tDampingProbe: the transform above the shape goes with it
        // -shapes: without it listConnections returns the transform, whose parent (a user group) would be deleted
        MStringArray probes = melStrArr(MString("listConnections -shapes true -source true -destination false \"") + solverShape + ".iProbes\"");
        for (unsigned int i = 0; i < probes.length(); ++i)
        {
            const MString shape = trimResult(probes[i]);
            MStringArray parent = melStrArr(MString("listRelatives -parent -fullPath \"") + shape + "\"");
            leftovers.append(parent.length() > 0 ? trimResult(parent[0]) : shape);
        }
    }
    queue(melStrArr(MString("listConnections -type tEmbedder -source false -destination true \"") + solverShape + ".oSolved\""));
    // Lines of action of the solver (iSolverParams wired from the solver transform; their curves stay)
    queue(melStrArr(MString("listConnections -type tLineOfAction -source false -destination true \"") + solverXform
                    + ".oSolverParams\""));
    queue(planeXforms);
    // A field adaptor goes with its last body (one shared with a body of another solver stays)
    for (unsigned int i = 0; i < adaptors.length(); ++i)
    {
        if (melStrArr(MString("listConnections -source false -destination true \"") + adaptors[i] + ".outField\"").length() == 0)
            leftovers.append(adaptors[i]);
    }
    // Rivets of this solver (startFrame wired from the solver transform) go with their locator
    {
        MStringArray rivets = melStrArr(MString("listConnections -type tRivetToBone -source false -destination true \"")
                                        + solverXform + ".startFrame\"");
        for (unsigned int i = 0; i < rivets.length(); ++i)
            deleteRivetAndLocator(trimResult(rivets[i]));
    }
    MStringArray xf; xf.append(solverXform);
    queue(xf);
    {
        MStringArray drivers = melStrArr(MString("listRelatives -allDescendents -fullPath -type tSolverRunup \"") + solverXform + "\"");
        for (unsigned int i = 0; i < leftovers.length(); ++i) drivers.append(leftovers[i]);
        disconnectDriverOutputs(drivers);
    }
    melExec(deleteEachIfExists(leftovers));
    if (wasDefault)
    {
        // only when it was the default one: removing another solver keeps the default
        const MString globals = fem_globals::nodeName();
        melExec(MString("if (`objExists \"") + globals + "\"`) setAttr -type \"string\" \"" + globals + ".defaultSolver\" \"\";");
    }

    FEM_LOG(std::string("[FemBuilder] removeAll done, meshes=") + std::to_string(meshes.length()));
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Line of action / rivet to bone
// -----------------------------------------------------------------------

// All tFiber nodes of the payload chain of a mesh, in chain order.
static MStringArray fibersOfMesh(const MString& meshTransform)
{
    MStringArray fibers;
    MString node = findTGeoOf(meshTransform);
    for (int guard = 0; guard < 64 && node.length() > 0; ++guard)
    {
        MStringArray dsts = melStrArr(MString("listConnections -source false -destination true \"") + node + ".oGeo\"");
        MString next;
        for (unsigned int i = 0; i < dsts.length() && next.length() == 0; ++i)
        {
            const MString t = nodeTypeOf(dsts[i]);
            if (t == "tTissue" || t == "tCloth" || t == "tTets" || t == "tMaterial" || t == "tFiber" || t == "tRestShape" || t == "tCollisionMap")
            {
                next = trimResult(dsts[i]);
                if (t == "tFiber") fibers.append(next);
            }
        }
        node = next;
    }
    return fibers;
}

// A tFiber node, or a mesh carrying exactly one fiber.
MStatus resolveFiber(const MString& name, MString& fiber)
{
    MSelectionList sel;
    if (sel.add(name) != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] Object not found: ") + name);
        return MS::kInvalidParameter;
    }
    MObject obj;
    sel.getDependNode(0, obj);
    if (MFnDependencyNode(obj).typeName() == "tFiber")
    {
        fiber = MFnDependencyNode(obj).name();
        return MS::kSuccess;
    }

    MString meshShape, meshTransform;
    if (resolveMesh(name, meshShape, meshTransform) != MS::kSuccess)
        return MS::kInvalidParameter;
    MStringArray fibers = fibersOfMesh(meshTransform);
    if (fibers.length() != 1)
    {
        MGlobal::displayError(MString("[fem] ") + name + " carries " + fibers.length()
                              + " fiber(s): pass the tFiber node explicitly (exactly one expected)");
        return MS::kInvalidParameter;
    }
    fiber = fibers[0];
    return MS::kSuccess;
}

// Visible nurbsCurve shape (full path) of a curve transform or shape.
static MStatus resolveCurveShape(const MString& name, MDagPath& outPath)
{
    MSelectionList sel;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, outPath) != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] Object not found: ") + name);
        return MS::kInvalidParameter;
    }
    if (!outPath.node().hasFn(MFn::kNurbsCurve))
        outPath.extendToShape();
    if (!outPath.node().hasFn(MFn::kNurbsCurve))
    {
        MGlobal::displayError(MString("[fem] Not a nurbs curve: ") + name);
        return MS::kInvalidParameter;
    }
    return MS::kSuccess;
}

bool isCurve(const MString& name)
{
    MSelectionList sel;
    MDagPath path;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return false;
    if (path.node().hasFn(MFn::kNurbsCurve)) return true;
    return path.extendToShape() == MS::kSuccess && path.node().hasFn(MFn::kNurbsCurve);
}

// tLineOfAction driving a fiber, empty when none.
static MString lineOfActionOfFiber(const MString& fiber)
{
    MStringArray src = melStrArr(MString("listConnections -type tLineOfAction -source true -destination false \"")
                                 + fiber + ".iLineOfActionData\"");
    return src.length() > 0 ? trimResult(src[0]) : MString();
}

MStatus addLineOfAction(MDGModifier& /*mod*/, MStringArray& undoCmds,
                         const MStringArray& fibers, const MStringArray& curves,
                         const MString& solverXform, const MString& solverShape,
                         MStringArray& createdNodes, const MString& weightPlug, const MString& loaIn)
{
    // weightPlug set: the line of action drives that scalar plug (tRestShape weight) in Ratio mode, no fiber involved
    const bool drivesPlug = weightPlug.length() > 0;
    MString driven = weightPlug;
    for (unsigned int f = 0; f < fibers.length(); ++f)
        driven += (driven.length() ? MString(" ") : MString()) + fibers[f];

    std::vector<MDagPath> curvePaths(curves.length());
    for (unsigned int i = 0; i < curves.length(); ++i)
        if (resolveCurveShape(curves[i], curvePaths[i]) != MS::kSuccess) return MS::kInvalidParameter;

    // Line of action to use: the given one, else the one already driving the weight / the first driven fiber
    MString loa = loaIn;
    if (loa.length() == 0 && drivesPlug)
    {
        MStringArray existing = melStrArr(MString("listConnections -type tLineOfAction -source true -destination false \"")
                                          + weightPlug + "\"");
        if (existing.length() > 0) loa = trimResult(existing[0]);
    }
    for (unsigned int f = 0; f < fibers.length() && loa.length() == 0; ++f)
        loa = lineOfActionOfFiber(fibers[f]);

    bool created = false;
    if (loa.length() == 0)
    {
        if (curves.length() == 0)
        {
            MGlobal::displayError("[fem] -lineOfAction: at least one curve is required to create a line of action");
            return MS::kInvalidParameter;
        }
        MDagPath xform = curvePaths[0];
        xform.pop();
        loa = trimResult(melStr(MString("createNode tLineOfAction -name \"") + safeName(xform.partialPathName())
                                + "_tLineOfAction\";"));
        if (loa.length() == 0)
        {
            MGlobal::displayError("[fem] Failed to create tLineOfAction");
            return MS::kFailure;
        }
        created = true;
        melExec(MString("connectAttr -f \"") + solverXform + ".oSolverParams\" \"" + loa + ".iSolverParams\";");

        // The integrator lives on the solver shape: QuasiStatic disables the velocity / acceleration terms
        MSelectionList shSel;
        MObject shObj;
        if (shSel.add(solverShape) == MS::kSuccess && shSel.getDependNode(0, shObj) == MS::kSuccess
            && MFnDependencyNode(shObj).hasAttribute("integrator"))
            melExec(MString("connectAttr -f \"") + solverShape + ".integrator\" \"" + loa + ".iIntegrator\";");

        if (drivesPlug)
        {
            // Standard mode needs the gain of a tissue (a fiber): a plain weight is driven by the Ratio mode
            melExec(MString("setAttr \"") + loa + ".mode\" 1;");
            melExec(MString("connectAttr -f \"") + loa + ".oExcitation\" \"" + weightPlug + "\";");
        }
        createdNodes.append(loa);
        undoCmds.append(MString("delete \"") + loa + "\";");
    }

    // Fibers: oLineOfActionData fans out, each fiber takes at most one line of action (another one is replaced)
    for (unsigned int f = 0; f < fibers.length(); ++f)
    {
        const MString former = lineOfActionOfFiber(fibers[f]);
        if (former == loa) continue;
        melExec(MString("connectAttr -f \"") + loa + ".oLineOfActionData\" \"" + fibers[f] + ".iLineOfActionData\";");
        if (former.length() > 0)
        {
            MGlobal::displayWarning(MString("[fem] ") + fibers[f] + " was driven by " + former + ", now by " + loa);
            undoCmds.append(MString("connectAttr -f \"") + former + ".oLineOfActionData\" \"" + fibers[f] + ".iLineOfActionData\";");
        }
        else if (!created)
            undoCmds.append(MString("disconnectAttr \"") + loa + ".oLineOfActionData\" \"" + fibers[f] + ".iLineOfActionData\";");
    }

    for (unsigned int i = 0; i < curves.length(); ++i)
    {
        // Skip a curve already driving this line of action
        MStringArray already = melStrArr(MString("listConnections -shapes true -source true -destination false \"")
                                         + loa + ".curves\"");
        bool dup = false;
        for (unsigned int a = 0; a < already.length() && !dup; ++a)
        {
            MSelectionList s2;
            MDagPath ap;
            if (s2.add(already[a]) == MS::kSuccess && s2.getDagPath(0, ap) == MS::kSuccess && ap == curvePaths[i]) dup = true;
        }
        if (dup)
        {
            MGlobal::displayWarning(MString("[fem] ") + curves[i] + " already drives " + loa);
            continue;
        }

        int idx = 0;
        connectNextFree(curvePaths[i].fullPathName(), "worldSpace[0]", loa, "curves", &idx);
        if (!created)
            undoCmds.append(MString("removeMultiInstance -break true \"") + loa + ".curves[" + idx + "]\";");
    }

    FEM_LOG(std::string("[FemBuilder] addLineOfAction ") + loa.asChar() + " -> " + driven.asChar());
    MGlobal::displayInfo(MString("[fem] Line of action: ") + loa + " -> " + driven);
    return MS::kSuccess;
}

MStatus createLineOfActionCurve(MStringArray& undoCmds, const MString& fiberOrMesh, MString& curveOut)
{
    MString fiber;
    if (resolveFiber(fiberOrMesh, fiber) != MS::kSuccess) return MS::kInvalidParameter;

    const MString meshTransform = meshOfTGeo(payloadRootTGeo(fiber));
    if (meshTransform.length() == 0)
    {
        MGlobal::displayError(MString("[fem] Cannot find the mesh of ") + fiber);
        return MS::kFailure;
    }

    MPointArray pts;
    if (!restMeshWorldPoints(meshTransform, pts))
    {
        MGlobal::displayError(MString("[fem] Cannot read the points of ") + meshTransform);
        return MS::kFailure;
    }

    MSelectionList fsl;
    MObject fobj;
    fsl.add(fiber);
    fsl.getDependNode(0, fobj);
    MFnDoubleArrayData fnEp(MFnDependencyNode(fobj).findPlug("endPoints", false).asMObject());
    const unsigned int nEp = fnEp.length();
    if (nEp != pts.length())
    {
        MGlobal::displayError(MString("[fem] ") + fiber + ": endPoints map size does not match the vertex count");
        return MS::kFailure;
    }

    // Centroids of the "in" (<= 0.1) and "out" (>= 0.9) vertices: the shared law (OzLoaCurveRules.h), also oz_law_loa_curve_from_fiber
    std::vector<double> flat(3 * (size_t)nEp), ends((size_t)nEp);
    for (unsigned int i = 0; i < nEp; ++i)
    {
        flat[3 * i] = pts[i].x;
        flat[3 * i + 1] = pts[i].y;
        flat[3 * i + 2] = pts[i].z;
        ends[i] = fnEp[i];
    }
    double in[3], out[3];
    if (!oz_loa_curve::end_centroids(flat.data(), ends.data(), nEp, in, out))
    {
        MGlobal::displayError(MString("[fem] ") + fiber + ": endPoints need at least one value <= 0.1 and one >= 0.9");
        return MS::kFailure;
    }
    const MPoint cIn(in[0], in[1], in[2]), cOut(out[0], out[1], out[2]);

    const MString curveName = safeName(meshTransform) + "_loaCurve";
    MString curve = trimResult(melStr(MString("curve -d 1 -p 0 0 0 -p 1 0 0 -name \"") + curveName + "\";"));
    if (curve.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create the line of action curve");
        return MS::kFailure;
    }

    MDagPath cp;
    if (resolveCurveShape(curve, cp) != MS::kSuccess) return MS::kFailure;
    MFnNurbsCurve fnCurve(cp);
    fnCurve.setCV(0, cIn,  MSpace::kWorld);
    fnCurve.setCV(1, cOut, MSpace::kWorld);
    fnCurve.updateCurve();

    undoCmds.append(MString("delete \"") + curve + "\";");
    curveOut = curve;
    MGlobal::displayInfo(MString("[fem] Line of action curve: ") + curve);
    return MS::kSuccess;
}

// Transform (full path) of the tRivetLocator wired to a rivet (oAnchorMatrix -> offsetParentMatrix), empty if none.
static MString rivetLocatorOf(const MString& rivet)
{
    MStringArray dst = melStrArr(MString("listConnections -source false -destination true \"") + rivet + ".oAnchorMatrix\"");
    if (dst.length() == 0) return MString();
    MStringArray full = melStrArr(MString("ls -long \"") + trimResult(dst[0]) + "\"");
    return full.length() > 0 ? trimResult(full[0]) : MString();
}

// Visible curve shape deformed by a rivet (end of the deformer chain: chained rivets share the same curve).
static bool rivetCurvePath(const MString& rivet, MDagPath& outPath)
{
    MSelectionList sl;
    MObject obj;
    if (sl.add(rivet) != MS::kSuccess || sl.getDependNode(0, obj) != MS::kSuccess) return false;
    MFnGeometryFilter fnFilter(obj);
    return fnFilter.getPathAtIndex(0, outPath) == MS::kSuccess;
}

// Creates the handle of a rivet: <curve>_tRivet transform (world root) + tRivetLocator shape, wired
// oAnchorMatrix -> offsetParentMatrix, matrix -> iHandleMatrix, oSegments -> iSegments.
static MString createRivetLocator(const MString& rivet, MStringArray& undoCmds, MStringArray& createdNodes,
                                  const MString& name = MString())
{
    MString base = name.length() > 0 ? name : MString("tRivet");
    MDagPath curvePath;
    if (name.length() == 0 && rivetCurvePath(rivet, curvePath))
    {
        curvePath.pop();
        base = safeName(curvePath.partialPathName()) + "_tRivet";
    }
    const MString xf = trimResult(melStr(MString("createNode transform -name \"") + base + "\";"));
    if (xf.length() == 0) return MString();
    const MString shape = trimResult(melStr(MString("createNode tRivetLocator -name \"") + xf + "Shape\" -parent \"" + xf + "\";"));
    if (shape.length() == 0)
    {
        melExec(MString("delete \"") + xf + "\";");
        return MString();
    }
    melExec(MString("connectAttr -f \"") + rivet + ".oAnchorMatrix\" \"" + xf + ".offsetParentMatrix\";");
    melExec(MString("connectAttr -f \"") + xf + ".matrix\" \"" + rivet + ".iHandleMatrix\";");
    melExec(MString("connectAttr -f \"") + rivet + ".oSegments\" \"" + shape + ".iSegments\";");

    undoCmds.append(MString("delete \"") + xf + "\";");
    createdNodes.append(xf);
    FEM_LOG(std::string("[FemBuilder] rivet locator ") + xf.asChar() + " for " + rivet.asChar());
    return xf;
}

static void deleteRivetAndLocator(const MString& rivet)
{
    const MString loc = rivetLocatorOf(rivet);
    if (loc.length() > 0) melExec(deleteIfExists(loc));
    melExec(deleteIfExists(rivet));
}

// tRivetToBone driving a rivet locator (its transform or its tRivetLocator shape), empty if obj is none.
static MString rivetOfLocator(const MString& obj)
{
    MSelectionList sl;
    MDagPath path;
    if (sl.add(obj) != MS::kSuccess || sl.getDagPath(0, path) != MS::kSuccess) return MString();
    if (path.node().hasFn(MFn::kLocator) || MFnDependencyNode(path.node()).typeName() == "tRivetLocator") path.pop();
    MFnDependencyNode fn(path.node());
    if (!fn.hasAttribute("offsetParentMatrix")) return MString();
    MPlugArray src;
    fn.findPlug("offsetParentMatrix", false).connectedTo(src, true, false);
    if (src.length() == 0) return MString();
    MFnDependencyNode fnSrc(src[0].node());
    return fnSrc.typeName() == "tRivetToBone" ? fnSrc.name() : MString();
}

// Rivet nodes designated by a list of rivet nodes, rivet locators and / or curves (a curve gives all its rivets).
static MStringArray rivetNodesOf(const MStringArray& objects)
{
    MStringArray all = melStrArr("ls -type tRivetToBone");
    MStringArray out;
    auto add = [&](const MString& r)
    {
        for (unsigned int i = 0; i < out.length(); ++i) if (out[i] == r) return;
        out.append(r);
    };
    for (unsigned int o = 0; o < objects.length(); ++o)
    {
        if (nodeTypeOf(objects[o]) == "tRivetToBone") { add(objects[o]); continue; }
        const MString viaLocator = rivetOfLocator(objects[o]);
        if (viaLocator.length() > 0) { add(viaLocator); continue; }
        MSelectionList sl;
        MDagPath curve;
        if (sl.add(objects[o]) != MS::kSuccess || sl.getDagPath(0, curve) != MS::kSuccess) continue;
        if (!curve.node().hasFn(MFn::kNurbsCurve)) curve.extendToShape();
        if (!curve.node().hasFn(MFn::kNurbsCurve)) continue;
        for (unsigned int i = 0; i < all.length(); ++i)
        {
            MDagPath rc;
            if (rivetCurvePath(all[i], rc) && rc.fullPathName() == curve.fullPathName()) add(all[i]);
        }
    }
    return out;
}

MStatus addRivetLocators(MStringArray& undoCmds, const MStringArray& objects, MStringArray& createdNodes)
{
    MStringArray rivets = rivetNodesOf(objects);
    if (rivets.length() == 0)
        rivets = melStrArr("ls -type tRivetToBone");   // no (usable) argument: every rivet
    int n = 0;
    for (unsigned int i = 0; i < rivets.length(); ++i)
    {
        if (rivetLocatorOf(rivets[i]).length() > 0) continue;
        if (createRivetLocator(rivets[i], undoCmds, createdNodes).length() > 0) ++n;
    }
    MGlobal::displayInfo(MString("[fem] Rivet locators created: ") + n);
    return MS::kSuccess;
}

int removeRivets(const MString& object)
{
    MStringArray objs;
    objs.append(object);
    MStringArray rivets = rivetNodesOf(objs);
    for (unsigned int i = 0; i < rivets.length(); ++i)
        deleteRivetAndLocator(rivets[i]);
    if (rivets.length() > 0)
        MGlobal::displayInfo(MString("[fem] Removed ") + (int)rivets.length() + " rivet(s) of " + object);
    return (int)rivets.length();
}

MStatus addRivetToBone(MStringArray& undoCmds, const MString& curveShape, const MIntArray& cvs,
                        const MString& boneMesh, MStringArray& createdNodes, const MString& locatorName)
{
    MDagPath curvePath;
    if (resolveCurveShape(curveShape, curvePath) != MS::kSuccess) return MS::kInvalidParameter;

    // No bone: unlinked rivet (free CV), linked later with linkRivets
    const bool linked = boneMesh.length() > 0;
    MString boneShape, boneTransform;
    MDagPath bonePath;
    if (linked)
    {
        if (resolveMesh(boneMesh, boneShape, boneTransform) != MS::kSuccess) return MS::kInvalidParameter;
        MSelectionList bsl;
        bsl.add(boneShape);
        bsl.getDagPath(0, bonePath);
    }

    // Bind first: nothing is created when it fails
    MIntArray tris;
    MDoubleArray bary, offset;
    int    anchorVerts[3] = {-1, -1, -1};
    double anchorBary[3] = {1.0, 0.0, 0.0};
    if (linked && TRivetToBoneNode::bindCVs(curvePath, bonePath, cvs, tris, bary, offset, anchorVerts, anchorBary) != MS::kSuccess)
    {
        MGlobal::displayError("[fem] tRivetToBone: bind failed");
        return MS::kFailure;
    }

    MDagPath curveXform = curvePath;
    curveXform.pop();
    const MString defName = safeName(curveXform.partialPathName()) + "_tRivetToBone1";
    // The first deformer of a curve creates its Orig shape: noted to remove it on undo
    const MString curveCreate = curvePath.fullPathName() + ".create";
    const MString upBefore = upstreamPlugOf(curveCreate);
    const MStringArray shapesBefore = melStrArr(MString("listRelatives -shapes -fullPath \"") + curveXform.fullPathName() + "\"");
    MStringArray made = melStrArr(MString("deformer -type tRivetToBone -name \"") + defName + "\" \""
                                  + curvePath.fullPathName() + "\";");
    if (made.length() == 0)
    {
        MGlobal::displayError("[fem] Failed to create tRivetToBone");
        return MS::kFailure;
    }
    const MString def = trimResult(made[0]);
    {
        MStringArray shapesAfter = melStrArr(MString("listRelatives -shapes -fullPath \"") + curveXform.fullPathName() + "\"");
        for (unsigned int i = 0; i < shapesAfter.length(); ++i)
        {
            bool known = false;
            for (unsigned int j = 0; j < shapesBefore.length() && !known; ++j) known = (shapesBefore[j] == shapesAfter[i]);
            if (known) continue;
            // run after the deformer is deleted: the curve gets its history (or nothing) back, the Orig goes
            const MString orig = trimResult(shapesAfter[i]);
            MString cmd = MString("if (`objExists \"") + orig + "\"`) { string $u[] = `listConnections -plugs 1 -source 1 "
                          "-destination 0 \"" + curveCreate + "\"`; if (size($u) > 0) disconnectAttr $u[0] \"" + curveCreate + "\"; ";
            if (upBefore.length() > 0) cmd += MString("connectAttr -f \"") + upBefore + "\" \"" + curveCreate + "\"; ";
            undoCmds.append(cmd + "delete \"" + orig + "\"; }");
        }
    }

    MSelectionList dsl;
    MObject dobj;
    dsl.add(def);
    dsl.getDependNode(0, dobj);
    MFnDependencyNode fnDef(dobj);
    {
        MFnIntArrayData fnI;
        MPlug pCv = fnDef.findPlug("cvIndices", false);
        pCv.setMObject(fnI.create(cvs));
        MPlug pTri = fnDef.findPlug("bindTriangles", false);
        pTri.setMObject(fnI.create(tris));
        MFnDoubleArrayData fnD;
        MPlug pBary = fnDef.findPlug("bindBary", false);
        pBary.setMObject(fnD.create(bary));
        MPlug pOff = fnDef.findPlug("bindOffset", false);
        pOff.setMObject(fnD.create(offset));

        // Handle anchor (closest bone point to the centroid of the rivetted CVs): the vertices of its triangle
        fnDef.findPlug("anchorTriangle", false).setInt(-1);
        MPlug pAtv = fnDef.findPlug("anchorTriangleVertices", false);
        for (unsigned int i = 0; i < 3; ++i) pAtv.child(i).setInt(anchorVerts[i]);
        MPlug pBr = fnDef.findPlug("anchorBary", false);
        for (unsigned int i = 0; i < 3; ++i) pBr.child(i).setDouble(anchorBary[i]);
    }
    if (linked)
        melExec(MString("connectAttr -f \"") + boneShape + ".worldMesh[0]\" \"" + def + ".rivetMesh\";");

    // Free at rest, rivetted after startFrame: time + startFrame of the solver (local startFrame without a solver).
    // The connections go with the node on delete, so the undo of the node covers them.
    melExec(MString("connectAttr -f time1.outTime \"") + def + ".time\";");
    // Moving a CV of the deformed curve writes shape.controlPoints (applied after the deformer): feed it back so
    // that the rivet binds the CV where the user left it and the shape does not add a fixed offset on top
    for (unsigned int k = 0; k < cvs.length(); ++k)
        melExec(MString("connectAttr -f \"") + curvePath.fullPathName() + ".controlPoints[" + cvs[k] + "]\" \""
                + def + ".cvTweak[" + cvs[k] + "]\";");
    {
        // The solver the bone mesh belongs to (the default one when it is among them): remove -all of another solver keeps it
        MString solverXf = fem_globals::getDefaultSolver();
        if (linked)
        {
            MStringArray simOf, boneOf;
            solversOfBody(boneMesh, simOf, boneOf);
            bool hasDefault = false;
            for (unsigned int i = 0; i < boneOf.length() && !hasDefault; ++i)
                hasDefault = solverXf.length() > 0 && MObjectHandle(nodeObject(boneOf[i])) == MObjectHandle(nodeObject(solverXf));
            if (!hasDefault && boneOf.length() > 0) solverXf = boneOf[0];
        }
        MSelectionList solverSl;
        if (solverXf.length() == 0 || solverSl.add(solverXf) != MS::kSuccess)
        {
            MStringArray all = melStrArr("ls -type tSolverTransform;");
            solverXf = all.length() > 0 ? all[0] : MString("");
        }
        if (solverXf.length() > 0)
            melExec(MString("connectAttr -f \"") + solverXf + ".startFrame\" \"" + def + ".startFrame\";");
        else
            melExec(MString("setAttr \"") + def + ".startFrame\" `playbackOptions -q -min`;");
    }

    undoCmds.append(MString("delete \"") + def + "\";");
    createdNodes.append(def);
    // undo deletes the locator first (commands replayed in reverse)
    createRivetLocator(def, undoCmds, createdNodes, locatorName);
    FEM_LOG(std::string("[FemBuilder] addRivetToBone ") + def.asChar() + " cvs=" + std::to_string(cvs.length())
            + (linked ? "" : " (unlinked)"));
    MGlobal::displayInfo(MString("[fem] Rivet to bone: ") + def + " (" + (int)cvs.length() + " CV"
                         + (linked ? MString(")") : MString(", not linked: fem -rivetLink)")));
    return MS::kSuccess;
}

// Closest mesh (full shape path) of meshes to a world point, empty when meshes is empty.
static MString closestMeshTo(const MPoint& p, const MStringArray& meshes)
{
    MString best;
    double  bestD = -1.0;
    for (unsigned int m = 0; m < meshes.length(); ++m)
    {
        MString shape, xf;
        if (resolveMesh(meshes[m], shape, xf) != MS::kSuccess) continue;
        MSelectionList sl;
        MDagPath path;
        if (sl.add(shape) != MS::kSuccess || sl.getDagPath(0, path) != MS::kSuccess) continue;
        MPoint q;
        if (MFnMesh(path).getClosestPoint(p, q, MSpace::kWorld) != MS::kSuccess) continue;
        const double d = p.distanceTo(q);
        if (bestD < 0.0 || d < bestD) { bestD = d; best = shape; }
    }
    return best;
}

MStatus addRivetCurveEnds(MStringArray& undoCmds, const MStringArray& curves, const MStringArray& meshes,
                          MStringArray& createdNodes)
{
    int n = 0;
    for (unsigned int c = 0; c < curves.length(); ++c)
    {
        MDagPath curvePath;
        if (resolveCurveShape(curves[c], curvePath) != MS::kSuccess) continue;
        MFnNurbsCurve fnCurve(curvePath);
        const int nCv = fnCurve.numCVs();
        if (nCv < 2)
        {
            MGlobal::displayWarning(MString("[fem] -rivetCurveEnds: ") + curvePath.partialPathName() + " has less than 2 CVs, skipped");
            continue;
        }
        MDagPath curveXform = curvePath;
        curveXform.pop();
        const MString base = safeName(curveXform.partialPathName());

        const int     ends[2]     = {0, nCv - 1};
        const char*   suffixes[2] = {"_tRivetIn", "_tRivetOut"};
        for (int e = 0; e < 2; ++e)
        {
            MPoint p;
            fnCurve.getCV(ends[e], p, MSpace::kWorld);
            MIntArray cv;
            cv.append(ends[e]);
            MStatus s = addRivetToBone(undoCmds, curvePath.fullPathName(), cv, closestMeshTo(p, meshes), createdNodes,
                                       base + suffixes[e]);
            if (s != MS::kSuccess) return s;
            ++n;
        }
    }
    MGlobal::displayInfo(MString("[fem] Rivets on curve ends: ") + n);
    return MS::kSuccess;
}

MStatus addRivetsOnCvs(MStringArray& undoCmds, const MString& curveShape, const MIntArray& cvs,
                       const MStringArray& meshes, MStringArray& createdNodes)
{
    MDagPath curvePath;
    if (resolveCurveShape(curveShape, curvePath) != MS::kSuccess) return MS::kInvalidParameter;
    MFnNurbsCurve fnCurve(curvePath);
    MDagPath curveXform = curvePath;
    curveXform.pop();
    const MString base = safeName(curveXform.partialPathName());

    // CVs rivetted already (by any rivet of this curve) are left alone
    std::vector<int> taken;
    MStringArray curveObj;
    curveObj.append(curvePath.fullPathName());
    MStringArray existing = rivetNodesOf(curveObj);
    for (unsigned int r = 0; r < existing.length(); ++r)
    {
        MSelectionList rs;
        MObject robj;
        if (rs.add(existing[r]) != MS::kSuccess || rs.getDependNode(0, robj) != MS::kSuccess) continue;
        MObject data = MFnDependencyNode(robj).findPlug("cvIndices", false).asMObject();
        if (data.isNull()) continue;
        const MIntArray used = MFnIntArrayData(data).array();
        for (unsigned int k = 0; k < used.length(); ++k) taken.push_back(used[k]);
    }

    int made = 0, skipped = 0, linked = 0;
    for (unsigned int k = 0; k < cvs.length(); ++k)
    {
        if (std::find(taken.begin(), taken.end(), cvs[k]) != taken.end()) { ++skipped; continue; }
        MPoint p;
        fnCurve.getCV(cvs[k], p, MSpace::kWorld);
        MIntArray one;
        one.append(cvs[k]);
        const MString bone = closestMeshTo(p, meshes);   // "" (no mesh): an unlinked rivet
        MStatus s = addRivetToBone(undoCmds, curvePath.fullPathName(), one, bone, createdNodes,
                                   base + "_tRivet" + cvs[k]);
        if (s != MS::kSuccess) return s;
        taken.push_back(cvs[k]);
        ++made;
        if (bone.length() > 0) ++linked;
    }
    MGlobal::displayInfo(MString("[fem] ") + curveXform.partialPathName() + ": " + made + " rivet(s), " + linked
                         + " linked" + (skipped > 0 ? MString(", ") + skipped + " CV(s) rivetted already" : MString()));
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Rivet link / re-projection. Both bake the handle into the CVs (shape tweaks) and rebind the rivet at the CV
// positions, at the start frame only (after it the rivet follows the bone).
// -----------------------------------------------------------------------

static MObject dependNodeOf(const MString& name)
{
    MSelectionList sl;
    MObject obj;
    if (sl.add(name) == MS::kSuccess) sl.getDependNode(0, obj);
    return obj;
}

// false (with an error) for a rivet that cannot be edited now: legacy rivet (time not connected, stored bind) or
// current time after its start frame.
static bool rivetEditable(const MString& rivet)
{
    MFnDependencyNode fn(dependNodeOf(rivet));
    if (!fn.findPlug("time", false).isConnected())
    {
        MGlobal::displayError(MString("[fem] ") + rivet + ": old rivet (time not connected), recreate it with fem -rivetToBone");
        return false;
    }
    const double t     = MAnimControl::currentTime().as(MTime::uiUnit());
    const int    start = fn.findPlug("startFrame", false).asInt();
    if (t > (double)start + 1e-4)
    {
        MGlobal::displayError(MString("[fem] ") + rivet + ": go to the start frame (" + start + ") to edit the rivet");
        return false;
    }
    return true;
}

static MIntArray rivetCvs(const MString& rivet)
{
    MFnDependencyNode fn(dependNodeOf(rivet));
    MFnIntArrayData   fnCv(fn.findPlug("cvIndices", false).asMObject());
    return fnCv.array();
}

// Bone shape path connected to rivetMesh, false when the rivet is not linked.
static bool rivetBonePath(const MString& rivet, MDagPath& out)
{
    MFnDependencyNode fn(dependNodeOf(rivet));
    MPlugArray src;
    fn.findPlug("rivetMesh", false).connectedTo(src, true, false);
    if (src.length() == 0) return false;
    MSelectionList sl;
    MFnDagNode fnDag(src[0].node());
    return sl.add(fnDag.fullPathName()) == MS::kSuccess && sl.getDagPath(0, out) == MS::kSuccess;
}

// Visible world positions of the rivetted CVs (handle included). Read through worldSpace so that the DG is
// evaluated after the plugs this command just changed.
static MPointArray rivetCvWorld(const MDagPath& curvePath, const MIntArray& cvs)
{
    MFnDependencyNode fnShape(curvePath.node());
    MObject geo = fnShape.findPlug("worldSpace", false).elementByLogicalIndex(curvePath.instanceNumber()).asMObject();
    MFnNurbsCurve fnCurve(geo);
    MPointArray out;
    for (unsigned int k = 0; k < cvs.length(); ++k)
    {
        MPoint p;
        fnCurve.getCV(cvs[k], p, MSpace::kObject);   // worldSpace data: object space = world
        out.append(p);
    }
    return out;
}

// Puts the rivetted CVs on targets (world): the locator goes back to identity (the handle is baked) and the shape
// tweaks (controlPoints, re-read by the rivet through cvTweak) take the difference. Undoable through undoCmds.
static void placeRivetCvs(MStringArray& undoCmds, const MString& rivet, const MDagPath& curvePath,
                          const MIntArray& cvs, const MPointArray& targets)
{
    const MString loc = rivetLocatorOf(rivet);
    if (loc.length() > 0)
    {
        MFnDependencyNode fnLoc(dependNodeOf(loc));
        const char*  attrs[3]    = {"translate", "rotate", "scale"};
        const double defaults[3] = {0.0, 0.0, 1.0};
        for (int a = 0; a < 3; ++a)
        {
            MPlug plug = fnLoc.findPlug(attrs[a], false);
            MString undo = MString("setAttr \"") + loc + "." + attrs[a] + "\"";
            bool    moved = false;
            for (unsigned int i = 0; i < 3; ++i)
            {
                MPlug  child = plug.child(i);
                double v     = child.asDouble();   // internal units (cm, radians)
                if (std::fabs(v - defaults[a]) > 1e-12) moved = true;
                if (a == 0)      v = MDistance(v, MDistance::internalUnit()).as(MDistance::uiUnit());
                else if (a == 1) v = MAngle(v, MAngle::internalUnit()).as(MAngle::uiUnit());
                undo += MString(" ") + melNum(v).c_str();
                child.setDouble(defaults[a]);
            }
            if (moved) undoCmds.append(undo + ";");
        }
    }

    const MMatrix     worldToLocal = curvePath.inclusiveMatrixInverse();
    const MPointArray now          = rivetCvWorld(curvePath, cvs);   // handle already reset
    MFnDependencyNode fnShape(curvePath.node());
    MPlug             cps = fnShape.findPlug("controlPoints", false);
    for (unsigned int k = 0; k < cvs.length() && k < targets.length() && k < now.length(); ++k)
    {
        const MVector delta = (targets[k] - now[k]) * worldToLocal;
        MPlug cp = cps.elementByLogicalIndex((unsigned)cvs[k]);
        MString undo = MString("setAttr \"") + curvePath.fullPathName() + ".controlPoints[" + cvs[k] + "]\"";
        for (unsigned int i = 0; i < 3; ++i)
        {
            MPlug  child = cp.child(i);
            const double v = child.asDouble();
            undo += MString(" ") + melNum(MDistance(v, MDistance::internalUnit()).as(MDistance::uiUnit())).c_str();
            child.setDouble(v + delta[i]);
        }
        undoCmds.append(undo + ";");
    }
}

static MString intArrayMel(const MString& plug, const MIntArray& a)
{
    MString cmd = MString("setAttr \"") + plug + "\" -type Int32Array " + (int)a.length();
    for (unsigned int i = 0; i < a.length(); ++i) cmd += MString(" ") + a[i];
    return cmd + ";";
}

static MString doubleArrayMel(const MString& plug, const MDoubleArray& a)
{
    MString cmd = MString("setAttr \"") + plug + "\" -type doubleArray " + (int)a.length();
    for (unsigned int i = 0; i < a.length(); ++i) cmd += MString(" ") + melNum(a[i]).c_str();
    return cmd + ";";
}

// Rebinds a rivet on a bone at the current (visible) CV positions: stored bind, handle anchor and linked vertices
// (vertices: one bone vertex per CV, empty = closest bone point). Undoable.
static MStatus rebindRivet(MStringArray& undoCmds, const MString& rivet, const MDagPath& curvePath,
                           const MDagPath& bonePath, const MIntArray& vertices = MIntArray())
{
    const MIntArray cvs = rivetCvs(rivet);
    MIntArray    tris;
    MDoubleArray bary, offset;
    int    anchorVerts[3] = {-1, -1, -1};
    double anchorBary[3] = {1.0, 0.0, 0.0};
    // One CV linked to a vertex: the handle anchor is that vertex (same triangulation as the node)
    const int anchorVertex = (cvs.length() == 1 && vertices.length() == 1) ? vertices[0] : -1;
    if (TRivetToBoneNode::bindCVs(curvePath, bonePath, cvs, tris, bary, offset, anchorVerts, anchorBary, anchorVertex) != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] ") + rivet + ": bind failed");
        return MS::kFailure;
    }

    MFnDependencyNode fn(dependNodeOf(rivet));
    MPlug pTri  = fn.findPlug("bindTriangles", false);
    MPlug pBary = fn.findPlug("bindBary", false);
    MPlug pOff  = fn.findPlug("bindOffset", false);
    MPlug pATr  = fn.findPlug("anchorTriangle", false);
    MPlug pAtv  = fn.findPlug("anchorTriangleVertices", false);
    MPlug pABr  = fn.findPlug("anchorBary", false);
    MPlug pVtx  = fn.findPlug("bindVertices", false);
    {
        MFnIntArrayData    oldTri(pTri.asMObject());
        MFnDoubleArrayData oldBary(pBary.asMObject());
        MFnDoubleArrayData oldOff(pOff.asMObject());
        MFnIntArrayData    oldVtx(pVtx.asMObject());
        undoCmds.append(intArrayMel(rivet + ".bindVertices", oldVtx.array()));
        undoCmds.append(intArrayMel(rivet + ".bindTriangles", oldTri.array()));
        undoCmds.append(doubleArrayMel(rivet + ".bindBary", oldBary.array()));
        undoCmds.append(doubleArrayMel(rivet + ".bindOffset", oldOff.array()));
        undoCmds.append(MString("setAttr \"") + rivet + ".anchorTriangle\" " + pATr.asInt() + ";");
        undoCmds.append(MString("setAttr \"") + rivet + ".anchorTriangleVertices\" " + pAtv.child(0).asInt() + " "
                        + pAtv.child(1).asInt() + " " + pAtv.child(2).asInt() + ";");
        undoCmds.append(MString("setAttr \"") + rivet + ".anchorBary\" " + melNum(pABr.child(0).asDouble()).c_str() + " "
                        + melNum(pABr.child(1).asDouble()).c_str() + " " + melNum(pABr.child(2).asDouble()).c_str() + ";");
    }
    MFnIntArrayData    fnI;
    MFnDoubleArrayData fnD;
    pTri.setMObject(fnI.create(tris));
    pBary.setMObject(fnD.create(bary));
    pOff.setMObject(fnD.create(offset));
    pATr.setInt(-1);
    for (unsigned int i = 0; i < 3; ++i) pAtv.child(i).setInt(anchorVerts[i]);
    for (unsigned int i = 0; i < 3; ++i) pABr.child(i).setDouble(anchorBary[i]);
    pVtx.setMObject(fnI.create(vertices));
    return MS::kSuccess;
}

MStatus linkRivets(MStringArray& undoCmds, const MStringArray& objects, const MString& mesh, MStringArray& linked)
{
    MString boneShape, boneTransform;
    if (resolveMesh(mesh, boneShape, boneTransform) != MS::kSuccess) return MS::kInvalidParameter;
    MDagPath bonePath;
    {
        MSelectionList bsl;
        bsl.add(boneShape);
        bsl.getDagPath(0, bonePath);
    }

    const MStringArray rivets = rivetNodesOf(objects);
    if (rivets.length() == 0)
    {
        MGlobal::displayError("[fem] -rivetLink: no rivet (tRivetToBone, rivet locator or rivetted curve) given");
        return MS::kInvalidParameter;
    }
    for (unsigned int r = 0; r < rivets.length(); ++r)
    {
        const MString rivet = rivets[r];
        MDagPath curvePath;
        if (!rivetEditable(rivet) || !rivetCurvePath(rivet, curvePath)) continue;

        // The CVs stay where they are seen: the handle (world axes while unlinked) is baked first, since the frame
        // it is expressed in changes with the bone
        const MIntArray cvs = rivetCvs(rivet);
        placeRivetCvs(undoCmds, rivet, curvePath, cvs, rivetCvWorld(curvePath, cvs));

        const MString previous = upstreamPlugOf(rivet + ".rivetMesh");
        const MString source   = boneShape + ".worldMesh[0]";
        MDagPath current;
        if (!rivetBonePath(rivet, current) || !(current == bonePath))   // already on this mesh: nothing to connect
        {
            if (previous.length() > 0)
                undoCmds.append(MString("connectAttr -f \"") + previous + "\" \"" + rivet + ".rivetMesh\";");
            else
                undoCmds.append(MString("disconnectAttr \"") + source + "\" \"" + rivet + ".rivetMesh\";");
            melExec(MString("connectAttr -f \"") + source + "\" \"" + rivet + ".rivetMesh\";");
        }

        if (rebindRivet(undoCmds, rivet, curvePath, bonePath) != MS::kSuccess) continue;
        linked.append(rivet);
        MGlobal::displayInfo(MString("[fem] Rivet ") + rivet + " linked to " + boneTransform);
    }
    return MS::kSuccess;
}

// Closest vertex of a mesh to p (world), -1 for an empty mesh.
static int closestVertex(const MPointArray& pts, const MPoint& p)
{
    int    best   = -1;
    double bestD2 = -1.0;
    for (unsigned int i = 0; i < pts.length(); ++i)
    {
        const double d2 = (pts[i] - p) * (pts[i] - p);
        if (bestD2 < 0.0 || d2 < bestD2) { bestD2 = d2; best = (int)i; }
    }
    return best;
}

MStatus updateRivets(MStringArray& undoCmds, const MStringArray& objects, RivetUpdateMode mode, MStringArray& updated)
{
    MStringArray rivets = objects.length() > 0 ? rivetNodesOf(objects) : melStrArr("ls -type tRivetToBone");
    if (rivets.length() == 0)
    {
        MGlobal::displayWarning("[fem] -rivetUpdate: no rivet (tRivetToBone, rivet locator or rivetted curve) given");
        return MS::kSuccess;
    }
    for (unsigned int r = 0; r < rivets.length(); ++r)
    {
        const MString rivet = trimResult(rivets[r]);
        MDagPath curvePath, bonePath;
        if (!rivetBonePath(rivet, bonePath))
        {
            MGlobal::displayWarning(MString("[fem] -rivetUpdate: ") + rivet + " is not linked to a mesh (fem -rivetLink), skipped");
            continue;
        }
        if (!rivetEditable(rivet) || !rivetCurvePath(rivet, curvePath)) continue;

        // Current rivet position (handle included): kept, or snapped on the bone
        const MIntArray cvs = rivetCvs(rivet);
        MPointArray targets = rivetCvWorld(curvePath, cvs);
        MFnMesh     fnBone(bonePath);
        MPointArray bonePts;
        fnBone.getPoints(bonePts, MSpace::kWorld);
        MIntArray vertices;   // empty: closest bone point (kSnapClosestPoint)
        for (unsigned int k = 0; k < targets.length(); ++k)
        {
            if (mode == kSnapClosestPoint)
            {
                MPoint q = targets[k];
                fnBone.getClosestPoint(targets[k], q, MSpace::kWorld);
                targets[k] = q;
                continue;
            }
            const int v = closestVertex(bonePts, targets[k]);
            vertices.append(v);
            if (mode == kSnapVertex && v >= 0) targets[k] = bonePts[v];
        }
        placeRivetCvs(undoCmds, rivet, curvePath, cvs, targets);

        if (rebindRivet(undoCmds, rivet, curvePath, bonePath, vertices) != MS::kSuccess) continue;
        updated.append(rivet);
    }
    const char* what = mode == kSnapClosestPoint ? "snapped on the closest point: "
                     : mode == kSnapVertex       ? "snapped on and linked to the closest vertex: "
                                                 : "linked to the closest vertex (kept in place): ";
    MGlobal::displayInfo(MString("[fem] Rivets ") + what + (int)updated.length());
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// tRestShape: add / remove targets / remove disconnected / remove node
// One node per tissue, appended at the end of the payload chain like addFiber (layers accumulate).
// -----------------------------------------------------------------------

struct RestShapeChainInfo
{
    bool    hasGeo   = false;   // the mesh has a tGeo (it is simulated or a collider)
    bool    isCloth  = false;
    bool    hasTets  = false;
    MString restShape;          // existing tRestShape of the tissue
    MString last;               // last payload node (tMaterial / tFiber / tRestShape)
};

static RestShapeChainInfo inspectRestShapeChain(const MString& meshTransform)
{
    RestShapeChainInfo info;
    MString node = findTGeoOf(meshTransform);
    info.hasGeo = node.length() > 0;
    MString lastMat;
    walkPayloadChain(meshTransform, lastMat, info.last);
    for (int guard = 0; guard < 64 && node.length() > 0; ++guard)
    {
        MStringArray dsts = melStrArr(MString("listConnections -source false -destination true \"") + node + ".oGeo\"");
        MString next;
        for (unsigned int i = 0; i < dsts.length() && next.length() == 0; ++i)
        {
            const MString t = nodeTypeOf(dsts[i]);
            if (t == "tTissue" || t == "tCloth" || t == "tTets" || t == "tMaterial" || t == "tFiber" || t == "tRestShape" || t == "tCollisionMap")
            {
                next = trimResult(dsts[i]);
                if (t == "tCloth") info.isCloth = true;
                if (t == "tTets") info.hasTets = true;
                if (t == "tRestShape" && info.restShape.length() == 0) info.restShape = next;
            }
        }
        node = next;
    }
    return info;
}

// Vertex and triangle counts of a mesh shape (the neutral triangulation law, as TGeoNode counts it)
static bool restShapeMeshCounts(const MString& shape, int& nV, int& nTri)
{
    MSelectionList sl;
    MDagPath dp;
    if (sl.add(shape) != MS::kSuccess || sl.getDagPath(0, dp) != MS::kSuccess) return false;
    MFnMesh fn(dp);
    nV   = fn.numVertices();
    nTri = (int)oz_mesh_surface::triangle_count(fn);
    return true;
}

static bool restShapeNodeObject(const MString& node, MObject& obj)
{
    MSelectionList sl;
    return sl.add(node) == MS::kSuccess && sl.getDependNode(0, obj) == MS::kSuccess;
}

// Full path of the shape feeding target[idx] ("" when disconnected)
static MString restShapeTargetSource(const MString& node, int idx)
{
    const MString up = upstreamPlugOf(node + ".target[" + idx + "]");
    if (up.length() == 0) return MString();
    const std::string s = up.asChar();
    return MString(s.substr(0, s.find('.')).c_str());
}

// Logical indices of target / targetWeight / targetCache (union, sorted)
static std::vector<int> restShapeIndices(const MString& node)
{
    std::vector<int> out;
    MObject obj;
    if (!restShapeNodeObject(node, obj)) return out;
    MFnDependencyNode fn(obj);
    for (const char* attr : {"target", "targetWeight", "targetCache"})
    {
        MPlug arr = fn.findPlug(attr, false);
        for (unsigned int i = 0; i < arr.numElements(); ++i)
            out.push_back((int)arr.elementByPhysicalIndex(i).logicalIndex());
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// True when the shape feeding target[idx] is the given mesh shape
static bool restShapeTargetIs(const MString& node, int idx, const MDagPath& shapePath)
{
    const MString src = restShapeTargetSource(node, idx);
    MSelectionList a;
    MDagPath pa;
    return src.length() > 0 && a.add(src) == MS::kSuccess && a.getDagPath(0, pa) == MS::kSuccess && pa == shapePath;
}

// Alias for a new target: transform short name, sanitised, renamed when it already exists on the node
static MString restShapeUniqueAlias(const MString& node, const MString& transformName)
{
    std::string base = safeName(transformName).asChar();
    for (char& c : base)
        if (!(std::isalnum((unsigned char)c) || c == '_')) c = '_';
    if (base.empty() || std::isdigit((unsigned char)base[0])) base = "t" + base;

    MObject obj;
    restShapeNodeObject(node, obj);
    MFnDependencyNode fn(obj);
    auto exists = [&](const std::string& n)
    {
        MStatus st;
        fn.findPlug(MString(n.c_str()), false, &st);
        return st == MS::kSuccess || fn.hasAttribute(MString(n.c_str()));
    };
    std::string cand = base;
    for (int n = 1; exists(cand) && n < 1000; ++n) cand = base + std::to_string(n);
    return MString(cand.c_str());
}

// Removes target index idx (target, targetWeight, alias, cache) and records the MEL that restores it
static void restShapeRemoveIndex(MStringArray& undoCmds, const MString& node, int idx)
{
    MObject obj;
    if (!restShapeNodeObject(node, obj)) return;
    MFnDependencyNode fn(obj);
    MPlug wPlug = fn.findPlug("targetWeight", false).elementByLogicalIndex((unsigned int)idx);
    const MString alias = fn.plugsAlias(wPlug);
    const MString src   = restShapeTargetSource(node, idx);

    // Undo, a disconnected target too (removeDisconnected): the target mesh, the weight (its value or what drives it: a
    // line of action, an animCurve) and the alias
    const MString w = node + ".targetWeight[" + idx + "]";
    MString cmd;
    if (src.length() > 0)
        cmd += MString("connectAttr -f \"") + src + ".worldMesh[0]\" \"" + node + ".target[" + idx + "]\"; ";
    MPlugArray drivers;
    wPlug.connectedTo(drivers, true, false);
    if (drivers.length() > 0)
        cmd += MString("connectAttr -f \"") + drivers[0].name() + "\" \"" + w + "\"; ";
    else
        cmd += MString("setAttr \"") + w + "\" " + wPlug.asDouble() + "; ";
    if (alias.length() > 0)
        cmd += MString("aliasAttr \"") + alias + "\" \"" + w + "\";";
    undoCmds.append(cmd);

    if (alias.length() > 0)
        melExec(MString("aliasAttr -rm \"") + node + "." + alias + "\";");
    melExec(MString("catchQuiet(`removeMultiInstance -break true \"") + node + ".target[" + idx + "]\"`);");
    melExec(MString("catchQuiet(`removeMultiInstance -break true \"") + node + ".targetWeight[" + idx + "]\"`);");
    melExec(MString("catchQuiet(`removeMultiInstance -break true \"") + node + ".targetCache[" + idx + "]\"`);");
}

MStatus addRestShape(MStringArray& undoCmds, const MString& tissue, const MStringArray& targets,
                      const MString& solverShape, MStringArray& createdNodes, MString& resultNode)
{
    MString tissueShape, tissueXform;
    if (resolveMesh(tissue, tissueShape, tissueXform) != MS::kSuccess) return MS::kInvalidParameter;
    {
        // a source mesh of a multi-mesh body stands for its sim mesh
        const MString sim = simMeshOf(tissueXform);
        const MString simShape = (sim != tissueXform) ? visibleMeshShape(sim) : MString();
        if (simShape.length() > 0) { tissueXform = sim; tissueShape = simShape; }
    }

    const RestShapeChainInfo info = inspectRestShapeChain(tissueXform);
    if (info.isCloth)
    {
        MGlobal::displayError(MString("[fem] ") + safeName(tissueShape) + " is a cloth: a rest shape needs a tissue (tTets)");
        return MS::kInvalidParameter;
    }
    if (!info.hasGeo || !info.hasTets || info.last.length() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + safeName(tissueShape) + " must be a tissue, but has no tTets node");
        return MS::kInvalidParameter;
    }

    int tissueV = 0, tissueT = 0;
    if (!restShapeMeshCounts(tissueShape, tissueV, tissueT))
    {
        MGlobal::displayError(MString("[fem] Cannot read the mesh ") + tissueShape);
        return MS::kFailure;
    }

    // Validate every target before touching the scene
    std::vector<MString> tgtShapes, tgtXforms;
    for (unsigned int i = 0; i < targets.length(); ++i)
    {
        MString shape, xform;
        if (resolveMesh(targets[i], shape, xform) != MS::kSuccess) return MS::kInvalidParameter;

        if (xform == tissueXform || findTGeoOf(xform).length() > 0)
        {
            MGlobal::displayError(MString("[fem] cannot use ") + safeName(shape)
                                  + " as target because it is already a simulated Soft Body");
            return MS::kInvalidParameter;
        }
        for (size_t k = 0; k < tgtShapes.size(); ++k)
            if (tgtShapes[k] == shape)
            {
                MGlobal::displayError(MString("[fem] ") + safeName(shape) + " is given twice");
                return MS::kInvalidParameter;
            }
        if (info.restShape.length() > 0)
        {
            MSelectionList b;
            MDagPath pb;
            b.add(shape);
            b.getDagPath(0, pb);
            for (int idx : restShapeIndices(info.restShape))
                if (restShapeTargetIs(info.restShape, idx, pb))
                {
                    MGlobal::displayError(MString("[fem] ") + safeName(shape) + " is already a target shape of " + info.restShape);
                    return MS::kInvalidParameter;
                }
        }
        int nV = 0, nT = 0;
        if (!restShapeMeshCounts(shape, nV, nT) || nV != tissueV || nT != tissueT)
        {
            MGlobal::displayError(MString("[fem] Mesh topology mismatch. ") + safeName(tissueShape) + " has " + tissueT
                                  + " triangles and " + tissueV + " vertices, but " + safeName(shape) + " has " + nT
                                  + " triangles and " + nV + " vertices");
            return MS::kInvalidParameter;
        }
        tgtShapes.push_back(shape);
        tgtXforms.push_back(xform);
    }

    // Create the node when the tissue has none, appended at the end of the payload chain
    MString node = info.restShape;
    if (node.length() == 0)
    {
        const MString last = info.last;
        node = trimResult(melStr(MString("createNode tRestShape -name \"") + safeName(tissueXform) + "_tRestShape\";"));
        if (node.length() == 0)
        {
            MGlobal::displayError("[fem] Failed to create tRestShape");
            return MS::kFailure;
        }

        // Geometry stack (painting): node.input[0] <- last.outputGeometry[0], former consumers <- node.outputGeometry[0]
        {
            const MString lastOut = last + ".outputGeometry[0]";
            MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + lastOut + "\"");
            melExec(MString("connectAttr -f \"") + lastOut + "\" \"" + node + ".input[0].inputGeometry\";");
            for (unsigned int i = 0; i < dsts.length(); ++i)
            {
                const MString dst = trimResult(dsts[i]);
                if (dst == node + ".input[0].inputGeometry") continue;
                melExec(MString("connectAttr -f \"") + node + ".outputGeometry[0]\" \"" + dst + "\";");
            }
        }

        // Payload chain: last.oGeo -> node.iGeo -> (downstream | solver.iGeo)
        MStringArray downArr = melStrArr(MString("listConnections -plugs true -source false \"") + last + ".oGeo\"");
        const MString downstreamPlug = (downArr.length() > 0) ? trimResult(downArr[0]) : MString();
        melExec(MString("connectAttr -f \"") + last + ".oGeo\" \"" + node + ".iGeo\";");
        if (downstreamPlug.length() > 0)
        {
            melExec(MString("disconnectAttr \"") + last + ".oGeo\" \"" + downstreamPlug + "\";");
            melExec(MString("connectAttr -f \"") + node + ".oGeo\" \"" + downstreamPlug + "\";");
        }
        else
            connectNextFree(node, "oGeo", solverShape, "iGeo");

        // Undo: give the chain back to the former consumer, then drop the node
        MString undoNode;
        if (downstreamPlug.length() > 0)
            undoNode = MString("connectAttr -f \"") + last + ".oGeo\" \"" + downstreamPlug + "\"; ";
        undoCmds.append(undoNode + "delete \"" + node + "\";");
        createdNodes.append(node);
    }
    resultNode = node;

    // New index = max + 1 over target / targetWeight / targetCache (no compaction after a removal)
    int nextIdx = 0;
    for (int idx : restShapeIndices(node)) nextIdx = std::max(nextIdx, idx + 1);

    for (size_t k = 0; k < tgtShapes.size(); ++k, ++nextIdx)
    {
        const MString alias = restShapeUniqueAlias(node, tgtXforms[k]);
        melExec(MString("connectAttr -f \"") + tgtShapes[k] + ".worldMesh[0]\" \"" + node + ".target[" + nextIdx + "]\";");
        melExec(MString("setAttr \"") + node + ".targetWeight[" + nextIdx + "]\" 1;");
        melExec(MString("aliasAttr \"") + alias + "\" \"" + node + ".targetWeight[" + nextIdx + "]\";");

        undoCmds.append(MString("aliasAttr -rm \"") + node + "." + alias + "\";"
                        + " catchQuiet(`removeMultiInstance -break true \"" + node + ".target[" + nextIdx + "]\"`);"
                        + " catchQuiet(`removeMultiInstance -break true \"" + node + ".targetWeight[" + nextIdx + "]\"`);"
                        + " catchQuiet(`removeMultiInstance -break true \"" + node + ".targetCache[" + nextIdx + "]\"`);");
        FEM_LOG(std::string("[FemBuilder] addRestShape ") + node.asChar() + " target[" + std::to_string(nextIdx) + "] = " + alias.asChar());
    }

    MGlobal::displayInfo(MString("[fem] Rest shape: ") + node + " (" + (int)tgtShapes.size() + " target(s) added)");
    return MS::kSuccess;
}

// The tRestShape of a tissue (error message when absent)
static MStatus findRestShapeOf(const MString& tissue, MString& node)
{
    MString tissueShape, tissueXform;
    if (resolveMesh(tissue, tissueShape, tissueXform) != MS::kSuccess) return MS::kInvalidParameter;
    node = inspectRestShapeChain(tissueXform).restShape;
    if (node.length() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + safeName(tissueXform) + " has no tRestShape");
        return MS::kInvalidParameter;
    }
    return MS::kSuccess;
}

MStatus removeRestShapeTargets(MStringArray& undoCmds, const MString& tissue, const MStringArray& targets,
                                MString& resultNode)
{
    MString node;
    if (findRestShapeOf(tissue, node) != MS::kSuccess) return MS::kInvalidParameter;
    resultNode = node;

    // Resolve every target to its index first
    std::vector<int> found;
    for (unsigned int i = 0; i < targets.length(); ++i)
    {
        MString shape, xform;
        if (resolveMesh(targets[i], shape, xform) != MS::kSuccess) return MS::kInvalidParameter;
        MSelectionList b;
        MDagPath pb;
        b.add(shape);
        b.getDagPath(0, pb);

        int hit = -1;
        for (int idx : restShapeIndices(node))
            if (restShapeTargetIs(node, idx, pb)) { hit = idx; break; }
        if (hit < 0)
        {
            MGlobal::displayError(MString("[fem] ") + safeName(shape) + " is not a target shape of " + node);
            return MS::kInvalidParameter;
        }
        found.push_back(hit);
    }
    for (int idx : found) restShapeRemoveIndex(undoCmds, node, idx);
    MGlobal::displayInfo(MString("[fem] Rest shape: ") + node + " (" + (int)found.size() + " target(s) removed)");
    return MS::kSuccess;
}

MStatus removeRestShapeDisconnected(MStringArray& undoCmds, const MString& tissue, MString& resultNode)
{
    MString node;
    if (findRestShapeOf(tissue, node) != MS::kSuccess) return MS::kInvalidParameter;
    resultNode = node;

    int n = 0;
    for (int idx : restShapeIndices(node))
    {
        if (restShapeTargetSource(node, idx).length() > 0) continue;
        restShapeRemoveIndex(undoCmds, node, idx);
        ++n;
    }
    MGlobal::displayInfo(MString("[fem] Rest shape: ") + node + " (" + n + " disconnected target(s) removed)");
    return MS::kSuccess;
}

MStatus removeRestShapeNode(MStringArray& /*undoCmds*/, const MString& node)
{
    // Reconnect the payload chain first: upstream.oGeo -> every consumer of node.oGeo
    const MString up = upstreamPlugOf(node + ".iGeo");
    MStringArray dsts = melStrArr(MString("listConnections -plugs true -source false -destination true \"") + node + ".oGeo\"");
    freeRestShapeDrivers(node);
    if (up.length() > 0)
        for (unsigned int i = 0; i < dsts.length(); ++i)
            melExec(MString("connectAttr -f \"") + up + "\" \"" + trimResult(dsts[i]) + "\";");
    melExec(MString("delete \"") + node + "\";");
    MGlobal::displayInfo(MString("[fem] Removed ") + node);
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Maya fields: tFieldAdaptor, one per field, plugged on every selected body
// -----------------------------------------------------------------------

MString findBodyNode(const MString& meshTransform)
{
    const MString tgeo = findTGeoOf(meshTransform);
    if (tgeo.length() == 0) return MString();
    MStringArray dsts = melStrArr(MString("listConnections -source false -destination true \"") + tgeo + ".oGeo\"");
    for (unsigned int i = 0; i < dsts.length(); ++i)
    {
        const MString t = nodeTypeOf(dsts[i]);
        if (t == "tTissue" || t == "tCloth") return trimResult(dsts[i]);
    }
    return MString();
}

MStatus connectFields(MStringArray& undoCmds, const MStringArray& fieldShapes, const MStringArray& bodyNodes,
                       MStringArray& adaptorsOut)
{
    for (unsigned int f = 0; f < fieldShapes.length(); ++f)
    {
        const MString field = fieldShapes[f];

        // Reuse the adaptor already fed by this field (avoids a doubled force)
        MString adaptor;
        MStringArray existing = melStrArr(MString("listConnections -type tFieldAdaptor -source false -destination true \"")
                                          + field + ".message\"");
        if (existing.length() > 0) adaptor = trimResult(existing[0]);
        if (adaptor.length() == 0)
        {
            MStringArray parent = melStrArr(MString("listRelatives -parent \"") + field + "\"");
            const MString base = safeName(parent.length() > 0 ? trimResult(parent[0]) : field);
            adaptor = trimResult(melStr(MString("createNode tFieldAdaptor -name \"") + base + "_tFieldAdaptor\";"));
            if (adaptor.length() == 0) { MGlobal::displayError("[fem] Failed to create tFieldAdaptor"); return MS::kFailure; }
            undoCmds.append(MString("delete \"") + adaptor + "\";");
            melExec(MString("connectAttr -f \"") + field + ".message\" \"" + adaptor + ".field\";");
        }

        for (unsigned int b = 0; b < bodyNodes.length(); ++b)
        {
            const MString body = bodyNodes[b];
            bool linked = false;
            MStringArray fed = melStrArr(MString("listConnections -type tFieldAdaptor -source true -destination false \"")
                                         + body + ".fields\"");
            for (unsigned int k = 0; k < fed.length() && !linked; ++k) linked = (trimResult(fed[k]) == adaptor);
            if (linked) continue;
            int idx = 0;
            if (connectNextFree(adaptor, "outField", body, "fields", &idx) == MS::kSuccess)
                undoCmds.append(MString("removeMultiInstance -break true \"") + body + ".fields[" + idx + "]\";");
        }

        bool known = false;
        for (unsigned int k = 0; k < adaptorsOut.length() && !known; ++k) known = (adaptorsOut[k] == adaptor);
        if (!known) adaptorsOut.append(adaptor);
        FEM_LOG(std::string("[FemBuilder] connectFields ") + field.asChar() + " -> " + adaptor.asChar());
    }
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Reference-solver subtissues: parent tTissue.oChildTissue -> child tTissue.iParentTissue (messages). The child keeps its own payload
// chain; the solver shape routes it to its parent (docs/theory/attachments.rst). Lookups follow the payload (never listHistory).
// -----------------------------------------------------------------------

// Solver shape that consumes a payload chain starting at `node` (x.oGeo -> ... -> solverShape.iGeo[]), empty if none
static MString solverOfChain(MString node)
{
    for (int guard = 0; guard < 64 && node.length() > 0; ++guard)
    {
        MStringArray dsts = melStrArr(MString("listConnections -source false -destination true \"") + node + ".oGeo\"");
        MString next;
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            const MString t = nodeTypeOf(dsts[i]);
            if (t == "sofaSolverShape") return trimResult(dsts[i]);
            if (next.length() == 0 && (t == "tTissue" || t == "tTets" || t == "tMaterial" || t == "tFiber" || t == "tRestShape" || t == "tCollisionMap"))
                next = trimResult(dsts[i]);
        }
        node = next;
    }
    return MString();
}

// tTissue of a mesh (error message when the mesh has no tissue)
static MString tissueOfMesh(const MString& name, MString& meshTransformOut)
{
    MString shape;
    if (resolveMesh(name, shape, meshTransformOut) != MS::kSuccess) return MString();
    const MString body = findBodyNode(meshTransformOut);
    if (body.length() == 0 || nodeTypeOf(body) != "tTissue")
    {
        MGlobal::displayError(MString("[fem] ") + name + " is not a tissue (fem -tissue first)");
        return MString();
    }
    return body;
}

MStatus addSubtissue(MStringArray& undoCmds, const MString& parentMesh, const MStringArray& childMeshes,
                     MStringArray& childNodesOut)
{
    MString parentXform;
    const MString parent = tissueOfMesh(parentMesh, parentXform);
    if (parent.length() == 0) return MS::kInvalidParameter;
    const MString parentSolver = solverOfChain(parent);

    for (unsigned int c = 0; c < childMeshes.length(); ++c)
    {
        MString childXform;
        const MString child = tissueOfMesh(childMeshes[c], childXform);
        if (child.length() == 0) return MS::kInvalidParameter;
        if (child == parent)
        {
            MGlobal::displayError(MString("[fem] -addSubtissue: ") + childMeshes[c] + " cannot be its own subtissue");
            return MS::kInvalidParameter;
        }
        const MString childSolver = solverOfChain(child);
        if (parentSolver.length() > 0 && childSolver.length() > 0 && parentSolver != childSolver)
        {
            MGlobal::displayError(MString("[fem] -addSubtissue: ") + childMeshes[c] + " and " + parentMesh + " are not in the same solver");
            return MS::kInvalidParameter;
        }
        // Cycle: the child must not be an ancestor of the parent
        {
            MString cur = parent;
            for (int guard = 0; guard < 64 && cur.length() > 0; ++guard)
            {
                if (cur == child)
                {
                    MGlobal::displayError(MString("[fem] -addSubtissue: ") + childMeshes[c] + " is an ancestor of " + parentMesh + " (cycle)");
                    return MS::kInvalidParameter;
                }
                const MString up = upstreamPlugOf(cur + ".iParentTissue");
                cur = up.length() > 0 ? MString(up.asChar()) : MString();
                if (cur.length() > 0)
                {
                    const std::string str = cur.asChar();
                    cur = MString(str.substr(0, str.find('.')).c_str());
                }
            }
        }

        const MString newSrc = parent + ".oChildTissue";
        const MString dst    = child + ".iParentTissue";
        const MString oldSrc = upstreamPlugOf(dst);
        if (oldSrc == newSrc) { childNodesOut.append(child); continue; }   // already a child of this parent
        if (oldSrc.length() > 0)
        {
            // re-parent: the previous connection is removed (and restored by undo)
            melExec(MString("disconnectAttr \"") + oldSrc + "\" \"" + dst + "\";");
            undoCmds.append(MString("connectAttr \"") + oldSrc + "\" \"" + dst + "\";");
        }
        melExec(MString("connectAttr \"") + newSrc + "\" \"" + dst + "\";");
        undoCmds.append(MString("disconnectAttr \"") + newSrc + "\" \"" + dst + "\";");
        childNodesOut.append(child);
        FEM_LOG(std::string("[FemBuilder] subtissue: ") + child.asChar() + " -> " + parent.asChar());
    }
    return MS::kSuccess;
}

MStatus removeSubtissue(MStringArray& undoCmds, const MStringArray& childMeshes, MStringArray& childNodesOut)
{
    for (unsigned int c = 0; c < childMeshes.length(); ++c)
    {
        MString childXform;
        const MString child = tissueOfMesh(childMeshes[c], childXform);
        if (child.length() == 0) return MS::kInvalidParameter;
        const MString dst = child + ".iParentTissue";
        const MString src = upstreamPlugOf(dst);
        if (src.length() == 0)
        {
            MGlobal::displayWarning(MString("[fem] -removeSubtissue: ") + childMeshes[c] + " is not a subtissue, skipped");
            continue;
        }
        melExec(MString("disconnectAttr \"") + src + "\" \"" + dst + "\";");
        undoCmds.append(MString("connectAttr \"") + src + "\" \"" + dst + "\";");
        childNodesOut.append(child);
        FEM_LOG(std::string("[FemBuilder] subtissue removed: ") + child.asChar());
    }
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Fat relink (fem -fatInner / -fatOuter <fat> [mesh]): give a fat that lost its inner or outer mesh a new one.
// The body (tGeo, tTissue, tTets, materials, tFat settings and cuts) is kept: the new mesh gets an Orig, the fat
// deformers of the remaining mesh at the same geometry index, an embedder slot, and the tGeo / tFat inputs.
// -----------------------------------------------------------------------

// Node of a plug "node.attr" ("" for "")
static MString nodeOfPlug(const MString& plug)
{
    const std::string s = plug.asChar();
    return MString(s.substr(0, s.find('.')).c_str());
}

static int vertexCount(const MString& mesh)
{
    MSelectionList sel;
    MDagPath path;
    if (sel.add(mesh) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return 0;
    path.extendToShape();
    return MFnMesh(path).numVertices();
}

// tFat of a name: the node itself, a tFatProject, or a mesh of the body ("" when not found)
MString findFat(const MString& name)
{
    const MString t = nodeTypeOf(name);
    if (t == "tFat") return name;
    if (t == "tRetopo") return findFat(fatProjectOfRetopo(name));
    MString geo;
    if (t == "tFatProject")
    {
        MStringArray dst = melStrArr(MString("listConnections -plugs true -source false -destination true \"")
                                     + fatInnerPlug(name) + "\"");
        for (unsigned int i = 0; i < dst.length() && geo.length() == 0; ++i)
        {
            // the inner Orig, or tGeo itself once the inner is deleted (Maya reconnects oMesh to what the Orig fed)
            const MString node = nodeOfPlug(trimResult(dst[i]));
            if (nodeTypeOf(node) == "tGeo") { geo = node; break; }
            if (nodeTypeOf(node) != "mesh") continue;
            MStringArray geos = melStrArr(MString("listConnections -type tGeo -source false -destination true \"")
                                          + node + ".outMesh\"");
            if (geos.length() > 0) geo = trimResult(geos[0]);
        }
        if (geo.length() == 0)
        {
            // inner gone: the outer stack -> tTets -> tTissue -> tGeo
            MString outerXform, innerXform;
            fatProjectMeshes(name, outerXform, innerXform);
            if (outerXform.length() > 0) geo = findTGeoOf(outerXform);
        }
    }
    else
    {
        MSelectionList sel;
        MDagPath path;
        if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return MString();
        if (path.node().hasFn(MFn::kMesh)) path.pop();
        geo = findTGeoOf(path.fullPathName());
        if (geo.length() == 0)
        {
            // only the outer left: its chain goes through tTets, whose payload comes from the tGeo
            MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + path.fullPathName() + "\"");
            MString plug = vis.length() > 0 ? upstreamPlugOf(trimResult(vis[0]) + ".inMesh") : MString();
            MString node;
            int k = 0;
            for (int guard = 0; guard < 512 && geo.length() == 0 && splitOutputGeometryPlug(plug, node, k); ++guard)
            {
                if (nodeTypeOf(node) == "tTets")
                    geo = payloadRootTGeo(node);
                plug = upstreamPlugOf(node + ".input[" + k + "].inputGeometry");
            }
        }
    }
    if (geo.length() == 0) return MString();
    MStringArray fats = melStrArr(MString("listConnections -type tFat -source true -destination false \"") + geo + ".iFatData\"");
    return fats.length() > 0 ? trimResult(fats[0]) : MString();
}

// tTets of a name: the node itself, or the tTets in the deformer stack of a mesh (a source of a combined body resolves to
// its sim mesh). "" when not found.
MString findTets(const MString& name)
{
    if (nodeTypeOf(name) == "tTets") return name;
    MSelectionList sel;
    MDagPath path;
    if (sel.add(name) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return MString();
    if (path.node().hasFn(MFn::kMesh)) path.pop();
    const MString xform = simMeshOf(path.fullPathName());
    MStringArray vis = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + xform + "\"");
    MString plug = vis.length() > 0 ? upstreamPlugOf(trimResult(vis[0]) + ".inMesh") : MString();
    MString node;
    int k = 0;
    for (int guard = 0; guard < 512 && splitOutputGeometryPlug(plug, node, k); ++guard)
    {
        if (nodeTypeOf(node) == "tTets") return node;
        plug = upstreamPlugOf(node + ".input[" + k + "].inputGeometry");
    }
    return MString();
}

// Range of a source mesh in the sim mesh of its combined body (tPart): the sim mesh transform and the vertex offset of the
// source. False (simXform = the mesh, offset 0) when the mesh is not a source of a tPart.
bool sourceRangeInSim(const MString& meshXform, MString& simXform, int& offset)
{
    simXform = meshXform;
    offset = 0;
    int k = -1;
    const MString tpart = tPartOfSource(meshXform, &k);
    if (tpart.length() == 0 || k < 0) return false;
    const MString sim = simMeshOfTPart(tpart);
    if (sim.length() == 0) return false;
    MSelectionList sel;
    MObject obj;
    if (sel.add(tpart) != MS::kSuccess || sel.getDependNode(0, obj) != MS::kSuccess) return false;
    const MIntArray counts = intArrayOf(MFnDependencyNode(obj), "partCounts");
    for (int i = 0; i < k && i < (int)counts.length(); ++i) offset += counts[i];
    simXform = sim;
    return true;
}

// Logical indices of a multi attribute ("getAttr -multiIndices"), empty when none
static MIntArray multiIndices(const MString& plug)
{
    MIntArray out;
    MGlobal::executeCommand(MString("getAttr -multiIndices \"") + plug + "\"", out, false, false);
    return out;
}

// -----------------------------------------------------------------------
// Topology change of a source mesh of a multi-mesh body (fem -fatRetopo, relink): the tPart is rebuilt (partCounts) and
// the maps of the sim mesh stack follow, by closest vertex of the source range at the old state; the other ranges are
// copied as they are.
// -----------------------------------------------------------------------

// For every point of `to`, the index of the closest point of `from` (uniform grid, rings of cells)
static std::vector<int> nearestPointMap(const MPointArray& from, const MPointArray& to)
{
    std::vector<int> out(to.length(), -1);
    const unsigned int n = from.length();
    if (n == 0) return out;
    MPoint lo = from[0], hi = from[0];
    for (unsigned int i = 1; i < n; ++i)
    {
        lo.x = std::min(lo.x, from[i].x); lo.y = std::min(lo.y, from[i].y); lo.z = std::min(lo.z, from[i].z);
        hi.x = std::max(hi.x, from[i].x); hi.y = std::max(hi.y, from[i].y); hi.z = std::max(hi.z, from[i].z);
    }
    const double dim[3] = {hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    const double maxDim = std::max(std::max(dim[0], dim[1]), std::max(dim[2], 1e-9));
    const int perAxis = std::max(1, (int)std::cbrt((double)n) * 2);
    const double cell = maxDim / perAxis;
    int res[3];
    for (int a = 0; a < 3; ++a) res[a] = std::min(perAxis, std::max(1, (int)std::ceil(dim[a] / cell)));
    auto coord = [&](double v, double base, int a) { return std::min(res[a] - 1, std::max(0, (int)((v - base) / cell))); };
    std::vector<std::vector<int>> grid((size_t)res[0] * res[1] * res[2]);
    auto cellIndex = [&](int cx, int cy, int cz) { return ((size_t)cz * res[1] + cy) * res[0] + cx; };
    for (unsigned int i = 0; i < n; ++i)
        grid[cellIndex(coord(from[i].x, lo.x, 0), coord(from[i].y, lo.y, 1), coord(from[i].z, lo.z, 2))].push_back((int)i);
    const int maxRing = std::max(res[0], std::max(res[1], res[2]));
    for (unsigned int j = 0; j < to.length(); ++j)
    {
        const MPoint& q = to[j];
        const int cx = coord(q.x, lo.x, 0), cy = coord(q.y, lo.y, 1), cz = coord(q.z, lo.z, 2);
        double best = 1e300;
        int bestIdx = -1;
        for (int r = 0; r <= maxRing; ++r)
        {
            // the points of the ring r are at least (r - 1) cells away: stop when the best is closer than that
            if (bestIdx >= 0 && r > 1 && best <= ((r - 1) * cell) * ((r - 1) * cell)) break;
            for (int z = std::max(0, cz - r); z <= std::min(res[2] - 1, cz + r); ++z)
                for (int y = std::max(0, cy - r); y <= std::min(res[1] - 1, cy + r); ++y)
                    for (int x = std::max(0, cx - r); x <= std::min(res[0] - 1, cx + r); ++x)
                    {
                        if (std::max(std::abs(x - cx), std::max(std::abs(y - cy), std::abs(z - cz))) != r) continue;
                        for (int i : grid[cellIndex(x, y, z)])
                        {
                            const double dx = from[(unsigned int)i].x - q.x, dy = from[(unsigned int)i].y - q.y,
                                         dz = from[(unsigned int)i].z - q.z;
                            const double d2 = dx * dx + dy * dy + dz * dz;
                            if (d2 < best) { best = d2; bestIdx = i; }
                        }
                    }
        }
        out[j] = bestIdx;
    }
    return out;
}

PartSnapshot snapshotPart(const MString& tpart, int part)
{
    PartSnapshot snap;
    MSelectionList sl;
    MObject obj;
    if (tpart.length() == 0 || sl.add(tpart) != MS::kSuccess || sl.getDependNode(0, obj) != MS::kSuccess) return snap;
    MFnDependencyNode fn(obj);
    const MIntArray counts = intArrayOf(fn, "partCounts");
    if (part < 0 || (unsigned int)part >= counts.length()) return snap;
    snap.tpart = tpart;
    snap.part = part;
    snap.counts = counts;
    for (unsigned int i = 0; i < counts.length(); ++i)
    {
        if ((int)i < part) snap.offset += counts[i];
        snap.total += counts[i];
    }
    snap.count = counts[(unsigned int)part];
    // The combined mesh as the last valid evaluation of the tPart left it (it keeps it when a part is missing)
    MObject mesh = fn.findPlug("outMesh", false).asMObject();
    if (!mesh.isNull())
    {
        MFnMesh fm(mesh);
        if (fm.numVertices() == snap.total)
        {
            MPointArray all;
            fm.getPoints(all, MSpace::kObject);
            for (int i = 0; i < snap.count; ++i) snap.pts.append(all[(unsigned int)(snap.offset + i)]);
        }
    }
    return snap;
}

PartSnapshot snapshotPartOfSource(const MString& sourceXform)
{
    int part = -1;
    const MString tpart = tPartOfSource(sourceXform, &part);
    return snapshotPart(tpart, part);
}

// setAttr command of a vector on a plug (doubleArray attribute, or the range [0:n-1] of a multi attribute)
static MString vectorSetCmd(const MString& plug, const std::vector<double>& v, bool doubleArray)
{
    std::string s;
    s.reserve(v.size() * 8 + 64);
    char buf[40];
    for (double x : v)
    {
        std::snprintf(buf, sizeof(buf), " %.9g", x);
        s += buf;
    }
    if (doubleArray)
        return MString("setAttr \"") + plug + "\" -type \"doubleArray\" " + (int)v.size() + s.c_str() + ";";
    return MString("setAttr -s ") + (int)v.size() + " \"" + plug + "[0:" + (int)(v.size() - 1) + "]\"" + s.c_str() + ";";
}

MStatus remapPartMaps(const PartSnapshot& snap, int newCount, MStringArray& undoCmds)
{
    if (snap.tpart.length() == 0 || newCount == snap.count) return MS::kSuccess;
    const int newTotal = snap.total - snap.count + newCount;

    // 1. partCounts: the tPart accepts the new vertex count of the part
    MIntArray newCounts = snap.counts;
    newCounts[(unsigned int)snap.part] = newCount;
    auto countsCmd = [&](const MIntArray& c) {
        MString cmd = MString("setAttr \"") + snap.tpart + ".partCounts\" -type \"Int32Array\" " + (int)c.length();
        for (unsigned int i = 0; i < c.length(); ++i) cmd += MString(" ") + c[i];
        return cmd + ";";
    };
    melExec(countsCmd(newCounts));
    undoCmds.append(countsCmd(snap.counts));

    // 2. Where each vertex of the new range comes from (closest vertex of the old range, world)
    MSelectionList sl;
    MObject obj;
    sl.add(snap.tpart);
    sl.getDependNode(0, obj);
    MObject mesh = MFnDependencyNode(obj).findPlug("outMesh", false).asMObject();
    std::vector<int> from((size_t)newCount, -1);
    if (!mesh.isNull() && MFnMesh(mesh).numVertices() == newTotal && snap.pts.length() == (unsigned int)snap.count)
    {
        MPointArray all, range;
        MFnMesh(mesh).getPoints(all, MSpace::kObject);
        for (int i = 0; i < newCount; ++i) range.append(all[(unsigned int)(snap.offset + i)]);
        from = nearestPointMap(snap.pts, range);
    }
    else
        MGlobal::displayWarning(MString("[fem] ") + snap.tpart + ": the old shape of the part is not available, its maps are "
                                "reset to 0 on the new range");
    auto remap = [&](const std::vector<double>& old) {
        std::vector<double> out((size_t)newTotal, 0.0);
        for (int i = 0; i < snap.offset && (size_t)i < old.size(); ++i) out[(size_t)i] = old[(size_t)i];
        for (int j = 0; j < newCount; ++j)
            if (from[(size_t)j] >= 0 && (size_t)(snap.offset + from[(size_t)j]) < old.size())
                out[(size_t)(snap.offset + j)] = old[(size_t)(snap.offset + from[(size_t)j])];
        for (int i = snap.offset + snap.count; i < snap.total && (size_t)i < old.size(); ++i)
            out[(size_t)(i - snap.count + newCount)] = old[(size_t)i];
        return out;
    };

    // 3. The maps of the sim mesh stack
    const MString simXform = simMeshOfTPart(snap.tpart);
    const MString simShape = simXform.length() > 0 ? visibleMeshShape(simXform) : MString();
    int nMaps = 0;
    MString plug = simShape.length() > 0 ? upstreamPlugOf(simShape + ".inMesh") : MString();
    MString node;
    int k = 0;
    for (int guard = 0; guard < 512 && splitOutputGeometryPlug(plug, node, k); ++guard)
    {
        const MString t = nodeTypeOf(node);
        if (t == "tTets" || t == "tMaterial" || t == "tFiber" || t == "tRestShape" || t == "tCollisionMap" || t == "tAttachment")
        {
            const MString w = node + ".weightList[" + k + "].weights";
            const MString drop = MString("catchQuiet(`removeMultiInstance -break true \"") + node + ".weightList[" + k + "]\"`);";
            if (multiIndices(w).length() > 0)
            {
                MDoubleArray old;
                MGlobal::executeCommand(MString("getAttr \"") + w + "[0:" + (snap.total - 1) + "]\"", old, false, false);
                if ((int)old.length() == snap.total)
                {
                    std::vector<double> oldV(old.length());
                    for (unsigned int i = 0; i < old.length(); ++i) oldV[i] = old[i];
                    const std::vector<double> newV = remap(oldV);
                    melExec(drop);
                    melExec(vectorSetCmd(w, newV, false));
                    // undo: the old values (same size as before the change)
                    undoCmds.append(vectorSetCmd(w, oldV, false));   // run in reverse: the drop first, then the values
                    undoCmds.append(drop);
                    ++nMaps;
                }
            }
            if (t == "tFiber")
            {
                MDoubleArray ep;
                MGlobal::executeCommand(MString("getAttr \"") + node + ".endPoints\"", ep, false, false);
                if ((int)ep.length() == snap.total)
                {
                    std::vector<double> oldV(ep.length());
                    for (unsigned int i = 0; i < ep.length(); ++i) oldV[i] = ep[i];
                    const std::vector<double> newV = remap(oldV);
                    melExec(vectorSetCmd(node + ".endPoints", newV, true));
                    undoCmds.append(vectorSetCmd(node + ".endPoints", oldV, true));
                    ++nMaps;
                }
            }
        }
        plug = upstreamPlugOf(node + ".input[" + k + "].inputGeometry");
    }
    MGlobal::displayInfo(MString("[fem] ") + snap.tpart + ": part " + snap.part + " went from " + snap.count + " to " + newCount
                         + " vertices, " + nMaps + " map(s) of the sim mesh carried by closest vertex");
    return MS::kSuccess;
}

MStatus relinkFatMesh(MStringArray& undoCmds, const MString& fatName, int side, const MString& meshName,
                      const MString& solverShape, MStringArray& createdNodes)
{
    const char* flag = side == 0 ? "-fatInner" : "-fatOuter";
    const char* sideName = side == 0 ? "inner" : "outer";
    const MString fat = findFat(fatName);
    if (fat.length() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": " + fatName + " is not a fat (tFat, tFatProject or a fat mesh)");
        return MS::kInvalidParameter;
    }
    const char* sidePlug[2] = {"iInner", "iOuter"};
    // a source that is not a mesh shape is the history of a deleted mesh (Maya reconnects it): missing too
    auto meshSource = [](const MString& plug) {
        const MString src = upstreamPlugOf(plug);
        return src.length() > 0 && nodeTypeOf(nodeOfPlug(src)) == "mesh" ? src : MString();
    };
    const MString ghost = nodeOfPlug(upstreamPlugOf(fat + "." + sidePlug[side]));
    if (meshSource(fat + "." + sidePlug[side]).length() > 0)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": " + fat + " already has its " + sideName
                              + " mesh: remove that mesh first");
        return MS::kInvalidParameter;
    }
    MStringArray geos = melStrArr(MString("listConnections -type tGeo -source false -destination true \"") + fat + ".oFat\"");
    if (geos.length() == 0) { MGlobal::displayError(MString("[fem] ") + flag + ": no tGeo on " + fat); return MS::kFailure; }
    const MString geo = trimResult(geos[0]);
    const MString tpart = tPartOfTGeo(geo);
    if (tpart.length() == 0) { MGlobal::displayError(MString("[fem] ") + flag + ": " + fat + " has no tPart"); return MS::kFailure; }
    const MString simXform = simMeshOfTPart(tpart);
    const MString simShape = simXform.length() > 0 ? visibleMeshShape(simXform) : MString();
    if (simShape.length() == 0) { MGlobal::displayError(MString("[fem] ") + flag + ": the sim mesh of " + fat + " is missing"); return MS::kFailure; }

    // Old state of the part (the tPart keeps its last valid output while the mesh is missing)
    const PartSnapshot snap = snapshotPart(tpart, side);

    // The remaining mesh: the other side of the fat (a projected inner is generated from its tFatProject)
    const char* otherPlug[2] = {"iOuter", "iInner"};
    const MString otherSrc = meshSource(fat + "." + otherPlug[side]);
    if (otherSrc.length() == 0)
    {
        MGlobal::displayError(MString("[fem] ") + flag + ": " + fat + " has neither its inner nor its outer mesh: "
                              "rebuild the fat (fem -fat)");
        return MS::kFailure;
    }
    const MString otherXform = transformOfPlug(otherSrc);
    const MString fatProject = findFatProject(otherXform);   // the remaining mesh belongs to a projected fat

    // The new mesh: given, or generated from the projection (inner of a projected fat)
    MString shape, xform;
    if (side == 0 && fatProject.length() > 0)
    {
        if (meshName.length() > 0)
        {
            MGlobal::displayError(MString("[fem] -fatInner: ") + fat + " is a projected fat, its inner is generated: "
                                  "give the fat only");
            return MS::kInvalidParameter;
        }
        MSelectionList sel;
        MObject fpObj;
        sel.add(fatProject);
        sel.getDependNode(0, fpObj);
        MObject meshData = fatProjectInnerData(fatProject);
        if (meshData.isNull() || MFnMesh(meshData).numVertices() == 0)
        {
            MGlobal::displayError(MString("[fem] -fatInner: the projection of ") + fatProject + " is empty");
            return MS::kFailure;
        }
        const MString base = safeName(otherXform);
        const MString xName = trimResult(melStr(MString("createNode transform -name \"") + base + "_fatInner\";"));
        MSelectionList xs;
        MObject xObj;
        xs.add(xName);
        xs.getDependNode(0, xObj);
        MObject shapeObj = MFnMesh().copy(meshData, xObj);
        MDagPath shapePath;
        MDagPath::getAPathTo(shapeObj, shapePath);
        melExec(MString("rename \"") + shapePath.fullPathName() + "\" \"" + base + "_fatInnerShape\";");
        MDagPath::getAPathTo(shapeObj, shapePath);
        shape = shapePath.fullPathName();
        shapePath.pop();
        xform = shapePath.fullPathName();
        melExec(MString("sets -edit -forceElement initialShadingGroup \"") + shape + "\";");
        undoCmds.append(MString("if (`objExists \"") + xform + "\"`) delete \"" + xform + "\";");
        createdNodes.append(xform);
    }
    else
    {
        if (meshName.length() == 0)
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": give the fat then the new " + sideName + " mesh");
            return MS::kInvalidParameter;
        }
        if (resolveMesh(meshName, shape, xform) != MS::kSuccess) return MS::kInvalidParameter;
        if (findTGeoOf(xform).length() > 0)
        {
            MGlobal::displayError(MString("[fem] ") + flag + ": " + xform + " is already simulated");
            return MS::kInvalidParameter;
        }
        MStringArray vs = melStrArr(MString("listRelatives -shapes -noIntermediate -fullPath \"") + xform + "\"");
        if (vs.length() > 0) shape = trimResult(vs[0]);
    }

    // The tPart accepts the new vertex count before the new part is connected (no transient mismatch message); the maps
    // of the sim mesh follow below
    {
        const int nVerts = vertexCount(shape);
        if (snap.tpart.length() > 0 && snap.count != nVerts)
        {
            MIntArray c = snap.counts;
            c[(unsigned int)side] = nVerts;
            MString cmd = MString("setAttr \"") + tpart + ".partCounts\" -type \"Int32Array\" " + (int)c.length();
            for (unsigned int i = 0; i < c.length(); ++i) cmd += MString(" ") + c[i];
            melExec(cmd + ";");
        }
    }

    // 1. The orphan tSplit of the deleted mesh goes; the new mesh gets its own (it creates the Orig, rest shape)
    MStringArray oldSplits = melStrArr(MString("listConnections -type tSplit -source false -destination true \"") + tpart + ".oPartInfo\"");
    for (unsigned int i = 0; i < oldSplits.length(); ++i)
    {
        const MString sp = trimResult(oldSplits[i]);
        if (nodeTypeOf(sp) == "tSplit" && melStr(MString("getAttr \"") + sp + ".partIndex\"").asInt() == side
            && upstreamPlugOf(sp + ".input[0].inputGeometry").length() == 0)
            melExec(MString("delete \"") + sp + "\";");
    }
    MStringArray sArr = melStrArr(MString("deformer -type tSplit -name \"") + safeName(xform) + "_tSplit\" \"" + xform + "\"");
    if (sArr.length() == 0) { MGlobal::displayError(MString("[fem] ") + flag + ": failed to create the tSplit"); return MS::kFailure; }
    const MString split = trimResult(sArr[0]);
    const MString orig = origShapeOf(xform);
    undoCmds.append(deleteIfExists(split));
    createdNodes.append(split);
    if (orig.length() == 0) { MGlobal::displayError(MString("[fem] ") + flag + ": no rest shape for " + xform); return MS::kFailure; }

    // 2. The projected fat: the inner takes its tFatProject at the head of its stack; a new outer is read by the tFatProject
    if (side == 1 && fatProject.length() > 0)
    {
        melExec(MString("connectAttr -f \"") + orig + ".outMesh\" \"" + fatProject + ".input[0].inputGeometry\";");
        melExec(MString("setAttr \"") + fatProject + ".outerRestMatrix\" -type \"matrix\"" + worldMatrixValues(xform) + ";");
    }
    else if (side == 0 && fatProject.length() > 0)
        insertFatProject(undoCmds, fatProject, otherXform, xform, flag);

    // 3. Rest mesh into the tPart and the tFat, the sim mesh into the tSplit
    melExec(MString("setAttr \"") + split + ".partIndex\" " + side + ";");
    melExec(MString("connectAttr -f \"") + tpart + ".oPartInfo\" \"" + split + ".iPartInfo\";");
    melExec(MString("connectAttr -f \"") + simShape + ".worldMesh[0]\" \"" + split + ".iSimMesh\";");
    melExec(MString("connectAttr -f \"") + orig + ".outMesh\" \"" + tpart + ".iPart[" + side + "].iPartMesh\";");
    melExec(MString("connectAttr -f \"") + xform + ".worldMatrix[0]\" \"" + tpart + ".iPart[" + side + "].iPartMatrix\";");
    melExec(MString("connectAttr -f \"") + orig + ".outMesh\" \"" + fat + "." + sidePlug[side] + "\";");
    melExec(MString("connectAttr -f \"") + xform + ".worldMatrix[0]\" \"" + fat + "." + sidePlug[side] + "Matrix\";");
    melExec(MString("setAttr \"") + xform + ".visibility\" 0;");
    undoCmds.append(MString("if (`objExists \"") + xform + "\"`) setAttr \"" + xform + ".visibility\" 1;");

    // 4. A different vertex count shifts every range of the sim mesh: the tPart takes the new count and the maps of the sim
    //    mesh stack follow (closest vertex of the old shape of the part; the tPart kept its last valid output)
    {
        const int nVerts = vertexCount(shape);
        if (snap.tpart.length() > 0 && snap.count != nVerts)
        {
            MGlobal::displayWarning(MString("[fem] ") + flag + ": " + xform + " has " + nVerts + " vertices, the " + sideName
                                    + " had " + snap.count + ": the maps of the sim mesh " + simXform
                                    + " are carried by closest vertex");
            remapPartMaps(snap, nVerts, undoCmds);
        }
    }
    // the history node of the deleted mesh, now unused
    if (ghost.length() > 0 && nodeTypeOf(ghost) != "mesh"
        && melStrArr(MString("listConnections -source false -destination true \"") + ghost + "\"").length() == 0)
        melExec(MString("delete \"") + ghost + "\";");
    // a tSet finds the transform of a tFat through iInnerMatrix, which no attribute of the set depends on: the sets of the
    // fat are dirtied here (the undo of fem dirties every tSet once its modifiers are undone)
    {
        MStringArray sets = melStrArr(MString("listConnections -type tSet -source false -destination true \"") + fat + ".message\"");
        for (unsigned int i = 0; i < sets.length(); ++i) melExec(MString("dgdirty \"") + trimResult(sets[i]) + "\";");
    }

    MGlobal::displayInfo(MString("[fem] ") + fat + ": " + sideName + " relinked to " + xform
                         + (fatProject.length() > 0 ? MString(" (projected)") : MString("")));
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// tSolverLink (docs/theory/solver_links.rst): fem -link / -unlink / -link -query.
// Solvers are identified by MObject / connection, never by short name; nothing is written on a solver node but the input
// connections (iLinks, and the optional substeps / iRunup syncs), which Maya records as reference edits.
// -----------------------------------------------------------------------

// The sofaSolverShape a link command object stands for: a solver transform, its shape (or tCache, draw, runup...), or a body
// of the solver. Error (shown unless quiet) when it is none, or a body of several solvers.
static MStatus linkSolverShapeOf(const MString& object, MObject& shapeOut, bool quiet = false)
{
    MString xf = solverOfSolverNode(object);
    if (xf.length() == 0)
    {
        MStringArray sim, bone;
        solversOfBody(object, sim, bone);
        std::vector<MString> all;
        for (unsigned int i = 0; i < sim.length(); ++i) addUnique(all, sim[i]);
        for (unsigned int i = 0; i < bone.length(); ++i) addUnique(all, bone[i]);
        if (all.size() != 1)
        {
            if (!quiet)
                MGlobal::displayError(all.empty() ? MString("[fem] -link: ") + object + " is neither a solver nor a body of a solver"
                                                  : MString("[fem] -link: ") + object + " belongs to several solvers (" + listSolvers(all)
                                                        + "): give the solver itself");
            return MS::kFailure;
        }
        xf = all[0];
    }
    MSelectionList sel;
    MDagPath path;
    if (sel.add(xf) != MS::kSuccess || sel.getDagPath(0, path) != MS::kSuccess) return MS::kFailure;
    unsigned int n = 0;
    path.numberOfShapesDirectlyBelow(n);
    for (unsigned int i = 0; i < n; ++i)
    {
        MDagPath sp(path);
        sp.extendToShapeDirectlyBelow(i);
        if (MFnDependencyNode(sp.node()).typeId() == SofaSolverShapeNode::typeId)
        {
            shapeOut = sp.node();
            return MS::kSuccess;
        }
    }
    if (!quiet) MGlobal::displayError(MString("[fem] -link: solver ") + partialDagPath(xf) + " has no sofaSolverShape");
    return MS::kFailure;
}

// Partial path of the solver transform of a shape (the name shown to the user)
static MString solverLabelOfShape(const MObject& shape)
{
    MDagPath p;
    if (shape.isNull() || MDagPath::getAPathTo(shape, p) != MS::kSuccess) return MString("<none>");
    p.pop();
    return p.partialPathName();
}

static MString shapeFullPath(const MObject& shape)
{
    MDagPath p;
    return MDagPath::getAPathTo(shape, p) == MS::kSuccess ? p.fullPathName() : MString();
}

// The solver shape connected to a message input of a link (null when not connected)
static MObject linkEnd(const MObject& link, const MObject& messageAttr)
{
    MPlugArray srcs;
    MPlug(link, messageAttr).connectedTo(srcs, true, false);
    return srcs.length() > 0 ? srcs[0].node() : MObject::kNullObj;
}

// tSolverLink nodes wired to shape.iLinks
static std::vector<MObject> linksOfShape(const MObject& shape)
{
    std::vector<MObject> out;
    MPlug arr = MFnDependencyNode(shape).findPlug("iLinks", false);
    if (arr.isNull() || !arr.isArray()) return out;
    for (unsigned int i = 0, n = arr.numConnectedElements(); i < n; ++i)
    {
        MPlugArray srcs;
        arr.connectionByPhysicalIndex(i).connectedTo(srcs, true, false);
        for (unsigned int k = 0; k < srcs.length(); ++k)
            if (MFnDependencyNode(srcs[k].node()).typeId() == TSolverLinkNode::typeId)
            {
                bool seen = false;
                for (const MObject& o : out) seen = seen || MObjectHandle(o) == MObjectHandle(srcs[k].node());
                if (!seen) out.push_back(srcs[k].node());
            }
    }
    return out;
}

// True when `shape` reads, directly or through other solvers, an output of `target` (chain A -> a' -> bone of B)
static bool solverDependsOn(const MObject& shape, const MObject& target)
{
    std::vector<MObject> todo(1, shape);
    std::vector<MObjectHandle> seen(1, MObjectHandle(shape));
    while (!todo.empty())
    {
        const MObject cur = todo.back();
        todo.pop_back();
        for (const MObject& up : oz_solver_deps::upstreamSolvers(cur))
        {
            const MObjectHandle h(up);
            if (h == MObjectHandle(target)) return true;
            bool known = false;
            for (const MObjectHandle& s : seen) known = known || s == h;
            if (known) continue;
            seen.push_back(h);
            todo.push_back(up);
        }
    }
    return false;
}

// (source, destination) of every connection into iRunup or one of its descendants
static void runupConnections(const MPlug& plug, std::vector<std::pair<MPlug, MPlug>>& out)
{
    MPlugArray srcs;
    plug.connectedTo(srcs, true, false);
    for (unsigned int i = 0; i < srcs.length(); ++i) out.push_back({srcs[i], plug});
    if (plug.isCompound())
        for (unsigned int c = 0; c < plug.numChildren(); ++c) runupConnections(plug.child(c), out);
}

static MString uniqueLinkName(const MObject& link) { return MFnDependencyNode(link).uniqueName(); }

MStatus createSolverLink(MStringArray& undoCmds, const MString& objA, const MString& objB, const MString& name,
                         bool syncSubsteps, bool syncRunup, MString& linkOut, bool& existing, MStringArray& createdNodes)
{
    existing = false;
    MObject shA, shB;
    if (linkSolverShapeOf(objA, shA) != MS::kSuccess || linkSolverShapeOf(objB, shB) != MS::kSuccess) return MS::kFailure;
    const MString labelA = solverLabelOfShape(shA), labelB = solverLabelOfShape(shB);

    if (MObjectHandle(shA) == MObjectHandle(shB))
    {
        MGlobal::displayError(MString("[fem] -link: ") + objA + " and " + objB + " are the same solver (" + labelA
                              + "): a link joins two different solvers");
        return MS::kInvalidParameter;
    }
    if (solverDependsOn(shA, shB) || solverDependsOn(shB, shA))
    {
        const bool aOnB = solverDependsOn(shA, shB);
        MGlobal::displayError(MString("[fem] -link: solver ") + (aOnB ? labelA : labelB) + " reads the output of solver "
                              + (aOnB ? labelB : labelA) + " (a chain, directly or through other solvers): solvers of a same chain "
                              "are not linked");
        return MS::kFailure;
    }

    // A link between these two shapes exists: returned as it is
    for (const MObject& l : linksOfShape(shA))
    {
        const MObjectHandle a(linkEnd(l, TSolverLinkNode::aSolverA)), b(linkEnd(l, TSolverLinkNode::aSolverB));
        const bool same = (a == MObjectHandle(shA) && b == MObjectHandle(shB)) || (a == MObjectHandle(shB) && b == MObjectHandle(shA));
        if (!same) continue;
        linkOut = uniqueLinkName(l);
        existing = true;
        MGlobal::displayWarning(MString("[fem] -link: ") + labelA + " and " + labelB + " are already linked by " + linkOut
                                + " (nothing created)");
        return MS::kSuccess;
    }

    // Locked inputs: refused before anything is created
    const MObject both[2] = {shA, shB};
    for (const MObject& sh : both)
    {
        const MFnDependencyNode fn(sh);
        if (fn.isLocked() || fn.findPlug("iLinks", false).isLocked())
        {
            MGlobal::displayError(MString("[fem] -link: ") + shapeFullPath(sh) + " (solver " + solverLabelOfShape(sh)
                                  + ") is locked: its iLinks input cannot be connected");
            return MS::kFailure;
        }
    }
    const MFnDependencyNode fnA(shA), fnB(shB);
    if (syncSubsteps)
    {
        const MPlug subB = fnB.findPlug("substeps", false), subA = fnA.findPlug("substeps", false);
        MPlugArray srcs;
        subB.connectedTo(srcs, true, false);
        if (subB.isLocked() || (srcs.length() > 0 && !(srcs[0] == subA)))
        {
            MGlobal::displayError(MString("[fem] -link -syncSubsteps: ") + subB.info()
                                  + (subB.isLocked() ? MString(" is locked") : MString(" is already driven by ") + srcs[0].info()
                                                                                  + " (disconnect it first)"));
            return MS::kFailure;
        }
    }
    MString runupSource;   // plug that feeds iRunup of A
    if (syncRunup)
    {
        MPlugArray srcs;
        fnA.findPlug("iRunup", false).connectedTo(srcs, true, false);
        if (srcs.length() == 0)
        {
            MGlobal::displayError(MString("[fem] -link -syncRunup: solver ") + labelA + " has no tSolverRunup connected to its iRunup "
                                  "(its runup is the neutral one): nothing to share");
            return MS::kFailure;
        }
        runupSource = srcs[0].info();
        std::vector<std::pair<MPlug, MPlug>> old;
        runupConnections(fnB.findPlug("iRunup", false), old);
        for (const auto& c : old)
            if (c.second.isLocked())
            {
                MGlobal::displayError(MString("[fem] -link -syncRunup: ") + c.second.info() + " is locked");
                return MS::kFailure;
            }
    }

    // The node, in the current namespace
    std::string given;
    if (name.length() > 0) given = name.asChar();
    else if (bareName(labelA) != bareName(labelB)) given = bareName(labelA) + "_" + bareName(labelB) + "_link";
    else
    {
        // two references of one asset: the namespaces tell them apart
        std::string a = leafName(labelA).asChar(), b = leafName(labelB).asChar();
        for (char& c : a) if (c == ':') c = '_';
        for (char& c : b) if (c == ':') c = '_';
        given = a + "_" + b + "_link";
    }
    const MString link = trimResult(melStr(MString("createNode tSolverLink -name \"") + given.c_str() + "\";"));
    if (link.length() == 0)
    {
        MGlobal::displayError("[fem] -link: failed to create the tSolverLink");
        return MS::kFailure;
    }
    undoCmds.append(deleteIfExists(link));
    createdNodes.append(link);

    // Identity by connection, then the output into both solvers
    const MString pathA = shapeFullPath(shA), pathB = shapeFullPath(shB);
    MStatus st = melExec(MString("connectAttr -f \"") + pathA + ".message\" \"" + link + ".solverA\";");
    if (st == MS::kSuccess) st = melExec(MString("connectAttr -f \"") + pathB + ".message\" \"" + link + ".solverB\";");
    // start frames of both solver transforms: origin of the contact runup (first frame both solvers run)
    for (int s = 0; s < 2 && st == MS::kSuccess; ++s)
    {
        MStringArray xf = melStrArr(MString("listRelatives -parent -fullPath \"") + (s == 0 ? pathA : pathB) + "\"");
        if (xf.length() > 0)
            st = melExec(MString("connectAttr -f \"") + trimResult(xf[0]) + ".startFrame\" \"" + link
                         + (s == 0 ? ".startFrameA\";" : ".startFrameB\";"));
    }
    int idx = 0;
    if (st == MS::kSuccess) st = connectNextFree(link, "oLink", pathA, "iLinks", &idx);
    if (st == MS::kSuccess) st = connectNextFree(link, "oLink", pathB, "iLinks", &idx);
    if (st != MS::kSuccess)
    {
        MGlobal::displayError(MString("[fem] -link: Maya refused a connection of ") + link + " to " + labelA + " / " + labelB
                              + " (locked or referenced input)");
        return MS::kFailure;   // run() undoes what was built
    }

    // Optional syncs, recorded on the link so that -unlink can undo them
    std::string sync;
    if (syncSubsteps)
    {
        const MPlug subB = fnB.findPlug("substeps", false);
        const int oldValue = subB.asInt();
        MPlugArray srcs;
        subB.connectedTo(srcs, true, false);
        if (srcs.length() == 0)
        {
            melExec(MString("connectAttr -f \"") + pathA + ".substeps\" \"" + pathB + ".substeps\";");
            undoCmds.append(MString("catchQuiet(`disconnectAttr \"") + pathA + ".substeps\" \"" + pathB + ".substeps\"`); "
                            "catchQuiet(`setAttr \"" + pathB + ".substeps\" " + oldValue + "`);");
            sync += "substeps|" + std::to_string(oldValue) + ";";
        }
    }
    if (syncRunup)
    {
        MPlug runB = fnB.findPlug("iRunup", false);
        std::vector<std::pair<MPlug, MPlug>> old;
        runupConnections(runB, old);
        bool already = false;
        for (const auto& c : old) already = already || c.first.info() == runupSource;
        if (!already)
        {
            for (const auto& c : old)
            {
                melExec(MString("disconnectAttr \"") + c.first.info() + "\" \"" + c.second.info() + "\";");
                undoCmds.append(MString("catchQuiet(`connectAttr -f \"") + c.first.info() + "\" \"" + c.second.info() + "\"`);");
            }
            const MString dst = runB.info();
            st = melExec(MString("connectAttr -f \"") + runupSource + "\" \"" + dst + "\";");
            if (st != MS::kSuccess)
            {
                MGlobal::displayError(MString("[fem] -link -syncRunup: cannot connect ") + runupSource + " to " + dst);
                return MS::kFailure;
            }
            undoCmds.append(MString("catchQuiet(`disconnectAttr \"") + runupSource + "\" \"" + dst + "\"`);");
            sync += "runup;";
        }
    }
    if (!sync.empty())
        melExec(MString("setAttr -type \"string\" \"") + link + ".syncConnections\" \"" + sync.c_str() + "\";");

    FEM_LOG(std::string("[FemBuilder] solver link ") + link.asChar() + ": " + labelA.asChar() + " <-> " + labelB.asChar());
    linkOut = link;
    return MS::kSuccess;
}

// A link given by name, or the link between two solvers (objects resolved like -link), through the modifier of the
// caller (the undo gives the node, its connections and its keys back)
MStatus removeSolverLink(MDGModifier& mod, const MStringArray& objects, MString& removedOut)
{
    MObject link;
    if (objects.length() == 1)
    {
        link = nodeObject(objects[0]);
        if (link.isNull() || MFnDependencyNode(link).typeId() != TSolverLinkNode::typeId)
        {
            link = MObject::kNullObj;
            // one solver only: its link when it has exactly one
            MObject sh;
            if (linkSolverShapeOf(objects[0], sh, true) == MS::kSuccess)
            {
                const std::vector<MObject> l = linksOfShape(sh);
                if (l.size() != 1)
                {
                    MGlobal::displayError(MString("[fem] -unlink: solver ") + solverLabelOfShape(sh) + " has " + (int)l.size()
                                          + " links: give the link, or the two solvers");
                    return MS::kFailure;
                }
                link = l[0];
            }
            else
            {
                MGlobal::displayError(MString("[fem] -unlink: ") + objects[0] + " is not a tSolverLink");
                return MS::kInvalidParameter;
            }
        }
    }
    else if (objects.length() == 2)
    {
        MObject shA, shB;
        if (linkSolverShapeOf(objects[0], shA) != MS::kSuccess || linkSolverShapeOf(objects[1], shB) != MS::kSuccess) return MS::kFailure;
        for (const MObject& l : linksOfShape(shA))
        {
            const MObjectHandle a(linkEnd(l, TSolverLinkNode::aSolverA)), b(linkEnd(l, TSolverLinkNode::aSolverB));
            if ((a == MObjectHandle(shA) && b == MObjectHandle(shB)) || (a == MObjectHandle(shB) && b == MObjectHandle(shA)))
                link = l;
        }
        if (link.isNull())
        {
            MGlobal::displayError(MString("[fem] -unlink: no link between ") + solverLabelOfShape(shA) + " and " + solverLabelOfShape(shB));
            return MS::kNotFound;
        }
    }
    else
    {
        MGlobal::displayError("[fem] -unlink: give a tSolverLink, or two solvers");
        return MS::kInvalidParameter;
    }

    const MFnDependencyNode fnLink(link);
    const MString linkName = uniqueLinkName(link);
    const MObject shA = linkEnd(link, TSolverLinkNode::aSolverA), shB = linkEnd(link, TSolverLinkNode::aSolverB);
    const MelModifierScope scope(mod);

    // The syncs made by -link, undone before the node goes
    const std::string sync = fnLink.findPlug("syncConnections", false).asString().asChar();
    if (!sync.empty() && !shA.isNull() && !shB.isNull())
    {
        const MString pathA = shapeFullPath(shA), pathB = shapeFullPath(shB);
        std::istringstream in(sync);
        std::string line;
        while (std::getline(in, line, ';'))
        {
            if (line.rfind("substeps|", 0) == 0)
            {
                melExec(MString("catchQuiet(`disconnectAttr \"") + pathA + ".substeps\" \"" + pathB + ".substeps\"`);");
                melExec(MString("setAttr \"") + pathB + ".substeps\" " + line.substr(9).c_str() + ";");
            }
            else if (line == "runup")
            {
                // B goes back to a runup of its own (its tSolverRunup is connected again, one is created if it is gone)
                const MPlug runB = MFnDependencyNode(shB).findPlug("iRunup", false);
                std::vector<std::pair<MPlug, MPlug>> cur;
                runupConnections(runB, cur);
                MPlugArray srcA;
                MFnDependencyNode(shA).findPlug("iRunup", false).connectedTo(srcA, true, false);
                for (const auto& c : cur)
                    if (srcA.length() > 0 && c.first == srcA[0])
                        melExec(MString("disconnectAttr \"") + c.first.info() + "\" \"" + c.second.info() + "\";");
                MStringArray created;
                ensureSolverRunup(solverLabelOfShape(shB), shapeFullPath(shB), created);
            }
        }
    }
    const MStatus s = melExec(MString("delete \"") + linkName + "\";");
    removedOut = linkName;
    return s;
}

MStatus querySolverLinks(const MStringArray& objects, MStringArray& out)
{
    // Solvers named by the objects (the ones that are not solvers or bodies are ignored): none = every link of the scene
    std::vector<MObject> solvers;
    for (unsigned int i = 0; i < objects.length(); ++i)
    {
        MObject sh;
        if (linkSolverShapeOf(objects[i], sh, true) == MS::kSuccess) solvers.push_back(sh);
    }
    for (MItDependencyNodes it(MFn::kPluginDependNode); !it.isDone(); it.next())
    {
        const MObject l = it.thisNode();
        if (MFnDependencyNode(l).typeId() != TSolverLinkNode::typeId) continue;
        const MObject a = linkEnd(l, TSolverLinkNode::aSolverA), b = linkEnd(l, TSolverLinkNode::aSolverB);
        bool wanted = solvers.empty();
        for (const MObject& s : solvers)
            wanted = wanted || (!a.isNull() && MObjectHandle(a) == MObjectHandle(s)) || (!b.isNull() && MObjectHandle(b) == MObjectHandle(s));
        if (!wanted) continue;
        const MString name = uniqueLinkName(l);
        out.append(name);
        MGlobal::displayInfo(MString("[fem] link ") + name + ": " + solverLabelOfShape(a) + " <-> " + solverLabelOfShape(b));
    }
    return MS::kSuccess;
}

} // namespace fem_builder
