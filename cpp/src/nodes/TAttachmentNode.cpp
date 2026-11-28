#include "TAttachmentNode.h"
#include "GeoData.h"
#include "PartMapping.h"
#include "SolverParamData.h"
#include "FEMLog.h"
#include "OzRuleCommon.h"
#include "dll_loader/FEMGeomLoader.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MPlug.h>
#include <maya/MGlobal.h>
#include <maya/MItGeometry.h>
#include <maya/MMatrix.h>
#include <maya/MPoint.h>

#include <vector>
#include <cfloat>
#include <cmath>

MTypeId TAttachmentNode::typeId   = MTypeId(0x00127709);
MString TAttachmentNode::typeName = "tAttachment";

MObject TAttachmentNode::aInGeo2;
MObject TAttachmentNode::aAttachmentMode;
MObject TAttachmentNode::aStiffness;
MObject TAttachmentNode::aAllowOverride;
MObject TAttachmentNode::aStiffnessExp;
MObject TAttachmentNode::aDamping;
MObject TAttachmentNode::aMaintainOffset;
MObject TAttachmentNode::aSlidingMassFactor;
MObject TAttachmentNode::aSlidingFriction;
MObject TAttachmentNode::aInGeo1Data;
MObject TAttachmentNode::aInSolverParams;
MObject TAttachmentNode::aOutAttachment;

void* TAttachmentNode::creator() { return new TAttachmentNode(); }

// Passthrough - tAttachment does not deform the source mesh
MStatus TAttachmentNode::deform(MDataBlock& /*block*/, MItGeometry& /*iter*/,
                                 const MMatrix& /*mat*/, unsigned int /*multiIndex*/)
{
    return MS::kSuccess;
}

MStatus TAttachmentNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // When weightList changes (Artisan paint), force dirty on aOutAttachment
    // to propagate down to sofaSolverShape.iAttachment → oDraw → tSolverDraw
    if (plug == weightList || plug.parent() == weightList)
    {
        m_cacheDirty = true;
        MPlug outPlug(thisMObject(), aOutAttachment);
        plugArray.append(outPlug);
    }
    return MPxDeformerNode::setDependentsDirty(plug, plugArray);
}

