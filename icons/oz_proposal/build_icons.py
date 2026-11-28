"""Oz icon set proposal: writes the SVG sources and renders the PNGs.

Run with mayapy (QtSvg is needed for the PNG step):
    mayapy build_icons.py

Node icons: 48-unit grid, one ink outline, flat fills with one shade, colour by family.
Tool badges (fat / cut menu): 32-unit rounded badge in the family colour, white pictogram.
The SOFA logo (sofaSolverShape*.png) is not redrawn: it is copied unchanged.
"""
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC_ICONS = os.path.dirname(HERE)
SVG_DIR = os.path.join(HERE, "svg")
PNG_DIR = os.path.join(HERE, "png")

INK = "#1E2230"
W = 2.6

# Families: (base, light, dark)
TISSUE = ("#F26B6B", "#F9A5A2", "#D9484E")
TENDON = ("#FBE3C0", "#FFF3E0", "#EBC48C")
FAT = ("#FFC765", "#FFE3A8", "#F0A93A")
CLOTH = ("#C77A48", "#E3A57A", "#A35C30")
SOLVER = ("#5B8DEF", "#AFC8FF", "#3E6FD6")
GEOM = ("#B07FE6", "#DCC4F7", "#9160CF")
LINK = ("#2FB8A6", "#A3E9DE", "#1F9585")
ACCENT = ("#FFD54A", "#FFE88F", "#F5B820")
GREEN = ("#5CCB6E", "#B6EFC0", "#3FAF55")
PINK = ("#F58BA6", "#FBC0CF", "#E0607F")
STEEL = ("#DDE3EA", "#F4F6F9", "#8A98A8")
DRIVER = ("#FF9F45", "#FFD0A1", "#E07B1F")
CUT = ("#F08A3C", "#FFC9A0", "#C9661F")

BADGE = {
    "cut": "#F08A3C",
    "target": "#2AA79A",
    "paint": "#9466DB",
    "volume": "#4DB363",
}


# ---------------------------------------------------------------- helpers

def svg48(body, defs=""):
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48" width="512" height="512">'
            '<defs>%s</defs>'
            '<g stroke-linecap="round" stroke-linejoin="round">%s</g></svg>' % (defs, body))


def shape(elem, fill, stroke=INK, sw=W, extra=""):
    """Closed shape with the ink outline."""
    return elem.replace("/>", ' fill="%s" stroke="%s" stroke-width="%s" %s/>' % (fill, stroke, sw, extra), 1)


def line(d, color=INK, sw=W, extra=""):
    return '<path d="%s" fill="none" stroke="%s" stroke-width="%s" %s/>' % (d, color, sw, extra)


def union(parts, fill):
    """Several pieces drawn as one silhouette: ink underlay, then the fills on top.
    parts: list of (elem, line_width) — line_width None for an area, else the stroke width of a line piece."""
    under, top = [], []
    for elem, lw in parts:
        if lw is None:
            under.append(elem.replace("/>", ' fill="%s" stroke="%s" stroke-width="%s"/>' % (INK, INK, 2 * W), 1))
            top.append(elem.replace("/>", ' fill="%s" stroke="none"/>' % fill, 1))
        else:
            under.append(elem.replace("/>", ' fill="none" stroke="%s" stroke-width="%s"/>' % (INK, lw + 2 * W), 1))
            top.append(elem.replace("/>", ' fill="none" stroke="%s" stroke-width="%s"/>' % (fill, lw), 1))
    return "".join(under) + "".join(top)


def ring(d, width, color, extra=""):
    """Thick coloured band with an ink border on both sides."""
    return (line(d, INK, width + 2 * W, extra) + line(d, color, width, extra))


def muscle(cx, cy, scale, angle, colors=TISSUE, tendon=True):
    """Fusiform muscle belly along the local x axis, tendons at both ends."""
    base, light, dark = colors
    g = []
    if tendon:
        for sx in (-1, 1):
            g.append(shape('<rect x="%s" y="-3.6" width="7" height="7.2" rx="1.6"/>' % (-3.5 + sx * 15.5),
                           TENDON[0]))
            g.append(line("M%s -2.4 V2.4" % (sx * 14.2 + (-1.8 if sx > 0 else 1.8) * 0), TENDON[2], 1.6))
    g.append(shape('<path d="M-13 0 C-8 -10 8 -10 13 0 C8 10 -8 10 -13 0 Z"/>', base))
    g.append(line("M-10 -1.5 C-5 -6.5 5 -6.5 10 -1.5", light, 2.2))
    g.append(line("M-9 2.5 C-4 6 4 6 9 2.5", dark, 1.8))
    g.append(line("M-11 0.5 C-5 -2 5 -2 11 0.5", dark, 1.8))
    return '<g transform="translate(%s %s) rotate(%s) scale(%s)">%s</g>' % (cx, cy, angle, scale, "".join(g))


def tet(colors, hidden=True):
    base, light, dark = colors
    a, b, c, d = (24, 4), (5, 38), (27, 44), (43, 32)
    g = []
    g.append(shape('<path d="M%s %s L%s %s L%s %s Z"/>' % (a + b + c), base))
    g.append(shape('<path d="M%s %s L%s %s L%s %s Z"/>' % (a + c + d), light))
    g.append(line("M23 9 L9 35", light, 2))
    if hidden:
        g.append(line("M%s %s L%s %s" % (b + d), INK, W, 'stroke-dasharray="3.2 3.6"'))
    return "".join(g)


