#include "OzFatRules.h"
#include "TGeoNode.h"
#include "TPartNode.h"
#include "TBoneNode.h"
#include "GeoData.h"
#include "OzBodyId.h"
#include "FEMLog.h"

#include <maya/MFnMesh.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MFnMatrixAttribute.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnData.h>
#include <maya/MFnMeshData.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnMatrixData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnDagNode.h>
#include <maya/MDagPath.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MPointArray.h>
#include <maya/MIntArray.h>
#include <maya/MFloatVectorArray.h>
#include <algorithm>
#include <cmath>
#include <maya/MMatrix.h>
#include <maya/MVector.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MGlobal.h>
#include <maya/MFileIO.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MNodeMessage.h>

MTypeId TGeoNode::typeId   = MTypeId(0x00127700);
MString TGeoNode::typeName = "tGeo";

MObject TGeoNode::aInMesh;
MObject TGeoNode::aInSolverParams;
MObject TGeoNode::aInNeutralMatrix;
MObject TGeoNode::aInPartInfo;
MObject TGeoNode::aInFatData;
MObject TGeoNode::aOzId;
MObject TGeoNode::aOutGeo;

void* TGeoNode::creator() { return new TGeoNode(); }

// Appends one mesh to the payload surface: world positions (cm), triangles shifted by the current vertex
// count, world normals (neutral surface laws, OzMeshSurface.h). Always true.
static bool appendMesh(const MObject& meshObj, const MMatrix& neutralMatrix, GeoPayload& p, oz_mesh_surface::Cache* cache)
{
    MFnMesh fnMesh(meshObj);
    const int base = (int)p.positions.size() / 3;

    // --- Extraire positions (object space * worldMatrix) ---
    MPointArray points;
    fnMesh.getPoints(points, MSpace::kObject);
    const unsigned int nVerts = points.length();
    p.positions.reserve(p.positions.size() + nVerts * 3);
    for (unsigned int i = 0; i < nVerts; ++i)
    {
        // Apply worldMatrix only - positions in Maya units (cm).
        // The cm->m conversion is done by SceneBuilder (world_scale) to avoid double scaling.
        MPoint wp = points[i] * neutralMatrix;
        p.positions.push_back((float)wp.x);
        p.positions.push_back((float)wp.y);
        p.positions.push_back((float)wp.z);
    }

    // --- Triangles and normals: the neutral surface laws on the float world positions just stored ---
    std::vector<int> tris;
    oz_mesh_surface::triangles(fnMesh, p.positions.data() + 3 * (size_t)base, nVerts, cache, tris);
    p.surface_tris.reserve(p.surface_tris.size() + tris.size());
    for (int t : tris) p.surface_tris.push_back(t + base);
    oz_mesh_surface::normals(fnMesh, p.positions.data() + 3 * (size_t)base, nVerts, p.normals);
    return true;
}

// Full DAG path of the transform of the shape feeding `plug` ("" when not connected to a DAG node).
static std::string transformPathOf(const MPlug& plug)
{
    MPlugArray sources;
    plug.connectedTo(sources, true, false);
    if (sources.length() == 0 || !sources[0].node().hasFn(MFn::kDagNode)) return std::string();
    MDagPath path;
    if (MDagPath::getAPathTo(sources[0].node(), path) != MS::kSuccess) return std::string();
    path.pop();
    return path.fullPathName().asChar();
}

// A fat mesh input must come from a mesh shape: when a mesh with construction history is deleted, Maya reconnects
// its history (polySphere.output...) to the inputs its Orig fed, which would simulate a mesh that no longer exists
static bool fedByMeshShape(const MPlug& p)
{
    MPlugArray src;
    p.connectedTo(src, true, false);
    return src.length() > 0 && src[0].node().hasFn(MFn::kMesh);
}

void TGeoNode::warnFat(const std::string& reason)
{
    if (reason == m_fatWarning) return;
    m_fatWarning = reason;
    MGlobal::displayWarning(MString("[tGeo] ") + MFnDependencyNode(thisMObject()).name() + ": fat disabled, "
                            + reason.c_str() + " (relink with fem -fatInner / -fatOuter <fat> <mesh>)");
}