MStatus TAttachmentNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutAttachment)
        return MS::kUnknownParameter;

    // Read iGeo1Data - GeoData from tMaterial.oGeo (source)
    MDataHandle geo1H = data.inputValue(aInGeo1Data);
    MObject geo1Obj   = geo1H.data();
    if (geo1Obj.isNull() || geo1Obj.apiType() != MFn::kPluginData)
    {
        MGlobal::displayWarning("[tAttachment] iGeo1Data not connected or invalid");
        return MS::kSuccess;
    }
    MFnPluginData fnData1(geo1Obj);
    GeoData* gd1 = static_cast<GeoData*>(fnData1.data());
    if (!gd1) { MGlobal::displayWarning("[tAttachment] iGeo1Data cast failed"); return MS::kSuccess; }
    const GeoPayload& src = gd1->payload;

    // Lire iGeo2 (target)
    MDataHandle geo2H = data.inputValue(aInGeo2);
    MObject geo2Obj   = geo2H.data();
    if (geo2Obj.isNull() || geo2Obj.apiType() != MFn::kPluginData)
    {
        MGlobal::displayWarning("[tAttachment] iGeo2 not connected or invalid");
        return MS::kSuccess;
    }
    MFnPluginData fnData2(geo2Obj);
    GeoData* gd2 = static_cast<GeoData*>(fnData2.data());
    if (!gd2) { MGlobal::displayWarning("[tAttachment] iGeo2 cast failed"); return MS::kSuccess; }
    const GeoPayload& tgt = gd2->payload;

    const int   mode           = data.inputValue(aAttachmentMode).asShort();
    const float stiffness      = data.inputValue(aStiffness).asFloat();
    const int   stiffExp       = (int)data.inputValue(aStiffnessExp).asShort();
    const float damping        = data.inputValue(aDamping).asFloat();
    const float maintainOffset = data.inputValue(aMaintainOffset).asFloat();
    const float slidingMassFactor = (float)data.inputValue(aSlidingMassFactor).asDouble();
    const float slidingFriction   = data.inputValue(aSlidingFriction).asFloat();
    const bool  allowOverride     = data.inputValue(aAllowOverride).asBool();
    // MPxDeformerNode::envelope: live, it multiplies the stiffness in the solver (sofa_set_attachments_live). The pairs and their
    // weights never depend on it (built at envelope 1), so animating it neither rebuilds the scene nor recomputes the pairs.
    const float envelope  = data.inputValue(MPxDeformerNode::envelope).asFloat();

    const int nVerts1 = (int)src.positions.size() / 3;
    const int nTris1  = (int)src.surface_tris.size() / 3;
    const int nVerts2 = (int)tgt.positions.size() / 3;

    // Painted map weightList[k] (k=0 source / input[0], k=1 target / input[1]), indexed by vertex.
    // Maya stores weights sparsely: elements not stored keep the default 1.0 (the reference leaves its
    // painted 1.0 region unstored), so read by logical index, never by physical position.
    // Empty map = unpainted = all 1 (returned empty, handled downstream).
    auto readWeightMap = [&](unsigned int k, int nVerts) -> std::vector<float>
    {
        std::vector<float> w;
        MArrayDataHandle wlH = data.inputArrayValue(weightList);
        if (nVerts <= 0 || wlH.jumpToElement(k) != MS::kSuccess)
            return w;
        MArrayDataHandle wH = wlH.inputValue().child(weights);
        const unsigned int nElem = wH.elementCount();
        if (nElem == 0)
            return w;
        w.assign(nVerts, 1.f);
        for (unsigned int e = 0; e < nElem; ++e, wH.next())
        {
            const unsigned int idx = wH.elementIndex();
            if ((int)idx < nVerts) w[idx] = wH.inputValue().asFloat();
        }
        return w;
    };
    // A multi-part body is one combined sim mesh (tPart): the maps cover the whole payload, parts included.
    const std::vector<float> sourceWeights = readWeightMap(0, nVerts1);
    // The target map is binary: above 0 the vertex accepts the attachment (1), 0 refuses it. The pairing never
    // projects onto a refused region, it takes the closest accepted point instead.
    std::vector<float> targetWeights = readWeightMap(1, nVerts2);
    for (float& w : targetWeights) w = w > 0.f ? 1.f : 0.f;

    // Hash of the weights to detect paint changes
    int wHash = 0;
    auto mixHash = [](int h, int v) { return h ^ (v + 0x9e3779b9 + (h << 6) + (h >> 2)); };
    for (float w : sourceWeights) wHash = mixHash(wHash, (int)(w * 1000.f));
    for (float w : targetWeights) wHash = mixHash(wHash, (int)(w * 1000.f));

    // Anchors must follow the (possibly animated) target while the scene is not simulated yet:
    // positions enter the signature when iSolverParams is not connected or current_frame <= start_frame.
    // After the start frame the cache is kept (the draw then comes from the solver).
    bool hashPositions = true;
    {
        MPlug spPlug(thisMObject(), aInSolverParams);
        if (spPlug.isConnected())
        {
            MObject spObj = data.inputValue(aInSolverParams).data();
            if (!spObj.isNull() && spObj.apiType() == MFn::kPluginData)
            {
                MFnPluginData fnSp(spObj);
                SolverParamData* spd = static_cast<SolverParamData*>(fnSp.data());
                if (spd) hashPositions = spd->params.current_frame <= spd->params.start_frame;
            }
        }
    }
    // First compute (e.g. a scene opened after its start frame): the cache is built from these positions, so hash them too;
    // otherwise the first start frame evaluation sees a new signature and recomputes every pair for nothing.
    if (hashPositions || !m_posHashValid)
    {
        m_posHashValid = true;
        // 1e-4 cm quantization, 32-bit mix of every source and target coordinate
        int ph = 0;
        for (float v : src.positions) ph = mixHash(ph, (int)std::lround((double)v * 1e4));
        for (float v : tgt.positions) ph = mixHash(ph, (int)std::lround((double)v * 1e4));
        m_posHash = ph;
    }
    const int sig = mixHash(mixHash(mixHash(nVerts1 * 10000 + nTris1, nVerts2), wHash), m_posHash);

    if (sig != m_inputSignature || m_cacheDirty)
    {
        m_inputSignature = sig;
        m_cacheDirty     = false;

        m_cachedSourceIndices.clear();
        m_cachedSourceWeights.clear();
        m_cachedTargetIndices.clear();
        m_cachedTargetTriIndices.clear();
        m_cachedTargetRestPositions.clear();
        m_cachedTargetRestNormals.clear();
        m_cachedRestLengths.clear();

        // Pairs, rest lengths, bone triangles, projected points and normals (for a bone source: the closest points of the
        // tissue surface): FEMGeom (fem_attach_pairs), from the raw surfaces. Threshold 0.01 on the target map (binary above).
        if (femgeom_loader::attach_pairs)
        {
            const bool isBone = (tgt.kind == GeoKind::Collider);
            char err[512] = {};
            FEMAttachPairsResult res = {};
            FEMResult rc = femgeom_loader::attach_pairs(
                src.positions.empty() ? nullptr : src.positions.data(), (int)src.positions.size(),
                src.normals.empty()   ? nullptr : src.normals.data(),   (int)src.normals.size(),
                sourceWeights.empty() ? nullptr : sourceWeights.data(), (int)sourceWeights.size(),
                tgt.positions.empty() ? nullptr : tgt.positions.data(), (int)tgt.positions.size(),
                tgt.normals.empty()   ? nullptr : tgt.normals.data(),   (int)tgt.normals.size(),
                tgt.surface_tris.empty() ? nullptr : tgt.surface_tris.data(), (int)tgt.surface_tris.size(),
                targetWeights.empty() ? nullptr : targetWeights.data(), (int)targetWeights.size(),
                oz_rules::k_attach_threshold,
                isBone ? 1 : 0,
                src.kind == GeoKind::Collider ? 1 : 0,   // map painted on a bone: closest points of the tissue surface
                &res,
                err, sizeof(err));

            if (rc != FEM_OK)
                MGlobal::displayWarning(MString("[tAttachment] FEMGeom: ") + err);
            else
            {
                if (res.flags & FEM_ATTACH_F_NO_TRIANGLE)
                    MGlobal::displayWarning(MString("[tAttachment] ") + MFnDependencyNode(thisMObject()).name()
                        + ": the target map accepts no triangle (3 vertices painted above 0), attachment disabled");
                if (res.flags & FEM_ATTACH_F_TRI_FAILED)
                    MGlobal::displayWarning(MString("[tAttachment] attach_closest_triangles: ") + err);
                const int n = res.n_pairs;
                if (res.source_indices)        m_cachedSourceIndices.assign(res.source_indices, res.source_indices + n);
                if (res.source_weights)        m_cachedSourceWeights.assign(res.source_weights, res.source_weights + n);
                if (res.target_indices)        m_cachedTargetIndices.assign(res.target_indices, res.target_indices + n);
                if (res.target_tri_indices)    m_cachedTargetTriIndices.assign(res.target_tri_indices, res.target_tri_indices + n);
                if (res.target_rest_positions) m_cachedTargetRestPositions.assign(res.target_rest_positions, res.target_rest_positions + n * 3);
                if (res.target_rest_normals)   m_cachedTargetRestNormals.assign(res.target_rest_normals, res.target_rest_normals + n * 3);
                if (res.rest_lengths)          m_cachedRestLengths.assign(res.rest_lengths, res.rest_lengths + n);
                femgeom_loader::free_attach_pairs_result(&res);
            }
        }
    }

    const std::string targetKind = (tgt.kind == GeoKind::Collider) ? "bone" : "tissue";

    MObject outObj = MFnPluginData().create(GeoData::kTypeId);
    MFnPluginData fnOut(outObj);
    GeoData* outGd = static_cast<GeoData*>(fnOut.data());

    GeoPayload& out = outGd->payload;
    out.kind           = GeoKind::Attachment;
    out.name           = src.name;
    out.transform_name = src.transform_name;
    out.node_name      = MFnDependencyNode(thisMObject()).name().asChar();

    out.attachment_source_name            = src.name;
    out.attachment_target_name            = tgt.name;
    out.attachment_target_kind            = targetKind;
    out.attachment_source_indices         = m_cachedSourceIndices;
    out.attachment_source_weights         = m_cachedSourceWeights;
    out.attachment_target_indices         = m_cachedTargetIndices;
    out.attachment_target_mask            = targetWeights;
    out.attachment_target_tri_indices     = m_cachedTargetTriIndices;
    out.attachment_target_rest_positions  = m_cachedTargetRestPositions;
    out.attachment_target_rest_normals    = m_cachedTargetRestNormals;
    out.attachment_rest_lengths           = m_cachedRestLengths;
    out.attachment_stiffness              = stiffness;
    out.attachment_stiffness_exp          = stiffExp;
    out.attachment_damping                = damping;
    out.attachment_envelope               = envelope;
    out.attachment_maintain_offset        = maintainOffset;
    out.attachment_sliding_mass_factor    = slidingMassFactor;
    out.attachment_sliding_friction       = slidingFriction;
    out.attachment_mode                   = mode;
    out.allow_override                    = allowOverride;

    data.outputValue(aOutAttachment).setMPxData(outGd);
    data.setClean(aOutAttachment);
    return MS::kSuccess;
}