def arrow_head(x, y, angle, size=4.2):
    return line("M%s %s L0 0 L%s %s" % (-size, -size, -size, size), INK, W,
                'transform="translate(%s %s) rotate(%s)"' % (x, y, angle))


# ---------------------------------------------------------------- node icons (48 grid)

def i_tissue():
    return svg48(muscle(24, 24, 1.15, -45))


def i_subtissue():
    body = muscle(24, 24, 1.15, -45)
    inner = ('<g transform="translate(24 24) rotate(-45) scale(1.15)">'
             + shape('<path d="M-9 -2.6 C-5 -7 5 -7 9 -2.6 C5 0.4 -5 0.4 -9 -2.6 Z"/>', PINK[1], INK, 1.8)
             + shape('<path d="M-9 2.8 C-5 -0.6 5 -0.6 9 2.8 C5 6.8 -5 6.8 -9 2.8 Z"/>', PINK[1], INK, 1.8)
             + '</g>')
    return svg48(body + inner)


def i_bone():
    base, light, dark = TENDON
    parts = [('<path d="M11 37 L37 11"/>', 8.5),
             ('<circle cx="7" cy="34.5" r="5"/>', None), ('<circle cx="13.5" cy="41" r="5"/>', None),
             ('<circle cx="34.5" cy="7" r="5"/>', None), ('<circle cx="41" cy="13.5" r="5"/>', None)]
    g = union(parts, base)
    g += line("M15.5 37.5 L37.5 15.5", dark, 2.4)
    g += line("M9.5 42.5 C11.5 44 14.5 44 16.5 42", dark, 2.2)
    g += line("M42.5 9.5 C44 11.5 44 14.5 42 16.5", dark, 2.2)
    g += '<circle cx="33.5" cy="6.5" r="1.3" fill="%s"/><circle cx="12" cy="40.5" r="1.3" fill="%s"/>' % (INK, INK)
    return svg48(g)


def i_attachment():
    link = '<rect x="-14" y="-8" width="28" height="16" rx="8"/>'

    def ring_rect(color, cx, cy):
        r = '<g transform="translate(%s %s) rotate(-45)">' % (cx, cy)
        r += link.replace("/>", ' fill="none" stroke="%s" stroke-width="%s"/>' % (INK, 4.6 + 2 * W))
        r += link.replace("/>", ' fill="none" stroke="%s" stroke-width="4.6"/>' % color)
        return r + "</g>"

    g = ring_rect(ACCENT[0], 16.93, 31.07) + ring_rect(SOLVER[1], 31.07, 16.93)
    g += line("M8 8 L12 12 M4 17 H9 M17 4 V9", INK, W)
    g += line("M40 40 L36 36 M44 31 H39 M31 44 V39", INK, W)
    return svg48(g)


def i_solver_transform():
    t, ur, lr, bt, ll, ul, c = (24, 15), (33.5, 20.5), (33.5, 31.5), (24, 37), (14.5, 31.5), (14.5, 20.5), (24, 26)
    g = line("M24 15 V4.5", INK, W) + arrow_head(24, 4.5, -90)
    g += line("M14.5 31.5 L5 37", INK, W) + arrow_head(5, 37, 150)
    g += line("M33.5 31.5 L43 37", INK, W) + arrow_head(43, 37, 30)
    g += shape('<path d="M%s %s L%s %s L%s %s L%s %s Z"/>' % (t + ur + c + ul), SOLVER[0])
    g += shape('<path d="M%s %s L%s %s L%s %s L%s %s Z"/>' % (ul + c + bt + ll), GREEN[0])
    g += shape('<path d="M%s %s L%s %s L%s %s L%s %s Z"/>' % (c + ur + lr + bt), TISSUE[0])
    return svg48(g)


def i_solver_draw():
    g = union([('<path d="M27 27 L41 41"/>', 7)], CLOTH[0])
    g += line("M31 31 L33.5 33.5 M35.5 35.5 L38 38", CLOTH[2], 7, 'stroke-linecap="butt"')
    g += shape('<path d="M5 5 C13 7 23 9 26 17 C27.5 21.5 21.5 27.5 17 26 C9 23 7 13 5 5 Z"/>', ACCENT[0])
    g += line("M10 10 C12 16 15 20 19 21.5", ACCENT[2], 2.2)
    g += shape('<rect x="-3.6" y="-2.6" width="7.2" height="5.2" rx="1"/>', STEEL[2], INK, W,
               'transform="translate(25.5 25.5) rotate(45)"')
    return svg48(g)


def i_runup():
    # stopwatch: the time the solver takes to come up to speed before the start frame
    g = shape('<rect x="20.5" y="3.5" width="7" height="4.5" rx="1.5"/>', SOLVER[0])
    g += line("M24 8 V11.5", INK, W)
    g += shape('<rect x="-2.6" y="-21.5" width="5.2" height="4.5" rx="1.5"/>', SOLVER[0], INK, W,
               'transform="translate(24 28) rotate(45)"')
    g += shape('<circle cx="24" cy="28" r="16"/>', STEEL[1])
    g += '<path d="M24 28 L24 16 A12 12 0 0 1 34.39 34 Z" fill="%s"/>' % SOLVER[1]
    g += line("M24 14.5 V17 M37.5 28 H35 M24 41.5 V39 M10.5 28 H13", INK, 2.2)
    g += line("M24 28 L33 33.2", INK, 3)
    g += shape('<circle cx="24" cy="28" r="3"/>', ACCENT[0], INK, 2.2)
    return svg48(g)


