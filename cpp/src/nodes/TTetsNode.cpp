#include "TTetsNode.h"
#include <cstring>
#include <cstdint>
#include "GeoData.h"
#include "MeshingNodes.h"
#include "PartMapping.h"
#include "FEMLog.h"
#include "OzRuleCommon.h"
#include "dll_loader/FEMGeomLoader.h"
#include "OzTetsRules.h"
#include "OzFatRules.h"
#include "OzCutRules.h"
#include "OzUserTetsRules.h"
#include "OzRuleHost.h"

#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>
#include <algorithm>

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MFnPluginData.h>
#include <maya/MFnMesh.h>
#include <maya/MFnMeshData.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MItGeometry.h>
#include <maya/MPointArray.h>
#include <maya/MIntArray.h>
#include <maya/MMatrix.h>
#include <maya/MGlobal.h>
#include <maya/MPlugArray.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MSelectionList.h>
#include <maya/MDagPath.h>
#include <maya/MPoint.h>
#include <maya/MFnIntArrayData.h>
#include <maya/MFnMessageAttribute.h>
#include <maya/MFnDagNode.h>
#include <maya/MAnimControl.h>
#include <maya/MTime.h>

#include <climits>
#include <map>

MTypeId TTetsNode::typeId   = MTypeId(0x00127702);
MString TTetsNode::typeName = "tTets";

MObject TTetsNode::aInGeo;
MObject TTetsNode::aTetSize;
MObject TTetsNode::aSurfaceRefinement;
MObject TTetsNode::aRefinementPropagation;
MObject TTetsNode::aMaxResolution;
MObject TTetsNode::aTetType;
MObject TTetsNode::aFillInterior;
MObject TTetsNode::aRegion;
MObject TTetsNode::aRegionEnable;
MObject TTetsNode::aRegionTetSize;
MObject TTetsNode::aRegionSurfaceRefinement;
MObject TTetsNode::aRegionRefinementPropagation;
MObject TTetsNode::aRegionMaxResolution;
MObject TTetsNode::aCut;
MObject TTetsNode::aCutEdges;
MObject TTetsNode::aCutEnable;
MObject TTetsNode::aSeamMode;
MObject TTetsNode::aSeamWeight;
MObject TTetsNode::aCutPlane;
MObject TTetsNode::aCutCollisions;
MObject TTetsNode::aSeamStiffness;
MObject TTetsNode::aSeamStiffnessExp;
MObject TTetsNode::aSeamDamping;
MObject TTetsNode::aInUserTet;
MObject TTetsNode::aOutGeo;
MObject TTetsNode::aOutTetMesh;
MObject TTetsNode::aComputeBackend;

void* TTetsNode::creator() { return new TTetsNode(); }

// Pass-through: the paint weights are read by updateTetCache
// (part_mapping::read_weights), which already rebuilds the tets when the map changes.
MStatus TTetsNode::deform(MDataBlock&, MItGeometry&, const MMatrix&, unsigned int)
{
    return MS::kSuccess;
}


MStatus TTetsNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    const MObject attr = plug.attribute();
    if (plug == aTetSize || plug == aSurfaceRefinement ||
        plug == aRefinementPropagation || plug == aMaxResolution ||
        plug == aTetType || plug == aFillInterior || plug == aInUserTet || plug == aComputeBackend ||
        attr == aRegion || attr == aRegionEnable || attr == aRegionTetSize || attr == aRegionSurfaceRefinement ||
        attr == aRegionRefinementPropagation || attr == aRegionMaxResolution)
        m_tetCacheDirty = true;
    return MPxDeformerNode::setDependentsDirty(plug, plugArray);
}

// Points the embedder will bind that the tets of the payload surface may miss: the deformer input (world cm, the matrix
// tEmbedder binds with) where it differs from the payload. They differ when the mesh has component tweaks below the
// tTets (tGeo reads the Orig shape). A geometry whose vertex count does not match the payload gives all its points.
static void embeddedCoverPoints(const MObject& node, MDataBlock& data, const GeoPayload& p, std::vector<float>& out)
{
    out.clear();
    const int nv = (int)p.positions.size() / 3;
    if (nv <= 0) return;
    MArrayDataHandle inArr = data.inputArrayValue(MPxGeometryFilter::input);
    for (unsigned int e = 0; e < inArr.elementCount(); ++e, inArr.next())
    {
        const unsigned int g = inArr.elementIndex();
        const MObject geom = inArr.inputValue().child(MPxGeometryFilter::inputGeom).asMesh();
        if (geom.isNull()) continue;
        if (g != 0) continue;
        const std::string xform = part_mapping::deformed_transform(node, g);
        MMatrix toWorld;
        MSelectionList sel;
        MDagPath path;
        if (!xform.empty() && sel.add(xform.c_str()) == MS::kSuccess && sel.getDagPath(0, path) == MS::kSuccess)
            toWorld = path.inclusiveMatrix();
        MPointArray pts;
        MFnMesh(geom).getPoints(pts, MSpace::kObject);
        std::vector<double> world(3 * (size_t)pts.length());
        for (unsigned int i = 0; i < pts.length(); ++i)
        {
            const MPoint w = pts[i] * toWorld;
            world[3 * (size_t)i] = w.x; world[3 * (size_t)i + 1] = w.y; world[3 * (size_t)i + 2] = w.z;
        }
        oz_fat::cover_points(world.data(), (int)pts.length(), p.positions, out);
    }
}

