#include "TFatNode.h"
#include "GeoData.h"
#include "FEMLog.h"
#include "OzRuleCommon.h"
#include "dll_loader/FEMGeomLoader.h"
#include "MeshToolCommands.h"
#include "TSetNode.h"
#include "OzFatRules.h"
#include "OzRuleHost.h"
#include "MeshTools.h"
#include "dll_loader/OzGeomLoader.h"

#include <maya/MArrayDataHandle.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnMatrixAttribute.h>
#include <maya/MFnMessageAttribute.h>
#include <maya/MFnMesh.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MFileIO.h>
#include <maya/MGlobal.h>
#include <maya/MPlugArray.h>
#include <maya/MIntArray.h>
#include <maya/MMatrix.h>
#include <maya/MPointArray.h>
#include <maya/MPoint.h>
#include <maya/MVector.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

MTypeId TFatNode::typeId   = MTypeId(0x00127718);
MString TFatNode::typeName = "tFat";

MObject TFatNode::aInInner;
MObject TFatNode::aInInnerMatrix;
MObject TFatNode::aInOuter;
MObject TFatNode::aInOuterMatrix;
MObject TFatNode::aInClip;
MObject TFatNode::aMinCellsAcross;
MObject TFatNode::aCollideInner;
MObject TFatNode::aCollideOuter;
MObject TFatNode::aCut;
MObject TFatNode::aCutOuterEdges;
MObject TFatNode::aCutInnerEdges;
MObject TFatNode::aCutDepth;
MObject TFatNode::aCutEnable;
MObject TFatNode::aCutCollisions;
MObject TFatNode::aSeamMode;
MObject TFatNode::aSeamWeight;
MObject TFatNode::aSeamTopWeight;
MObject TFatNode::aSeamBottomWeight;
MObject TFatNode::aSeamOuterWeights;
MObject TFatNode::aCutPlane;
MObject TFatNode::aSeamStiffness;
MObject TFatNode::aSeamStiffnessExp;
MObject TFatNode::aSeamDamping;
MObject TFatNode::aOutFat;

void* TFatNode::creator() { return new TFatNode(); }

void TFatNode::postConstructor()
{
    MPxNode::postConstructor();
    MObject node = thisMObject();
    m_connCallback = MNodeMessage::addAttributeChangedCallback(node, onAttributeChanged, nullptr);
}

TFatNode::~TFatNode()
{
    if (m_connCallback) MMessage::removeCallback(m_connCallback);
}

void TFatNode::onAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug&, void*)
{
    if (!(msg & (MNodeMessage::kConnectionMade | MNodeMessage::kConnectionBroken)) || plug.attribute() != aInInnerMatrix
        || MFileIO::isReadingFile())
        return;
    MPlugArray dst;
    MFnDependencyNode(plug.node()).findPlug("message", false).connectedTo(dst, false, true);
    // a dgdirty run inside the connection notification does not hold: it runs once the edit is done (Node Editor, connectAttr)
    for (unsigned int i = 0; i < dst.length(); ++i)
    {
        const MFnDependencyNode set(dst[i].node());
        if (set.typeId() == TSetNode::typeId)
            MGlobal::executeCommandOnIdle(MString("if (`objExists \"") + set.name() + "\"`) dgdirty \"" + set.name() + "\";", false);
    }
}

