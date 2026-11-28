#pragma once

#include <maya/MPxLocatorNode.h>
#include "OzLocatorChannels.h"
#include <maya/MPxDrawOverride.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MColor.h>
#include <maya/MMatrix.h>

// tCutPlane: a rectangle that cuts a fat or a tissue through (docs/theory/cuts.rst).
// Locator under its own transform, drawn as the outline of a width x height rectangle in its local XZ plane. Nothing is
// evaluated when it moves: fem -cutPlaneUpdate writes the edges crossing it into the cut[] element it drives
// (plane.message -> tFat.cut[k].cutPlane or tTets.cut[k].cutPlane). The plane is only a tool: fem -cutPlaneRemove (or
// a Maya delete) removes the plane, the cut stays (an ordinary cut, Delete Cut removes it).
class TCutPlaneNode : public MPxLocatorNode
{
public:
    TCutPlaneNode() = default;
    ~TCutPlaneNode() override = default;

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

    static MObject aWidth;     // width / wd   along local X (cm)
    static MObject aHeight;    // height / ht  along local Z (cm)
    static MObject aColor;     // color / col
    static MObject aInBody;    // iBody / ibd  <- tFat.message or tTets.message: the body the plane cuts
};

// Per-draw copy of the data (addUIDrawables is read-only)
struct TCutPlaneData : public MUserData
{
    TCutPlaneData() : MUserData() {}

    MColor color = MColor(1.f, 0.45f, 0.1f, 1.f);
    float  width = 10.f, height = 10.f;
};

class TCutPlaneOverride : public MHWRender::MPxDrawOverride
{
public:
    static MHWRender::MPxDrawOverride* creator(const MObject& obj);

    ~TCutPlaneOverride() override = default;

    MHWRender::DrawAPI supportedDrawAPIs() const override;

    bool isBounded(const MDagPath&, const MDagPath&) const override { return true; }
    MBoundingBox boundingBox(const MDagPath& objPath, const MDagPath& cameraPath) const override;

    MUserData* prepareForDraw(const MDagPath& objPath, const MDagPath& cameraPath,
                              const MHWRender::MFrameContext& frameContext, MUserData* oldData) override;

    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;

    bool hasUIDrawables() const override { return true; }

private:
    explicit TCutPlaneOverride(const MObject& obj);
};
