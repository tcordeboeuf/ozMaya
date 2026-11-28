#include "TEmbedderNode.h"
#include "PartMapping.h"
#include "SolverOutputData.h"
#include "FEMLog.h"
#include "dll_loader/EmbedderLoader.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnData.h>
#include <maya/MFnPluginData.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MItGeometry.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MMatrix.h>
#include <maya/MGlobal.h>

MTypeId TEmbedderNode::typeId   = MTypeId(0x00127707);
MString TEmbedderNode::typeName = "tEmbedder";

MObject TEmbedderNode::aInSolved;
MObject TEmbedderNode::aTissueIndex;
MObject TEmbedderNode::aTissueOzId;
MObject TEmbedderNode::aSimStatus;

void* TEmbedderNode::creator() { return new TEmbedderNode(); }

MStatus TEmbedderNode::deform(MDataBlock& data, MItGeometry& iter,
                               const MMatrix& localToWorld, unsigned int multiIndex)
{
    // --- Read SolverOutputData ---
    MDataHandle solvedH = data.inputValue(aInSolved);
    MObject     solvedObj = solvedH.data();

    if (solvedObj.isNull() || solvedObj.apiType() != MFn::kPluginData)
        return MS::kSuccess;

    MFnPluginData fnData(solvedObj);
    SolverOutputData* sod = static_cast<SolverOutputData*>(fnData.data());
    if (!sod || !sod->output.valid)
        return MS::kSuccess;

    const SolverOutput& out = sod->output;

    // --- Resolve tissue index ---
    int tissueIdx = (int)multiIndex;
    {
        MArrayDataHandle tiH = data.inputArrayValue(aTissueIndex);
        if (tiH.jumpToElement(multiIndex) == MS::kSuccess)
            tissueIdx = tiH.inputValue().asInt();
    }

    // By Oz id first (OzSim 0.24): the tissue whose oz_id is the id of the slot, when exactly one has it. An empty id (old
    // scene, slot not connected, referenced tGeo without a stored id), an id no tissue has or an id held twice keep the rank.
    {
        MArrayDataHandle idH = data.inputArrayValue(aTissueOzId);
        if (idH.jumpToElement(multiIndex) == MS::kSuccess)
        {
            const MString id = idH.inputValue().asString();
            if (id.length() > 0)
            {
                int found = -1, count = 0;
                for (size_t t = 0; t < out.tissues.size(); ++t)
                    if (out.tissues[t].oz_id == id.asChar()) { found = (int)t; ++count; }
                if (count == 1) tissueIdx = found;
            }
        }
    }

    if (tissueIdx < 0 || tissueIdx >= (int)out.tissues.size())
        return MS::kSuccess;

    const TissueOutput& tissue = out.tissues[tissueIdx];
    // topology part (tets, rest nodes, surface indices, embedding): shared by the frames of one topology since OzSim 0.23
    const TissueOutput& topo = out.topologyOf((size_t)tissueIdx);

    // The deformation itself is embedder.dll's (oz_embed_*, shared with the offline runner): this node reads and writes the
    // geometry and goes between world and local space
    if (!embedder_loader::deform)
    {
        // every simulated output needs the DLL, the cloth (identity) and the fTetWild wrap included
        if (!tissue.positions.empty())
            MGlobal::displayWarning("[tEmbedder] embedder.dll missing or older than oz_embed_* - pass-through");
        return MS::kSuccess;
    }

    OzEmbedTissue view{};
    view.struct_size          = (int)sizeof(OzEmbedTissue);
    view.identity             = tissue.identity ? 1 : 0;
    view.tet_type             = topo.tet_type;   // 0=fTetWild(wrap), 1=Quartet(bary), 2=BCC(bary)
    view.world_scale          = out.world_scale;
    view.positions            = tissue.positions.data();          view.n_positions          = (int)tissue.positions.size();
    view.tetrahedra           = topo.tetrahedra.data();           view.n_tetrahedra         = (int)topo.tetrahedra.size();
    view.tet_vertices_rest    = topo.tet_vertices_rest.data();    view.n_tet_vertices_rest  = (int)topo.tet_vertices_rest.size();
    view.surface_indices      = topo.surface_indices.data();      view.n_surface_indices    = (int)topo.surface_indices.size();
    view.surface_embed_tet    = topo.surface_embed_tet.data();    view.n_surface_embed_tet  = (int)topo.surface_embed_tet.size();
    view.surface_embed_bary   = topo.surface_embed_bary.data();   view.n_surface_embed_bary = (int)topo.surface_embed_bary.size();

    const int nSurf = iter.count();
    OzEmbedHandle& bind = m_bind[multiIndex];
    if (!bind) bind = embedder_loader::create();
    if (!bind) return MS::kSuccess;

    // --- (Re)bind on topology or mode change: the rest points are the input mesh in world space ---
    const int need = embedder_loader::needs_bind(bind, &view, nSurf);
    if (need == OZ_EMBED_BIND || need == OZ_EMBED_BIND_REST)
    {
        std::vector<float> surf_ws;
        if (need == OZ_EMBED_BIND_REST)
        {
            surf_ws.resize((size_t)nSurf * 3);
            int vi = 0;
            for (iter.reset(); !iter.isDone(); iter.next(), ++vi)
            {
                MPoint p = iter.position() * localToWorld;
                surf_ws[vi * 3 + 0] = (float)p.x;
                surf_ws[vi * 3 + 1] = (float)p.y;
                surf_ws[vi * 3 + 2] = (float)p.z;
            }
            iter.reset();
        }
        int n_outside = 0;
        char message[512] = {};
        if (embedder_loader::bind(bind, &view, surf_ws.empty() ? nullptr : surf_ws.data(), nSurf, &n_outside, message,
                                  (int)sizeof(message)) != OZ_EMBED_OK)
        {
            MGlobal::displayWarning(MString("[tEmbedder] ") + message);
            return MS::kSuccess;
        }
        // Golden rule: every embedded vertex lies in a tet (the BCC tTets adds the tets that hold them)
        if (n_outside > 0)
            MGlobal::displayError(
                MString("[tEmbedder] bind: ") + n_outside + " verts of "
                + part_mapping::deformed_transform(thisMObject(), multiIndex).c_str()
                + " outside the tets - clamped: add tets (tTets tetType BCC covers the embedded mesh)");
    }

    // --- Deform (world cm) ---
    const float* world = nullptr;
    if (embedder_loader::deform(bind, &view, nSurf, &world) != OZ_EMBED_OK || !world)
        return MS::kSuccess;   // nothing to write: keep the input mesh

    // Write back: world cm -> object space, one call for the whole mesh
    const MMatrix worldToLocal = localToWorld.inverse();
    MPointArray pts((unsigned)nSurf);
    for (int i = 0; i < nSurf; ++i)
        pts[(unsigned)i] = MPoint(world[i * 3 + 0], world[i * 3 + 1], world[i * 3 + 2]) * worldToLocal;
    iter.setAllPositions(pts);
    return MS::kSuccess;
}

