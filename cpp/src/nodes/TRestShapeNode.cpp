#include "TRestShapeNode.h"
#include "OzPayloadChain.h"
#include "GeoData.h"
#include "FEMLog.h"
#include "OzMeshSurface.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnMesh.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MItGeometry.h>
#include <maya/MMatrix.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MDoubleArray.h>
#include <maya/MPointArray.h>
#include <maya/MIntArray.h>
#include <maya/MPlug.h>
#include <maya/MGlobal.h>

#include <set>
#include <algorithm>
#include <string>
#include <vector>

MTypeId TRestShapeNode::typeId   = MTypeId(0x0012770E);
MString TRestShapeNode::typeName = "tRestShape";

MObject TRestShapeNode::aInGeo;
MObject TRestShapeNode::aSurfacePenalty;
MObject TRestShapeNode::aAllowOverride;
MObject TRestShapeNode::aSurfacePenaltyExp;
MObject TRestShapeNode::aTarget;
MObject TRestShapeNode::aTargetWeight;
MObject TRestShapeNode::aTargetCache;
MObject TRestShapeNode::aOutGeo;

void* TRestShapeNode::creator() { return new TRestShapeNode(); }

void TRestShapeNode::postConstructor()
{
    MPxDeformerNode::postConstructor();
    m_deleteGuard = oz_payload_chain::installDeleteGuard(thisMObject());
}

TRestShapeNode::~TRestShapeNode()
{
    if (m_deleteGuard) MMessage::removeCallback(m_deleteGuard);
}

MStatus TRestShapeNode::deform(MDataBlock&, MItGeometry&, const MMatrix&, unsigned int)
{
    // Passthrough: the rest shape only contributes to the payload chain
    return MS::kSuccess;
}

MStatus TRestShapeNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // Paint (Artisan) on weightList must dirty oGeo, whatever the depth of the plug
    MPlug p = plug;
    for (int guard = 0; guard < 4; ++guard)
    {
        if (p.attribute() == weightList)
        {
            plugArray.append(MPlug(thisMObject(), aOutGeo));
            break;
        }
        if (!p.isChild() && !p.isElement()) break;
        p = p.isChild() ? p.parent() : p.array();
    }
    return MPxDeformerNode::setDependentsDirty(plug, plugArray);
}

MStatus TRestShapeNode::connectionBroken(const MPlug& plug, const MPlug& otherPlug, bool asSrc)
{
    // target[i] lost its source: keep the last positions in the stored cache (survives a save)
    if (!asSrc && plug.isElement() && plug.array().attribute() == aTarget)
    {
        const int idx = (int)plug.logicalIndex();
        auto it = m_lastPositions.find(idx);
        if (it != m_lastPositions.end() && !it->second.empty())
        {
            MDoubleArray arr((unsigned int)it->second.size());
            for (size_t i = 0; i < it->second.size(); ++i) arr[(unsigned int)i] = it->second[i];
            MFnDoubleArrayData fnArr;
            MPlug cachePlug = MPlug(thisMObject(), aTargetCache).elementByLogicalIndex((unsigned int)idx);
            cachePlug.setMObject(fnArr.create(arr));
        }
    }
    return MPxDeformerNode::connectionBroken(plug, otherPlug, asSrc);
}

