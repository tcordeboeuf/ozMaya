// CONTRACT FROZEN
#pragma once

// VP2 rendering of a tSolverDraw: eye marker, rivets, sections 1-5 through oz_draw::walk (OzDrawRenderer.h) on the
// MUIDrawManager, then the projected fat. Kept apart from TSolverDrawOverride.cpp (node reads) so that a test can compile
// it against the devkit headers alone.

#include "TSolverDrawData.h"
#include "OzDrawRenderer.h"

#include <maya/MUIDrawManager.h>

namespace oz_draw_vp2
{
    // Body of TSolverDrawOverride::addUIDrawables
    void addUIDrawables(MHWRender::MUIDrawManager& dm, const TSolverDrawData& dd);
}
