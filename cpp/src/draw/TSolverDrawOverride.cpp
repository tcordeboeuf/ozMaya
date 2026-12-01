#include "TSolverDrawOverride.h"
#include "TSolverDrawVP2.h"
#include "TSolverDrawNode.h"
#include "DrawOutputData.h"

#include <maya/MFnDependencyNode.h>
#include <maya/MFnPluginData.h>
#include <maya/MPlug.h>
#include <maya/MColor.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MHWGeometryUtilities.h>
#include <maya/MUIDrawManager.h>
#include <maya/MFrameContext.h>
#include <maya/MSelectionList.h>
#include <maya/MDagPath.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnMesh.h>
#include <maya/MGlobal.h>
#include <maya/MItSelectionList.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MPlugArray.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MIntArray.h>
#include <maya/MDoubleArray.h>
#include <maya/MUintArray.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <maya/MVector.h>
#include <maya/MRampAttribute.h>
#include <maya/MFnSet.h>
#include <maya/MStringArray.h>
#include "OzViewCursor.h"
#include "TRivetToBoneNode.h"
#include "OzDrawSubset.h"

// -----------------------------------------------------------------------
// Selection
// -----------------------------------------------------------------------
// Rules (multiple selection supported - accumulation in sets):
//   nothing selected            -> showAll=false, selectedTransforms/Nodes empty -> nothing drawn
//   tSolverDraw (or its transform) of the solver -> showAll=true (only trigger of the full draw)
//   solver transform / P / runup / cache     -> ignored (only their marker)
//   mesh parented under the solver -> treated as any mesh
//   any mesh transform           -> added to selectedTransforms
//   tTets / tBone / tAttachment / tFiber / tRivetToBone -> added to selectedNodes (filtered by node_name)
//   tLineOfAction                → its driven tFiber nodes in selectedNodes
//   tTissue / tCloth / tMaterial / tRestShape / tGeo → body mesh transform (chain walked upstream) in selectedTransforms
//   tFat / tFatProject           → fat body transform; tSet → its members, by the rules above
//
// Filtering in oz_draw::walk (union: visible if node OR transform matches):
//   tets        -> tm.node_name in selectedNodes OR tm.transform_name in selectedTransforms
//   bones       -> bd.node_name in selectedNodes OR bd.transform_name in selectedTransforms
//   attachments -> al.node_name in selectedNodes OR (al.dst_transform OR al.src_transform) in selectedTransforms

static void prepareFatProjectDraw(TSolverDrawData* dd);   // projected fats, defined before addUIDrawables

// Transforms of the meshes feeding a payload chain node (tGeo -> tTissue / tCloth -> tTets -> tMaterial -> tFiber /
// tRestShape): walks the inputs upstream through the chain nodes only (message plugs skipped: a subtissue does not
// reach its parent) and keeps the transform of every mesh met.
static void chainBodyTransforms(const MObject& start, std::set<std::string>& out)
{
    static const std::set<std::string> kChain = {"tGeo", "tTissue", "tCloth", "tTets", "tMaterial", "tFiber", "tRestShape", "tCollisionMap"};
    std::vector<MObject> todo(1, start);
    std::set<std::string> seen;
    while (!todo.empty() && seen.size() < 64)
    {
        MObject node = todo.back();
        todo.pop_back();
        MFnDependencyNode fn(node);
        if (!seen.insert(fn.name().asChar()).second) continue;
        MPlugArray plugs;
        fn.getConnections(plugs);
        for (unsigned int i = 0; i < plugs.length(); ++i)
        {
            if (plugs[i].attribute().hasFn(MFn::kMessageAttribute)) continue;
            MPlugArray src;
            plugs[i].connectedTo(src, true, false);
            for (unsigned int s = 0; s < src.length(); ++s)
            {
                MObject up = src[s].node();
                if (up.hasFn(MFn::kMesh))
                {
                    MFnDagNode dag(up);
                    if (dag.parentCount() > 0) out.insert(MFnDependencyNode(dag.parent(0)).name().asChar());
                }
                else if (kChain.count(MFnDependencyNode(up).typeName().asChar()))
                    todo.push_back(up);
            }
        }
    }
}

// A selected DG node of the rig -> what it shows: its own draw (selectedNodes, filtered by node_name) and / or the
// draw of its body (selectedTransforms). A tSet shows the bodies of its members.
static void addSelectedRigNode(const MObject& depObj, std::set<std::string>& outSelectedTransforms,
                               std::set<std::string>& outSelectedNodes, int depth = 0)
{
    MFnDependencyNode fn(depObj);
    const std::string typeName = fn.typeName().asChar();
    const std::string nodeName = fn.name().asChar();

    // Nodes with their own draw: filtered directly by node_name
    if (typeName == "tTets" || typeName == "tBone" || typeName == "tAttachment" || typeName == "tFiber" || typeName == "tRivetToBone")
    {
        outSelectedNodes.insert(nodeName);
        return;
    }

    // tLineOfAction -> the fibers it drives (downstream tFiber)
    if (typeName == "tLineOfAction")
    {
        MPlugArray plugs;
        fn.getConnections(plugs);
        for (unsigned int i = 0; i < plugs.length(); ++i)
        {
            MPlugArray dst;
            plugs[i].connectedTo(dst, false, true);
            for (unsigned int d = 0; d < dst.length(); ++d)
            {
                MFnDependencyNode fnDst(dst[d].node());
                if (fnDst.typeName() == "tFiber") outSelectedNodes.insert(fnDst.name().asChar());
            }
        }
        return;
    }

    // tSet -> its members (body nodes), nested sets included
    if (typeName == "tSet" && depth < 8)
    {
        MStatus st;
        MFnSet fnSet(depObj, &st);
        MSelectionList members;
        if (st != MS::kSuccess || fnSet.getMembers(members, false) != MS::kSuccess) return;
        for (unsigned int m = 0; m < members.length(); ++m)
        {
            MObject member;
            if (members.getDependNode(m, member) == MS::kSuccess)
                addSelectedRigNode(member, outSelectedTransforms, outSelectedNodes, depth + 1);
        }
        return;
    }

    // tFat / tFatProject → the fat body (its inner transform): the meshes may be hidden to see the volume only
    if (typeName == "tFat" || typeName == "tFatProject")
    {
        MPlug plug = fn.findPlug(typeName == "tFat" ? "iInner" : "oMesh", false);
        MPlugArray conns;
        plug.connectedTo(conns, typeName == "tFat", typeName != "tFat");
        for (unsigned int ci = 0; ci < conns.length(); ++ci)
        {
            MObject connNode = conns[ci].node();
            if (!connNode.hasFn(MFn::kMesh)) continue;
            MFnDagNode dag(connNode);
            if (dag.parentCount() > 0)
                outSelectedTransforms.insert(MFnDependencyNode(dag.parent(0)).name().asChar());
            break;
        }
        return;
    }

    // Payload chain nodes (tTissue, tCloth, tMaterial, tRestShape, tGeo) → the body mesh transform
    if (typeName == "tTissue" || typeName == "tCloth" || typeName == "tMaterial" || typeName == "tRestShape" || typeName == "tCollisionMap" || typeName == "tGeo")
        chainBodyTransforms(depObj, outSelectedTransforms);
}