def i_cache():
    base, light, dark = PINK
    left = [('<circle cx="13" cy="17" r="7"/>', None), ('<circle cx="9.5" cy="26" r="6"/>', None),
            ('<circle cx="13" cy="35" r="7"/>', None), ('<rect x="13" y="12" width="9" height="29" rx="2"/>', None)]
    right = [('<circle cx="33" cy="20" r="6"/>', None), ('<circle cx="37.5" cy="28" r="6"/>', None),
             ('<circle cx="33" cy="36" r="7"/>', None), ('<rect x="26" y="15" width="9" height="26" rx="2"/>', None)]
    g = union(left, base) + union(right, base)
    g += line("M14 22 C17 22 18 25 17 27 M10 31 C13 30 15 32 15 34 M18 37 C17 35 19 33 21 34", dark, 2.2)
    g += line("M31 26 C34 25 36 27 35 30 M31 35 C34 34 35 37 34 39", dark, 2.2)
    g += line("M31 20 C33 19 35 20 35.5 22", dark, 2.2)
    return svg48('<g transform="translate(0 -2)">%s</g>' % g)


def i_cloth():
    hide = ("M16 5 H32 C32 11 36 13 42 11 L44.5 17.5 C38.5 21.5 38.5 29.5 44.5 33.5 L42 40 C36 38 32 40 31 44.5 "
            "H17 C16 40 12 38 6 40 L3.5 33.5 C9.5 29.5 9.5 21.5 3.5 17.5 L6 11 C12 13 16 11 16 5 Z")
    g = shape('<path d="%s"/>' % hide, CLOTH[0])
    g += line("M35 15 C33 22 33 30 37 37", CLOTH[2], 2.4)
    g += line(hide, INK, 2, 'transform="translate(24 25) scale(0.68) translate(-24 -25)" stroke-dasharray="4 4.5"')
    return svg48(g)


def i_fat():
    drop = "M24 3.5 C30 12.5 39.5 20.5 39.5 30 A15.5 15.5 0 0 1 8.5 30 C8.5 20.5 18 12.5 24 3.5 Z"
    g = shape('<path d="%s"/>' % drop, FAT[0])
    g += line("M34.5 27 C35.5 33 32 38.5 27 40", FAT[2], 2.6)
    for cx, cy, r in ((18.5, 28, 4.2), (27.5, 25.5, 3.4), (22.5, 36, 3.6)):
        g += shape('<circle cx="%s" cy="%s" r="%s"/>' % (cx, cy, r), FAT[1], INK, 2)
    return svg48(g)


def i_fat_project():
    skin = "#FBD3A8"
    torso = "M12.5 5 C13.5 11 10.5 15 11.5 21 C9.5 29 10 37 12 44 H36 C38 37 38.5 29 36.5 21 C37.5 15 34.5 11 35.5 5 Z"
    g = shape('<path d="%s"/>' % torso, skin)
    g += shape('<path d="M10.6 25 C19 27.5 29 27.5 37.4 25 L37.9 33 C31.5 34 27 38 24 42 C21 38 16.5 34 10.1 33 Z"/>',
               PINK[0])
    g += line("M17 6 C16 16 15.5 30 17.5 43 M31 6 C32 16 32.5 30 30.5 43", INK, 2, 'stroke-dasharray="0.1 4.2"')
    g += '<rect x="22.8" y="15" width="2.4" height="3.4" rx="1" fill="%s"/>' % INK
    g += line("M2 12 H8", INK, W) + arrow_head(8, 12, 0, 3.4)
    g += line("M46 12 H40", INK, W) + arrow_head(40, 12, 180, 3.4)
    return svg48(g)


def i_fiber():
    # fibers run tendon to tendon through the belly; the bolt is the excitation that contracts them
    base, light, dark = TISSUE
    m = '<g transform="translate(25 25) rotate(-45) scale(1.1)">'
    for sx in (-1, 1):
        m += shape('<rect x="%s" y="-3.6" width="7" height="7.2" rx="1.6"/>' % (-3.5 + sx * 15.5), TENDON[0])
    m += shape('<path d="M-13 0 C-8 -10 8 -10 13 0 C8 10 -8 10 -13 0 Z"/>', light)
    m += line("M-13 0 C-7 -6.5 7 -6.5 13 0 M-13 0 C-7 6.5 7 6.5 13 0 M-13 0 C-7 -2.5 7 -2.5 13 0 "
              "M-13 0 C-7 2.5 7 2.5 13 0", dark, 2.2)
    m += line("M-13 0 C-8 -10 8 -10 13 0 C8 10 -8 10 -13 0 Z", INK, W)
    m += "</g>"
    bolt = "M0 -9 L-6.5 1.5 H-1 L-3.5 10 L7 -1.5 H1.5 L4.5 -9 Z"
    g = m + shape('<path d="%s"/>' % bolt, ACCENT[0], INK, W, 'transform="translate(11.5 12)"')
    return svg48(g)