MStatus TGeoNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutGeo)
        return MS::kUnknownParameter;

    // --- Read the mesh ---
    MDataHandle meshHandle = data.inputValue(aInMesh);
    MObject meshObj = meshHandle.asMesh();
    const bool fatBody = MPlug(thisMObject(), aInFatData).isConnected();
    if (meshObj.isNull() && fatBody)
    {
        // Fat without its inner (deleted, or not relinked yet): the body is disabled, not an error
        MStatus pdStatus;
        MFnPluginData fnOutData;
        MObject outObj = fnOutData.create(GeoData::kTypeId, &pdStatus);
        CHECK_MSTATUS_AND_RETURN_IT(pdStatus);
        GeoData* gd = static_cast<GeoData*>(fnOutData.data());
        gd->payload.name          = MFnDependencyNode(thisMObject()).name().asChar();
        gd->payload.oz_id         = oz_body_id::effectiveId(thisMObject(), data.inputValue(aOzId).asString().asChar());
        gd->payload.tissue_enable = false;
        warnFat("no inner mesh");
        data.outputValue(aOutGeo).setMPxData(gd);
        data.setClean(aOutGeo);
        return MS::kSuccess;
    }
    if (meshObj.isNull())
    {
        FEM_LOG("tGeo: inMesh is NULL -> return kFailure");
        MGlobal::displayError("[tGeo] inMesh is null");
        return MS::kFailure;
    }

    // --- mesh worldMatrix (to store the neutral pose in world space) ---
    MMatrix neutralMatrix;
    {
        MDataHandle mH = data.inputValue(aInNeutralMatrix);
        neutralMatrix = mH.asMatrix();
    }

    // --- Build the GeoData ---
    MStatus pdStatus;
    MFnPluginData fnOutData;
    MObject outObj = fnOutData.create(GeoData::kTypeId, &pdStatus);
    CHECK_MSTATUS_AND_RETURN_IT(pdStatus);
    GeoData* gd = static_cast<GeoData*>(fnOutData.data());

    GeoPayload& p = gd->payload;
    // Oz id of the body: read from this node's own ozId (never written here), not part of any signature
    p.oz_id = oz_body_id::effectiveId(thisMObject(), data.inputValue(aOzId).asString().asChar());
    MFnDependencyNode fnSelf(thisMObject());
    // Get shape name + transform name from the source node connected to iInMesh
    {
        MPlug meshPlug = fnSelf.findPlug(aInMesh, false);
        MPlugArray sources;
        meshPlug.connectedTo(sources, true, false);
        p.transform_path = transformPathOf(meshPlug);
        if (sources.length() > 0)
        {
            MObject srcNode = sources[0].node();
            MFnDependencyNode fnSrc(srcNode);
            p.name = fnSrc.name().asChar();
            // Walk up to the parent transform
            if (srcNode.hasFn(MFn::kDagNode))
            {
                MFnDagNode fnDag(srcNode);
                if (fnDag.parentCount() > 0)
                {
                    MFnDependencyNode fnParent(fnDag.parent(0));
                    p.transform_name = fnParent.name().asChar();
                }
            }
        }
        else
        {
            p.name = fnSelf.name().asChar();
        }
    }

    const bool allNormals = appendMesh(meshObj, neutralMatrix, p, &m_surface);
    if (!allNormals)
        p.normals.clear();

    // --- Multi-mesh body (fem -tissue -parts, fat): the mesh is the combined sim mesh of a tPart, whose ranges say which
    //     source mesh is which part. A part that went missing or changed its vertex count disables the tissue.
    bool partInfoOk = true;
    if (MPlug(thisMObject(), aInPartInfo).isConnected())
    {
        MObject piObj = data.inputValue(aInPartInfo).data();
        const GeoData* pi = (!piObj.isNull() && piObj.apiType() == MFn::kPluginData)
                          ? static_cast<const GeoData*>(MFnPluginData(piObj).data()) : nullptr;
        if (pi && !pi->payload.part_counts.empty())
        {
            p.part_paths   = pi->payload.part_paths;
            p.part_offsets = pi->payload.part_offsets;
            p.part_counts  = pi->payload.part_counts;
            int sum = 0;
            for (int c : p.part_counts) sum += c;
            if (!pi->payload.tissue_enable || sum != (int)(p.positions.size() / 3))
            {
                partInfoOk = false;
                p.tissue_enable = false;
                warnFat("a part of its tPart is missing or changed its vertex count");
            }
        }
        else
        {
            partInfoOk = false;
            p.tissue_enable = false;
            warnFat("its tPart has no part");
        }
    }

    // A part that went missing: the body is disabled and empty (nothing to build tets from), not an error
    if (!partInfoOk)
    {
        const std::string name = p.name, ozId = p.oz_id;
        p = GeoPayload();
        p.name          = name;
        p.oz_id         = ozId;
        p.tissue_enable = false;
        data.outputValue(aOutGeo).setMPxData(gd);
        data.setClean(aOutGeo);
        return MS::kSuccess;
    }

    // --- Fat layer block (tFat.oFat): part 0 = inner, part 1 = outer, sizes must match this surface ---
    //     A fat body without its two meshes (or whose tFat lost one) is disabled: tissue_enable = false
    if (fatBody)
    {
        MObject fatObj = data.inputValue(aInFatData).data();
        const GeoData* fd = (!fatObj.isNull() && fatObj.apiType() == MFn::kPluginData)
                          ? static_cast<const GeoData*>(MFnPluginData(fatObj).data()) : nullptr;
        if (!fedByMeshShape(MPlug(thisMObject(), aInMesh)))
        {
            p.tissue_enable = false;
            warnFat("no inner mesh");
        }
        else if (p.part_counts.size() != 2 || !partInfoOk)
        {
            p.tissue_enable = false;
            warnFat("no inner or outer part");
        }
        else if (!fd || !fd->payload.fat)
        {
            p.tissue_enable = false;
            warnFat("its tFat has no inner or outer rest mesh");
        }
        else
            m_fatWarning.clear();
    }
    {
        MObject fatObj = data.inputValue(aInFatData).data();
        if (!fatObj.isNull() && fatObj.apiType() == MFn::kPluginData)
        {
            const GeoData* fd = static_cast<const GeoData*>(MFnPluginData(fatObj).data());
            if (fd && fd->payload.fat)
            {
                if (!oz_fat::copy_to_geo(fd->payload, p) && p.part_counts.size() == 2)
                {
                    p.tissue_enable = false;
                    warnFat("the tFat inner / outer meshes are not the meshes of the body (different vertex counts)");
                }
            }
        }
    }

    // tet_vertices empty at this stage - filled by tTets (the tet generator may add vertices)
    p.tet_vertex_count = 0;

    MDataHandle outH = data.outputValue(aOutGeo);
    outH.setMPxData(gd);
    data.setClean(aOutGeo);

    return MS::kSuccess;
}

