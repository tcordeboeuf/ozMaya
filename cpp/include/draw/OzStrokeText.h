#pragma once

// Ground markers of the solver locators, drawn with line strokes flat on the ground plane (XZ) of the solver transform,
// in its units (they follow its scale): RUNUP text under the end of the X axis, cache floppy disk beside the end of the
// Z axis, draw eye in the corner X = 1, Z = 1, P of the solver shape next to the origin (layout at the end).
// Read from +Z: the "up" of a marker is -Z. Selectable like any drawn line.

#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MMatrix.h>

#include <cmath>

namespace oz_stroke_text
{

static const double kPi = 3.14159265358979323846;

// Segments (u0, v0, u1, v1) of a letter in a 0.6 x 1 cell, v up
struct Glyph { char c; const float (*seg)[4]; int n; };

static const float kN[][4] = {{0,0,0,1}, {0,1,0.6f,0}, {0.6f,0,0.6f,1}};
static const float kP[][4] = {{0,0,0,1}, {0,1,0.45f,1}, {0.45f,1,0.6f,0.85f}, {0.6f,0.85f,0.6f,0.65f},
                              {0.6f,0.65f,0.45f,0.5f}, {0.45f,0.5f,0,0.5f}};
static const float kR[][4] = {{0,0,0,1}, {0,1,0.45f,1}, {0.45f,1,0.6f,0.85f}, {0.6f,0.85f,0.6f,0.65f},
                              {0.6f,0.65f,0.45f,0.5f}, {0.45f,0.5f,0,0.5f}, {0.25f,0.5f,0.6f,0}};
static const float kU[][4] = {{0,1,0,0.15f}, {0,0.15f,0.15f,0}, {0.15f,0,0.45f,0}, {0.45f,0,0.6f,0.15f}, {0.6f,0.15f,0.6f,1}};

static const float kA[][4] = {{0,0,0.3f,1}, {0.3f,1,0.6f,0}, {0.12f,0.4f,0.48f,0.4f}};

static const Glyph kGlyphs[] = {{'A', kA, 3}, {'N', kN, 3}, {'P', kP, 6}, {'R', kR, 7}, {'U', kU, 5}};

// Point of the ground at (u, v) around the centre (cx, cz), solver units: u along X, v up (-Z)
inline MPoint groundPoint(const MMatrix& m, double cx, double cz, double u, double v)
{
    return MPoint(cx + u, 0.0, cz - v) * m;
}

inline void segment(MPointArray& lines, const MMatrix& m, double cx, double cz, double u0, double v0, double u1, double v1)
{
    lines.append(groundPoint(m, cx, cz, u0, v0));
    lines.append(groundPoint(m, cx, cz, u1, v1));
}

// Closed polyline of the ellipse (radii ru, rv) centred on (u, v), from angle a0 to a1
inline void arc(MPointArray& lines, const MMatrix& m, double cx, double cz, double u, double v, double ru, double rv,
                double a0, double a1, int n)
{
    for (int k = 0; k < n; ++k)
    {
        const double t0 = a0 + (a1 - a0) * k / n, t1 = a0 + (a1 - a0) * (k + 1) / n;
        segment(lines, m, cx, cz, u + ru * std::cos(t0), v + rv * std::sin(t0), u + ru * std::cos(t1), v + rv * std::sin(t1));
    }
}

// Width of an upper case text of `height` (0.6 x height letters, 0.85 x height advance)
inline double textWidth(const char* text, double height)
{
    int n = 0;
    for (const char* p = text; *p; ++p) ++n;
    return n > 0 ? n * 0.85 * height - 0.25 * height : 0.0;
}

// Upper case text (letters of kGlyphs) centred on (cx, cz), letters `height` high
inline void appendText(MPointArray& lines, const char* text, const MMatrix& m, double cx, double cz, double height)
{
    const double advance = 0.85 * height;
    const double u0 = -0.5 * textWidth(text, height), v0 = -0.5 * height;
    int c = 0;
    for (const char* p = text; *p; ++p, ++c)
        for (const Glyph& g : kGlyphs)
        {
            if (g.c != *p) continue;
            const double cu = u0 + c * advance;
            for (int s = 0; s < g.n; ++s)
                segment(lines, m, cx, cz, cu + g.seg[s][0] * height, v0 + g.seg[s][1] * height,
                        cu + g.seg[s][2] * height, v0 + g.seg[s][3] * height);
            break;
        }
}

// Eye `width` wide centred on (cx, cz): almond outline, iris and pupil
inline void appendEye(MPointArray& lines, const MMatrix& m, double cx, double cz, double width)
{
    const double w = 0.5 * width;
    const int n = 12;
    for (int k = 0; k < n; ++k)   // upper and lower lids: v = +-0.55 w sin(pi t)
    {
        const double t0 = (double)k / n, t1 = (double)(k + 1) / n;
        const double u0 = -w + 2.0 * w * t0, u1 = -w + 2.0 * w * t1;
        const double h0 = 0.55 * w * std::sin(kPi * t0), h1 = 0.55 * w * std::sin(kPi * t1);
        segment(lines, m, cx, cz, u0, h0, u1, h1);
        segment(lines, m, cx, cz, u0, -h0, u1, -h1);
    }
    arc(lines, m, cx, cz, 0.0, 0.0, 0.32 * w, 0.32 * w, 0.0, 2.0 * kPi, 16);
    arc(lines, m, cx, cz, 0.0, 0.0, 0.12 * w, 0.12 * w, 0.0, 2.0 * kPi, 10);
}

// Floppy disk `width` wide centred on (cx, cz): body with a cut corner, metal shutter at the top, label at the bottom
inline void appendFloppy(MPointArray& lines, const MMatrix& m, double cx, double cz, double width)
{
    const double w = 0.5 * width, cut = 0.3 * w;
    const double body[][2] = {{-w, -w}, {w, -w}, {w, w - cut}, {w - cut, w}, {-w, w}, {-w, -w}};
    for (int k = 0; k < 5; ++k) segment(lines, m, cx, cz, body[k][0], body[k][1], body[k + 1][0], body[k + 1][1]);
    const double shutter[][2] = {{-0.5 * w, w}, {-0.5 * w, 0.35 * w}, {0.45 * w, 0.35 * w}, {0.45 * w, w}};
    for (int k = 0; k < 3; ++k)
        segment(lines, m, cx, cz, shutter[k][0], shutter[k][1], shutter[k + 1][0], shutter[k + 1][1]);
    segment(lines, m, cx, cz, 0.15 * w, 0.85 * w, 0.15 * w, 0.5 * w);   // shutter slot
    segment(lines, m, cx, cz, 0.3 * w, 0.85 * w, 0.3 * w, 0.5 * w);
    const double label[][2] = {{-0.7 * w, -w}, {-0.7 * w, -0.15 * w}, {0.7 * w, -0.15 * w}, {0.7 * w, -w}};
    for (int k = 0; k < 3; ++k) segment(lines, m, cx, cz, label[k][0], label[k][1], label[k + 1][0], label[k + 1][1]);
}

// ---- Layout of the solver markers (solver units, ground XZ), clear of the axes drawn from the origin to 1 ----
static const double kTextHeight = 0.1;   // RUNUP, P
static const double kIconWidth  = 0.2;   // floppy disk, eye

// P of the solver shape (its properties) next to the origin, between the X and Z axes
static const double kSolverMarkerU = 0.07, kSolverMarkerZ = 0.08;

// RUNUP under the X axis (+Z side), on the row of the P (its top edge on the top edge of the P), its end on the end of
// the axis (X = 1)
inline void appendRunupMarker(MPointArray& lines, const MMatrix& m, double size)
{
    const double h = kTextHeight * size;
    const double top = kSolverMarkerZ - 0.5 * kTextHeight;
    appendText(lines, "RUNUP", m, 1.0 - 0.5 * textWidth("RUNUP", h), top + 0.5 * h, h);
}

// A of the override controller (tOverrideController), on the row of RUNUP, left of it (RUNUP starts at X = 0.6)
inline void appendOverrideControllerMarker(MPointArray& lines, const MMatrix& m, double size)
{
    const double h = 1.4 * kTextHeight * size;
    appendText(lines, "A", m, 0.5, kSolverMarkerZ, h);
}

// Floppy disk beside the Z axis (+X side), on the column of the P (its left edge on the left edge of the P), its end on
// the end of the axis (Z = 1)
inline void appendCacheMarker(MPointArray& lines, const MMatrix& m)
{
    const double left = kSolverMarkerU - 0.5 * 0.6 * kTextHeight;
    appendFloppy(lines, m, left + 0.5 * kIconWidth, 1.0 - 0.5 * kIconWidth, kIconWidth);
}

// Eye in the corner X = 1, Z = 1
inline void appendDrawMarker(MPointArray& lines, const MMatrix& m)
{
    appendEye(lines, m, 1.0 - 0.5 * kIconWidth, 1.0 - 0.5 * kIconWidth, kIconWidth);
}

inline void appendSolverMarker(MPointArray& lines, const MMatrix& m)
{
    appendText(lines, "P", m, kSolverMarkerU, kSolverMarkerZ, kTextHeight);
}
inline MPoint solverMarkerCenter(const MMatrix& m) { return groundPoint(m, kSolverMarkerU, kSolverMarkerZ, 0.0, 0.0); }
inline MPoint solverMarkerEdge(const MMatrix& m)   { return groundPoint(m, kSolverMarkerU, kSolverMarkerZ, 0.0, 0.5 * kTextHeight); }

} // namespace oz_stroke_text