def i_embedder():
    octo = "M16 4 H32 L44 16 V32 L32 44 H16 L4 32 V16 Z"
    g = '<path d="%s" fill="%s"/>' % (octo, ACCENT[0])
    g += '<g fill="#F7A23B">'
    g += '<rect x="17" y="17" width="14" height="14"/>'
    g += ('<path d="M4 16 L16 4 H17 V17 H4 Z"/><path d="M44 16 L32 4 H31 V17 H44 Z"/>'
          '<path d="M4 32 L16 44 H17 V31 H4 Z"/><path d="M44 32 L32 44 H31 V31 H44 Z"/></g>')
    g += line("M17 4 V44 M31 4 V44 M4 17 H44 M4 31 H44", INK, W)
    g += '<path d="%s" fill="none" stroke="%s" stroke-width="%s"/>' % (octo, INK, W)
    return svg48(g)


def i_field_adaptor():
    # small fan blowing to the right
    cx, cy = 18, 24
    blade = "M0 -2 C-4 -6 -4 -14 1 -15.5 C6 -16.5 8 -10 4 -3 Z"
    g = ""
    for angle in (0, 120, 240):
        g += shape('<path d="%s"/>' % blade, SOLVER[1], INK, W, 'transform="translate(%s %s) rotate(%s)"'
                   % (cx, cy, angle))
    for angle in (0, 120, 240):
        g += line("M1 -13 C4 -12 5 -9 3.5 -5", SOLVER[0], 2, 'transform="translate(%s %s) rotate(%s)"'
                  % (cx, cy, angle))
    g += shape('<circle cx="%s" cy="%s" r="4"/>' % (cx, cy), STEEL[2])
    g += line("M35 15 C38 15 40 13 44 14 M36 24 H44 M35 33 C38 33 40 35 44 34", INK, W)
    return svg48(g)


def i_geo():
    g = ring("M24 4.5 L7.2 14.2 V33.8 L24 43.5", 4.2, GEOM[0])
    g += ring("M24 4.5 L40.8 14.2 V33.8 L24 43.5", 4.2, SOLVER[0])
    g += line("M24 4.5 L7.2 14.2 V33.8 L24 43.5", GEOM[0], 4.2)
    return svg48(g)


def i_loa(dashed=False, plus=False):
    g = ring("M10 38 L38 10", 3, LINK[0], 'stroke-dasharray="5 4"' if dashed else "")
    for cx, cy in ((9, 39), (39, 9)):
        g += shape('<rect x="%s" y="%s" width="9" height="9" rx="2"/>' % (cx - 4.5, cy - 4.5), LINK[1])
    if plus:
        g += shape('<circle cx="36" cy="36" r="8"/>', ACCENT[0])
        g += line("M36 31.5 V40.5 M31.5 36 H40.5", INK, W)
    return svg48(g)


def i_material():
    g = shape('<rect x="5" y="12" width="38" height="32" rx="2"/>', ACCENT[0])
    g += '<g stroke="%s" stroke-width="%s">' % (INK, W)
    g += '<path d="M5 12 H43 V31 C34 34 26 29 18 32 C12 34 8 31 5 32 Z" fill="%s"/>' % TISSUE[1]
    g += ('<path d="M5 12 H43 V24 C38 28 36 20 30 22 C24 24 22 28 16 24 C11 21 9 26 5 25 Z" fill="%s"/>'
          % TISSUE[0])
    g += '<path d="M5 12 H43 V16.5 C35 14.5 13 18.5 5 16.5 Z" fill="%s"/>' % TISSUE[1]
    g += "</g>"
    for cx, cy in ((11, 28.5), (23, 27.5), (35, 26.8)):
        g += shape('<ellipse cx="%s" cy="%s" rx="2.2" ry="1.7"/>' % (cx, cy), "#FFFFFF", INK, 1.8)
    g += line("M10 37 H16 M24 36 H30 M17 41 H23 M33 40.5 H38", INK, 2)
    g += line("M10 12 C10 8 8.5 6.5 6 6 M19 12 C19 8 17.5 6.5 15 6 M28 12 C28 8 26.5 6.5 24 6 "
              "M37 12 C37 8 35.5 6.5 33 6", INK, 2)
    g += shape('<rect x="5" y="12" width="38" height="32" rx="2"/>', "none")
    return svg48(g)


def i_rest_shape():
    g = '<circle cx="25" cy="25" r="16" fill="#E9EBF0"/>'
    g += muscle(15, 14, 0.62, -40, TISSUE, False)
    g += muscle(17, 33, 0.62, -40, TISSUE, False)
    g += muscle(33, 30, 0.62, -40, TISSUE, False)
    g += line("M38 6 V12 M35 9 H41", INK, 2.2)
    g += '<circle cx="31" cy="12" r="1.3" fill="%s"/>' % INK
    return svg48(g)


def i_rivet():
    g = '<g transform="translate(31 17) rotate(45)">'
    g += shape('<path d="M-3 2 H3 V26 L0 31 L-3 26 Z"/>', STEEL[0])
    g += line("M3 9 H0.5 M3 14 H0.5 M3 19 H0.5", INK, 1.8)
    g += shape('<rect x="-8.5" y="-1.5" width="17" height="4.5" rx="1.5"/>', CLOTH[1])
    g += shape('<path d="M-6 -1.5 C-6 -10.5 6 -10.5 6 -1.5 Z"/>', CLOTH[0])
    g += shape('<rect x="-2.2" y="-14.5" width="4.4" height="6" rx="2.2"/>', STEEL[0])
    g += "</g>"
    return svg48(g)