TEmbedderNode::~TEmbedderNode()
{
    // embedder.dll may already be unloaded (plugin unload before the node goes): then nothing is freed through it
    if (embedder_loader::destroy)
        for (auto& slot : m_bind) embedder_loader::destroy(slot.second);
}

MStatus TEmbedderNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MStatus             status;

    aInSolved = fnTyped.create("iSolved", "solved", MFnData::kPlugin,
                               MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInSolved));

    aTissueIndex = fnNum.create("tissueIndex", "tiIdx", MFnNumericData::kInt, 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setArray(true);
    fnNum.setUsesArrayDataBuilder(true);
    fnNum.setStorable(true);
    fnNum.setWritable(true);
    fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTissueIndex));

    // Connected from tGeo.ozId by the Oz id pass (oz_body_id, fem_builder::embedderIdLinksToMake): follows a repaired id,
    // never saved as a value
    aTissueOzId = fnTyped.create("tissueOzId", "tiOid", MFnData::kString, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setArray(true);
    fnTyped.setUsesArrayDataBuilder(true);
    fnTyped.setStorable(false);
    fnTyped.setWritable(true);
    fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTissueOzId));

    aSimStatus = fnTyped.create("simStatus", "sess", MFnData::kString,
                                MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSimStatus));

    attributeAffects(aInSolved,    outputGeom);
    attributeAffects(aTissueIndex, outputGeom);
    attributeAffects(aTissueOzId,  outputGeom);

    return MS::kSuccess;
}