namespace {

// World positions (cm) and triangles (neutral surface law, OzMeshSurface.h) of a mesh, appended (triangle indices shifted by the current count).
void appendMesh(const MObject& mesh, const MMatrix& m, std::vector<float>& pos, std::vector<int>& tris, oz_mesh_surface::Cache& cache)
{
    MFnMesh fn(mesh);
    const int base = (int)pos.size() / 3;
    MPointArray pts;
    fn.getPoints(pts, MSpace::kObject);
    for (unsigned int i = 0; i < pts.length(); ++i)
    {
        const MPoint w = pts[i] * m;
        pos.push_back((float)w.x);
        pos.push_back((float)w.y);
        pos.push_back((float)w.z);
    }
    std::vector<int> local;
    oz_mesh_surface::triangles(fn, pos.data() + 3 * (size_t)base, pts.length(), &cache, local);
    for (int t : local) tris.push_back(t + base);
}

// Connected components of the open border edges (edges used by one triangle), vertex lists in increasing order.
std::vector<std::vector<int>> borderComponents(const std::vector<int>& tris, int vBegin, int vEnd)
{
    std::map<std::pair<int, int>, int> edgeUse;
    for (size_t t = 0; t + 2 < tris.size(); t += 3)
    {
        if (tris[t] < vBegin || tris[t] >= vEnd) continue;
        for (int k = 0; k < 3; ++k)
        {
            int a = tris[t + k], b = tris[t + (k + 1) % 3];
            if (a > b) std::swap(a, b);
            ++edgeUse[{a, b}];
        }
    }
    std::map<int, int> parent;
    auto find = [&](int x) { while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; } return x; };
    for (const auto& e : edgeUse)
    {
        if (e.second != 1) continue;
        const int a = e.first.first, b = e.first.second;
        if (!parent.count(a)) parent[a] = a;
        if (!parent.count(b)) parent[b] = b;
        parent[find(a)] = find(b);
    }
    std::map<int, std::vector<int>> byRoot;
    for (const auto& kv : parent) byRoot[find(kv.first)].push_back(kv.first);
    std::vector<std::vector<int>> out;
    for (auto& kv : byRoot) { std::sort(kv.second.begin(), kv.second.end()); out.push_back(std::move(kv.second)); }
    return out;
}

} // namespace