def i_set():
    g = '<circle cx="17" cy="24" r="13" fill="%s"/>' % SOLVER[1]
    g += '<circle cx="31" cy="24" r="13" fill="%s"/>' % FAT[0]
    g += '<path d="M24 13.05 A13 13 0 0 1 24 34.95 A13 13 0 0 1 24 13.05 Z" fill="%s"/>' % PINK[0]
    g += '<circle cx="17" cy="24" r="13" fill="none" stroke="%s" stroke-width="%s"/>' % (INK, W)
    g += '<circle cx="31" cy="24" r="13" fill="none" stroke="%s" stroke-width="%s"/>' % (INK, W)
    return svg48(g)


def i_tets():
    return svg48(tet(GEOM))


def i_tets_preview():
    g = tet(GREEN)
    g += line("M24 4 L22 30 M5 38 L22 30 L43 32 M22 30 L27 44", INK, 2, 'stroke-dasharray="2.8 3.2"')
    g += '<circle cx="22" cy="30" r="2" fill="%s"/>' % INK
    return svg48(g)


def i_playback():
    g = shape('<circle cx="24" cy="24" r="20"/>', GREEN[0])
    g += line("M37 12.5 A17 17 0 0 1 12.5 37", GREEN[2], 3.2)
    g += shape('<path d="M19 14.5 V33.5 L35 24 Z"/>', GREEN[1])
    return svg48(g)


def i_fat_seam():
    g = shape('<rect x="4" y="22" width="40" height="20" rx="2"/>', TISSUE[1])
    g += '<path d="M4 34 C14 31 30 37 44 33 V40 C44 41 43 42 42 42 H6 C5 42 4 41 4 40 Z" fill="%s" stroke="%s" ' \
         'stroke-width="%s"/>' % (FAT[0], INK, W)
    g += line("M8 26 H40", INK, W)
    g += line("M12 23.5 L14 28.5 M20 23.5 L22 28.5 M28 23.5 L30 28.5 M36 23.5 L38 28.5", INK, 2)
    g += '<g transform="translate(30 14) rotate(-35)">'
    g += shape('<path d="M-14 -2 H2 V2 H-12 C-14 2 -15 0 -14 -2 Z"/>', STEEL[0])
    g += shape('<rect x="2" y="-2.6" width="14" height="5.2" rx="2"/>', CLOTH[0])
    g += "</g>"
    return svg48(g)


def i_globals():
    # gear: scene-wide settings
    import math
    cx, cy, r_out, r_in, teeth = 24, 24, 19, 14.5, 8
    pts = []
    for k in range(teeth):
        a = 2 * math.pi * k / teeth
        for da, r in ((-0.30, r_in), (-0.17, r_out), (0.17, r_out), (0.30, r_in)):
            pts.append("%.2f %.2f" % (cx + r * math.cos(a + da), cy + r * math.sin(a + da)))
    g = shape('<path d="M%s Z"/>' % " L".join(pts), SOLVER[1])
    g += line("M14 20 A10.5 10.5 0 0 1 26 13.6", "#FFFFFF", 2.2, 'stroke-opacity="0.7"')
    g += shape('<circle cx="24" cy="24" r="6"/>', STEEL[0])
    return svg48(g)


def i_attribute_override():
    # mixing faders: each one pushes a value toward its override
    g = ""
    for x, knob in ((12, 30), (24, 14), (36, 23)):
        g += line("M%s 6 V42" % x, INK, 3.4)
        g += line("M%s %s V42" % (x, knob + 4), DRIVER[0], 3.4 - 1.6)
        g += shape('<rect x="%s" y="%s" width="10" height="7" rx="2"/>' % (x - 5, knob), DRIVER[1])
        g += line("M%s %s H%s" % (x - 2.5, knob + 3.5, x + 2.5), INK, 1.8)
    return svg48(g)


def i_override_controller():
    # weight animation: a curve and its keys
    g = shape('<rect x="4" y="6" width="40" height="36" rx="4"/>', STEEL[1])
    g += line("M8 36 C15 36 15 13 24 13 C33 13 33 29 40 29", INK, W)
    for x, y in ((8, 36), (24, 13), (40, 29)):
        g += shape('<rect x="-3.6" y="-3.6" width="7.2" height="7.2" rx="1"/>', DRIVER[0], INK, 2.2,
                   'transform="translate(%s %s) rotate(45)"' % (x, y))
    return svg48(g)


def i_damping_probe():
    # a point pinned on a bone, measuring its own acceleration
    bone = [('<path d="M10 38 H38"/>', 5.5),
            ('<circle cx="7.5" cy="35.5" r="3.6"/>', None), ('<circle cx="7.5" cy="40.5" r="3.6"/>', None),
            ('<circle cx="40.5" cy="35.5" r="3.6"/>', None), ('<circle cx="40.5" cy="40.5" r="3.6"/>', None)]
    g = union(bone, TENDON[0])
    g += line("M29 27 V34.5", INK, W)
    g += line("M5 13 H14 M3 19 H15 M7 25 H16", INK, W)
    g += shape('<circle cx="29" cy="19" r="8"/>', DRIVER[0])
    g += line("M24.5 17 A5 5 0 0 1 28 13.8", "#FFFFFF", 2.2, 'stroke-opacity="0.8"')
    return svg48(g)