// FNV-1a of the float bits: exact to the bit
static uint64_t restPositionsHash(const std::vector<float>& positions)
{
    uint64_t h = 1469598103934665603ull;
    for (float c : positions)
    {
        uint32_t bits;
        std::memcpy(&bits, &c, sizeof(bits));
        h = (h ^ bits) * 1099511628211ull;
    }
    return h;
}

// Start frame of the solver that consumes the payload chain of `node` (oGeo -> ... -> sofaSolverShape.iGeo[]),
// false when the chain reaches no solver
static bool solverStartFrame(const MObject& node, int& startFrame)
{
    MObject cur = node;
    for (int guard = 0; guard < 64 && !cur.isNull(); ++guard)
    {
        const MPlug out = MFnDependencyNode(cur).findPlug("oGeo", false);
        if (out.isNull()) return false;
        MPlugArray dsts;
        out.connectedTo(dsts, false, true);
        MObject next;
        for (unsigned int i = 0; i < dsts.length(); ++i)
        {
            const MObject d = dsts[i].node();
            if (MFnDependencyNode(d).typeName() == "sofaSolverShape")
            {
                MFnDagNode dag(d);
                if (dag.parentCount() == 0) return false;
                const MPlug sf = MFnDependencyNode(dag.parent(0)).findPlug("startFrame", false);
                if (sf.isNull()) return false;
                startFrame = sf.asInt();
                return true;
            }
            if (next.isNull()) next = d;
        }
        cur = next;
    }
    return false;
}

