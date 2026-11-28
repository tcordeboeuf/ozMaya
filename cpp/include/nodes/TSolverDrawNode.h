#pragma once

#include <maya/MPxLocatorNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPlugArray.h>
#include <maya/MCallbackIdArray.h>

// FEM visualization locator, parented under tSolverTransform.
// Receives iDraw (DrawOutputData) from sofaSolverShape.oDraw.
// The draw is delegated to TSolverDrawOverride (VP2.0).
class TSolverDrawNode : public MPxLocatorNode
{
public:
    TSolverDrawNode() = default;
    ~TSolverDrawNode() override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;
    void    postConstructor() override;

    void draw(M3dView&, const MDagPath&,
              M3dView::DisplayStyle, M3dView::DisplayStatus) override {}

    bool isBounded() const override { return false; }

    static void*   creator();
    static MStatus initialize();

    // Default entries in the empty ramps of every tSolverDraw of the scene: called after a file read (open / import /
    // reference), the scene's own entries being applied after postConstructor
    static void fillEmptyRamps();

    // Redraw of the tSolverDraw nodes with attachmentsByProximity on (the mouse cursor moved: plugin timer)
    static void refreshProximityDraws();

    static MTypeId typeId;
    static MString typeName;

    // Only input: DrawOutputData precomputed by the solver
    static MObject aInDraw;

    // Visibility per layer
    static MObject aShowTets;
    static MObject aShowAttachments;
    static MObject aShowBones;
    static MObject aShowCollisions;
    static MObject aShowFibers;
    static MObject aShowRivets;
    static MObject aShowCuts;         // cut edges of the tissues / fats (tFat / tTets cut[]), 3 x drawThickness
    static MObject aDrawInFront;      // the draw is seen through the meshes (x-ray) instead of hidden by them
    static MObject aShowAxes;
    static MObject aAxisLength;       // solver units, 1 = one solver unit (scale 100 -> 100 cm)
    static MObject aDrawThickness;    // multiplier on every line width and point size
    // Attachments shown whatever the selection: all of them, or those near the mouse cursor (screen radius in pixels).
    // A click on a shown attachment selects its tAttachment.
    static MObject aAttachmentsAlwaysVisible;
    static MObject aAttachmentsByProximity;
    static MObject aProximityRadius;
    // Set by the Oz Editor, draw only (no solver input), hidden and not saved with the scene:
    //   editorShow    FEM nodes (names separated by spaces) drawn alone, in place of what the selection shows (the selection kept)
    //   editorHide    nothing drawn (while a map is painted)
    //   mapHighlight  maps whose vertices are drawn in mapHighlightColor x their value: "node,attribute,index,mesh"
    //                 items separated by ';' (index = the weightList element, -1 = a per vertex double array attribute)
    static MObject aEditorShow;
    static MObject aEditorHide;
    static MObject aMapHighlight;
    static MObject aMapHighlightColor;   // stored: a colour of the draw style
    // Fixed colours (defaults = the historical hard-coded look)
    static MObject aTetColor,         aTetAlpha;
    static MObject aCutColor;
    static MObject aBoneColor,        aBoneAlpha;
    static MObject aBoneEdgeColor,    aBoneEdgeAlpha;
    static MObject aRivetColor;
    static MObject aAttachmentFixedColor;
    static MObject aAttachmentSlidingColor;
    static MObject aAttachmentOffColor;
    static MObject aCollisionBoneColor;
    static MObject aCollisionTissueColor;
    static MObject aFiberInColor;
    static MObject aFiberOutColor;
    static MObject aFiberOffColor;
    static MObject aFatInnerColor;   // legacy, hidden and not saved: lets older scenes that set it load silently
    static MObject aFatOuterColor;
    static MObject aFatClippedColor;

    // Ramps (solver style) + modes
    static MObject aMuscleFiberColorRamp;     // activation [0,1]
    static MObject aFiberRestColorRamp;       // pre-contracted fibers: a - n remapped to [0,1], 0.5 = at the tone
    static MObject aAttachmentColorRamp;
    static MObject aAttachmentColorMode;      // 0 = by type (fixed / sliding), 1 = by stretch
    static MObject aCollisionColorRamp;
    static MObject aCollisionColorMode;       // 0 = by type (bone / tissue), 1 = by contact length
    static MObject aMaxVisualStretch;         // cm, end of the attachment / collision ramps

    // Dummy output to force the DG evaluation
    static MObject aOutDummy;

private:
    MCallbackIdArray m_callbacks;

    static void selectionChangedCB(void* clientData);
};
