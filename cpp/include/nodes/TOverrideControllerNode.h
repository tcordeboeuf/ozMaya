#pragma once

#include <maya/MPxLocatorNode.h>
#include "OzLocatorChannels.h"
#include "OzDeleteReset.h"
#include <maya/MPxDrawOverride.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MColor.h>
#include <maya/MMatrix.h>

// tOverrideController: the animation controller of the override weights of a solver (docs/theory/overrides_and_probes.rst).
// One per solver, locator under its own transform <solverXf>OverrideCtrl, child of the tSolverRunup transform. Animators key
// overrideWeight[i] (alias = name of the override i, see OzOverrideController.h); element i is connected to
// <override>.weight. overrideNode[i] (message) is wired from <override>.message: it says which override owns the element, so
// the element survives a disconnect (its alias and keys are kept) and is found again after a rename or a file open.
// No compute: the elements are read directly by the overrides.
class TOverrideControllerNode : public MPxLocatorNode
{
public:
    TOverrideControllerNode() = default;
    ~TOverrideControllerNode() override { if (m_deleteCallback) MMessage::removeCallback(m_deleteCallback); }

    void draw(M3dView&, const MDagPath&, M3dView::DisplayStyle, M3dView::DisplayStatus) override {}
    bool isBounded() const override { return false; }
    // localPosition / localScale kept out of the channel box (rule of the Oz custom shapes)
    // Deleted: the plugs it drives go back to their default (OzDeleteReset.h)
    void postConstructor() override
    {
        oz_locator_channels::hideLocalTransform(thisMObject());
        m_deleteCallback = oz_delete_reset::install(thisMObject());
    }

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;
    static MString drawDbClassification;

    static MObject aOverrideWeight;   // overrideWeight / ovw  double [0, 1] keyable array, one element per driven override
    static MObject aOverrideNode;     // overrideNode / ovn    message array, same logical index: <override>.message
    static MObject aSize;             // size / sz             height of the "A" (solver units, 1 = 0.14)
    static MObject aColor;

private:
    MCallbackId m_deleteCallback = 0;
};

// Per-draw copy of the data (addUIDrawables is read-only)
struct TOverrideControllerData : public MUserData
{
    TOverrideControllerData() : MUserData() {}

    MColor  color = MColor(0.3f, 0.9f, 1.f, 1.f);
    float   size  = 1.f;
    MMatrix handle;                          // inclusive matrix of the locator
};

class TOverrideControllerOverride : public MHWRender::MPxDrawOverride
{
public:
    static MHWRender::MPxDrawOverride* creator(const MObject& obj);

    ~TOverrideControllerOverride() override = default;

    MHWRender::DrawAPI supportedDrawAPIs() const override;

    // Drawn in world space (marker placed with the inclusive matrix): no object transform
    MMatrix transform(const MDagPath&, const MDagPath&) const override { return MMatrix::identity; }
    bool    isBounded(const MDagPath&, const MDagPath&) const override { return false; }

    MUserData* prepareForDraw(const MDagPath& objPath, const MDagPath& cameraPath,
                              const MHWRender::MFrameContext& frameContext, MUserData* oldData) override;

    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;

    bool hasUIDrawables() const override { return true; }

private:
    explicit TOverrideControllerOverride(const MObject& obj);
};
