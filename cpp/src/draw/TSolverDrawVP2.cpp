#include "TSolverDrawVP2.h"
#include "OzStrokeText.h"

#include <maya/MColor.h>
#include <maya/MColorArray.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MVector.h>

#include <string>
#include <vector>

namespace
{
    // World cm -> the space the drawables are drawn in (TSolverDrawData::drawSpace): no-op without one
    void toDrawSpace(MPointArray& pts, const TSolverDrawData& dd)
    {
        if (!dd.hasDrawSpace) return;
        for (unsigned int i = 0; i < pts.length(); ++i) pts[i] = pts[i] * dd.worldToDraw;
    }

    // A drawable of the draw: depth tested as the meshes of the scene (hidden behind them)
    void beginDrawable(MHWRender::MUIDrawManager& dm, MHWRender::MUIDrawManager::Selectability s, const TSolverDrawData& dd)
    {
        dm.beginDrawable(s);
        if (dd.hasDepthPriority) dm.setDepthPriority(dd.depthPriority);
    }

    void endDrawable(MHWRender::MUIDrawManager& dm, const TSolverDrawData&)
    {
        dm.endDrawable();
    }

    // One primitive of a drawable. With tSolverDraw.drawInFront the lines and points are drawn over the meshes
    // (MUIDrawManager x-ray), the filled triangles (bones) stay depth tested: the meshes remain visible between the lines.
    void primitive(MHWRender::MUIDrawManager& dm, const TSolverDrawData& dd, MHWRender::MUIDrawManager::Primitive mode,
                   const MPointArray& pts, const MColorArray* cols = nullptr)
    {
        const bool xray = dd.inFront && mode != MHWRender::MUIDrawManager::kTriangles;
        if (xray) dm.beginDrawInXray();
        dm.mesh(mode, pts, nullptr, cols);
        if (xray) dm.endDrawInXray();
    }

    // OzDrawRenderer on the MUIDrawManager, inside the drawable opened by addUIDrawables
    class Vp2Renderer : public OzDrawRenderer
    {
    public:
        Vp2Renderer(MHWRender::MUIDrawManager& dm, const TSolverDrawData& dd) : m_dm(dm), m_dd(dd) {}

        void setSelectable(bool selectable) override
        {
            endDrawable(m_dm, m_dd);
            beginDrawable(m_dm, selectable ? MHWRender::MUIDrawManager::kSelectable
                                           : MHWRender::MUIDrawManager::kNonSelectable, m_dd);
        }

        void setColor(const OzRgba& c) override { m_dm.setColor(MColor(c.r, c.g, c.b, c.a)); }
        void setLineWidth(float width) override { m_dm.setLineWidth(width); }
        void setPointSize(float size) override { m_dm.setPointSize(size); }

        void mesh(OzPrim prim, const double* xyz, size_t nPoints, const OzRgba* perPointColors) override
        {
            const MHWRender::MUIDrawManager::Primitive mode =
                prim == OzPrim::Lines  ? MHWRender::MUIDrawManager::kLines
              : prim == OzPrim::Points ? MHWRender::MUIDrawManager::kPoints
                                       : MHWRender::MUIDrawManager::kTriangles;
            MPointArray pts;
            pts.setLength((unsigned)nPoints);
            for (size_t i = 0; i < nPoints; ++i)
                pts[(unsigned)i] = MPoint(xyz[i * 3], xyz[i * 3 + 1], xyz[i * 3 + 2]);
            toDrawSpace(pts, m_dd);
            if (!perPointColors)
            {
                primitive(m_dm, m_dd, mode, pts);
                return;
            }
            MColorArray cols;
            cols.setLength((unsigned)nPoints);
            for (size_t i = 0; i < nPoints; ++i)
            {
                const OzRgba& c = perPointColors[i];
                cols[(unsigned)i] = MColor(c.r, c.g, c.b, c.a);
            }
            primitive(m_dm, m_dd, mode, pts, &cols);
        }

    private:
        MHWRender::MUIDrawManager& m_dm;
        const TSolverDrawData&     m_dd;
    };
}

