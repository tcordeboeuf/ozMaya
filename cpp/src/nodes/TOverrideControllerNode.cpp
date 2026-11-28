#include "TOverrideControllerNode.h"
#include "OzStrokeText.h"

#include <maya/MFnNumericAttribute.h>
#include <maya/MFnMessageAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MPlug.h>
#include <maya/MPointArray.h>
#include <maya/MDagPath.h>
#include <maya/MUIDrawManager.h>
#include <maya/MFrameContext.h>
#include <maya/MHWGeometryUtilities.h>

MTypeId TOverrideControllerNode::typeId               = MTypeId(0x00127723);
MString TOverrideControllerNode::typeName             = "tOverrideController";
MString TOverrideControllerNode::drawDbClassification = "drawdb/geometry/tOverrideController";

MObject TOverrideControllerNode::aOverrideWeight;
MObject TOverrideControllerNode::aOverrideNode;
MObject TOverrideControllerNode::aSize;
MObject TOverrideControllerNode::aColor;

void* TOverrideControllerNode::creator() { return new TOverrideControllerNode(); }

MStatus TOverrideControllerNode::initialize()
{
    MFnNumericAttribute fnNum;
    MFnMessageAttribute fnMsg;
    MStatus             status;

    // Weights the animator keys. Default 1 = the default of tAttributeOverride.weight. Elements are created by fem
    // -overrideConnect (value = the weight of the override) and named by an alias (the name of the override).
    aOverrideWeight = fnNum.create("overrideWeight", "ovw", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setArray(true);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOverrideWeight));

    // Owner of each element (same logical index): kept while the element is disconnected from the override
    aOverrideNode = fnMsg.create("overrideNode", "ovn", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnMsg.setArray(true);
    fnMsg.setStorable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOverrideNode));

    aSize = fnNum.create("size", "sz", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setMin(0.0);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSize));

    aColor = fnNum.createColor("color", "col", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setDefault(0.3f, 0.9f, 1.0f);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aColor));
    return MS::kSuccess;
}

// -----------------------------------------------------------------------
// Draw override: the letter A lying flat on the ground of the solver, left of the RUNUP text (OzStrokeText.h), selectable.
// -----------------------------------------------------------------------

MHWRender::MPxDrawOverride* TOverrideControllerOverride::creator(const MObject& obj)
{
    return new TOverrideControllerOverride(obj);
}

TOverrideControllerOverride::TOverrideControllerOverride(const MObject& obj)
    : MPxDrawOverride(obj, nullptr, true)
{}

MHWRender::DrawAPI TOverrideControllerOverride::supportedDrawAPIs() const
{
    return MHWRender::kOpenGL | MHWRender::kDirectX11 | MHWRender::kOpenGLCoreProfile;
}

MUserData* TOverrideControllerOverride::prepareForDraw(const MDagPath& objPath, const MDagPath&,
                                                       const MHWRender::MFrameContext&, MUserData* oldData)
{
    TOverrideControllerData* dd = oldData ? static_cast<TOverrideControllerData*>(oldData) : new TOverrideControllerData();

    MFnDependencyNode fn(objPath.node());
    dd->size = (float)fn.findPlug(TOverrideControllerNode::aSize, false).asDouble();

    MPlug pCol = fn.findPlug(TOverrideControllerNode::aColor, false);
    dd->color = MColor(pCol.child(0).asFloat(), pCol.child(1).asFloat(), pCol.child(2).asFloat(), 1.f);
    const MHWRender::DisplayStatus status = MHWRender::MGeometryUtilities::displayStatus(objPath);
    if (status == MHWRender::kActive || status == MHWRender::kLead || status == MHWRender::kHilite)
        dd->color = MHWRender::MGeometryUtilities::wireframeColor(objPath);

    dd->handle = objPath.inclusiveMatrix();
    return dd;
}

void TOverrideControllerOverride::addUIDrawables(const MDagPath&, MHWRender::MUIDrawManager& dm,
                                                 const MHWRender::MFrameContext&, const MUserData* data)
{
    const TOverrideControllerData* dd = static_cast<const TOverrideControllerData*>(data);
    if (!dd) return;

    MPointArray lines;
    oz_stroke_text::appendOverrideControllerMarker(lines, dd->handle, (double)dd->size);

    dm.beginDrawable(MHWRender::MUIDrawManager::kSelectable);
    dm.setColor(dd->color);
    dm.setLineWidth(2.f);
    dm.mesh(MHWRender::MUIDrawManager::kLines, lines);
    dm.setLineWidth(1.f);
    dm.endDrawable();
}