void TTetsNode::updateTetCache(MDataBlock& data, GeoPayload& tmpPayload)
{
    {
        MDataHandle inH   = data.inputValue(aInGeo);
        MObject     inObj = inH.data();
        if (!inObj.isNull() && inObj.apiType() == MFn::kPluginData)
        {
            MFnPluginData fnIn(inObj);
            GeoData* inGd = static_cast<GeoData*>(fnIn.data());
            if (inGd) tmpPayload = inGd->payload;
        }
    }

    {
        const int nv  = (int)tmpPayload.positions.size() / 3;
        const int nt  = (int)tmpPayload.surface_tris.size() / 3;
        const int sig = nv * 10000 + nt;
        if (sig != m_inputSignature)
        {
            m_inputSignature = sig;
            m_tetCacheDirty  = true;
        }
        std::string fatSig;
        if (tmpPayload.fat)
        {
            fatSig = std::to_string(tmpPayload.fat_min_cells_across);
            for (double c : tmpPayload.fat_clip_planes) fatSig += "/" + std::to_string(c);
            double cutSum = 0.0;
            for (float c : tmpPayload.cut_positions) cutSum += c;
            fatSig += "|cut " + std::to_string(tmpPayload.cut_tris.size()) + " " + std::to_string(cutSum);
            long long regionSum = 0;
            for (size_t v = 0; v < tmpPayload.fat_region.size(); ++v) regionSum += (long long)(v + 1) * tmpPayload.fat_region[v];
            fatSig += "|regions " + std::to_string(tmpPayload.fat_region.size()) + " " + std::to_string(regionSum);
        }
        if (fatSig != m_fatSignature)
        {
            m_fatSignature  = fatSig;
            m_tetCacheDirty = true;
        }
        // rest positions of a tissue or a fat body (transform or Orig moved at constant topology; a projected inner, tFatProject,
        // changes a fat body's at constant topology). Applied out of the simulation only: an animated transform moves them at
        // every frame, the tets are then rebuilt back at the start frame
        {
            const uint64_t restHash = restPositionsHash(tmpPayload.positions);
            if (restHash == m_restHash || m_cachedTetVerts.empty())
                m_restPending = false;
            else
            {
                int start = 0;
                const bool simRunning = solverStartFrame(thisMObject(), start)
                    && std::abs(MAnimControl::currentTime().as(MTime::uiUnit()) - (double)start) > 1e-6;
                if (!simRunning)
                {
                    m_restPending   = false;
                    m_tetCacheDirty = true;
                }
                else if (!m_restPending)
                {
                    m_restPending = true;
                    MGlobal::displayWarning(MFnDependencyNode(thisMObject()).name()
                        + ": rest positions changed while the simulation runs, the tets are rebuilt at the start frame");
                }
            }
        }
        // tissue cut edges (a fat body is cut by its tFat)
        readCutEdges(data, tmpPayload);
        std::string cutSig;
        for (size_t i = 0; i < m_cutEdgePairs.size(); ++i) cutSig += std::to_string(m_cutEdgePairs[i]) + (i % 2 ? ";" : ",");
        for (int t : m_cutEdgeTags) cutSig += "/" + std::to_string(t);
        if (cutSig != m_cutSignature)
        {
            m_cutSignature  = cutSig;
            m_tetCacheDirty = true;
        }
        // a cut tissue embeds its surface by vertex (surface_embed_tet): no cover points
        std::vector<float> cover;
        if (!tmpPayload.fat && m_cutEdgePairs.empty())
            embeddedCoverPoints(thisMObject(), data, tmpPayload, cover);
        if (cover != m_coverPoints)
        {
            m_coverPoints.swap(cover);
            m_tetCacheDirty = true;
        }
    }

    // Paint weights are read here so that pulling oGeo alone — femExport, or a solver evaluated
    // before the mesh — sees the current map. Reference semantics: an unpainted map is 0 (no refinement);
    // it counts as painted as soon as it stores elements, so a constant flood of 1.0 is honoured.
    {
        std::vector<float> w;
        part_mapping::read_weights(data, weightList, weights, tmpPayload, 0.f, w);
        if (tmpPayload.fat)
        {
            const int capped = oz_fat::refinement_weights(tmpPayload, data.inputValue(aTetSize).asFloat(),
                                                    data.inputValue(aSurfaceRefinement).asFloat(), w);
            if (capped > 0 && w != m_paintWeights)
                MGlobal::displayWarning(MFnDependencyNode(thisMObject()).name() + ": " + capped
                    + " fat vertices need more subdivisions than surfaceRefinement allows (minCellsAcross not reached):"
                    " raise surfaceRefinement or lower tetSize");
        }
        if (w != m_paintWeights)
        {
            m_paintWeights.swap(w);
            m_tetCacheDirty = true;
        }
    }

    if (m_tetCacheDirty)
    {
        m_restHash = restPositionsHash(tmpPayload.positions);
        m_restPending = false;
        m_cachedTetVerts.clear();
        m_cachedTets.clear();
        m_cachedTetSurfTris.clear();
        m_cachedSurfaceIndices.clear();
        m_cachedTetFraction.clear();
        m_cachedSurfaceEmbedTet.clear();
        m_cachedSurfaceEmbedBary.clear();
        for (int s = 0; s < 2; ++s) { m_cachedLipTet[s].clear(); m_cachedLipBary[s].clear(); }
        m_cachedCutPositions.clear();
        m_cachedCutTris.clear();
        m_cachedCutTag.clear();
        m_cachedNSurfaceVerts = 0;

        m_cachedUserTets  = false;
        m_cachedTetVolume = 0.f;

        // A valid user tet mesh (iTet) replaces the generation
        if (!tmpPayload.positions.empty() && !tmpPayload.surface_tris.empty() && !buildUserTets(data, tmpPayload))
        {
            const float tetSize       = data.inputValue(aTetSize).asFloat();
            const int   maxResolution = data.inputValue(aMaxResolution).asInt();
            // volume fractions on the backend of the node, for the FEMGeom calls of this thread only
            const int   backend       = data.inputValue(aComputeBackend).asShort();

            // The routing of the generators (tetType, cover points, maxResolution test) is oz_tets::generate (OzTetsRules.h), the
            // same code OzSim.dll exports; the fat layer and the tissue cut below are the node's own generators.
            oz_tets::Fns fns;
            fns.tetrahedralize               = femgeom_loader::tetrahedralize;
            fns.free_tet_result              = femgeom_loader::free_tet_result;
            fns.tetrahedralize_adaptive      = femgeom_loader::tetrahedralize_adaptive;
            fns.tetrahedralize_lattice       = femgeom_loader::tetrahedralize_lattice;
            fns.tetrahedralize_lattice_cover = femgeom_loader::tetrahedralize_lattice_cover;
            fns.set_thread_backend           = femgeom_loader::set_thread_backend;
            fns.last_fraction_backend        = femgeom_loader::last_fraction_backend;

            // tetType: 0=fTetWild, 1=Quartet (adaptive stuffing, default), 2=BCC (reference lattice, forced by fem -tissue)
            const short tetType        = data.inputValue(aTetType).asShort();
            const float surfRefinement = data.inputValue(aSurfaceRefinement).asFloat();
            const float* rmap          = oz_tets::refinement_map_of(m_paintWeights);

            oz_tets::Request rq;
            rq.positions              = tmpPayload.positions.data();
            rq.n_positions            = (int)tmpPayload.positions.size();
            rq.surface_tris           = tmpPayload.surface_tris.data();
            rq.n_surface_tris         = (int)tmpPayload.surface_tris.size();
            rq.refinement_map         = rmap;
            rq.tet_size               = tetSize;
            rq.surface_refinement     = surfRefinement;
            rq.refinement_propagation = data.inputValue(aRefinementPropagation).asFloat();
            rq.fill_interior          = data.inputValue(aFillInterior).asShort();
            rq.max_resolution         = maxResolution;
            rq.tet_type               = tetType;
            rq.backend                = backend;
            rq.cover_points           = m_coverPoints.empty() ? nullptr : m_coverPoints.data();
            rq.n_cover_points         = (int)m_coverPoints.size();
            rq.has_cut                = !m_cutEdgePairs.empty();

            // BCC (2): reference-compatible lattice. Quartet (1) uses tetrahedralize_adaptive.
            // fTetWild (0) uses the direct tetrahedralize path.
            oz_fat::Fns ff;
            ff.tetrahedralize_regions     = femgeom_loader::tetrahedralize_regions;
            ff.tetrahedralize_lattice_fat = femgeom_loader::tetrahedralize_lattice_fat;
            ff.split_fat_tets             = femgeom_loader::split_fat_tets;
            ff.cut_fat_tets               = femgeom_loader::cut_fat_tets;
            const bool fatLattice = tmpPayload.fat && oz_fat::lattice_available(tetType, ff);
            if (femgeom_loader::tetrahedralize && tmpPayload.fat && !fatLattice)
                MGlobal::displayWarning(oz_fat::lattice_missing_text());
            if (fatLattice)
                rq.fat_hook = [&](FEMTetResult& res, FEMResult& rc, char* err, int errSize) -> bool {
                    // Fat layer (oz_fat::generate_tets): fill mode 3 (inner = part 0), clip planes; fillInterior is not used
                    std::vector<oz_rules::RegionSetting> regions;
                    {
                        MArrayDataHandle regionH = data.inputArrayValue(aRegion);
                        for (unsigned int e = 0; e < regionH.elementCount(); ++e, regionH.next())
                        {
                            const unsigned int r = regionH.elementIndex();
                            if (r >= 4096) continue;
                            MDataHandle h = regionH.inputValue();
                            if (regions.size() <= r) regions.resize((size_t)r + 1);
                            oz_rules::RegionSetting& rs = regions[r];
                            rs.enable                 = h.child(aRegionEnable).asBool();
                            rs.tet_size               = h.child(aRegionTetSize).asFloat();
                            rs.surface_refinement     = h.child(aRegionSurfaceRefinement).asFloat();
                            rs.refinement_propagation = h.child(aRegionRefinementPropagation).asFloat();
                            rs.max_resolution         = h.child(aRegionMaxResolution).asInt();
                        }
                    }
                    oz_fat::TetsRequest fr;
                    fr.payload                = &tmpPayload;
                    fr.refinement_map         = rmap;
                    fr.tet_size               = tetSize;
                    fr.surface_refinement     = surfRefinement;
                    fr.refinement_propagation = data.inputValue(aRefinementPropagation).asFloat();
                    fr.max_resolution         = maxResolution;
                    fr.regions                = &regions;
                    oz_fat::TetsOut fo;
                    std::vector<oz_rules::Message> msgs;
                    const bool done = oz_fat::generate_tets(fr, ff, res, rc, err, errSize, fo, msgs);
                    m_cachedSurfaceEmbedTet  = std::move(fo.surface_embed_tet);
                    m_cachedSurfaceEmbedBary = std::move(fo.surface_embed_bary);
                    for (int s = 0; s < 2; ++s) { m_cachedLipTet[s] = std::move(fo.lip_tet[s]); m_cachedLipBary[s] = std::move(fo.lip_bary[s]); }
                    oz_rule_host::show(msgs);
                    return done;
                };
            if (!m_cutEdgePairs.empty())
                rq.cut_hook = [&](FEMTetResult& res) { return buildCutTets(data, tmpPayload, rmap, res); };

            oz_tets::Result gen;
            // Quartet stuffs on the dx grid only: the painted refinement is not used (BCC does)
            if (tetType == 1 && !m_quartetWarned && rmap && surfRefinement > 0.f)
            {
                float maxW = 0.f;
                const size_t nW = tmpPayload.positions.size() / 3;
                for (size_t i = 0; i < nW; ++i) maxW = std::max(maxW, rmap[i]);
                if (maxW > 1e-4f)
                {
                    m_quartetWarned = true;
                    MGlobal::displayWarning(MFnDependencyNode(thisMObject()).name()
                        + ": Quartet: refinement settings are ignored, use BCC (tetType 2) for a painted refinement");
                }
            }
            oz_tets::generate(rq, fns, gen);
            const MString nodeName = MFnDependencyNode(thisMObject()).name();
            for (const oz_tets::Event& e : gen.events)
            {
                switch (e.kind)
                {
                case oz_tets::Event::NotLoaded:
                    MGlobal::displayWarning("[tTets] FEMGeom.dll not loaded");
                    break;
                case oz_tets::Event::CutIgnored:
                    MGlobal::displayWarning(nodeName + ": tissue cuts need tetType BCC (2), cut ignored");
                    break;
                case oz_tets::Event::CoverAdded:
                    MGlobal::displayWarning(nodeName + ": "
                        + (int)(m_coverPoints.size() / 3) + " embedded vertices differ from the simulated surface"
                        " (component tweaks under the FEM deformers): tets added to cover them. Bake the tweaks"
                        " (cut the rig, delete history, paste) so that the simulation sees the modelled shape.");
                    break;
                case oz_tets::Event::CoverApiMissing:
                    MGlobal::displayWarning(nodeName + ": FEMGeom.dll too old for cover points (fem_tetrahedralize_lattice_cover)");
                    break;
                case oz_tets::Event::LatticeFailed:
                    MGlobal::displayWarning(MString("[tTets] BCC lattice failed (rc=") + e.rc + "): " + e.err.c_str());
                    break;
                case oz_tets::Event::AdaptiveFailed:
                    MGlobal::displayWarning(MString("[tTets] ") + oz_tets::algo_name(e.tet_type)
                        + " failed (rc=" + e.rc + "): " + e.err.c_str());
                    break;
                case oz_tets::Event::Failed:
                    MGlobal::displayWarning(MString("[tTets] FEMGeom: ") + e.err.c_str());
                    break;
                case oz_tets::Event::Rejected:
                    MGlobal::displayError(MString("[tTets] tetSize too small: dx=")
                        + gen.dx + " < bbox_longest/" + maxResolution + "=" + gen.min_tet_size
                        + ". Increase tetSize or maxResolution.");
                    break;
                }
            }
            if (gen.outcome == oz_tets::Result::Ok)
            {
                FEMTetResult& res = gen.res;
                m_cachedTetVerts.assign(res.vertices,   res.vertices   + res.n_vertices);
                m_cachedTets.assign(res.tetrahedra,     res.tetrahedra + res.n_tetrahedra);
                m_cachedTetSurfTris.assign(res.surface_tris, res.surface_tris + res.n_surface_tris);
                m_cachedNSurfaceVerts = res.n_surface_verts;
                if (res.surface_indices && res.n_surface_indices > 0)
                    m_cachedSurfaceIndices.assign(res.surface_indices,
                                                  res.surface_indices + res.n_surface_indices);
                // Keep phi_t only when it matches the tet count (one float per tet).
                if (res.tet_fraction && res.n_tet_fraction == res.n_tetrahedra / 4)
                    m_cachedTetFraction.assign(res.tet_fraction,
                                               res.tet_fraction + res.n_tet_fraction);
                tmpPayload.tet_volume_cm3 = res.volume_cm3;
                m_cachedTetVolume = res.volume_cm3;
                femgeom_loader::free_tet_result(&res);
            }
            if (femgeom_loader::set_thread_backend)
            {
                const int used = gen.fraction_backend;
                if (used == 1) FEM_LOG("[tTets] volume fractions on the GPU (OzWindingGPU.dll)");
                if (used == -1 && !m_gpuWarned)
                {
                    m_gpuWarned = true;
                    MGlobal::displayWarning(MFnDependencyNode(thisMObject()).name()
                                            + ": computeBackend gpu but OzWindingGPU.dll or the GPU is unavailable, the CPU ran");
                }
            }
            else if (backend != 0 && !m_gpuWarned)
            {
                m_gpuWarned = true;
                MGlobal::displayWarning("[tTets] FEMGeom.dll too old for computeBackend (fem_set_thread_backend): CPU");
            }
        }

        m_tetCacheDirty = false;
    }
}