// A source mesh of a multi-mesh body (fem -tissue -parts, fat inner / outer) stands for its sim mesh in the selection:
// its rest shape feeds a tPart whose combined mesh is the Orig of the sim mesh (tets and attachments are filtered by the
// transform of the sim mesh)
static void addSimMeshOfSource(const std::string& xformName, std::set<std::string>& out)
{
    MSelectionList sl;
    MDagPath xf;
    if (sl.add(xformName.c_str()) != MS::kSuccess || sl.getDagPath(0, xf) != MS::kSuccess) return;
    MFnDagNode fnXf(xf);
    for (unsigned int c = 0; c < fnXf.childCount(); ++c)
    {
        const MObject child = fnXf.child(c);
        if (!child.hasFn(MFn::kMesh)) continue;
        MPlugArray dsts;
        MFnDependencyNode(child).findPlug("outMesh", false).connectedTo(dsts, false, true);
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            if (MFnDependencyNode(dsts[i].node()).typeName() != "tPart") continue;
            MPlugArray simDsts;
            MFnDependencyNode(dsts[i].node()).findPlug("outMesh", false).connectedTo(simDsts, false, true);
            for (unsigned int s = 0; s < simDsts.length(); ++s)
            {
                if (!simDsts[s].node().hasFn(MFn::kDagNode)) continue;
                MFnDagNode simShape(simDsts[s].node());
                if (simShape.parentCount() > 0) out.insert(MFnDependencyNode(simShape.parent(0)).name().asChar());
            }
        }
    }
}

static void resolveSelection(const MDagPath& drawNodePath,
                             bool& outShowAll,
                             std::set<std::string>& outSelectedTransforms,
                             std::set<std::string>& outSelectedNodes)
{
    outShowAll = false;
    outSelectedTransforms.clear();
    outSelectedNodes.clear();

    MSelectionList sel;
    MGlobal::getActiveSelectionList(sel);
    if (sel.isEmpty()) return;

    // Solver transform: the closest tSolverTransform above the draw (the draw has its own transform under it)
    MDagPath solverXformPath = drawNodePath;
    while (solverXformPath.length() > 1 && MFnDependencyNode(solverXformPath.node()).typeName() != "tSolverTransform")
        solverXformPath.pop();
    const std::string solverFull = solverXformPath.fullPathName().asChar();

    for (MItSelectionList it(sel); !it.isDone(); it.next())
    {
        MDagPath dagPath;
        MObject  depObj;

        if (it.getDagPath(dagPath) == MS::kSuccess)
        {
            MString selName = dagPath.partialPathName();

            // Only the tSolverDraw of this solver (or its transform) shows everything. The solver transform, the P
            // (solver shape), the runup and the cache only show their own marker; meshes parented under the solver
            // fall through and show their own draw like any other mesh.
            const std::string full = dagPath.fullPathName().asChar();
            if (full == solverFull) continue;
            if (full.compare(0, solverFull.size() + 1, solverFull + "|") == 0)
            {
                MDagPath shapePath = dagPath;
                if (shapePath.node().hasFn(MFn::kTransform)) shapePath.extendToShape();
                const MString shapeType = MFnDependencyNode(shapePath.node()).typeName();
                if (shapeType == "tSolverDraw")
                {
                    outShowAll = true;
                    return;
                }
                if (shapeType == "sofaSolverShape" || shapeType == "tSolverRunup" || shapeType == "tCache")
                    continue;
            }

            // FEM node in the DAG (deformers: tTets, tAttachment) -> selectedNode
            {
                MFnDependencyNode fnDep(dagPath.node());
                std::string tn = fnDep.typeName().asChar();
                if (tn == "tTets" || tn == "tBone" || tn == "tAttachment" || tn == "tFiber" || tn == "tRivetToBone")
                {
                    outSelectedNodes.insert(fnDep.name().asChar());
                    continue;
                }
            }

            // Transform or mesh -> get the transform
            if (dagPath.node().hasFn(MFn::kTransform))
            {
                outSelectedTransforms.insert(selName.asChar());
            }
            else if (dagPath.node().hasFn(MFn::kMesh) || dagPath.node().hasFn(MFn::kNurbsCurve))
            {
                if (dagPath.length() >= 2)
                {
                    MDagPath parentPath = dagPath;
                    parentPath.pop();
                    outSelectedTransforms.insert(parentPath.partialPathName().asChar());
                }
                else
                {
                    outSelectedTransforms.insert(selName.asChar());
                }
            }
        }
        else
        {
            // Node DG (tTissue, tAttachment, tFiber, tSet...)
            if (it.getDependNode(depObj) != MS::kSuccess) continue;
            addSelectedRigNode(depObj, outSelectedTransforms, outSelectedNodes);
        }
    }

    // Source meshes (and the inner of a selected tFat) of a multi-mesh body: the body is its sim mesh
    const std::set<std::string> selected = outSelectedTransforms;
    for (const std::string& t : selected) addSimMeshOfSource(t, outSelectedTransforms);
}

// -----------------------------------------------------------------------
// Creator / ctor
// -----------------------------------------------------------------------

MHWRender::MPxSubSceneOverride* TSolverDrawOverride::creator(const MObject& obj)
{
    return new TSolverDrawOverride(obj);
}

TSolverDrawOverride::TSolverDrawOverride(const MObject& obj)
    : MPxSubSceneOverride(obj), m_node(obj)
{}

MHWRender::DrawAPI TSolverDrawOverride::supportedDrawAPIs() const
{
    return MHWRender::kOpenGL | MHWRender::kDirectX11 | MHWRender::kOpenGLCoreProfile;
}

// -----------------------------------------------------------------------
// prepareDrawData (called by requiresUpdate at each refresh)
// -----------------------------------------------------------------------

using oz_view_cursor::cursorInView;