MStatus TRestShapeNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug == outputGeom || (plug.isElement() && plug.array() == outputGeom))
        return MPxDeformerNode::compute(plug, data);

    if (plug != aOutGeo)
        return MS::kUnknownParameter;

    MStatus pdStatus;
    MFnPluginData fnOutData;
    MObject outObj = fnOutData.create(GeoData::kTypeId, &pdStatus);
    CHECK_MSTATUS_AND_RETURN_IT(pdStatus);
    GeoData* outGd = static_cast<GeoData*>(fnOutData.data());

    MDataHandle inH   = data.inputValue(aInGeo);
    MObject     inObj = inH.data();
    if (!inObj.isNull() && inObj.apiType() == MFn::kPluginData)
    {
        MFnPluginData fnIn(inObj);
        GeoData* inGd = static_cast<GeoData*>(fnIn.data());
        if (inGd) outGd->payload = inGd->payload;
    }

    GeoPayload& pl = outGd->payload;
    const int nVerts = (int)pl.positions.size() / 3;
    const int nTris  = (int)pl.surface_tris.size() / 3;

    RestShapeLayer layer;
    const MString nodeName = MFnDependencyNode(thisMObject()).name();
    layer.node_name = nodeName.asChar();
    // A negative envelope is forbidden (Tristan's decision: the reference accepts [-2, 2] but the inverse of a target is
    // obtained with a negative targetWeight instead). Clamped here as well, in case the attribute bound is bypassed.
    const float envelopeV = std::max(0.f, data.inputValue(MPxDeformerNode::envelope).asFloat());
    layer.allow_override  = data.inputValue(aAllowOverride).asBool();
    layer.envelope        = envelopeV;
    layer.surface_penalty_mantissa = data.inputValue(aSurfacePenalty).asFloat();
    layer.surface_penalty_exp      = (int)data.inputValue(aSurfacePenaltyExp).asShort();
    layer.surface_penalty = scaledByExp(layer.surface_penalty_mantissa, layer.surface_penalty_exp);

    // Target indices = union of target, targetWeight and targetCache logical indices (a disconnected target
    // keeps its weight and its cache, and its target[i] element does not survive a save)
    MArrayDataHandle tgtH = data.inputArrayValue(aTarget);
    MArrayDataHandle wgtH = data.inputArrayValue(aTargetWeight);
    MArrayDataHandle cacH = data.inputArrayValue(aTargetCache);
    std::set<int> indices;
    for (MArrayDataHandle* h : {&tgtH, &wgtH, &cacH})
    {
        const unsigned int n = h->elementCount();
        for (unsigned int e = 0; e < n; ++e)
        {
            h->jumpToArrayElement(e);
            indices.insert((int)h->elementIndex());
        }
    }

    MFnDependencyNode fnSelf(thisMObject());
    for (int idx : indices)
    {
        // 1. Positions: the connected mesh, else the stored cache, else the last positions read
        std::vector<float> pos;
        bool fromMesh = false;
        bool topoOk   = true;
        if (tgtH.jumpToElement((unsigned int)idx) == MS::kSuccess)
        {
            MObject meshObj = tgtH.inputValue().asMesh();
            if (!meshObj.isNull() && meshObj.hasFn(MFn::kMesh))
            {
                MFnMesh fnMesh(meshObj);
                const int nV = fnMesh.numVertices();
                if (nV > 0)
                {
                    fromMesh = true;
                    TopoCheck& tc = m_topo[idx];
                    if (tc.nV != nV || tc.nFV != fnMesh.numFaceVertices() || tc.nP != fnMesh.numPolygons()
                        || tc.tissueV != nVerts || tc.tissueT != nTris)
                    {
                        const int nTriTarget = (int)oz_mesh_surface::triangle_count(fnMesh);
                        tc.nV = nV; tc.nFV = fnMesh.numFaceVertices(); tc.nP = fnMesh.numPolygons();
                        tc.tissueV = nVerts; tc.tissueT = nTris;
                        tc.ok = (nV == nVerts) && (nTriTarget == nTris);
                        if (!tc.ok && nVerts > 0)
                            MGlobal::displayWarning(MString("tRestShape ") + nodeName + ": target[" + idx
                                + "] has " + nTriTarget + " triangles and " + nV
                                + " vertices, but the tissue has " + nTris + " triangles and " + nVerts
                                + " vertices: target skipped");
                    }
                    topoOk = tc.ok;
                    if (topoOk)
                    {
                        MPointArray pts;
                        fnMesh.getPoints(pts, MSpace::kWorld);   // worldMesh data carries the world transform (as tBone reads it)
                        pos.resize((size_t)nV * 3);
                        for (int i = 0; i < nV; ++i)
                        {
                            pos[3 * i]     = (float)pts[i].x;
                            pos[3 * i + 1] = (float)pts[i].y;
                            pos[3 * i + 2] = (float)pts[i].z;
                        }
                        m_lastPositions[idx] = pos;
                    }
                }
            }
        }
        if (!fromMesh)
        {
            if (cacH.jumpToElement((unsigned int)idx) == MS::kSuccess)
            {
                MFnDoubleArrayData fnArr(cacH.inputValue().data());
                const unsigned int n = fnArr.length();
                if (n > 0)
                {
                    pos.resize(n);
                    for (unsigned int i = 0; i < n; ++i) pos[i] = (float)fnArr[i];
                }
            }
            if (pos.empty())
            {
                auto it = m_lastPositions.find(idx);
                if (it != m_lastPositions.end()) pos = it->second;
            }
            if (pos.empty()) continue;   // weight without any shape: nothing to apply
            if (nVerts > 0 && (int)pos.size() != nVerts * 3) topoOk = false;
        }
        if (!topoOk || nVerts == 0) continue;

        // 2. Weight (default 1 when the element was never set) and name
        double w = 1.0;
        if (wgtH.jumpToElement((unsigned int)idx) == MS::kSuccess)
            w = wgtH.inputValue().asDouble();

        MPlug wPlug = MPlug(thisMObject(), aTargetWeight).elementByLogicalIndex((unsigned int)idx);
        MString alias = fnSelf.plugsAlias(wPlug);
        if (alias.length() == 0) alias = MString("target") + idx;

        layer.target_names.push_back(alias.asChar());
        layer.weights.push_back((float)(w * (double)envelopeV));
        layer.raw_weights.push_back((float)w);
        layer.target_positions.insert(layer.target_positions.end(), pos.begin(), pos.end());
    }

    // Painted map weightList[0] by logical index (unstored elements keep the default 1.0).
    // Empty map = unpainted = uniform 1.
    {
        MArrayDataHandle wlH = data.inputArrayValue(weightList);
        if (nVerts > 0 && wlH.jumpToElement(0) == MS::kSuccess)
        {
            MArrayDataHandle wH = wlH.inputValue().child(weights);
            const unsigned int nElem = wH.elementCount();
            if (nElem > 0)
            {
                layer.paint.assign(nVerts, 1.f);
                for (unsigned int e = 0; e < nElem; ++e, wH.next())
                {
                    const unsigned int idx = wH.elementIndex();
                    if ((int)idx < nVerts) layer.paint[idx] = wH.inputValue().asFloat();
                }
            }
        }
    }

    pl.restshape_layers.push_back(std::move(layer));

    MDataHandle outH = data.outputValue(aOutGeo);
    outH.setMPxData(outGd);
    data.setClean(aOutGeo);

    return MS::kSuccess;
}