// Enabled cut[k] edges (ids of the deformed mesh) as vertex pairs of the payload, tagged with k (oz_cut::cut_pairs). Nothing on
// a fat body (cut by its tFat) or when the deformed mesh does not match the payload.
void TTetsNode::readCutEdges(MDataBlock& data, const GeoPayload& payload)
{
    m_cutEdgePairs.clear();
    m_cutEdgeTags.clear();
    MArrayDataHandle cutH = data.inputArrayValue(aCut);
    if (payload.fat || cutH.elementCount() == 0) return;
    MArrayDataHandle inArr = data.inputArrayValue(MPxGeometryFilter::input);
    if (inArr.elementCount() == 0 || inArr.jumpToElement(0) != MS::kSuccess) return;
    const MObject mesh = inArr.inputValue().child(MPxGeometryFilter::inputGeom).asMesh();
    if (mesh.isNull()) return;
    MFnMesh fn(mesh);
    const int nv = (int)payload.positions.size() / 3;
    std::vector<oz_cut::CutIn> cuts;
    for (unsigned int e = 0; e < cutH.elementCount(); ++e, cutH.next())
    {
        MDataHandle elem = cutH.inputValue();
        oz_cut::CutIn cut;
        cut.k      = (int)cutH.elementIndex();
        cut.enable = elem.child(aCutEnable).asBool();
        if (cut.enable)
        {
            MObject ids = elem.child(aCutEdges).data();
            if (!ids.isNull())
            {
                cut.has_edges = true;
                const MIntArray edges = MFnIntArrayData(ids).array();
                for (unsigned int i = 0; i < edges.length(); ++i)
                {
                    int2 ev;
                    if (edges[i] < 0 || edges[i] >= fn.numEdges() || fn.getEdgeVertices(edges[i], ev) != MS::kSuccess) continue;
                    cut.pairs.push_back(ev[0]);
                    cut.pairs.push_back(ev[1]);
                }
            }
        }
        cuts.push_back(std::move(cut));
    }
    oz_cut::EdgePairs found;
    std::vector<oz_rules::Message> msgs;
    oz_cut::cut_pairs(payload.fat, fn.numVertices(), nv, cuts, MFnDependencyNode(thisMObject()).name().asChar(), found, msgs);
    oz_rule_host::show(msgs);
    m_cutEdgePairs = std::move(found.pairs);
    m_cutEdgeTags  = std::move(found.tags);
}

