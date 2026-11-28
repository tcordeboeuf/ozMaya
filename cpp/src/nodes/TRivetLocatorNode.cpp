#include "TRivetLocatorNode.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnDoubleArrayData.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MPlug.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MVector.h>
#include <maya/MDagPath.h>
#include <maya/MUIDrawManager.h>
#include <maya/MFrameContext.h>
#include <maya/MHWGeometryUtilities.h>

#include <algorithm>
#include <cmath>

MTypeId TRivetLocatorNode::typeId               = MTypeId(0x00127750);
MString TRivetLocatorNode::typeName             = "tRivetLocator";
MString TRivetLocatorNode::drawDbClassification = "drawdb/geometry/tRivetLocator";

MObject TRivetLocatorNode::aSegments;
MObject TRivetLocatorNode::aSize;
MObject TRivetLocatorNode::aColor;

void* TRivetLocatorNode::creator() { return new TRivetLocatorNode(); }

MStatus TRivetLocatorNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MStatus             status;

    {
        MFnDoubleArrayData fnDef;
        aSegments = fnTyped.create("iSegments", "iSg", MFnData::kDoubleArray, fnDef.create(MDoubleArray()), &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSegments));
    }

    aSize = fnNum.create("size", "sz", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true); fnNum.setMin(0.0);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSize));

    aColor = fnNum.createColor("color", "col", &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setDefault(1.0f, 0.1f, 0.1f);
    fnNum.setStorable(true); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aColor));

    return MS::kSuccess;
}

// Marker box (object space): the handle cross
MBoundingBox TRivetLocatorNode::boundingBox() const
{
    MObject self = thisMObject();
    const double s = MPlug(self, aSize).asDouble();
    return MBoundingBox(MPoint(-s, -s, -s), MPoint(s, s, s));
}

// -----------------------------------------------------------------------
// Draw override
// -----------------------------------------------------------------------

MHWRender::MPxDrawOverride* TRivetLocatorOverride::creator(const MObject& obj)
{
    return new TRivetLocatorOverride(obj);
}

TRivetLocatorOverride::TRivetLocatorOverride(const MObject& obj)
    : MPxDrawOverride(obj, nullptr, true)
{}

MHWRender::DrawAPI TRivetLocatorOverride::supportedDrawAPIs() const
{
    return MHWRender::kOpenGL | MHWRender::kDirectX11 | MHWRender::kOpenGLCoreProfile;
}

static void readSegments(const MObject& node, std::vector<float>& seg)
{
    seg.clear();
    MFnDependencyNode fn(node);
    MObject segObj = fn.findPlug(TRivetLocatorNode::aSegments, false).asMObject();
    if (segObj.isNull()) return;
    MFnDoubleArrayData fnSeg(segObj);
    seg.resize(fnSeg.length());
    for (unsigned int i = 0; i < fnSeg.length(); ++i) seg[i] = (float)fnSeg[i];
}

MBoundingBox TRivetLocatorOverride::boundingBox(const MDagPath& objPath, const MDagPath&) const
{
    // World space (transform() is the identity): marker around the handle + all segment end points
    const MObject node = objPath.node();
    const MFnDependencyNode fn(node);
    const double s = fn.findPlug(TRivetLocatorNode::aSize, false).asDouble();
    const MMatrix m = objPath.inclusiveMatrix();
    const MPoint  o(m[3][0], m[3][1], m[3][2]);
    MBoundingBox  box(MPoint(o.x - s, o.y - s, o.z - s), MPoint(o.x + s, o.y + s, o.z + s));

    std::vector<float> seg;
    readSegments(node, seg);
    for (size_t i = 0; i + 2 < seg.size(); i += 3)
        box.expand(MPoint(seg[i], seg[i + 1], seg[i + 2]));
    return box;
}

MUserData* TRivetLocatorOverride::prepareForDraw(const MDagPath& objPath, const MDagPath&,
                                                 const MHWRender::MFrameContext&, MUserData* oldData)
{
    TRivetLocatorData* dd = oldData ? static_cast<TRivetLocatorData*>(oldData) : new TRivetLocatorData();

    const MObject node = objPath.node();
    MFnDependencyNode fn(node);
    readSegments(node, dd->seg);
    dd->size = (float)fn.findPlug(TRivetLocatorNode::aSize, false).asDouble();

    MPlug pCol = fn.findPlug(TRivetLocatorNode::aColor, false);
    dd->color = MColor(pCol.child(0).asFloat(), pCol.child(1).asFloat(), pCol.child(2).asFloat(), 1.f);
    // Selected handle: use the Maya selection colour
    const MHWRender::DisplayStatus status = MHWRender::MGeometryUtilities::displayStatus(objPath);
    if (status == MHWRender::kActive || status == MHWRender::kLead || status == MHWRender::kHilite)
        dd->color = MHWRender::MGeometryUtilities::wireframeColor(objPath);

    dd->handle = objPath.inclusiveMatrix();
    return dd;
}

void TRivetLocatorOverride::addUIDrawables(const MDagPath&, MHWRender::MUIDrawManager& dm,
                                           const MHWRender::MFrameContext&, const MUserData* data)
{
    const TRivetLocatorData* dd = static_cast<const TRivetLocatorData*>(data);
    if (!dd) return;

    // Dotted lines CV -> anchor on the bone (same look as the tSolverDraw rivet lines), not pickable
    {
        MPointArray lines, dots;
        for (size_t i = 0; i + 5 < dd->seg.size(); i += 6)
        {
            const MPoint a(dd->seg[i], dd->seg[i + 1], dd->seg[i + 2]);
            const MPoint b(dd->seg[i + 3], dd->seg[i + 4], dd->seg[i + 5]);
            const MVector d = b - a;
            const double  len = d.length();
            // Dashes: ~0.4 cm period, 3..40 dashes per segment
            int n = (int)(len / 0.4);
            n = std::max(3, std::min(40, n));
            for (int k = 0; k < n; ++k)
            {
                lines.append(a + d * ((double)k / n));
                lines.append(a + d * ((k + 0.5) / n));
            }
            dots.append(b);
        }
        if (lines.length())
        {
            dm.beginDrawable(MHWRender::MUIDrawManager::kNonSelectable);
            dm.setColor(dd->color);
            dm.setLineWidth(1.5f);
            dm.setPointSize(6.f);
            dm.mesh(MHWRender::MUIDrawManager::kLines, lines);
            dm.mesh(MHWRender::MUIDrawManager::kPoints, dots);
            dm.setLineWidth(1.f);
            dm.endDrawable();
        }
    }

    // Marker at the handle: a 3-axis cross in the locator frame (no scale), selectable
    {
        const MMatrix& m = dd->handle;
        const MPoint o(m[3][0], m[3][1], m[3][2]);
        dm.beginDrawable(MHWRender::MUIDrawManager::kSelectable);
        dm.setColor(dd->color);
        dm.setLineWidth(2.f);
        for (int ax = 0; ax < 3; ++ax)
        {
            MVector v(m[ax][0], m[ax][1], m[ax][2]);
            if (v.length() > 1e-12) v.normalize();
            v *= (double)dd->size;
            dm.line(o - v, o + v);
        }
        dm.setLineWidth(1.f);
        dm.endDrawable();
    }
}