MStatus TFatNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutFat)
        return MS::kUnknownParameter;

    MStatus st;
    MFnPluginData fnOut;
    MObject outObj = fnOut.create(GeoData::kTypeId, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);
    GeoData* gd = static_cast<GeoData*>(fnOut.data());
    GeoPayload& p = gd->payload;
    const MString self = MFnDependencyNode(thisMObject()).name();
    p.node_name = self.asChar();

    const MObject inner = data.inputValue(aInInner).asMesh();
    const MObject outer = data.inputValue(aInOuter).asMesh();
    if (inner.isNull() || outer.isNull())
    {
        data.outputValue(aOutFat).setMPxData(gd);
        data.setClean(plug);
        return MS::kSuccess;
    }

    std::vector<float> pos;
    std::vector<int> tris;
    appendMesh(inner, data.inputValue(aInInnerMatrix).asMatrix(), pos, tris, m_surface[0]);
    const int nInner = (int)pos.size() / 3;
    appendMesh(outer, data.inputValue(aInOuterMatrix).asMatrix(), pos, tris, m_surface[1]);
    const int nV = (int)pos.size() / 3;

    p.fat = true;
    p.fat_min_cells_across = std::max(0, data.inputValue(aMinCellsAcross).asInt());
    p.fat_collide_inner = data.inputValue(aCollideInner).asBool();
    p.fat_collide_outer = data.inputValue(aCollideOuter).asBool();
    p.cut_collisions = data.inputValue(aCutCollisions).asBool();

    // Thickness and closest outer point of every inner vertex (FEMGeom, exact BVH)
    p.fat_thickness.assign((size_t)nV, 0.f);
    p.fat_inner_closest_tri.assign((size_t)nInner, -1);
    p.fat_inner_closest_bary.assign((size_t)nInner * 3, 0.f);
    if (femgeom_loader::fat_geometry)
    {
        char err[256] = {};
        if (femgeom_loader::fat_geometry(pos.data(), (int)pos.size(), tris.data(), (int)tris.size(), nInner,
                                         p.fat_thickness.data(), p.fat_inner_closest_tri.data(),
                                         p.fat_inner_closest_bary.data(), err, sizeof(err)) != FEM_OK)
            MGlobal::displayWarning("[tFat] " + self + ": " + err);
    }
    else
        MGlobal::displayWarning("[tFat] " + self + ": FEMGeom.dll too old (fem_fat_geometry missing)");

    // Clip planes: origin = transform position, normal = local +Y (kept side); a vertex on a plane counts as clipped
    {
        MArrayDataHandle clipH = data.inputArrayValue(aInClip);
        const unsigned int n = clipH.elementCount();
        std::vector<double> mats;
        for (unsigned int e = 0; e < n; ++e, clipH.next())
        {
            const MMatrix m = clipH.inputValue().asMatrix();
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) mats.push_back(m(r, c));
        }
        p.fat_clip_planes = oz_fat::clip_planes(mats.data(), (int)n);
    }
    p.fat_clipped = oz_fat::clipped(pos.data(), nV, p.fat_clip_planes);

    // Cuts of the fat (oz_fat::cut_sheet, docs/theory/fat.rst): the edges of every cut as vertex pairs
    std::vector<oz_fat::Cut> cuts;
    {
        MArrayDataHandle cutH = data.inputArrayValue(aCut);
        MFnMesh fnOuter(outer), fnInner(inner);
        auto pairsOf = [](MFnMesh& fn, const MIntArray& ids, std::vector<std::pair<int, int>>& out) {
            for (unsigned int i = 0; i < ids.length(); ++i)
            {
                int2 ev;
                if (ids[i] < 0 || ids[i] >= fn.numEdges() || fn.getEdgeVertices(ids[i], ev) != MS::kSuccess) continue;
                out.push_back({ev[0], ev[1]});
            }
        };
        for (unsigned int e = 0; e < cutH.elementCount(); ++e, cutH.next())
        {
            MDataHandle elem = cutH.inputValue();
            oz_fat::Cut cut;
            cut.enable = elem.child(aCutEnable).asBool();
            if (cut.enable)
            {
                MObject outerIds = elem.child(aCutOuterEdges).data();
                if (!outerIds.isNull())
                {
                    cut.outer_given = true;
                    const MIntArray oe = MFnIntArrayData(outerIds).array();
                    cut.n_outer_ids = (int)oe.length();
                    pairsOf(fnOuter, oe, cut.outer_pairs);
                }
                MObject innerIds = elem.child(aCutInnerEdges).data();
                if (!innerIds.isNull()) pairsOf(fnInner, MFnIntArrayData(innerIds).array(), cut.inner_pairs);
                cut.depth = elem.child(aCutDepth).asDouble();
                cut.seam_mode = elem.child(aSeamMode).asShort();
                cut.seam_weight = elem.child(aSeamWeight).asDouble();
                cut.seam_top = elem.child(aSeamTopWeight).asDouble();
                cut.seam_bottom = elem.child(aSeamBottomWeight).asDouble();
                MObject wObj = elem.child(aSeamOuterWeights).data();
                if (!wObj.isNull())
                {
                    const MDoubleArray w = MFnDoubleArrayData(wObj).array();
                    for (unsigned int i = 0; i < w.length(); ++i) cut.seam_outer_weights.push_back(w[i]);
                }
            }
            cuts.push_back(std::move(cut));
        }
    }
    const double seamK = oz_rules::seam_k(data.inputValue(aSeamStiffness).asFloat(), data.inputValue(aSeamStiffnessExp).asShort());
    p.seam_damping = data.inputValue(aSeamDamping).asFloat();
    {
        oz_fat::CutSheet sheet;
        oz_fat::cut_sheet(pos.data(), nV, tris.data(), tris.size(), nInner, cuts, seamK, sheet);
        p.cut_positions  = std::move(sheet.positions);
        p.cut_tris       = std::move(sheet.tris);
        p.seam_mode      = std::move(sheet.seam_mode);
        p.seam_stiffness = std::move(sheet.seam_stiffness);
    }
    p.cut_edges = oz_fat::cut_edges(cuts, nInner);

    // Regions separated by the through cuts (cutDepth 1): tTets makes one tet mesh per region, attached by the seam of the lips
    if (std::any_of(cuts.begin(), cuts.end(), [](const oz_fat::Cut& c) { return c.enable && c.outer_given; }))
    {
        // OzFatTools.dll (callable outside Maya); the same mesh_tools code linked in the plugin when it is missing
        oz_fat::RegionFns fns;
        fns.edge_table  = mesh_tools::mesh_edge_table;
        fns.cut_regions = mesh_tools::mesh_cut_regions;
        if (const auto* ft = oz_geom_loader::fat_tools())
        {
            if (ft->mesh_edge_table) fns.edge_table = ft->mesh_edge_table;
            if (ft->mesh_cut_regions) fns.cut_regions = ft->mesh_cut_regions;
        }
        MIntArray faceCounts, faceVerts;
        MFnMesh(outer).getVertices(faceCounts, faceVerts);
        std::vector<int> counts((size_t)faceCounts.length()), verts((size_t)faceVerts.length());
        for (unsigned int i = 0; i < faceCounts.length(); ++i) counts[i] = faceCounts[i];
        for (unsigned int i = 0; i < faceVerts.length(); ++i) verts[i] = faceVerts[i];
        std::vector<oz_rules::Message> msgs;
        oz_fat::through_regions(fns, self.asChar(), counts.data(), (int)counts.size(), verts.data(), nV - nInner, cuts, nInner,
                                tris.data(), p.fat_inner_closest_tri, p.fat_inner_closest_bary, p.fat_region, msgs);
        oz_rule_host::show(msgs);
    }

    // Open borders without a matching border on the other surface (offset beyond the thickness > 0.25 x thickness).
    // Log only: inner + outer are one volume and the tets embed both surfaces whatever their borders (Tristan,
    // 2026-10-17: the modelled gorilla fats all have borders offset by 20-40 % of the thickness, the warning fired on every
    // fat). Checked once per topology / clip change.
    {
        std::string sig = std::to_string(nInner) + "/" + std::to_string(nV) + "/" + std::to_string(tris.size());
        for (double c : p.fat_clip_planes) sig += "/" + std::to_string(c);
        if (sig != m_borderSignature)
        {
            m_borderSignature = sig;
            const std::vector<std::vector<int>> borders[2] = {borderComponents(tris, 0, nInner),
                                                              borderComponents(tris, nInner, nV)};
            const char* names[2] = {"inner", "outer"};
            for (int s = 0; s < 2; ++s)
            {
                const auto& others = borders[1 - s];
                for (const auto& comp : borders[s])
                {
                    bool clipped = true;
                    for (int v : comp) clipped = clipped && p.fat_clipped[(size_t)v];
                    if (clipped) continue;   // cut by a clip plane: handled
                    // Offset of the facing border beyond the thickness: d^2 = t^2 + offset^2 for two borders that
                    // face each other across the layer (aligned: offset ~ 0)
                    double meanOff = 0.0, meanT = 0.0;
                    for (int v : comp)
                    {
                        double best = 1e300;
                        for (const auto& oc : others)
                            for (int w : oc)
                            {
                                const double dx = pos[3 * v] - pos[3 * w], dy = pos[3 * v + 1] - pos[3 * w + 1],
                                             dz = pos[3 * v + 2] - pos[3 * w + 2];
                                best = std::min(best, dx * dx + dy * dy + dz * dz);
                            }
                        const double t = p.fat_thickness[(size_t)v];
                        meanOff += std::sqrt(std::max(0.0, best - t * t));
                        meanT += t;
                    }
                    meanOff /= (double)comp.size();
                    meanT /= (double)comp.size();
                    if (others.empty() || meanOff > 0.25 * meanT + 1e-6)
                    {
                        const int first = comp.front() - (s == 1 ? nInner : 0), last = comp.back() - (s == 1 ? nInner : 0);
                        FEM_LOG(std::string("[tFat] ") + self.asChar() + ": open border of the " + names[s] + " surface (vtx["
                                + std::to_string(first) + ".." + std::to_string(last) + "], " + std::to_string(comp.size())
                                + " vertices) offset from the " + names[1 - s] + " border by "
                                + std::to_string(meanOff / std::max(meanT, 1e-9)) + " x the thickness");
                    }
                }
            }
        }
    }

    FEM_LOG(std::string("[tFat] ") + self.asChar() + " inner=" + std::to_string(nInner) + " outer="
            + std::to_string(nV - nInner) + " clips=" + std::to_string(p.fat_clip_planes.size() / 6));
    data.outputValue(aOutFat).setMPxData(gd);
    data.setClean(plug);
    return MS::kSuccess;
}