// Distance in pixels from (px, py) to the screen segment a-b
static double screenSegmentDistance(double px, double py, double ax, double ay, double bx, double by)
{
    const double dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    double t = l2 > 0.0 ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0.0;
    t = std::max(0.0, std::min(1.0, t));
    const double ex = ax + t * dx - px, ey = ay + t * dy - py;
    return std::sqrt(ex * ex + ey * ey);
}

// Attachments drawn at the last draw of every tSolverDraw (full DAG path): base -> offset -> vertex, for the click pick
struct PickAttach { MPoint base, off, vtx; std::string node; };
static std::map<std::string, std::vector<PickAttach>> s_pickable;

static void collectShownAttachments(const DrawOutput& src, const TSolverDrawData& dd, bool cursorOk, const MMatrix& viewProj,
                                    int vpW, int vpH, double cx, double cy, std::vector<char>& shown,
                                    std::vector<PickAttach>& pickable);

std::string TSolverDrawOverride::pickAttachment(const MDagPath& drawShape)
{
    auto it = s_pickable.find(drawShape.fullPathName().asChar());
    if (it == s_pickable.end() || it->second.empty()) return std::string();
    M3dView view = M3dView::active3dView();
    double cx, cy;
    if (!cursorInView(view, cx, cy)) return std::string();
    const double kPickPixels = 6.0;
    double best = kPickPixels;
    std::string node;
    for (const PickAttach& p : it->second)
    {
        short bx, by, ox, oy, vx, vy;
        if (!view.worldToView(p.base, bx, by) || !view.worldToView(p.off, ox, oy) || !view.worldToView(p.vtx, vx, vy))
            continue;
        const double d = std::min(screenSegmentDistance(cx, cy, bx, by, ox, oy), screenSegmentDistance(cx, cy, ox, oy, vx, vy));
        if (d < best) { best = d; node = p.node; }
    }
    return node;
}