def i_collision_map():
    # painted tile: painted vertices take no part in the contacts
    g = shape('<rect x="5" y="5" width="34" height="34" rx="2"/>', "#FFFFFF")
    g += ('<path d="M6.3 22 C12 18 17 26 23 21 C27 18 30 24 30 30 C30 34 28 37.7 26 37.7 H8 C7 37.7 6.3 37 6.3 36 Z" '
          'fill="%s"/>' % TISSUE[1])
    g += line("M13.5 5 V39 M22 5 V39 M30.5 5 V39 M5 13.5 H39 M5 22 H39 M5 30.5 H39", STEEL[2], 1.4)
    g += shape('<rect x="5" y="5" width="34" height="34" rx="2"/>', "none")
    g += shape('<circle cx="36" cy="36" r="8.5"/>', "#FFFFFF")
    g += line("M30 42 L42 30", TISSUE[2], W)
    g += line("M36 27.5 A8.5 8.5 0 1 1 35.99 27.5", INK, W)
    return svg48(g)


def i_cut_plane():
    # a plane through a tissue
    g = muscle(24, 26, 1.1, 0)
    g += shape('<path d="M18 4 L30 10 V44 L18 38 Z"/>', CUT[0], INK, W, 'fill-opacity="0.85"')
    g += line("M21 11 V34", CUT[1], 2.2)
    return svg48(g)


def i_delaunay():
    # triangulation with the empty circumcircle of one triangle
    import math
    p = {"a": (7, 34), "b": (20, 8), "c": (40, 18), "d": (34, 41), "e": (24, 26)}
    tris = (("a", "b", "e", GEOM[1]), ("b", "c", "e", GEOM[0]), ("c", "d", "e", GEOM[1]), ("d", "a", "e", GEOM[0]))
    g = ""
    for i, j, k, color in tris:
        g += shape('<path d="M%s %s L%s %s L%s %s Z"/>' % (p[i] + p[j] + p[k]), color)
    (ax, ay), (bx, by), (cx, cy) = p["b"], p["c"], p["e"]
    dd = 2 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by))
    ux = ((ax ** 2 + ay ** 2) * (by - cy) + (bx ** 2 + by ** 2) * (cy - ay) + (cx ** 2 + cy ** 2) * (ay - by)) / dd
    uy = ((ax ** 2 + ay ** 2) * (cx - bx) + (bx ** 2 + by ** 2) * (ax - cx) + (cx ** 2 + cy ** 2) * (bx - ax)) / dd
    r = math.hypot(ax - ux, ay - uy)
    g += '<circle cx="%.2f" cy="%.2f" r="%.2f" fill="none" stroke="%s" stroke-width="2" stroke-dasharray="3 3"/>' % (
        ux, uy, r, INK)
    for x, y in p.values():
        g += shape('<circle cx="%s" cy="%s" r="2.4"/>' % (x, y), "#FFFFFF", INK, 1.8)
    return svg48(g)


def i_iso_mesh():
    # regular grid: the cells inside the iso contour are kept
    g = shape('<rect x="5" y="5" width="38" height="38" rx="2"/>', "#FFFFFF")
    step = 38 / 5.0
    for i in range(5):
        for j in range(5):
            x, y = 5 + i * step, 5 + j * step
            if (x + step / 2 - 24) ** 2 + (y + step / 2 - 24) ** 2 < 15.5 ** 2:
                g += '<rect x="%.2f" y="%.2f" width="%.2f" height="%.2f" fill="%s"/>' % (x, y, step, step, GEOM[1])
    grid = " ".join("M%.2f 5 V43 M5 %.2f H43" % (5 + k * step, 5 + k * step) for k in range(1, 5))
    g += line(grid, STEEL[2], 1.4)
    g += '<circle cx="24" cy="24" r="15" fill="none" stroke="%s" stroke-width="%s"/>' % (GEOM[2], 3)
    g += shape('<rect x="5" y="5" width="38" height="38" rx="2"/>', "none")
    return svg48(g)


def i_poly_combine():
    # two meshes become one
    g = union([('<rect x="5" y="5" width="23" height="23" rx="3"/>', None),
               ('<rect x="20" y="20" width="23" height="23" rx="3"/>', None)], GEOM[1])
    g += line("M20 28 V20 H28", INK, 2, 'stroke-dasharray="2.5 3"')
    g += line("M9 10 V16", "#FFFFFF", 2.2, 'stroke-opacity="0.8"')
    return svg48(g)


PIECE_L = "M6 12 H24 V20.43 H25.5 A5 5 0 1 1 25.5 27.57 H24 V36 H6 Z"
PIECE_R = "M24 12 H42 V36 H24 V27.57 H25.5 A5 5 0 1 0 25.5 20.43 H24 Z"


def i_part():
    # the source meshes fitted into one combined mesh
    g = shape('<path d="%s"/>' % PIECE_L, FAT[0]) + shape('<path d="%s"/>' % PIECE_R, PINK[1])
    return svg48(g)


def i_split():
    # the combined mesh copied back onto its source meshes
    g = shape('<path d="%s"/>' % PIECE_L, FAT[0], INK, W, 'transform="translate(-3.5 0)"')
    g += shape('<path d="%s"/>' % PIECE_R, PINK[1], INK, W, 'transform="translate(3.5 0)"')
    g += line("M8 42 H16 M40 42 H32", INK, W) + arrow_head(8, 42, 180, 3) + arrow_head(40, 42, 0, 3)
    return svg48(g)