MStatus TGeoNode::initialize()
{
    MFnTypedAttribute    fnTyped;
    MFnMatrixAttribute   fnMat;
    MFnCompoundAttribute fnComp;
    MStatus              status;

    // shortNames aligned with the reference geo node
    aInMesh = fnTyped.create("iInMesh", "iim", MFnData::kMesh, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInMesh));

    aInSolverParams = fnTyped.create("iSolverParams", "isp", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInSolverParams));

    aInNeutralMatrix = fnMat.create("iNeutralMesh", "iNMh", MFnMatrixAttribute::kDouble, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMat.setStorable(false); fnMat.setWritable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInNeutralMatrix));

    // iPartInfo - tPart.oPartInfo (source meshes of a multi-mesh body: fem -tissue -parts, fat)
    aInPartInfo = fnTyped.create("iPartInfo", "ipi", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInPartInfo));

    aInFatData = fnTyped.create("iFatData", "ifd", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInFatData));

    // ozId: identity of the body (payload oz_id), written by commands and scene callbacks only, not in the signature
    aOzId = fnTyped.create("ozId", "ozid", MFnData::kString, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(true); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOzId));

    aOutGeo = fnTyped.create("oGeo", "oGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutGeo));

    // iSolverParams is not read and affects nothing: it changed every frame and recomputed the whole body chain
    attributeAffects(aInMesh,          aOutGeo);
    attributeAffects(aInNeutralMatrix, aOutGeo);
    attributeAffects(aInPartInfo,      aOutGeo);
    attributeAffects(aInFatData,       aOutGeo);
    attributeAffects(aOzId,            aOutGeo);   // a repaired id reaches the payload (SIG_OUT: rebuilds nothing)

    return MS::kSuccess;
}