MStatus TFatNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnMatrixAttribute  fnMat;
    MFnNumericAttribute fnNum;
    MStatus             st;

    auto meshIn = [&](MObject& attr, const char* name, const char* shortName) -> MStatus
    {
        attr = fnTyped.create(name, shortName, MFnData::kMesh, MObject::kNullObj, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
        return addAttribute(attr);
    };
    auto matrixIn = [&](MObject& attr, const char* name, const char* shortName, bool array) -> MStatus
    {
        attr = fnMat.create(name, shortName, MFnMatrixAttribute::kDouble, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnMat.setStorable(false); fnMat.setWritable(true);
        if (array) { fnMat.setArray(true); fnMat.setDisconnectBehavior(MFnAttribute::kDelete); }
        return addAttribute(attr);
    };
    CHECK_MSTATUS_AND_RETURN_IT(meshIn(aInInner, "iInner", "iin"));
    CHECK_MSTATUS_AND_RETURN_IT(matrixIn(aInInnerMatrix, "iInnerMatrix", "iinm", false));
    CHECK_MSTATUS_AND_RETURN_IT(meshIn(aInOuter, "iOuter", "iou"));
    CHECK_MSTATUS_AND_RETURN_IT(matrixIn(aInOuterMatrix, "iOuterMatrix", "ioum", false));
    CHECK_MSTATUS_AND_RETURN_IT(matrixIn(aInClip, "iClip", "icl", true));

    // Optional: 0 (default) = the lattice embeds both surfaces (tets bigger than the thickness, like a reference fat).
    // n > 0 refines the tets until n cells cross the local thickness.
    aMinCellsAcross = fnNum.create("minCellsAcross", "mca", MFnNumericData::kInt, 0, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);
    fnNum.setMin(0); fnNum.setSoftMax(8);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMinCellsAcross));

    aCollideInner = fnNum.create("collideInner", "cin", MFnNumericData::kBoolean, 1, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollideInner));

    aCollideOuter = fnNum.create("collideOuter", "cou", MFnNumericData::kBoolean, 1, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollideOuter));

    // cut[]: folds cut in the tets (fem -cut)
    {
        MFnCompoundAttribute fnComp;
        aCutOuterEdges = fnTyped.create("cutOuterEdges", "coe", MFnData::kIntArray, MObject::kNullObj, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnTyped.setStorable(true);
        aCutInnerEdges = fnTyped.create("cutInnerEdges", "cie", MFnData::kIntArray, MObject::kNullObj, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnTyped.setStorable(true);
        aCutDepth = fnNum.create("cutDepth", "cdp", MFnNumericData::kDouble, 1.0, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setMin(0.0); fnNum.setMax(1.0); fnNum.setStorable(true); fnNum.setKeyable(false);
        aCutEnable = fnNum.create("cutEnable", "cen", MFnNumericData::kBoolean, 1, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setStorable(true); fnNum.setKeyable(false);
        // seam of the lips: off by default (the cut stays open)
        MFnEnumAttribute fnEnum;
        aSeamMode = fnEnum.create("seamMode", "smo", 0, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        // 2 = sliding: hidden from the user, kept for later; fem -cutSeam sliding sets it
        fnEnum.addField("off", 0); fnEnum.addField("fixed", 1);
        fnEnum.setStorable(true); fnEnum.setKeyable(false);
        aSeamWeight = fnNum.create("seamWeight", "swt", MFnNumericData::kDouble, oz_rules::k_cut_seam_weight_default, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setMin(0.0); fnNum.setSoftMax(1.0); fnNum.setStorable(true); fnNum.setKeyable(false);
        aSeamTopWeight = fnNum.create("seamTopWeight", "stw", MFnNumericData::kDouble, 1.0, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setMin(0.0); fnNum.setMax(1.0); fnNum.setStorable(true); fnNum.setKeyable(false);
        aSeamBottomWeight = fnNum.create("seamBottomWeight", "sbw", MFnNumericData::kDouble, 1.0, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setMin(0.0); fnNum.setMax(1.0); fnNum.setStorable(true); fnNum.setKeyable(false);
        aSeamOuterWeights = fnTyped.create("seamOuterWeights", "sow", MFnData::kDoubleArray, MObject::kNullObj, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnTyped.setStorable(true);
        // the tCutPlane writing this cut (fem -cutPlaneUpdate): a message, never evaluated
        MFnMessageAttribute fnMsg;
        aCutPlane = fnMsg.create("cutPlane", "cpl", &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnMsg.setStorable(true);
        aCut = fnComp.create("cut", "cut", &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnComp.addChild(aCutOuterEdges);
        fnComp.addChild(aCutInnerEdges);
        fnComp.addChild(aCutDepth);
        fnComp.addChild(aCutEnable);
        fnComp.addChild(aSeamMode);
        fnComp.addChild(aSeamWeight);
        fnComp.addChild(aSeamTopWeight);
        fnComp.addChild(aSeamBottomWeight);
        fnComp.addChild(aSeamOuterWeights);
        fnComp.addChild(aCutPlane);
        fnComp.setArray(true);
        fnComp.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCut));
    }
    aCutCollisions = fnNum.create("cutCollisions", "ccl", MFnNumericData::kBoolean, 1, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCutCollisions));

    // seam springs of every cut (same stiffness law as tAttachment, default 1 x 10^9)
    aSeamStiffness = fnNum.create("seamStiffness", "sst", MFnNumericData::kFloat, oz_rules::k_seam_stiffness_default, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);
    fnNum.setMin(0.0f); fnNum.setSoftMax(10.0f); fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSeamStiffness));
    {
        MFnEnumAttribute fnEnum;
        // 10^9 by default (Tristan, 2026-10-17): with the region split the seam is the only link between the two tet
        // meshes, 10^8 left the gorilla arm 27 % softer than the uncut fat
        aSeamStiffnessExp = fnEnum.create("seamStiffnessExp", "sse", (short)oz_rules::k_seam_exp_default, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        for (short i = 0; i <= 12; ++i) { MString lbl = "10^"; lbl += i; fnEnum.addField(lbl, i); }
        fnEnum.setStorable(true); fnEnum.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSeamStiffnessExp));
    }
    aSeamDamping = fnNum.create("seamDamping", "sdp", MFnNumericData::kFloat, 0.01f, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);
    fnNum.setMin(0.0f); fnNum.setSoftMax(1.0f); fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSeamDamping));

    aOutFat = fnTyped.create("oFat", "oFt", MFnData::kPlugin, MObject::kNullObj, &st);
    CHECK_MSTATUS_AND_RETURN_IT(st);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutFat));

    const MObject inputs[] = {aInInner, aInInnerMatrix, aInOuter, aInOuterMatrix, aInClip,
                              aMinCellsAcross, aCollideInner, aCollideOuter,
                              aCut, aCutOuterEdges, aCutInnerEdges, aCutDepth, aCutEnable, aCutCollisions,
                              aSeamMode, aSeamWeight, aSeamTopWeight, aSeamBottomWeight, aSeamOuterWeights,
                              aSeamStiffness, aSeamStiffnessExp, aSeamDamping};
    for (const MObject& a : inputs) attributeAffects(a, aOutFat);
    return MS::kSuccess;
}