def i_rivet_locator():
    # the handle of a rivet: a locator held above its bone
    bone = [('<path d="M11 40 H37"/>', 5.5),
            ('<circle cx="8.5" cy="37.5" r="3.6"/>', None), ('<circle cx="8.5" cy="42.5" r="3.6"/>', None),
            ('<circle cx="39.5" cy="37.5" r="3.6"/>', None), ('<circle cx="39.5" cy="42.5" r="3.6"/>', None)]
    g = union(bone, TENDON[0])
    g += line("M24 22 V36", INK, 2, 'stroke-dasharray="2.5 3"')
    g += line("M24 5 V25 M12 15 H36 M16 23 L32 7", INK, W)
    g += shape('<circle cx="24" cy="15" r="4"/>', LINK[0])
    return svg48(g)


NODE_ICONS = {
    "femGlobals": i_globals,
    "tAttributeOverride": i_attribute_override,
    "tOverrideController": i_override_controller,
    "tDampingProbe": i_damping_probe,
    "tCollisionMap": i_collision_map,
    "tCutPlane": i_cut_plane,
    "tDelaunayTetMesh": i_delaunay,
    "tIsoMesh": i_iso_mesh,
    "tPolyCombine": i_poly_combine,
    "tPart": i_part,
    "tSplit": i_split,
    "tRivetLocator": i_rivet_locator,
    "tTissue": i_tissue,
    "subTissue": i_subtissue,
    "tBone": i_bone,
    "tAttachment": i_attachment,
    "tSolverTransform": i_solver_transform,
    "tSolverDraw": i_solver_draw,
    "TSolverRunup": i_runup,
    "tCache": i_cache,
    "tCloth": i_cloth,
    "tFat": i_fat,
    "tFatProject": i_fat_project,
    "tFiber": i_fiber,
    "tEmbedder": i_embedder,
    "tFieldAdaptor": i_field_adaptor,
    "tGeo": i_geo,
    "tLineOfAction": lambda: i_loa(),
    "tLineOfActionUtils": lambda: i_loa(True, True),
    "tMaterial": i_material,
    "tRestShape": i_rest_shape,
    "tRivetToBone": i_rivet,
    "tSet": i_set,
    "tTets": i_tets,
    "tTetsPreview": i_tets_preview,
    "interactivePlayback": i_playback,
    "fatSeam": i_fat_seam,
}

# ---------------------------------------------------------------- tool badges (32 grid)

G = 'fill="none" stroke="#FFFFFF" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"'


def badge(family, glyph):
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32" width="32" height="32">'
            '<rect x="1.5" y="1.5" width="29" height="29" rx="7" fill="%s" stroke="%s" stroke-width="1.4"/>'
            '<g %s>%s</g></svg>' % (BADGE[family], INK, G, glyph))


SCISSORS = ('<circle cx="11" cy="22.5" r="3.2"/><circle cx="21" cy="22.5" r="3.2"/>'
            '<path d="M13.2 20.1 L20.5 7.5 M18.8 20.1 L11.5 7.5"/>')
TARGET = '<circle cx="14" cy="18" r="7.5"/><circle cx="14" cy="18" r="2.6"/>'
BOX = '<path d="M7 18 V24.5 H25 V18"/>'
STITCH = '<path d="M6 16 H26"/><path d="M8.5 12.5 L10.5 19.5 M14.5 12.5 L16.5 19.5 M20.5 12.5 L22.5 19.5"/>'
DASH = 'stroke-dasharray="2.6 3"'

