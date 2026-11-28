#include "SofaSolverShapeOverride.h"
#include "SofaSolverShapeNode.h"
#include "TSolverDrawNode.h"
#include "OzStrokeText.h"
#include "OzViewCursor.h"

#include <maya/MFnDependencyNode.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MUIDrawManager.h>
#include <maya/MFrameContext.h>
#include <maya/MHWGeometryUtilities.h>

MHWRender::MPxDrawOverride* SofaSolverShapeOverride::creator(const MObject& obj)
{
    return new SofaSolverShapeOverride(obj);
}

SofaSolverShapeOverride::SofaSolverShapeOverride(const MObject& obj)
    : MPxDrawOverride(obj, nullptr, true)
{}

MHWRender::DrawAPI SofaSolverShapeOverride::supportedDrawAPIs() const
{
    return MHWRender::kOpenGL | MHWRender::kDirectX11 | MHWRender::kOpenGLCoreProfile;
}

MUserData* SofaSolverShapeOverride::prepareForDraw(const MDagPath& objPath, const MDagPath&,
                                                   const MHWRender::MFrameContext&, MUserData* oldData)
{
    SofaSolverShapeDrawData* dd = oldData ? static_cast<SofaSolverShapeDrawData*>(oldData) : new SofaSolverShapeDrawData();
    dd->solverMatrix = objPath.inclusiveMatrix();

    // Axes settings on the tSolverDraw of the solver (oDraw -> iDraw); defaults without one
    dd->showAxes = true;
    dd->axisLength = 1.0;
    dd->thickness = 1.2f;
    MPlugArray dst;
    MFnDependencyNode(objPath.node()).findPlug(SofaSolverShapeNode::aOutDraw, false).connectedTo(dst, false, true);
    for (unsigned int i = 0; i < dst.length(); ++i)
    {
        const MObject draw = dst[i].node();
        if (MFnDependencyNode(draw).typeId() != TSolverDrawNode::typeId) continue;
        dd->showAxes   = MPlug(draw, TSolverDrawNode::aShowAxes).asBool();
        dd->axisLength = MPlug(draw, TSolverDrawNode::aAxisLength).asDouble();
        dd->thickness  = MPlug(draw, TSolverDrawNode::aDrawThickness).asFloat();
        break;
    }

    const MHWRender::DisplayStatus status = MHWRender::MGeometryUtilities::displayStatus(objPath);
    dd->markerColor = (status == MHWRender::kActive || status == MHWRender::kLead || status == MHWRender::kHilite)
                    ? MHWRender::MGeometryUtilities::wireframeColor(objPath) : MColor(0.9f, 0.9f, 0.9f, 1.f);
    return dd;
}

void SofaSolverShapeOverride::addUIDrawables(const MDagPath&, MHWRender::MUIDrawManager& dm,
                                             const MHWRender::MFrameContext&, const MUserData* data)
{
    const SofaSolverShapeDrawData* dd = static_cast<const SofaSolverShapeDrawData*>(data);
    if (!dd) return;
    const MMatrix& m = dd->solverMatrix;
    const float th = dd->thickness;

    dm.beginDrawable(MHWRender::MUIDrawManager::kSelectable);
    // Solver axes XYZ from the origin of the solver transform, length in solver units (follows the transform matrix,
    // so the scale too): axisLength 1 = one solver unit = the reference convention (scale 100 -> 100 cm)
    if (dd->showAxes)
    {
        const double L = dd->axisLength;
        const MPoint o = MPoint(0.0, 0.0, 0.0) * m;
        dm.setLineWidth(2.f * th);
        dm.setColor(MColor(1.f, 0.f, 0.f)); dm.line(o, MPoint(L, 0.0, 0.0) * m);
        dm.setColor(MColor(0.f, 1.f, 0.f)); dm.line(o, MPoint(0.0, L, 0.0) * m);
        dm.setColor(MColor(0.f, 0.2f, 1.f)); dm.line(o, MPoint(0.0, 0.0, L) * m);
    }
    // P of the solver shape properties, next to the origin between the X and Z axes
    MPointArray lines;
    oz_stroke_text::appendSolverMarker(lines, m);
    dm.setColor(dd->markerColor);
    dm.setLineWidth(2.f);
    dm.mesh(MHWRender::MUIDrawManager::kLines, lines);
    dm.setLineWidth(1.f);
    dm.endDrawable();
}

bool SofaSolverShapeOverride::cursorOnMarker(const MDagPath& shape)
{
    const MMatrix m = shape.inclusiveMatrix();
    return oz_view_cursor::cursorNear(oz_stroke_text::solverMarkerCenter(m), oz_stroke_text::solverMarkerEdge(m));
}
