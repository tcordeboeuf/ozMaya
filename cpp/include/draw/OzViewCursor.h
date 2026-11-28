#pragma once

// Mouse cursor in a Maya viewport (Qt of Maya, portable): used by the proximity display and the click picks of the
// solver locators (TSolverDrawOverride, SofaSolverShapeOverride).

#include <maya/M3dView.h>
#include <maya/MPoint.h>
#include <QtGui/QCursor>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cmath>

namespace oz_view_cursor
{

// Cursor in the port pixels of a view (origin bottom left, as M3dView::worldToView); false when it is outside the view
inline bool cursorInView(M3dView& view, double& x, double& y)
{
    QWidget* widget = view.widget();
    if (!widget || widget->width() <= 0 || widget->height() <= 0) return false;
    const QPoint p = widget->mapFromGlobal(QCursor::pos());
    const double pw = view.portWidth(), ph = view.portHeight();   // widget (logical) -> port pixels (display scaling)
    x = p.x() * pw / widget->width();
    y = ph - p.y() * ph / widget->height();
    return x >= 0.0 && y >= 0.0 && x <= pw && y <= ph;
}

// True when the cursor, in the active view, is within the screen radius of a marker: the projected distance from its
// world centre to a world point of its edge (6 px at least)
inline bool cursorNear(const MPoint& center, const MPoint& edge)
{
    M3dView view = M3dView::active3dView();
    double cx, cy;
    short px, py, ex, ey;
    if (!cursorInView(view, cx, cy) || !view.worldToView(center, px, py) || !view.worldToView(edge, ex, ey)) return false;
    const double r = std::hypot((double)(ex - px), (double)(ey - py));
    return std::hypot(cx - px, cy - py) <= std::max(r, 6.0);
}

} // namespace oz_view_cursor