TOOL_ICONS = {
    "fatCut": ("cut", SCISSORS),
    "fatCutMenu": ("cut", SCISSORS.replace("cy=\"22.5\"", "cy=\"21\"").replace("20.1", "18.6")
                   + '<path d="M23 26 L25.5 28.5 L28 26" stroke-width="1.8"/>'),
    "fatCutPartial": ("cut", '<path d="M6 16 H15"/><path d="M18.5 16 H26" %s/><path d="M6 12 V20"/>' % DASH),
    "fatCutDelete": ("cut", '<path d="M5 16 H27" %s stroke-opacity="0.55"/>'
                            '<path d="M10.5 10.5 L21.5 21.5 M21.5 10.5 L10.5 21.5" stroke-width="2.6"/>' % DASH),
    "fatCutSelect": ("cut", '<path d="M5 9 H27" %s/>'
                            '<path d="M12 13 V26 L15.3 22.8 L17.8 27.6 L20 26.5 L17.6 21.8 L22 21.8 Z" '
                            'fill="#FFFFFF" stroke-width="1.4"/>' % DASH),
    "fatClipPlane": ("cut", '<path d="M6 21.5 L12 11 H26 L20 21.5 Z"/><path d="M16 4.5 V10 M16 22.5 V27.5"/>'
                            '<path d="M16 12 V20" %s/>' % DASH),
    "fatRegions": ("cut", '<circle cx="16" cy="16" r="9.5"/><path d="M16 16 V6.5 M16 16 L7.8 20.8 M16 16 L24.2 20.8"/>'),
    "fatSeamFixed": ("cut", STITCH),
    "fatSeamOff": ("cut", '<path d="M6 16 H12.5 M19.5 16 H26"/><path d="M8.5 12.5 L10.5 19.5 M21.5 12.5 L23.5 19.5"/>'
                          '<path d="M16 11 V13 M16 19 V21" stroke-width="1.8"/>'),
    "fatSeamSliding": ("cut", '<path d="M6 12 H26"/><path d="M9 9 L10.5 15 M15.25 9 L16.75 15 M21.5 9 L23 15"/>'
                              '<path d="M8 23 H24 M11 20 L8 23 L11 26 M21 20 L24 23 L21 26"/>'),
    "fatBake": ("target", BOX + '<path d="M16 6.5 V19 M11.5 14.5 L16 19 L20.5 14.5"/>'),
    "fatExtract": ("target", BOX + '<path d="M16 19.5 V7 M11.5 11.5 L16 7 L20.5 11.5"/>'),
    "fatProjectMenu": ("target", '<path d="M5.5 25 H26.5"/><path d="M9 7 V19 M16 7 V19 M23 7 V19"/>'
                                 '<path d="M6.5 16.5 L9 19 L11.5 16.5 M13.5 16.5 L16 19 L18.5 16.5 '
                                 'M20.5 16.5 L23 19 L25.5 16.5"/>'),
    "fatSculpt": ("target", '<path d="M5.5 23.5 H10 C12.5 23.5 12 11 16 11 C20 11 19.5 23.5 22 23.5 H26.5"/>'),
    "fatSculptRemove": ("target", '<path d="M5.5 23.5 H10 C12.5 23.5 12 11 16 11 C20 11 19.5 23.5 22 23.5 H26.5" %s/>'
                                  '<path d="M21 8 H27"/>' % DASH),
    "fatTargetAdd": ("target", TARGET + '<path d="M25 5.5 V11.5 M22 8.5 H28"/>'),
    "fatTargetRemove": ("target", TARGET + '<path d="M22 8.5 H28"/>'),
    "fatTargetPrune": ("target", TARGET + '<path d="M22.5 5.5 L27.5 10.5 M27.5 5.5 L22.5 10.5"/>'),
    "fatTargetUnder": ("target", TARGET.replace('cy="18"', 'cy="13"').replace("r=\"7.5\"", "r=\"6.5\"")
                       .replace('cx="14"', 'cx="16"') + '<path d="M6 25.5 H26"/>'),
    "fatPaintDepth": ("paint", '<path d="M6 8 H26 M6 24 H26"/><path d="M16 11 V21 M13 13.5 L16 10.5 L19 13.5 '
                               'M13 18.5 L16 21.5 L19 18.5"/>'),
    "fatPaintOffset": ("paint", '<path d="M6 23 Q16 15 26 23"/><path d="M6 15 Q16 7 26 15" %s/>' % DASH),
    "fatPaintTension": ("paint", '<path d="M4.5 16 H7 L9.5 10.5 L13 21.5 L16.5 10.5 L20 21.5 L23 10.5 L25 16 H27.5"/>'),
    "fatVolume": ("volume", '<path d="M16 5.5 L25.5 10.8 V21.2 L16 26.5 L6.5 21.2 V10.8 Z"/>'
                            '<path d="M6.5 10.8 L16 16 L25.5 10.8 M16 16 V26.5"/>'),
}

UNTOUCHED = ["sofaSolverShape", "sofaSolverShapePreview"]


# ---------------------------------------------------------------- output

def write_svgs():
    os.makedirs(SVG_DIR, exist_ok=True)
    out = {}
    for name, fn in NODE_ICONS.items():
        out[name] = (fn(), 512)
    for name, (family, glyph) in TOOL_ICONS.items():
        out[name] = (badge(family, glyph), 32)
    for name, (svg, size) in out.items():
        with open(os.path.join(SVG_DIR, name + ".svg"), "w") as f:
            f.write(svg)
    return out


def render_pngs(icons):
    from PySide6 import QtCore, QtGui, QtSvg
    app = QtGui.QGuiApplication.instance() or QtGui.QGuiApplication(sys.argv)
    os.makedirs(PNG_DIR, exist_ok=True)
    for name, (svg, size) in icons.items():
        renderer = QtSvg.QSvgRenderer(QtCore.QByteArray(svg.encode("utf-8")))
        image = QtGui.QImage(size, size, QtGui.QImage.Format_ARGB32)
        image.fill(QtCore.Qt.transparent)
        painter = QtGui.QPainter(image)
        painter.setRenderHint(QtGui.QPainter.Antialiasing)
        renderer.render(painter)
        painter.end()
        image.save(os.path.join(PNG_DIR, name + ".png"))
        # node shapes use the same picture for the outliner (out_ prefix)
        if size == 512 and not name.startswith("fat") and name not in ("subTissue", "tLineOfActionUtils",
                                                                       "interactivePlayback"):
            image.save(os.path.join(PNG_DIR, "out_" + name + ".png"))
    for name in UNTOUCHED:
        for prefix in ("", "out_"):
            src = os.path.join(SRC_ICONS, prefix + name + ".png")
            if os.path.exists(src):
                shutil.copy2(src, os.path.join(PNG_DIR, prefix + name + ".png"))


if __name__ == "__main__":
    icons = write_svgs()
    render_pngs(icons)
    print("%d icons -> %s" % (len(icons), HERE))