// Builds the draw data of the tSolverDraw `objPath` for this frame into `dd` (kept from one frame to the next: the view
// subset of the solver draw is reused while its key does not change)
static void prepareDrawData(const MDagPath& objPath, const MHWRender::MFrameContext& frameContext, TSolverDrawData* dd)
{
    std::vector<PickAttach>& pickable = s_pickable[objPath.fullPathName().asChar()];
    pickable.clear();

    MObject nodeObj = objPath.node();
    MFnDependencyNode fnNode(nodeObj);

    OzDrawStyle& st = dd->style;
    st.showTets        = fnNode.findPlug(TSolverDrawNode::aShowTets,        false).asBool();
    st.showAttachments = fnNode.findPlug(TSolverDrawNode::aShowAttachments, false).asBool();
    st.showBones       = fnNode.findPlug(TSolverDrawNode::aShowBones,       false).asBool();
    st.showCollisions  = fnNode.findPlug(TSolverDrawNode::aShowCollisions,  false).asBool();
    st.showFibers      = fnNode.findPlug(TSolverDrawNode::aShowFibers,      false).asBool();

    dd->showRivets      = fnNode.findPlug(TSolverDrawNode::aShowRivets,      false).asBool();
    dd->inFront         = fnNode.findPlug(TSolverDrawNode::aDrawInFront,     false).asBool();
    dd->hasDepthPriority = true;
    dd->depthPriority    = MHWRender::MRenderItem::sDormantFilledDepthPriority;
    st.showCuts         = fnNode.findPlug(TSolverDrawNode::aShowCuts,        false).asBool();
    st.thickness        = fnNode.findPlug(TSolverDrawNode::aDrawThickness,   false).asFloat();
    dd->solverMatrix    = objPath.exclusiveMatrix();
    dd->worldToDraw     = objPath.inclusiveMatrixInverse();
    dd->hasDrawSpace    = !(dd->worldToDraw == MMatrix::identity);
    dd->attachAlways    = fnNode.findPlug(TSolverDrawNode::aAttachmentsAlwaysVisible, false).asBool();
    dd->attachProximity = fnNode.findPlug(TSolverDrawNode::aAttachmentsByProximity,   false).asBool();
    dd->proximityRadius = fnNode.findPlug(TSolverDrawNode::aProximityRadius,          false).asFloat();
    {
        const MHWRender::DisplayStatus status = MHWRender::MGeometryUtilities::displayStatus(objPath);
        dd->labelColor = (status == MHWRender::kActive || status == MHWRender::kLead || status == MHWRender::kHilite)
                       ? MHWRender::MGeometryUtilities::wireframeColor(objPath) : MColor(0.4f, 0.85f, 1.f, 1.f);
    }

    // Colours: attribute -> colour (alpha from the dedicated attribute where there is one, else the previous value)
    auto readRgb = [&](const MObject& attr, float& r, float& g, float& b)
    {
        MPlug p = fnNode.findPlug(attr, false);
        r = p.child(0).asFloat();
        g = p.child(1).asFloat();
        b = p.child(2).asFloat();
    };
    auto readColor = [&](const MObject& attr, const MObject& alphaAttr, OzRgba& out)
    {
        readRgb(attr, out.r, out.g, out.b);
        if (!alphaAttr.isNull()) out.a = fnNode.findPlug(alphaAttr, false).asFloat();
    };
    auto readMColor = [&](const MObject& attr, MColor& out)
    {
        readRgb(attr, out.r, out.g, out.b);
    };
    readColor(TSolverDrawNode::aTetColor,      TSolverDrawNode::aTetAlpha,      st.tetColor);
    readColor(TSolverDrawNode::aCutColor,      MObject::kNullObj,               st.cutColor);
    readColor(TSolverDrawNode::aBoneColor,     TSolverDrawNode::aBoneAlpha,     st.boneColor);
    readColor(TSolverDrawNode::aBoneEdgeColor, TSolverDrawNode::aBoneEdgeAlpha, st.boneEdgeColor);
    readMColor(TSolverDrawNode::aRivetColor,           dd->rivetColor);
    readColor(TSolverDrawNode::aAttachmentFixedColor,   MObject::kNullObj, st.attachFixedColor);
    readColor(TSolverDrawNode::aAttachmentSlidingColor, MObject::kNullObj, st.attachSlidingColor);
    readColor(TSolverDrawNode::aAttachmentOffColor,     MObject::kNullObj, st.attachOffColor);
    readColor(TSolverDrawNode::aCollisionBoneColor,     MObject::kNullObj, st.collisionBoneColor);
    readColor(TSolverDrawNode::aCollisionTissueColor,   MObject::kNullObj, st.collisionTissueColor);
    readColor(TSolverDrawNode::aFiberInColor,           MObject::kNullObj, st.fiberInColor);
    readColor(TSolverDrawNode::aFiberOutColor,          MObject::kNullObj, st.fiberOutColor);
    readMColor(TSolverDrawNode::aFatOuterColor,         dd->fatOuterColor);
    readMColor(TSolverDrawNode::aFatClippedColor,       dd->fatClippedColor);
    readColor(TSolverDrawNode::aFiberOffColor,          MObject::kNullObj, st.fiberOffColor);

    st.attachmentColorMode = fnNode.findPlug(TSolverDrawNode::aAttachmentColorMode, false).asInt();
    st.collisionColorMode  = fnNode.findPlug(TSolverDrawNode::aCollisionColorMode,  false).asInt();
    st.maxVisualStretch    = fnNode.findPlug(TSolverDrawNode::aMaxVisualStretch,    false).asDouble();

    resolveSelection(objPath, dd->showAll, dd->selectedTransforms, dd->selectedNodes);

    // The row chosen in the Oz Editor: drawn alone, in place of what the selection shows (the selection of Maya left as it is), so
    // that a selection can be looked at node by node
    {
        MStringArray tokens;
        fnNode.findPlug(TSolverDrawNode::aEditorShow, false).asString().split(' ', tokens);
        bool replaced = false;
        for (unsigned int t = 0; t < tokens.length(); ++t)
        {
            if (tokens[t].length() == 0 || replaced) continue;
            dd->showAll = false;
            dd->selectedTransforms.clear();
            dd->selectedNodes.clear();
            replaced = true;
        }
        for (unsigned int t = 0; t < tokens.length(); ++t)
        {
            MSelectionList sel;
            MObject shown;
            if (tokens[t].length() == 0 || sel.add(tokens[t]) != MS::kSuccess || sel.getDependNode(0, shown) != MS::kSuccess) continue;
            addSelectedRigNode(shown, dd->selectedTransforms, dd->selectedNodes);
        }
    }

    // The maps the Oz Editor shows: the vertices of value > 0 in mapHighlightColor x their value, read live (world cm), whatever the
    // selection
    dd->mapPoints.clear();
    dd->mapColors.clear();
    {
        MColor tint;
        readMColor(TSolverDrawNode::aMapHighlightColor, tint);
        MStringArray items;
        fnNode.findPlug(TSolverDrawNode::aMapHighlight, false).asString().split(';', items);
        for (unsigned int i = 0; i < items.length(); ++i)
        {
            MStringArray parts;
            items[i].split(',', parts);
            if (parts.length() != 4) continue;
            MSelectionList sel;
            MObject mapNode;
            MDagPath meshPath;
            if (sel.add(parts[0]) != MS::kSuccess || sel.add(parts[3]) != MS::kSuccess || sel.getDependNode(0, mapNode) != MS::kSuccess
                || sel.getDagPath(1, meshPath) != MS::kSuccess || meshPath.extendToShape() != MS::kSuccess || !meshPath.hasFn(MFn::kMesh))
                continue;
            MPointArray pts;
            if (MFnMesh(meshPath).getPoints(pts, MSpace::kWorld) != MS::kSuccess) continue;
            MFnDependencyNode fnMap(mapNode);
            const int index = parts[2].asInt();
            // a deformer weight left at its default is not stored: 1
            std::vector<double> values(pts.length(), 1.0);
            if (index >= 0)
            {
                MPlug list = fnMap.findPlug("weightList", false);
                if (list.isNull()) continue;
                MPlug weights = list.elementByLogicalIndex((unsigned int)index).child(0);
                MIntArray logical;
                weights.getExistingArrayAttributeIndices(logical);
                for (unsigned int k = 0; k < logical.length(); ++k)
                    if (logical[k] >= 0 && (unsigned int)logical[k] < pts.length())
                        values[logical[k]] = weights.elementByLogicalIndex((unsigned int)logical[k]).asDouble();
            }
            else
            {
                MPlug plug = fnMap.findPlug(parts[1], false);
                MObject data = plug.isNull() ? MObject::kNullObj : plug.asMObject();
                if (data.isNull() || !data.hasFn(MFn::kDoubleArrayData)) continue;
                MFnDoubleArrayData fnData(data);
                if (fnData.length() != pts.length()) continue;
                for (unsigned int k = 0; k < pts.length(); ++k) values[k] = fnData[k];
            }
            for (unsigned int k = 0; k < pts.length(); ++k)
            {
                if (values[k] <= 0.0) continue;
                const float w = (float)std::min(1.0, values[k]);
                dd->mapPoints.push_back(pts[k]);
                dd->mapColors.push_back(MColor(tint.r * w, tint.g * w, tint.b * w, 1.f));
            }
        }
    }

    // tRivetToBone segments of the rivets WITHOUT a locator (old scenes), pulled live from the rivet nodes (independent
    // of the solver output, so a CV moved at rest redraws at once). A rivet with a locator is drawn by the locator.
    dd->rivets.clear();
    if (dd->showRivets && TRivetToBoneNode::instanceCount() > 0)
    {
        MItDependencyNodes itRv(MFn::kPluginDeformerNode);
        for (; !itRv.isDone(); itRv.next())
        {
            MObject rvObj = itRv.thisNode();
            MFnDependencyNode fnRv(rvObj);
            if (fnRv.typeId() != TRivetToBoneNode::typeId) continue;

            // The locator is wired through oAnchorMatrix -> transform.offsetParentMatrix
            if (fnRv.findPlug(TRivetToBoneNode::aOutAnchorMatrix, false).isSource()) continue;

            MPlug segPlug = fnRv.findPlug(TRivetToBoneNode::aOutSegments, false);
            MObject segObj = segPlug.asMObject();
            if (segObj.isNull()) continue;
            MFnDoubleArrayData fnSeg(segObj);
            if (fnSeg.length() < 6) continue;

            TSolverDrawData::RivetDraw rd;
            rd.node_name = fnRv.name().asChar();
            rd.seg.resize(fnSeg.length());
            for (unsigned int i = 0; i < fnSeg.length(); ++i) rd.seg[i] = (float)fnSeg[i];
            dd->rivets.push_back(std::move(rd));
        }
    }

    // Cursor of this view, for the attachments shown by proximity
    double cx = 0.0, cy = 0.0;
    bool cursorOk = false;
    MMatrix viewProj;
    int vpX = 0, vpY = 0, vpW = 0, vpH = 0;
    if (dd->style.showAttachments && dd->attachProximity && !dd->attachAlways && !dd->showAll)
    {
        MString panel;
        M3dView view;
        if (frameContext.renderingDestination(panel) == MHWRender::MFrameContext::k3dViewport
            && M3dView::getM3dViewFromModelPanel(panel, view) == MS::kSuccess && cursorInView(view, cx, cy))
        {
            cursorOk = true;
            viewProj = frameContext.getMatrix(MHWRender::MFrameContext::kViewProjMtx);
            frameContext.getViewportDimensions(vpX, vpY, vpW, vpH);
        }
    }

    // Nothing selected, no attachment always shown and no cursor here: the walk would stop at its first gate. iDraw is not
    // even read then: pulling oDraw evaluates the whole rig of the solver when it is dirty (after a time change)
    const bool anySelected = dd->showAll || !dd->selectedTransforms.empty() || !dd->selectedNodes.empty();
    const bool mayShowAttachments = dd->style.showAttachments && (dd->attachAlways || cursorOk);
    const DrawOutput* src = nullptr;
    uint64_t srcSerial = 0;
    MObject drawObj;
    if (anySelected || mayShowAttachments)
        drawObj = fnNode.findPlug(TSolverDrawNode::aInDraw, false).asMObject();
    if (!drawObj.isNull() && drawObj.apiType() == MFn::kPluginData)
    {
        const DrawOutputData* dod = static_cast<const DrawOutputData*>(MFnPluginData(drawObj).data());
        if (dod && dod->get().valid)
        {
            src = &dod->get();
            srcSerial = dod->serial;
        }
    }
    if (!src)
    {
        dd->draw = DrawOutput();
        dd->attachShown.clear();
        dd->subsetKey = TSolverDrawData::SubsetKey();
        return;
    }

    // Attachments shown: by the selection (their tAttachment, the meshes they join, the solver), always, or near the
    // mouse cursor in this view: a line whose base or vertex is within proximityRadius pixels shows its whole
    // tAttachment. The shown ones are pickable. Nothing selected, not always and no cursor here: none is shown.
    std::vector<char> srcShown;
    if (dd->style.showAttachments && !src->attachLines.empty())
        collectShownAttachments(*src, *dd, cursorOk, viewProj, vpW, vpH, cx, cy, srcShown, pickable);

    // The subset of the draw this view shows: rebuilt only when the draw, the selection, the shown attachments or the show
    // flags change (a camera move keeps it)
    {
        const OzDrawStyle& s = dd->style;
        TSolverDrawData::SubsetKey key;
        key.serial      = srcSerial;
        key.showAll     = dd->showAll;
        key.transforms  = dd->selectedTransforms;
        key.nodes       = dd->selectedNodes;
        key.attachShown = std::move(srcShown);
        key.showFlags   = (s.showTets ? 1u : 0u) | (s.showAttachments ? 2u : 0u) | (s.showBones ? 4u : 0u)
                        | (s.showCollisions ? 8u : 0u) | (s.showFibers ? 16u : 0u) | (s.showCuts ? 32u : 0u);
        if (!(key == dd->subsetKey))
        {
            const OzDrawSelection sel{dd->showAll, dd->selectedTransforms, dd->selectedNodes, key.attachShown};
            oz_draw::visibleSubset(*src, s, sel, dd->draw, dd->attachShown);
            dd->subsetKey = std::move(key);
        }
    }
    if (!dd->draw.valid)   // the walk stops at its first gate: no ramp, no live point to read
        return;

    // Ramps -> LUT (main thread only: MRampAttribute reads the plugs)
    auto sampleRamp = [&](const MObject& attr, std::vector<OzRgba>& lut)
    {
        lut.assign(TSolverDrawData::kRampSize, OzRgba{1.f, 1.f, 1.f, 1.f});
        MStatus rampStatus;
        MRampAttribute ramp(fnNode.findPlug(attr, false), &rampStatus);
        if (rampStatus != MS::kSuccess || ramp.getNumEntries() == 0) return;
        for (int i = 0; i < TSolverDrawData::kRampSize; ++i)
        {
            MColor c;
            ramp.getColorAtPosition((float)i / (float)(TSolverDrawData::kRampSize - 1), c);
            lut[i] = OzRgba{c.r, c.g, c.b, 1.f};
        }
    };
    sampleRamp(TSolverDrawNode::aMuscleFiberColorRamp, st.fiberRamp);
    sampleRamp(TSolverDrawNode::aFiberRestColorRamp,   st.fiberRestRamp);
    sampleRamp(TSolverDrawNode::aAttachmentColorRamp,  st.attachmentRamp);
    sampleRamp(TSolverDrawNode::aCollisionColorRamp,   st.collisionRamp);

    // Read the live bone positions from the worldMesh (dag_path) to avoid the re-compute lag: the shown bones only
    for (auto& bd : dd->draw.boneMeshes)
    {
        if (bd.dag_path.empty()) continue;
        MSelectionList sel;
        if (sel.add(bd.dag_path.c_str()) != MS::kSuccess) continue;
        MDagPath dp;
        if (sel.getDagPath(0, dp) != MS::kSuccess) continue;
        MFnMesh fnMesh(dp);
        MPointArray pts;
        if (fnMesh.getPoints(pts, MSpace::kWorld) != MS::kSuccess) continue;
        bd.verts.resize(pts.length() * 3);
        for (unsigned int i = 0; i < pts.length(); ++i)
        {
            bd.verts[i*3+0] = (float)pts[i].x;
            bd.verts[i*3+1] = (float)pts[i].y;
            bd.verts[i*3+2] = (float)pts[i].z;
        }
    }

    // Fat surfaces: the deformed inner / outer meshes, live (tEmbedder output), for the fat bodies section 6 shows (selected
    // directly or through one of their surfaces, as in the walk); the others stay empty
    std::set<std::string> fatBodiesSelected;
    for (const auto& fs : dd->draw.fatSurfaces)
        if (dd->selectedTransforms.count(fs.dag_path.substr(fs.dag_path.find_last_of('|') + 1)))
            fatBodiesSelected.insert(fs.transform_name);
    for (auto& fs : dd->draw.fatSurfaces)
    {
        fs.verts.clear();
        if (!dd->showAll && !dd->selectedTransforms.count(fs.transform_name) && !fatBodiesSelected.count(fs.transform_name))
            continue;
        MSelectionList sel;
        MDagPath dp;
        if (sel.add(fs.dag_path.c_str()) != MS::kSuccess || sel.getDagPath(0, dp) != MS::kSuccess) continue;
        if (dp.extendToShape() != MS::kSuccess) continue;
        MPointArray pts;
        if (MFnMesh(dp).getPoints(pts, MSpace::kWorld) != MS::kSuccess) continue;
        fs.verts.resize(pts.length() * 3);
        for (unsigned int i = 0; i < pts.length(); ++i)
        {
            fs.verts[i * 3 + 0] = (float)pts[i].x;
            fs.verts[i * 3 + 1] = (float)pts[i].y;
            fs.verts[i * 3 + 2] = (float)pts[i].z;
        }
    }
    prepareFatProjectDraw(dd);

    return;
}

