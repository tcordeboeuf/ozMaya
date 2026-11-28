#pragma once

#include <maya/MPxLocatorNode.h>
#include "OzLocatorChannels.h"
#include <maya/MPxDrawOverride.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MColor.h>
#include <maya/MMatrix.h>
#include <maya/MBoundingBox.h>

#include <vector>

// tRivetLocator: the manipulable handle of a tRivetToBone (like a cluster handle).
// The transform above it is driven by tRivetToBone.oAnchorMatrix (offsetParentMatrix) and its local matrix feeds
// tRivetToBone.iHandleMatrix. The shape only draws: a marker at the handle and the segments (anchor -> CV) of the rivet.
class TRivetLocatorNode : public MPxLocatorNode
{
public:
    TRivetLocatorNode() = default;
    ~TRivetLocatorNode() override = default;

    void draw(M3dView&, const MDagPath&, M3dView::DisplayStyle, M3dView::DisplayStatus) override {}
    bool isBounded() const override { return true; }
    // localPosition / localScale kept out of the channel box (rule of the Oz custom shapes)
    void postConstructor() override { oz_locator_channels::hideLocalTransform(thisMObject()); }
    MBoundingBox boundingBox() const override;

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;
    static MString drawDbClassification;

    static MObject aSegments;   // iSegments / iSg  doubleArray, 6 per CV: CV, anchor (world cm), <- tRivetToBone.oSegments
    static MObject aSize;       // size / sz        double, half-length of the marker (cm)
    static MObject aColor;      // color / col      float3 color of the lines and of the marker
};

// Per-draw copy of the data (addUIDrawables is read-only)
struct TRivetLocatorData : public MUserData
{
    TRivetLocatorData() : MUserData() {}

    std::vector<float> seg;          // 6 floats per CV, world cm
    MColor             color = MColor(1.f, 0.1f, 0.1f, 1.f);
    float              size  = 1.f;
    MMatrix            handle;       // inclusive matrix of the locator transform
};

class TRivetLocatorOverride : public MHWRender::MPxDrawOverride
{
public:
    static MHWRender::MPxDrawOverride* creator(const MObject& obj);

    ~TRivetLocatorOverride() override = default;

    MHWRender::DrawAPI supportedDrawAPIs() const override;

    // The segments are world cm: no object transform (the marker is placed with the inclusive matrix)
    MMatrix transform(const MDagPath&, const MDagPath&) const override { return MMatrix::identity; }
    bool    isBounded(const MDagPath&, const MDagPath&) const override { return true; }
    MBoundingBox boundingBox(const MDagPath& objPath, const MDagPath& cameraPath) const override;

    MUserData* prepareForDraw(const MDagPath& objPath, const MDagPath& cameraPath,
                              const MHWRender::MFrameContext& frameContext, MUserData* oldData) override;

    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;

    bool hasUIDrawables() const override { return true; }

private:
    explicit TRivetLocatorOverride(const MObject& obj);
};