// Tissue cut (docs/theory/cuts.rst, oz_cut::generate_tets): the loops of the cut edges are filled by membranes, the surface is
// split into regions and every region is meshed by its own lattice (region[r] settings when enabled, the node settings
// otherwise). False (message shown) when the loops are refused: the caller meshes the tissue uncut.
bool TTetsNode::buildCutTets(MDataBlock& data, const GeoPayload& p, const float* refinementMap, FEMTetResult& res)
{
    std::vector<oz_rules::RegionSetting> regions;
    {
        MArrayDataHandle regionH = data.inputArrayValue(aRegion);
        for (unsigned int e = 0; e < regionH.elementCount(); ++e, regionH.next())
        {
            const unsigned int r = regionH.elementIndex();
            if (r >= 4096) continue;
            MDataHandle h = regionH.inputValue();
            if (regions.size() <= r) regions.resize((size_t)r + 1);
            oz_rules::RegionSetting& rs = regions[r];
            rs.enable                 = h.child(aRegionEnable).asBool();
            rs.tet_size               = h.child(aRegionTetSize).asFloat();
            rs.surface_refinement     = h.child(aRegionSurfaceRefinement).asFloat();
            rs.refinement_propagation = h.child(aRegionRefinementPropagation).asFloat();
            rs.max_resolution         = h.child(aRegionMaxResolution).asInt();
        }
    }
    oz_cut::Fns fns;
    fns.cut_loop_sheet         = femgeom_loader::cut_loop_sheet;
    fns.free_cut_sheet         = femgeom_loader::free_cut_sheet;
    fns.tetrahedralize_regions = femgeom_loader::tetrahedralize_regions;
    oz_cut::EdgePairs edges;
    edges.pairs = m_cutEdgePairs;
    edges.tags  = m_cutEdgeTags;
    oz_cut::TetsRequest rq;
    rq.payload                = &p;
    rq.edges                  = &edges;
    rq.refinement_map         = refinementMap;
    rq.tet_size               = data.inputValue(aTetSize).asFloat();
    rq.surface_refinement     = data.inputValue(aSurfaceRefinement).asFloat();
    rq.refinement_propagation = data.inputValue(aRefinementPropagation).asFloat();
    rq.max_resolution         = data.inputValue(aMaxResolution).asInt();
    rq.fill_interior          = (int)data.inputValue(aFillInterior).asShort();
    rq.regions                = &regions;
    oz_cut::TetsOut out;
    std::vector<oz_rules::Message> msgs;
    const bool done = oz_cut::generate_tets(rq, fns, MFnDependencyNode(thisMObject()).name().asChar(), res, out, msgs);
    oz_rule_host::show(msgs);
    if (!done) return false;
    m_cachedSurfaceEmbedTet  = std::move(out.surface_embed_tet);
    m_cachedSurfaceEmbedBary = std::move(out.surface_embed_bary);
    for (int s = 0; s < 2; ++s) { m_cachedLipTet[s] = std::move(out.lip_tet[s]); m_cachedLipBary[s] = std::move(out.lip_bary[s]); }
    m_cachedCutPositions = std::move(out.cut_positions);
    m_cachedCutTris      = std::move(out.cut_tris);
    m_cachedCutTag       = std::move(out.cut_tag);
    return true;
}