// Attachment lines of the solver draw shown in this view (see prepareDrawData), and the pickable ones
static void collectShownAttachments(const DrawOutput& src, const TSolverDrawData& dd, bool cursorOk, const MMatrix& viewProj,
                                    int vpW, int vpH, double cx, double cy, std::vector<char>& shown,
                                    std::vector<PickAttach>& pickable)
{
    const double r2 = (double)dd.proximityRadius * dd.proximityRadius;
    auto closeToCursor = [&](const float* p) {
        MPoint c = MPoint(p[0], p[1], p[2]) * viewProj;
        if (c.w <= 0.0) return false;
        const double sx = (c.x / c.w * 0.5 + 0.5) * vpW, sy = (c.y / c.w * 0.5 + 0.5) * vpH;
        return (sx - cx) * (sx - cx) + (sy - cy) * (sy - cy) <= r2;
    };
    // tAttachment nodes with a line near the cursor (a line without node stands for itself)
    std::set<std::string> nearNodes;
    std::vector<char> nearLine(src.attachLines.size(), 0);
    if (cursorOk)
        for (size_t i = 0; i < src.attachLines.size(); ++i)
        {
            const DrawAttachLine& al = src.attachLines[i];
            if (!closeToCursor(al.dst) && !closeToCursor(al.src)) continue;
            nearLine[i] = 1;
            if (!al.node_name.empty()) nearNodes.insert(al.node_name);
        }
    shown.assign(src.attachLines.size(), 0);
    const OzDrawSelection sel{dd.showAll, dd.selectedTransforms, dd.selectedNodes, shown};
    for (size_t i = 0; i < src.attachLines.size(); ++i)
    {
        const DrawAttachLine& al = src.attachLines[i];
        const bool isShown = oz_draw::attachShownBySelection(al, sel, dd.attachAlways)
                          || nearLine[i] || nearNodes.count(al.node_name);
        if (!isShown) continue;
        shown[i] = 1;
        if (!al.node_name.empty())
            pickable.push_back({MPoint(al.src[0], al.src[1], al.src[2]), MPoint(al.off[0], al.off[1], al.off[2]),
                                MPoint(al.dst[0], al.dst[1], al.dst[2]), al.node_name});
    }
}

