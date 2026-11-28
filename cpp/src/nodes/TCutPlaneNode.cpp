#include "TCutPlaneNode.h"

#include <maya/MFnNumericAttribute.h>
#include <maya/MFnMessageAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MBoundingBox.h>
#include <maya/MPlug.h>
#include <maya/MPoint.h>
#include <maya/MDagPath.h>
#include <maya/MUIDrawManager.h>
#include <maya/MFrameContext.h>
#include <maya/MHWGeometryUtilities.h>

MTypeId TCutPlaneNode::typeId               = MTypeId(0x0012771A);
MString TCutPlaneNode::typeName             = "tCutPlane";
MString TCutPlaneNode::drawDbClassification = "drawdb/geometry/tCutPlane";

MObject TCutPlaneNode::aWidth;
MObject TCutPlaneNode::aHeight;
MObject TCutPlaneNode::aColor;
MObject TCutPlaneNode::aInBody;

void* TCutPlaneNode::creator() { return new TCutPlaneNode(); }

static MBoundingBox rectangleBox(double width, double height)
{
    MBoundingBox box(MPoint(-0.5 * width, 0.0, -0.5 * height), MPoint(0.5 * width, 0.0, 0.5 * height));
    return box;
}

MBoundingBox TCutPlaneNode::boundingBox() const
{
    const MObject self = thisMObject();
    return rectangleBox(MPlug(self, aWidth).asDouble(), MPlug(self, aHeight).asDouble());
}

MStatus TCutPlaneNode::initialize()
{
    MFnNumericAttribute fnNum;
    MStatus status;

    aWidth = fnNum.create("width", "wd", MFnNumericData::kDouble, 10.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aWidth));

    aHeight = fnNum.create("height", "ht", MFnNumericData::kDouble, 10.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aHeight));

    aColor = fnNum.createColor("color", "col", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setDefault(1.0f, 0.45f, 0.1f);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aColor));

    MFnMessageAttribute fnMsg;
    aInBody = fnMsg.create("iBody", "ibd", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMsg.setStorable(true); fnMsg.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInBody));
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Draw override: the outline of the rectangle only (transparent), in the locator frame
// -----------------------------------------------------------------------

MHWRender::MPxDrawOverride* TCutPlaneOverride::creator(const MObject& obj)
{
    return new TCutPlaneOverride(obj);
}

TCutPlaneOverride::TCutPlaneOverride(const MObject& obj)
    : MPxDrawOverride(obj, nullptr, true)
{}

MHWRender::DrawAPI TCutPlaneOverride::supportedDrawAPIs() const
{
    return MHWRender::kOpenGL | MHWRender::kDirectX11 | MHWRender::kOpenGLCoreProfile;
}

MBoundingBox TCutPlaneOverride::boundingBox(const MDagPath& objPath, const MDagPath&) const
{
    MFnDependencyNode fn(objPath.node());
    return rectangleBox(fn.findPlug(TCutPlaneNode::aWidth, false).asDouble(),
                        fn.findPlug(TCutPlaneNode::aHeight, false).asDouble());
}

MUserData* TCutPlaneOverride::prepareForDraw(const MDagPath& objPath, const MDagPath&,
                                                const MHWRender::MFrameContext&, MUserData* oldData)
{
    TCutPlaneData* dd = oldData ? static_cast<TCutPlaneData*>(oldData) : new TCutPlaneData();
    MFnDependencyNode fn(objPath.node());
    dd->width  = (float)fn.findPlug(TCutPlaneNode::aWidth, false).asDouble();
    dd->height = (float)fn.findPlug(TCutPlaneNode::aHeight, false).asDouble();
    MPlug pCol = fn.findPlug(TCutPlaneNode::aColor, false);
    dd->color = MColor(pCol.child(0).asFloat(), pCol.child(1).asFloat(), pCol.child(2).asFloat(), 1.f);
    const MHWRender::DisplayStatus status = MHWRender::MGeometryUtilities::displayStatus(objPath);
    if (status == MHWRender::kActive || status == MHWRender::kLead || status == MHWRender::kHilite)
        dd->color = MHWRender::MGeometryUtilities::wireframeColor(objPath);
    return dd;
}

void TCutPlaneOverride::addUIDrawables(const MDagPath&, MHWRender::MUIDrawManager& dm,
                                          const MHWRender::MFrameContext&, const MUserData* data)
{
    const TCutPlaneData* dd = static_cast<const TCutPlaneData*>(data);
    if (!dd) return;
    const double w = 0.5 * dd->width, h = 0.5 * dd->height;
    const MPoint c[4] = {MPoint(-w, 0, -h), MPoint(w, 0, -h), MPoint(w, 0, h), MPoint(-w, 0, h)};
    dm.beginDrawable(MHWRender::MUIDrawManager::kSelectable);
    dm.setColor(dd->color);
    dm.setLineWidth(2.f);
    for (int k = 0; k < 4; ++k) dm.line(c[k], c[(k + 1) % 4]);
    dm.setLineWidth(1.f);
    dm.endDrawable();
}