// User tet mesh (iTet): decoded from the tet encoding and completed by FEMGeom like
// the generated tets (oz_user_tets). False (generation used, with a warning) when absent or invalid.
bool TTetsNode::buildUserTets(MDataBlock& data, const GeoPayload& payload)
{
    // Only while connected: a disconnected iTet keeps its last value in the data block
    // (fem -removeUserTetMesh goes back to the generated tets)
    if (!MPlug(thisMObject(), aInUserTet).isDestination())
        return false;
    const MObject mesh = data.inputValue(aInUserTet).asMesh();
    if (mesh.isNull() || MFnMesh(mesh).numPolygons() == 0)
        return false;

    const MString name = MFnDependencyNode(thisMObject()).name();
    std::vector<float> verts;
    std::vector<int>   tets;
    MString error;
    if (!meshing::read_tet_mesh(mesh, verts, tets, error))
    {
        MGlobal::displayWarning(oz_user_tets::ignored_text(name.asChar(), error.asChar()).c_str());
        return false;
    }

    oz_user_tets::Fns fns;
    fns.tet_from_user_mesh = femgeom_loader::tet_from_user_mesh;
    FEMTetResult res = {};
    std::vector<oz_rules::Message> msgs;
    const bool done = oz_user_tets::build(payload, verts, tets, fns, name.asChar(), res, msgs);
    if (!done)
    {
        oz_rule_host::show(msgs);
        return false;
    }

    m_cachedTetVerts.assign(res.vertices, res.vertices + res.n_vertices);
    m_cachedTets.assign(res.tetrahedra, res.tetrahedra + res.n_tetrahedra);
    m_cachedTetSurfTris.assign(res.surface_tris, res.surface_tris + res.n_surface_tris);
    m_cachedNSurfaceVerts = res.n_surface_verts;
    if (res.surface_indices && res.n_surface_indices > 0)
        m_cachedSurfaceIndices.assign(res.surface_indices, res.surface_indices + res.n_surface_indices);
    if (res.tet_fraction && res.n_tet_fraction == res.n_tetrahedra / 4)
        m_cachedTetFraction.assign(res.tet_fraction, res.tet_fraction + res.n_tet_fraction);
    m_cachedTetVolume = res.volume_cm3;
    m_cachedUserTets  = true;
    femgeom_loader::free_tet_result(&res);

    oz_rule_host::show(msgs);
    return true;
}