// tFatProject driving a fat surface: the source of an intermediate shape's inMesh (inner), or a node of the visible
// shape's deformation stack (outer). Null when the fat is not projected.
static MObject fatProjectOf(const MDagPath& transform)
{
    unsigned int nShapes = 0;
    transform.numberOfShapesDirectlyBelow(nShapes);
    for (unsigned int s = 0; s < nShapes; ++s)
    {
        MDagPath shape = transform;
        if (shape.extendToShapeDirectlyBelow(s) != MS::kSuccess || !shape.node().hasFn(MFn::kMesh)) continue;
        MFnDagNode fnShape(shape);
        MPlug plug = fnShape.findPlug("inMesh", false);
        const bool intermediate = fnShape.isIntermediateObject();
        for (int hop = 0; hop < 64 && !plug.isNull(); ++hop)
        {
            MPlugArray src;
            plug.connectedTo(src, true, false);
            if (src.length() == 0) break;
            MFnDependencyNode fn(src[0].node());
            if (fn.typeName() == "tFatProject") return src[0].node();
            // intermediate shape: only its direct source (the inner Orig fed by oMesh)
            if (intermediate || !src[0].isElement()) break;
            MObject inputAttr = fn.attribute(MString("input"));
            MObject inGeoAttr = fn.attribute(MString("inputGeometry"));
            if (inputAttr.isNull() || inGeoAttr.isNull()) break;
            plug = MPlug(src[0].node(), inputAttr).elementByLogicalIndex(src[0].logicalIndex()).child(inGeoAttr);
        }
    }
    return MObject();
}

// Colour ramp blue -> cyan -> green -> yellow -> red over [0, 1]
static MColor heatColor(double t)
{
    t = std::max(0.0, std::min(1.0, t));
    static const MColor stops[5] = {MColor(0.1f, 0.2f, 1.f), MColor(0.1f, 0.9f, 1.f), MColor(0.2f, 0.9f, 0.2f),
                                    MColor(1.f, 0.9f, 0.1f), MColor(1.f, 0.15f, 0.1f)};
    const double x = t * 4.0;
    const int i = std::min(3, (int)x);
    const float f = (float)(x - i);
    return stops[i] * (1.f - f) + stops[i + 1] * f;
}

// Distinct colour of a target index (golden ratio hues), grey off target
static MColor targetColor(int target)
{
    if (target < 0) return MColor(0.4f, 0.4f, 0.4f);
    const double h = std::fmod(0.13 + target * 0.618033988749895, 1.0) * 6.0;
    const int i = (int)h;
    const float f = (float)(h - i), v = 0.95f, p = 0.25f, q = v - (v - p) * f, t = p + (v - p) * f;
    switch (i % 6)
    {
        case 0: return MColor(v, t, p);
        case 1: return MColor(q, v, p);
        case 2: return MColor(p, v, t);
        case 3: return MColor(p, q, v);
        case 4: return MColor(t, p, v);
        default: return MColor(v, p, q);
    }
}

