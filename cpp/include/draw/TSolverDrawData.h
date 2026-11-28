#pragma once

// Draw data of a tSolverDraw (no Maya class beyond MUserData and value types): built by TSolverDrawOverride, drawn by
// oz_draw_vp2::addUIDrawables, constructed directly by test_oz_draw_renderer.

#include "DrawOutputData.h"
#include "OzDrawRenderer.h"

#include <maya/MUserData.h>
#include <maya/MColor.h>
#include <maya/MMatrix.h>
#include <maya/MPoint.h>

#include <cstdint>
#include <set>
#include <string>
#include <vector>

// TSolverDrawData — the draw data of a tSolverDraw for oz_draw_vp2::addUIDrawables, built from DrawOutputData and the
// tSolverDraw attributes at each refresh (TSolverDrawOverride::requiresUpdate).
struct TSolverDrawData : public MUserData
{
    TSolverDrawData() : MUserData() {}

    DrawOutput draw;   // the part of the solver draw this view shows (oz_draw::visibleSubset)

    // Walk settings (show flags, thickness, colours, ramps, modes): the single copy, read by oz_draw::walk and by the VP2 part
    OzDrawStyle style;

    bool showRivets      = true;
    bool inFront         = false;   // tSolverDraw.drawInFront: lines and points drawn over the meshes (MUIDrawManager x-ray)
    // Off x-ray: depth priority of the drawables. The default one of MUIDrawManager pulls the lines towards the camera,
    // so lines a little behind a mesh leaked through it; the filled-geometry priority makes the meshes hide them.
    bool         hasDepthPriority = false;
    unsigned int depthPriority    = 0;

    // Frame of the eye marker (the solver axes are drawn by the solver shape, SofaSolverShapeOverride)
    MMatrix solverMatrix;          // exclusive matrix of the tSolverDraw (world matrix of the tSolverTransform)

    // The draw data are world cm. A sub-scene override draws its UI drawables in the space of its DAG object: hasDrawSpace
    // sends every point through worldToDraw (inverse world matrix of the tSolverDraw) first. Off = points drawn as given.
    bool    hasDrawSpace = false;
    MMatrix worldToDraw;

    MColor labelColor     = MColor(0.4f, 0.85f, 1.f, 1.f);   // DRAW label on the ground (wireframe colour when selected)

    // Attachments: shown by the selection, always (attachmentsAlwaysVisible) or near the mouse cursor
    // (attachmentsByProximity, proximityRadius px), decided in prepareDrawData per draw.attachLines entry
    bool  attachAlways     = false;
    bool  attachProximity  = false;
    float proximityRadius  = 40.f;
    std::vector<char> attachShown;

    // tRivetToBone segments read live from the rivet nodes (oSegments): CV -> anchor on the bone, world cm.
    // Only the rivets WITHOUT a tRivetLocator (old scenes): the others are drawn by their locator.
    struct RivetDraw
    {
        std::string        node_name;
        std::vector<float> seg;   // 6 floats per rivetted CV
    };
    std::vector<RivetDraw> rivets;

    // Maps of the Oz Editor (tSolverDraw.mapHighlight): the vertices of value > 0, world cm, in mapHighlightColor x the value,
    // drawn whatever the selection
    std::vector<MPoint> mapPoints;
    std::vector<MColor> mapColors;

    // Projected fats (tFatProject.drawMode / drawLines), read live in prepareDrawData.
    // fatPointColors[k]: per vertex colour of draw.fatSurfaces[k], empty = the side colour.
    std::vector<std::vector<MColor>> fatPointColors;
    struct FatProjectLines
    {
        std::string body;                 // transform of the fat body (DrawFatSurface::transform_name)
        std::string innerLeaf, outerLeaf; // transforms of the inner / outer mesh (selection filter)
        std::vector<MPoint> pts;          // 2 per vertex, outer then inner
        std::vector<MColor> cols;         // 2 per vertex
    };
    std::vector<FatProjectLines> fatProjectLines;

    // Colours of the VP2 part only (the walk colours live in style)
    MColor rivetColor       = MColor(1.f, 0.1f, 0.1f, 1.f);
    MColor fatOuterColor    = MColor(1.f, 0.85f, 0.3f, 1.f);
    MColor fatClippedColor  = MColor(0.35f, 0.35f, 0.35f, 1.f);

    // Ramps sampled on the main thread (kRampSize entries over [0,1])
    static const int kRampSize = 64;

    // Selection context
    // showAll=true  → show everything (solver selected)
    // selectedTransforms → filter by Maya mesh transform (union, multiple selection)
    // selectedNodes  → filter by FEM node name (tTets/tBone/tAttachment), takes priority over selectedTransforms
    bool                  showAll = false;
    std::set<std::string> selectedTransforms;
    std::set<std::string> selectedNodes;     // names of the selected FEM nodes (e.g. "tTets1")

    // `draw` holds only the part of the solver draw this view can show (oz_draw::visibleSubset), kept while its key does
    // not change: same DrawOutputData (serial), selection, shown attachments and show flags. Filled by prepareDrawData only.
    struct SubsetKey
    {
        uint64_t              serial = 0;     // 0 = no subset
        bool                  showAll = false;
        std::set<std::string> transforms, nodes;
        std::vector<char>     attachShown;    // per line of the solver draw
        unsigned              showFlags = 0;

        bool operator==(const SubsetKey& o) const
        {
            return serial == o.serial && showAll == o.showAll && showFlags == o.showFlags && transforms == o.transforms
                && nodes == o.nodes && attachShown == o.attachShown;
        }
    };
    SubsetKey subsetKey;
};