MStatus TTetsNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug == outputGeom || (plug.isElement() && plug.array() == outputGeom))
        return MPxDeformerNode::compute(plug, data);

    if (plug != aOutGeo && plug != aOutTetMesh)
        return MS::kUnknownParameter;

    GeoPayload tmpPayload;
    updateTetCache(data, tmpPayload);

    // Tet mesh extraction (oMesh): rest tets, world space, tet encoding
    if (plug == aOutTetMesh)
    {
        MObject mesh = meshing::tet_mesh_data(m_cachedTetVerts.data(), (int)m_cachedTetVerts.size(),
                                              m_cachedTets.data(), (int)m_cachedTets.size());
        data.outputValue(aOutTetMesh).set(mesh);
        data.setClean(plug);
        return MS::kSuccess;
    }

    MStatus pdStatus;
    MFnPluginData fnOutData;
    MObject outObj = fnOutData.create(GeoData::kTypeId, &pdStatus);
    CHECK_MSTATUS_AND_RETURN_IT(pdStatus);
    GeoData* outGd = static_cast<GeoData*>(fnOutData.data());
    outGd->payload = tmpPayload;
    outGd->payload.node_name = MFnDependencyNode(thisMObject()).name().asChar();

    // Propagate tet_type so downstream nodes (sofaSolverShape, tEmbedder) can branch accordingly.
    // 3 = user tet mesh (embedded like Quartet / BCC: every consumer only special-cases 0 = fTetWild).
    outGd->payload.tet_type = oz_tets::tet_type_of(m_cachedUserTets, (int)data.inputValue(aTetType).asShort());

    if (!m_cachedTets.empty())
    {
        GeoPayload& p      = outGd->payload;
        p.tet_vertices     = m_cachedTetVerts;
        p.tetrahedra       = m_cachedTets;
        p.tet_surface_tris = m_cachedTetSurfTris;
        p.surface_indices  = m_cachedSurfaceIndices;
        p.tet_fraction     = m_cachedTetFraction;
        p.tet_vertex_count = (int)m_cachedTetVerts.size() / 3;
        p.n_surface_verts  = oz_tets::effective_n_surface_verts(m_cachedNSurfaceVerts, p.positions.size());
        p.tet_volume_cm3   = m_cachedTetVolume;
        p.surface_embed_tet  = m_cachedSurfaceEmbedTet;
        p.surface_embed_bary = m_cachedSurfaceEmbedBary;
        for (int s = 0; s < 2; ++s) { p.lip_tet[s] = m_cachedLipTet[s]; p.lip_bary[s] = m_cachedLipBary[s]; }
        // tissue cut: the sheet (lips), and the seam of every cut[k] (live: stiffness x 10^exp x seamWeight per unit area)
        const size_t nSheet = m_cachedCutPositions.size() / 3;
        if (!p.fat && nSheet > 0 && m_cachedCutTag.size() == nSheet)
        {
            p.cut_positions  = m_cachedCutPositions;
            p.cut_tris       = m_cachedCutTris;
            p.cut_collisions = data.inputValue(aCutCollisions).asBool();
            p.seam_damping   = data.inputValue(aSeamDamping).asFloat();
            const double seamK = oz_rules::seam_k(data.inputValue(aSeamStiffness).asFloat(), data.inputValue(aSeamStiffnessExp).asShort());
            std::vector<oz_cut::SeamIn> seams;
            MArrayDataHandle cutH = data.inputArrayValue(aCut);
            for (unsigned int e = 0; e < cutH.elementCount(); ++e, cutH.next())
            {
                MDataHandle elem = cutH.inputValue();
                oz_cut::SeamIn si;
                si.k = (int)cutH.elementIndex();
                si.mode = elem.child(aSeamMode).asShort();
                si.weight = elem.child(aSeamWeight).asDouble();
                seams.push_back(si);
            }
            oz_cut::seam(m_cachedCutTag, seamK, seams, p.seam_mode, p.seam_stiffness);
        }
    }
    // cut edges of a tissue (drawn thicker), also while the cut is refused
    if (!outGd->payload.fat)
        outGd->payload.cut_edges = m_cutEdgePairs;

    MDataHandle outH = data.outputValue(aOutGeo);
    outH.setMPxData(outGd);
    data.setClean(aOutGeo);

    return MS::kSuccess;
}

