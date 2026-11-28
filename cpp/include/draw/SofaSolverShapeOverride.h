#pragma once

#include <maya/MPxDrawOverride.h>
#include <maya/MUserData.h>
#include <maya/MColor.h>
#include <maya/MMatrix.h>
#include <maya/MDagPath.h>

// Draw of the sofaSolverShape: the solver axes XYZ (showAxes / axisLength / drawThickness read on the tSolverDraw fed by
// oDraw) and the P marker of its properties next to the origin (OzStrokeText.h). Both are drawn by the shape, directly
// under the tSolverTransform: a click on them selects the solver transform, a click on the P is swapped for the shape
// (plugin_main selection swap, cursorOnMarker).
struct SofaSolverShapeDrawData : public MUserData
{
    SofaSolverShapeDrawData() : MUserData() {}

    MMatrix solverMatrix;          // inclusive matrix of the shape = world matrix of the tSolverTransform
    bool    showAxes   = true;
    double  axisLength = 1.0;      // solver units
    float   thickness  = 1.2f;
    MColor  markerColor = MColor(0.9f, 0.9f, 0.9f, 1.f);
};

class SofaSolverShapeOverride : public MHWRender::MPxDrawOverride
{
public:
    static MHWRender::MPxDrawOverride* creator(const MObject& obj);

    ~SofaSolverShapeOverride() override = default;

    MHWRender::DrawAPI supportedDrawAPIs() const override;

    // Drawn in world space (placed with the inclusive matrix): no object transform
    MMatrix transform(const MDagPath&, const MDagPath&) const override { return MMatrix::identity; }
    bool    isBounded(const MDagPath&, const MDagPath&) const override { return false; }

    MUserData* prepareForDraw(const MDagPath& objPath, const MDagPath& cameraPath,
                              const MHWRender::MFrameContext& frameContext, MUserData* oldData) override;

    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;

    bool hasUIDrawables() const override { return true; }

    // True when the mouse cursor is on the P marker of the solver shape `shape` in the active view
    static bool cursorOnMarker(const MDagPath& shape);

private:
    explicit SofaSolverShapeOverride(const MObject& obj);
};