void oz_draw_vp2::addUIDrawables(MHWRender::MUIDrawManager& dm, const TSolverDrawData& dd)
{
    const float th = dd.style.thickness;   // tSolverDraw.drawThickness

    // --- Eye on the ground in the corner X = 1, Z = 1 of the solver (its units: follows the scale): the selectable handle
    //     of the draw (the click selects the tSolverDraw itself, plugin_main). The solver axes are drawn by the solver
    //     shape (SofaSolverShapeOverride): a click on them selects the solver transform ---
    {
        MPointArray eye;
        oz_stroke_text::appendDrawMarker(eye, dd.solverMatrix);
        toDrawSpace(eye, dd);
        beginDrawable(dm, MHWRender::MUIDrawManager::kSelectable, dd);
        dm.setColor(dd.labelColor);
        dm.setLineWidth(2.f * th);
        primitive(dm, dd, MHWRender::MUIDrawManager::kLines, eye);
        endDrawable(dm, dd);
    }

    // The FEM draw itself is not selectable, except the attachments (a click selects the tAttachment)
    beginDrawable(dm, MHWRender::MUIDrawManager::kNonSelectable, dd);

    // --- tRivetToBone without locator (old scenes): dotted line CV -> anchor on the bone, point on the anchor.
    //     Always visible (showRivets only) ---
    if (dd.showRivets && !dd.rivets.empty())
    {
        MPointArray lines, dots;
        for (const auto& rd : dd.rivets)
        {
            for (size_t i = 0; i + 5 < rd.seg.size(); i += 6)
            {
                const MPoint a(rd.seg[i], rd.seg[i + 1], rd.seg[i + 2]);
                const MPoint b(rd.seg[i + 3], rd.seg[i + 4], rd.seg[i + 5]);
                const MVector d = b - a;
                const double  len = d.length();
                // Dashes: ~0.4 cm period, 3..40 dashes per segment
                int n = (int)(len / 0.4);
                if (n < 3) n = 3;
                if (n > 40) n = 40;
                for (int k = 0; k < n; ++k)
                {
                    lines.append(a + d * ((double)k / n));
                    lines.append(a + d * ((k + 0.5) / n));
                }
                dots.append(b);
            }
        }
        if (lines.length())
        {
            dm.setColor(dd.rivetColor);
            dm.setLineWidth(1.5f * th);
            dm.setPointSize(6.f * th);
            toDrawSpace(lines, dd);
            toDrawSpace(dots, dd);
            primitive(dm, dd, MHWRender::MUIDrawManager::kLines, lines);
            primitive(dm, dd, MHWRender::MUIDrawManager::kPoints, dots);
            dm.setLineWidth(1.f * th);
        }
    }

    // --- Maps of the Oz Editor (tSolverDraw.mapHighlight): the vertices of value > 0, in the tint x their value, drawn over the meshes
    //     (a muscle is often inside another body) ---
    if (!dd.mapPoints.empty())
    {
        MPointArray pts;
        MColorArray cols;
        pts.setLength((unsigned int)dd.mapPoints.size());
        cols.setLength((unsigned int)dd.mapColors.size());
        for (size_t i = 0; i < dd.mapPoints.size(); ++i)
        {
            pts[(unsigned int)i] = dd.mapPoints[i];
            cols[(unsigned int)i] = dd.mapColors[i];
        }
        toDrawSpace(pts, dd);
        dm.setPointSize(3.f * th);
        dm.beginDrawInXray();
        dm.mesh(MHWRender::MUIDrawManager::kPoints, pts, nullptr, &cols);
        dm.endDrawInXray();
    }

    // --- 1 to 5: tets, cut edges, bones, attachments, collisions, fibers (stops at the "not valid" and "nothing
    //     selected" gates) ---
    const OzDrawSelection sel{dd.showAll, dd.selectedTransforms, dd.selectedNodes, dd.attachShown};
    Vp2Renderer renderer(dm, dd);
    oz_draw::walk(dd.draw, dd.style, sel, renderer);
    endDrawable(dm, dd);
}