MStatus TTetsNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MStatus             status;

    aInGeo = fnTyped.create("iGeo", "iGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInGeo));

    aTetSize = fnNum.create("tetSize", "tetSz", MFnNumericData::kFloat, 0.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTetSize));

    aSurfaceRefinement = fnNum.create("surfaceRefinement", "sRef",
                                      MFnNumericData::kFloat, 1.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSurfaceRefinement));

    aRefinementPropagation = fnNum.create("refinementPropagation", "grAd",
                                          MFnNumericData::kFloat, 0.f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.f); fnNum.setMax(1.f);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRefinementPropagation));

    aMaxResolution = fnNum.create("maxResolution", "mR", MFnNumericData::kInt, 500, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(1);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaxResolution));

    // tetType: 0=fTetWild, 1=Quartet (adaptive stuffing, default), 2=BCC (reference lattice)
    {
        MFnEnumAttribute fnEnum;
        aTetType = fnEnum.create("tetType", "tetTy", 1, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnEnum.addField("fTetWild", 0);
        fnEnum.addField("Quartet",  1);
        fnEnum.addField("BCC",      2);
        fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aTetType));
    }

    // fillInterior (BCC only, same semantics as the reference fillInterior)
    {
        MFnEnumAttribute fnEnum;
        aFillInterior = fnEnum.create("fillInterior", "fI", 1, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnEnum.addField("Surface Only",    0);
        fnEnum.addField("Filled Cavities", 1);
        fnEnum.addField("Empty Cavities",  2);
        fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aFillInterior));
    }

    // region[r] (regions of a cut fat or tissue): own lattice settings for region r (fem -cutRegions creates them)
    {
        aRegionEnable = fnNum.create("regionEnable", "rgEn", MFnNumericData::kBoolean, true, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setStorable(true); fnNum.setKeyable(false);
        aRegionTetSize = fnNum.create("regionTetSize", "rgTs", MFnNumericData::kFloat, 0.f, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setMin(0.f); fnNum.setStorable(true); fnNum.setKeyable(false);
        aRegionSurfaceRefinement = fnNum.create("regionSurfaceRefinement", "rgSr", MFnNumericData::kFloat, 1.f, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setMin(0.f); fnNum.setStorable(true); fnNum.setKeyable(false);
        aRegionRefinementPropagation = fnNum.create("regionRefinementPropagation", "rgRp", MFnNumericData::kFloat, 0.f, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setMin(0.f); fnNum.setMax(1.f); fnNum.setStorable(true); fnNum.setKeyable(false);
        aRegionMaxResolution = fnNum.create("regionMaxResolution", "rgMr", MFnNumericData::kInt, 500, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setMin(1); fnNum.setStorable(true); fnNum.setKeyable(false);
        MFnCompoundAttribute fnComp;
        aRegion = fnComp.create("region", "rg", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnComp.addChild(aRegionEnable);
        fnComp.addChild(aRegionTetSize);
        fnComp.addChild(aRegionSurfaceRefinement);
        fnComp.addChild(aRegionRefinementPropagation);
        fnComp.addChild(aRegionMaxResolution);
        fnComp.setArray(true);
        fnComp.setUsesArrayDataBuilder(true);
        fnComp.setIndexMatters(true);
        fnComp.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRegion));
    }

    // cut[]: closed edge loops that split the tissue (fem -cut, docs/theory/cuts.rst)
    {
        aCutEdges = fnTyped.create("cutEdges", "ced", MFnData::kIntArray, MObject::kNullObj, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(true);
        aCutEnable = fnNum.create("cutEnable", "cen", MFnNumericData::kBoolean, 1, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setStorable(true); fnNum.setKeyable(false);
        // seam of the lips: off by default (the pieces are free)
        MFnEnumAttribute fnEnum;
        aSeamMode = fnEnum.create("seamMode", "smo", 0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        // 2 = sliding: hidden from the user, kept for later; fem -cutSeam sliding sets it
        fnEnum.addField("off", 0); fnEnum.addField("fixed", 1);
        fnEnum.setStorable(true); fnEnum.setKeyable(false);
        aSeamWeight = fnNum.create("seamWeight", "swt", MFnNumericData::kDouble, oz_rules::k_cut_seam_weight_default, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnNum.setMin(0.0); fnNum.setSoftMax(1.0); fnNum.setStorable(true); fnNum.setKeyable(false);
        // the tCutPlane that wrote this cut (fem -cutPlaneUpdate): a message, never evaluated
        MFnMessageAttribute fnMsg;
        aCutPlane = fnMsg.create("cutPlane", "cpl", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnMsg.setStorable(true);
        MFnCompoundAttribute fnComp;
        aCut = fnComp.create("cut", "cut", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnComp.addChild(aCutEdges);
        fnComp.addChild(aCutEnable);
        fnComp.addChild(aSeamMode);
        fnComp.addChild(aSeamWeight);
        fnComp.addChild(aCutPlane);
        fnComp.setArray(true);
        fnComp.setStorable(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCut));
    }
    aCutCollisions = fnNum.create("cutCollisions", "ccl", MFnNumericData::kBoolean, 1, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCutCollisions));
    // seam springs of every cut (same law and defaults as tFat: 1 x 10^9, the seam is the only link between the regions)
    aSeamStiffness = fnNum.create("seamStiffness", "sst", MFnNumericData::kFloat, oz_rules::k_seam_stiffness_default, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0f); fnNum.setSoftMax(10.0f); fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSeamStiffness));
    {
        MFnEnumAttribute fnEnum;
        aSeamStiffnessExp = fnEnum.create("seamStiffnessExp", "sse", (short)oz_rules::k_seam_exp_default, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        for (short i = 0; i <= 12; ++i) { MString lbl = "10^"; lbl += i; fnEnum.addField(lbl, i); }
        fnEnum.setStorable(true); fnEnum.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSeamStiffnessExp));
    }
    aSeamDamping = fnNum.create("seamDamping", "sdp", MFnNumericData::kFloat, 0.01f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0f); fnNum.setSoftMax(1.0f); fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSeamDamping));

    aOutGeo =fnTyped.create("oGeo", "oGo", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutGeo));

    // User tet mesh input and tet mesh output, reference names (iTet storable, oMesh not storable)
    aInUserTet = fnTyped.create("iTet", "iT", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(true); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInUserTet));

    MFnEnumAttribute fnBackend;
    aComputeBackend = fnBackend.create("computeBackend", "cbk", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnBackend.addField("cpu", 0);
    fnBackend.addField("gpu", 1);
    fnBackend.addField("auto", 2);
    fnBackend.setStorable(true); fnBackend.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aComputeBackend));

    aOutTetMesh = fnTyped.create("oMesh", "oMh", MFnData::kMesh, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutTetMesh));

    const MObject tetInputs[] = { aInGeo, aTetSize, aSurfaceRefinement, aRefinementPropagation, aMaxResolution,
                                  aTetType, aFillInterior, weightList, aInUserTet, aRegion, aRegionEnable, aRegionTetSize,
                                  aRegionSurfaceRefinement, aRegionRefinementPropagation, aRegionMaxResolution, aComputeBackend,
                                  aCut, aCutEdges, aCutEnable };
    for (const MObject& a : tetInputs)
    {
        attributeAffects(a, aOutGeo);
        attributeAffects(a, aOutTetMesh);
    }
    // live settings of the cut (the tets are kept)
    const MObject liveInputs[] = { aSeamMode, aSeamWeight, aCutCollisions, aSeamStiffness, aSeamStiffnessExp, aSeamDamping };
    for (const MObject& a : liveInputs) attributeAffects(a, aOutGeo);
    // the embedded points (deformer input) are covered by the tets: a tweak under the tTets rebuilds them
    attributeAffects(inputGeom, aOutGeo);
    attributeAffects(inputGeom, aOutTetMesh);

    return MS::kSuccess;
}
