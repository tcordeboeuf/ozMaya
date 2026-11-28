#pragma once

#include "TSolverDrawData.h"

#include <maya/MPxSubSceneOverride.h>
#include <maya/MObject.h>
#include <maya/MDagPath.h>

#include <string>

// VP2 draw of the tSolverDraw: a sub-scene override with UI drawables only, kept by Maya between refreshes. Each refresh
// rebuilds the draw data (cheap: the solver draw is shared, only the view subset is copied, and only when it changes) and
// re-adds the drawables only when that data changed, so a camera move does not walk or upload the draw again. The data are
// world-space cm: UI drawables of a sub-scene override are drawn in world space (no parent transform applied).
class TSolverDrawOverride : public MHWRender::MPxSubSceneOverride
{
public:
    static MHWRender::MPxSubSceneOverride* creator(const MObject& obj);

    ~TSolverDrawOverride() override = default;

    MHWRender::DrawAPI supportedDrawAPIs() const override;

    bool requiresUpdate(const MHWRender::MSubSceneContainer& container,
                        const MHWRender::MFrameContext& frameContext) const override;
    void update(MHWRender::MSubSceneContainer&, const MHWRender::MFrameContext&) override {}

    bool hasUIDrawables() const override { return true; }
    bool areUIDrawablesDirty() const override { return m_uiDirty; }
    void addUIDrawables(MHWRender::MUIDrawManager& drawManager, const MHWRender::MFrameContext& frameContext) override;

    // tAttachment of the attachment drawn closest to the mouse cursor in the active view (within a few pixels) by the
    // tSolverDraw `drawShape` at its last draw; empty when none. Used by the click selection (plugin_main).
    static std::string pickAttachment(const MDagPath& drawShape);

private:
    explicit TSolverDrawOverride(const MObject& obj);

    MObject                 m_node;
    mutable TSolverDrawData m_data;            // rebuilt by requiresUpdate (const in the API)
    mutable bool            m_uiDirty = true;  // the drawables Maya keeps no longer match m_data
    mutable bool            m_hidden  = false; // hidden in this view: no drawable (a sub-scene override handles visibility)
};