MStatus TAttachmentNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MFnEnumAttribute    fnEnum;
    MStatus             status;

    // iGeo2 — target GeoData (tissue or bone)
    aInGeo2 = fnTyped.create("iGeo2", "iGo2", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInGeo2));

    // iGeo1Data — source GeoData from tMaterial.oGeo
    aInGeo1Data = fnTyped.create("iGeo1Data", "iG1D", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInGeo1Data));

    // iSolverParams — SolverParamData from tSolverTransform.oSolverParams (optional)
    aInSolverParams = fnTyped.create("iSolverParams", "isp", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInSolverParams));

    // attachmentMode enum
    aAttachmentMode = fnEnum.create("attachmentMode", "cM", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("fixed", 0);
    fnEnum.addField("sliding",  1);
    // applied when the simulation restarts (reference: channel box, R): not keyable (keyable audit)
    fnEnum.setKeyable(false); fnEnum.setStorable(true); fnEnum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAttachmentMode));

    // stiffness
    // allowOverride: a tAttributeOverride cited by a tSet that holds this body can move the live floats of this node;
    // off keeps the node's own values. Not keyable, never part of the scene signature.
    aAllowOverride = fnNum.create("allowOverride", "aOv", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAllowOverride));

    aStiffness = fnNum.create("stiffness", "stf", MFnNumericData::kFloat, 1.0f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0f); fnNum.setSoftMax(10.0f);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStiffness));

    // stiffnessExp — enum 10^0..10^12, default 10^8
    aStiffnessExp = fnEnum.create("stiffnessExp", "stE", 8, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i) { MString lbl = "10^"; lbl += i; fnEnum.addField(lbl, i); }
    fnEnum.setKeyable(true); fnEnum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStiffnessExp));

    // damping
    aDamping = fnNum.create("damping", "dmp", MFnNumericData::kFloat, 0.01f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0f); fnNum.setSoftMax(1.0f);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aDamping));

    // maintainOffset — multiplier on rest offset [0..N], 1=100%
    aMaintainOffset = fnNum.create("maintainOffset", "mOff", MFnNumericData::kFloat, 1.0f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0f); fnNum.setSoftMax(2.0f);
    fnNum.setKeyable(false); fnNum.setStorable(true); fnNum.setChannelBox(true);   // restart only (reference channel box)
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaintainOffset));

    // slidingMassFactor — inertialDamping: fraction of the rigid-body mass kept by a tissue held only by
    // sliding attachments (1 = full mass, stable; 0 = reference law, unstable at high inertialDamping).
    // Only meaningful in sliding mode; per body the solver uses the max over its sliding attachments.
    aSlidingMassFactor = fnNum.create("slidingMassFactor", "smf", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setKeyable(false); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSlidingMassFactor));

    // slidingFriction — Oz only (the reference sliding is frictionless): viscous friction on the tangential velocity relative to
    // the target, 0 = free, 1 = held; the fraction of that velocity the attached mass loses in 1/24 s (independent of the
    // mesh, the stiffness and the substeps). Sliding mode only, applies at once (live).
    aSlidingFriction = fnNum.create("slidingFriction", "sfr", MFnNumericData::kFloat, 0.0f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0f); fnNum.setMax(1.0f);
    fnNum.setKeyable(true); fnNum.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSlidingFriction));

    // oAttachment — output GeoData
    aOutAttachment = fnTyped.create("oAttachment", "oC", MFnData::kPlugin,
                                    MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutAttachment));

    MObject inputs[] = {
        aInGeo2, aInGeo1Data, aAttachmentMode, aAllowOverride, aStiffness, aStiffnessExp,
        aDamping, aMaintainOffset, aSlidingMassFactor, aSlidingFriction, aInSolverParams, envelope
    };
    for (auto& a : inputs)
        CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(a, aOutAttachment));
    // weightList[0] = source weights, weightList[1] = target weights (Artisan paint)
    CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(weightList, aOutAttachment));
    // input.inputGeometry dirty -> recompute oAttachment (geometry connection of the deformer stack)
    CHECK_MSTATUS_AND_RETURN_IT(attributeAffects(input, aOutAttachment));

    return MS::kSuccess;
}