// ---- rename ----

static MCallbackId g_renameCb = 0;

static bool isOzNode(const MObject& node)
{
    return (MFnDependencyNode(node).typeId().id() & 0xFFFFFF00u) == 0x00127700u;
}

// True when a source of an input plug of `node` is `renamed` or lies under it in the DAG (its path name changes)
static bool fedBy(const MObject& node, const MObject& renamed)
{
    MPlugArray plugs;
    MFnDependencyNode(node).getConnections(plugs);
    for (unsigned int i = 0; i < plugs.length(); ++i)
    {
        MPlugArray srcs;
        plugs[i].connectedTo(srcs, true, false);
        for (unsigned int s = 0; s < srcs.length(); ++s)
        {
            const MObject src = srcs[s].node();
            if (src == renamed) return true;
            if (!src.hasFn(MFn::kDagNode) || !renamed.hasFn(MFn::kDagNode)) continue;
            MDagPath path;
            if (MDagPath::getAPathTo(src, path) != MS::kSuccess) continue;
            while (path.length() > 0)
            {
                path.pop();
                if (path.length() > 0 && path.node() == renamed) return true;
            }
        }
    }
    return false;
}

// The bodies read names by connection in compute (tGeo: source mesh and transform, tPart: part paths, tBone: animated
// mesh, tTissue / tCloth: tFieldAdaptor names) and put their own node name in the payload (tFiber, tTets, tRestShape...).
// A rename dirties nothing: the tGeo / tPart / tBone fed by the renamed node, and the renamed Oz node itself, are
// dirtied so the chain downstream recomputes once with the new names.
static void onNameChanged(MObject& node, const MString& prevName, void*)
{
    if (MFileIO::isReadingFile() || MFileIO::isNewingFile() || !node.hasFn(MFn::kDependencyNode)) return;
    // node creation (no previous name, or the "name#" pattern of createNode): nothing holds its name yet
    if (prevName.length() == 0 || prevName.index('#') >= 0) return;
    const bool oz = isOzNode(node);
    if (!oz && !node.hasFn(MFn::kMesh) && !node.hasFn(MFn::kTransform)) return;
    MString cmd;
    if (oz)
        cmd += MString(" \"") + (node.hasFn(MFn::kDagNode) ? MFnDagNode(node).fullPathName() : MFnDependencyNode(node).name()) + "\"";
    for (MItDependencyNodes it(MFn::kPluginDependNode); !it.isDone(); it.next())
    {
        const MObject n = it.thisNode();
        const MTypeId id = MFnDependencyNode(n).typeId();
        if (id != TGeoNode::typeId && id != TPartNode::typeId && id != TBoneNode::typeId) continue;
        if (n != node && fedBy(n, node)) cmd += MString(" \"") + MFnDependencyNode(n).name() + "\"";
    }
    if (cmd.length() > 0) MGlobal::executeCommand(MString("dgdirty") + cmd);
}

void TGeoNode::installRenameCallback()
{
    if (g_renameCb == 0)
        g_renameCb = MNodeMessage::addNameChangedCallback(MObject::kNullObj, onNameChanged, nullptr);
}

void TGeoNode::removeRenameCallback()
{
    if (g_renameCb != 0)
    {
        MMessage::removeCallback(g_renameCb);
        g_renameCb = 0;
    }
}