MStatus TRestShapeNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MFnEnumAttribute    fnEnum;
    MStatus             status;

    // iGeo — shortName aligned with the reference (iGo)
    aInGeo = fnTyped.create("iGeo", "iGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInGeo));

    // allowOverride: a tAttributeOverride cited by a tSet that holds this body can move the live floats of this node;
    // off keeps the node's own values. Not keyable, never part of the scene signature.
    aAllowOverride = fnNum.create("allowOverride", "aOv", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAllowOverride));

    // surfacePenalty — mantissa, p = surfacePenalty * 10^surfacePenaltyExp (> 0)
    aSurfacePenalty = fnNum.create("surfacePenalty", "stf", MFnNumericData::kFloat, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(1.0e-6);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSurfacePenalty));

    // surfacePenaltyExp — enum 10^0 .. 10^12, default index 6
    aSurfacePenaltyExp = fnEnum.create("surfacePenaltyExp", "stE", 6, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    for (short i = 0; i <= 12; ++i)
    {
        MString label = "1e";
        label += i;
        fnEnum.addField(label, i);
    }
    fnEnum.setStorable(true); fnEnum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSurfacePenaltyExp));

    // target — multi mesh, receives <target>Shape.worldMesh (world space)
    aTarget = fnTyped.create("target", "tgt", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setArray(true);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTarget));

    // targetWeight — multi, keyable, no bounds (exponent of the log blend)
    aTargetWeight = fnNum.create("targetWeight", "wgt", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setArray(true);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTargetWeight));

    // targetCache — hidden: last world positions of a disconnected target (cm, xyz)
    {
        MFnDoubleArrayData fnDefault;
        MObject defObj = fnDefault.create(MDoubleArray());
        aTargetCache = fnTyped.create("targetCache", "tgC", MFnData::kDoubleArray, defObj, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setArray(true);
        fnTyped.setStorable(true); fnTyped.setKeyable(false); fnTyped.setHidden(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTargetCache));
    }

    // oGeo — shortName aligned with the reference (oGo)
    aOutGeo = fnTyped.create("oGeo", "oGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutGeo));

    // envelope (inherited): min 0, default 1 kept, no upper bound. A negative envelope is not allowed on tRestShape.
    {
        MFnNumericAttribute fnEnv(MPxDeformerNode::envelope, &status);
        if (status == MS::kSuccess) fnEnv.setMin(0.0f);
    }

    MObject inputs[] = {aInGeo, MPxDeformerNode::envelope, weightList, aAllowOverride, aSurfacePenalty, aSurfacePenaltyExp,
                        aTarget, aTargetWeight, aTargetCache};
    for (auto& in : inputs)
        attributeAffects(in, aOutGeo);

    return MS::kSuccess;
}