// Per vertex colours and outer -> inner lines of the projected fats (tFatProject display attributes)
static void prepareFatProjectDraw(TSolverDrawData* dd)
{
    dd->fatPointColors.assign(dd->draw.fatSurfaces.size(), std::vector<MColor>());
    dd->fatProjectLines.clear();

    struct Body { int inner = -1, outer = -1; MObject fp; };
    std::map<std::string, Body> bodies;
    for (size_t k = 0; k < dd->draw.fatSurfaces.size(); ++k)
    {
        const DrawFatSurface& fs = dd->draw.fatSurfaces[k];
        if (fs.verts.empty()) continue;   // body not shown in this view (prepareDrawData reads no point for it)
        MSelectionList sel;
        MDagPath dp;
        if (sel.add(fs.dag_path.c_str()) != MS::kSuccess || sel.getDagPath(0, dp) != MS::kSuccess) continue;
        Body& b = bodies[fs.transform_name];
        (fs.side == 1 ? b.inner : b.outer) = (int)k;
        if (b.fp.isNull()) b.fp = fatProjectOf(dp);
    }

    static const MColor kKindColor[5] = {
        MColor(0.2f, 0.4f, 1.0f),   // ray
        MColor(0.2f, 0.8f, 0.3f),   // closest
        MColor(1.0f, 0.85f, 0.1f),  // fill
        MColor(1.0f, 0.15f, 0.1f),  // overlap
        MColor(0.9f, 0.2f, 0.9f)};  // thin
    for (auto& entry : bodies)
    {
        Body& b = entry.second;
        if (b.fp.isNull()) continue;
        MFnDependencyNode fn(b.fp);
        const int mode = fn.findPlug("drawMode", false).asShort();
        const bool lines = fn.findPlug("drawLines", false).asBool();
        if (mode == 0 && !lines) continue;

        auto intArray = [&fn](const char* name) {
            MObject obj = fn.findPlug(name, false).asMObject();
            return obj.isNull() ? MIntArray() : MFnIntArrayData(obj).array();
        };
        const MIntArray kind = intArray("oHitKind");
        const MIntArray target = intArray("oHitTarget");
        MDoubleArray thick;
        {
            MObject obj = fn.findPlug("oThickness", false).asMObject();
            if (!obj.isNull()) thick = MFnDoubleArrayData(obj).array();
        }
        double maxThick = 0.0;
        for (unsigned int i = 0; i < thick.length(); ++i) maxThick = std::max(maxThick, thick[i]);

        const int nV = (int)kind.length();
        std::vector<MColor> cols;
        if (nV > 0)
        {
            cols.resize((size_t)nV);
            for (int i = 0; i < nV; ++i)
            {
                if (mode == 2 && (int)thick.length() == nV)
                    cols[(size_t)i] = heatColor(maxThick > 0.0 ? thick[i] / maxThick : 0.0);
                else if (mode == 3 && (int)target.length() == nV)
                    cols[(size_t)i] = targetColor(target[i]);
                else
                {
                    const int k = kind[i];
                    cols[(size_t)i] = kKindColor[(k >= 0 && k < 5) ? k : 2];
                }
            }
        }
        if (mode != 0)
            for (int side : {b.inner, b.outer})
                if (side >= 0 && (int)dd->draw.fatSurfaces[(size_t)side].verts.size() / 3 == nV)
                    dd->fatPointColors[(size_t)side] = cols;

        if (lines && b.inner >= 0 && b.outer >= 0)
        {
            const DrawFatSurface& in = dd->draw.fatSurfaces[(size_t)b.inner];
            const DrawFatSurface& out = dd->draw.fatSurfaces[(size_t)b.outer];
            const size_t nIn = in.verts.size() / 3, nOut = out.verts.size() / 3;
            // retopo inner (the tRetopo of the fat): the outer end of a light vertex = its anchors on the outer
            MObject rtNode;
            {
                MPlugArray rts;
                fn.findPlug("oProjected", false).connectedTo(rts, false, true);
                for (unsigned int r = 0; r < rts.length() && rtNode.isNull(); ++r)
                    if (MFnDependencyNode(rts[r].node()).typeName() == "tRetopo") rtNode = rts[r].node();
            }
            MIntArray anchors;
            MDoubleArray anchorW;
            if (nIn != nOut && !rtNode.isNull())
            {
                MFnDependencyNode fnRt(rtNode);
                MObject ao = fnRt.findPlug("retopoAnchors", false).asMObject();
                if (!ao.isNull()) anchors = MFnIntArrayData(ao).array();
                MObject wo = fnRt.findPlug("retopoWeights", false).asMObject();
                if (anchors.length() && !wo.isNull()) anchorW = MFnDoubleArrayData(wo).array();
            }
            const bool viaAnchors = anchors.length() == 3 * nIn && anchorW.length() == 3 * nIn;
            const size_t n = viaAnchors ? nIn : std::min(nIn, nOut);
            TSolverDrawData::FatProjectLines fl;
            fl.body = entry.first;
            fl.innerLeaf = in.dag_path.substr(in.dag_path.find_last_of('|') + 1);
            fl.outerLeaf = out.dag_path.substr(out.dag_path.find_last_of('|') + 1);
            for (size_t i = 0; i < n && (viaAnchors || nIn == nOut); ++i)
            {
                MPoint o(out.verts[i * 3], out.verts[i * 3 + 1], out.verts[i * 3 + 2]);
                int src = (int)i;
                if (viaAnchors)
                {
                    MVector p(0.0, 0.0, 0.0);
                    int best = 0;
                    for (int c = 0; c < 3; ++c)
                    {
                        const int a = anchors[3 * (unsigned int)i + c];
                        if (a < 0 || (size_t)a >= nOut) continue;
                        p += MVector(out.verts[a * 3], out.verts[a * 3 + 1], out.verts[a * 3 + 2]) * anchorW[3 * (unsigned int)i + c];
                        if (anchorW[3 * (unsigned int)i + c] > anchorW[3 * (unsigned int)i + best]) best = c;
                    }
                    o = MPoint(p);
                    src = anchors[3 * (unsigned int)i + best];
                }
                const MColor c = (mode != 0 && cols.size() == nOut && src >= 0 && (size_t)src < nOut) ? cols[(size_t)src]
                                                                                                      : dd->fatOuterColor;
                fl.pts.push_back(o);
                fl.pts.push_back(MPoint(in.verts[i * 3], in.verts[i * 3 + 1], in.verts[i * 3 + 2]));
                fl.cols.push_back(c);
                fl.cols.push_back(c);
            }
            dd->fatProjectLines.push_back(std::move(fl));
        }
    }
}

// -----------------------------------------------------------------------
// addUIDrawables
// -----------------------------------------------------------------------

// What the drawables are made of: the draw data except the subset itself (its key stands for it) and the caches
struct TSolverDrawSnapshot
{
    bool valid = false;
    OzDrawStyle style;
    bool showRivets = false, inFront = false;
    std::vector<TSolverDrawData::RivetDraw> rivets;
    MMatrix solverMatrix, worldToDraw;
    MColor labelColor, rivetColor, fatOuterColor, fatClippedColor;
    std::vector<char> attachShown;
    TSolverDrawData::SubsetKey subsetKey;
    std::vector<std::vector<float>> boneVerts, fatVerts;
    std::vector<std::vector<MColor>> fatPointColors;
    std::vector<TSolverDrawData::FatProjectLines> fatProjectLines;
    std::vector<MPoint> mapPoints;
    std::vector<MColor> mapColors;

    explicit TSolverDrawSnapshot(const TSolverDrawData& d)
        : valid(d.draw.valid), style(d.style), showRivets(d.showRivets), inFront(d.inFront), rivets(d.rivets), solverMatrix(d.solverMatrix),
          worldToDraw(d.worldToDraw), labelColor(d.labelColor), rivetColor(d.rivetColor), fatOuterColor(d.fatOuterColor),
          fatClippedColor(d.fatClippedColor), attachShown(d.attachShown), subsetKey(d.subsetKey),
          fatPointColors(d.fatPointColors), fatProjectLines(d.fatProjectLines), mapPoints(d.mapPoints), mapColors(d.mapColors)
    {
        for (const auto& bd : d.draw.boneMeshes) boneVerts.push_back(bd.verts);
        for (const auto& fs : d.draw.fatSurfaces) fatVerts.push_back(fs.verts);
    }
};

static bool sameRgba(const OzRgba& a, const OzRgba& b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

static bool sameRamp(const std::vector<OzRgba>& a, const std::vector<OzRgba>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!sameRgba(a[i], b[i])) return false;
    return true;
}

static bool sameStyle(const OzDrawStyle& a, const OzDrawStyle& b)
{
    return a.showTets == b.showTets && a.showAttachments == b.showAttachments && a.showBones == b.showBones
        && a.showCollisions == b.showCollisions && a.showFibers == b.showFibers && a.showCuts == b.showCuts
        && a.thickness == b.thickness && sameRgba(a.tetColor, b.tetColor) && sameRgba(a.cutColor, b.cutColor)
        && sameRgba(a.boneColor, b.boneColor) && sameRgba(a.boneEdgeColor, b.boneEdgeColor)
        && sameRgba(a.attachFixedColor, b.attachFixedColor) && sameRgba(a.attachSlidingColor, b.attachSlidingColor)
        && sameRgba(a.attachOffColor, b.attachOffColor) && sameRgba(a.collisionBoneColor, b.collisionBoneColor)
        && sameRgba(a.collisionTissueColor, b.collisionTissueColor) && sameRgba(a.fiberInColor, b.fiberInColor)
        && sameRgba(a.fiberOutColor, b.fiberOutColor) && sameRgba(a.fiberOffColor, b.fiberOffColor)
        && sameRamp(a.fiberRamp, b.fiberRamp) && sameRamp(a.fiberRestRamp, b.fiberRestRamp)
        && sameRamp(a.attachmentRamp, b.attachmentRamp) && sameRamp(a.collisionRamp, b.collisionRamp)
        && a.attachmentColorMode == b.attachmentColorMode && a.collisionColorMode == b.collisionColorMode
        && a.maxVisualStretch == b.maxVisualStretch;
}

static bool sameSnapshot(const TSolverDrawSnapshot& a, const TSolverDrawSnapshot& b)
{
    if (a.valid != b.valid || a.showRivets != b.showRivets || a.inFront != b.inFront || !(a.solverMatrix == b.solverMatrix) || !(a.worldToDraw == b.worldToDraw)
        || a.labelColor != b.labelColor || a.rivetColor != b.rivetColor || a.fatOuterColor != b.fatOuterColor
        || a.fatClippedColor != b.fatClippedColor || a.attachShown != b.attachShown || !(a.subsetKey == b.subsetKey)
        || a.boneVerts != b.boneVerts || a.fatVerts != b.fatVerts || a.fatPointColors != b.fatPointColors
        || !sameStyle(a.style, b.style))
        return false;
    if (a.rivets.size() != b.rivets.size() || a.fatProjectLines.size() != b.fatProjectLines.size()
        || a.mapPoints.size() != b.mapPoints.size() || a.mapColors != b.mapColors) return false;
    for (size_t i = 0; i < a.mapPoints.size(); ++i)
        if (!(a.mapPoints[i] == b.mapPoints[i])) return false;
    for (size_t i = 0; i < a.rivets.size(); ++i)
        if (a.rivets[i].node_name != b.rivets[i].node_name || a.rivets[i].seg != b.rivets[i].seg) return false;
    for (size_t i = 0; i < a.fatProjectLines.size(); ++i)
    {
        const auto& x = a.fatProjectLines[i];
        const auto& y = b.fatProjectLines[i];
        if (x.body != y.body || x.innerLeaf != y.innerLeaf || x.outerLeaf != y.outerLeaf || x.pts.size() != y.pts.size()
            || x.cols != y.cols)
            return false;
        for (size_t k = 0; k < x.pts.size(); ++k)
            if (!(x.pts[k] == y.pts[k])) return false;
    }
    return true;
}

// -----------------------------------------------------------------------
// Sub-scene override: no render item, only UI drawables kept by Maya from one refresh to the next. They are re-added
// (walk + upload) only when the draw data changed: a camera move or a redraw of another node costs the preparation only.
// -----------------------------------------------------------------------

// Visibility of the draw in this view. Maya leaves it to a sub-scene override: the visibility and lodVisibility of the
// node and its parents, their drawing overrides (display layers: overrideEnabled + overrideVisibility) and the
// Show > Locators filter of the view.
static bool drawVisible(const MDagPath& path, const MHWRender::MFrameContext& frameContext)
{
    if (frameContext.objectTypeExclusions() & MHWRender::MFrameContext::kExcludeLocators) return false;
    MDagPath p(path);
    while (p.length() > 0)
    {
        MFnDagNode fn(p);
        if (!fn.findPlug("visibility", false).asBool() || !fn.findPlug("lodVisibility", false).asBool()) return false;
        if (fn.findPlug("overrideEnabled", false).asBool() && !fn.findPlug("overrideVisibility", false).asBool()) return false;
        p.pop();
    }
    return true;
}

bool TSolverDrawOverride::requiresUpdate(const MHWRender::MSubSceneContainer&,
                                         const MHWRender::MFrameContext& frameContext) const
{
    MDagPath path;
    if (MDagPath::getAPathTo(m_node, path) != MS::kSuccess) return false;
    // Hidden (or hidden by the Oz Editor while a map is painted): nothing to draw and nothing to read (the solver output is not
    // pulled)
    const bool hidden = !drawVisible(path, frameContext)
                     || MFnDependencyNode(path.node()).findPlug(TSolverDrawNode::aEditorHide, false).asBool();
    if (hidden != m_hidden) { m_hidden = hidden; m_uiDirty = true; }
    if (hidden)
    {
        s_pickable.erase(path.fullPathName().asChar());
        return m_uiDirty;
    }
    const TSolverDrawSnapshot before(m_data);
    prepareDrawData(path, frameContext, &m_data);
    if (!sameSnapshot(before, TSolverDrawSnapshot(m_data))) m_uiDirty = true;
    return m_uiDirty;
}

void TSolverDrawOverride::addUIDrawables(MHWRender::MUIDrawManager& dm, const MHWRender::MFrameContext&)
{
    if (!m_hidden) oz_draw_vp2::addUIDrawables(dm, m_data);
    m_uiDirty = false;
}
