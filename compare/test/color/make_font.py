#!/usr/bin/env python3
# Creates color.ttf, requires fontTools. Usage: make_font.py <output>

import sys
from fontTools.colorLib.builder import buildCOLR, buildCPAL
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen

NAME = "libass Color Test"

PALETTE = [
    (.9, .1, .1, 1),    # 0: opaque
    (.1, .3, .9, .5),   # 1: translucent
    (0, .7, .2, 1),     # 2: opaque
    (0, 0, 0, 0),       # 3: invisible
]

# Bottom to top; 0xFFFF is the text color
LAYERS = {
    "C": [("square", 0), ("circle", 1), ("bar", 0xFFFF)],
    # layers have opposite orientations; shares a color with C
    "D": [("square", 2), ("reversed_circle", 0)],
    # there shouldn't be any trace of the circle
    "E": [("square", 2), ("circle", 3)],
}


def polygon(*points):
    pen = TTGlyphPen(None)
    pen.moveTo(points[0])
    for point in points[1:]:
        pen.lineTo(point)
    pen.closePath()
    return pen.glyph()


def rect(x0, y0, x1, y1):
    return polygon((x0, y0), (x0, y1), (x1, y1), (x1, y0))


def circle(x, y, r, reverse=False):
    # off-curve points only
    k = round(r * (2 ** .5 - 1))
    points = [(x + k, y + r), (x + r, y + k), (x + r, y - k), (x + k, y - r),
              (x - k, y - r), (x - r, y - k), (x - r, y + k), (x - k, y + r)]
    pen = TTGlyphPen(None)
    pen.qCurveTo(*(points[::-1] if reverse else points), None)
    pen.closePath()
    return pen.glyph()


glyphs = {
    ".notdef": rect(50, 0, 450, 700),
    "space": TTGlyphPen(None).glyph(),
    "A": polygon((50, 0), (350, 700), (650, 0), (500, 0), (350, 380), (200, 0)),
    # shown if color glyphs are disabled
    "C": rect(50, 0, 750, 700),
    "D": rect(50, 0, 750, 700),
    "E": rect(50, 0, 750, 700),
    "square": rect(50, 0, 600, 550),
    "circle": circle(500, 430, 270),
    "reversed_circle": circle(500, 430, 270, True),
    "bar": rect(150, 150, 650, 250),
}
advances = {name: 800 for name in glyphs}
advances.update(space=300, A=700)

fb = FontBuilder(1000, isTTF=True)
fb.setupGlyphOrder(list(glyphs))
# fullwidth letters get rotated in vertical layout
fb.setupCharacterMap({ord(c): c for c in "ACDE"} | {ord(" "): "space"} |
                     {ord(c) + 0xFEE0: c for c in "ACDE"})
fb.setupGlyf(glyphs)
glyf = fb.font["glyf"]
fb.setupHorizontalMetrics(
    {name: (advances[name], getattr(glyf[name], "xMin", 0)) for name in glyphs})
fb.setupHorizontalHeader(ascent=800, descent=-200)
fb.setupOS2(sTypoAscender=800, sTypoDescender=-200, usWinAscent=800, usWinDescent=200,
            yStrikeoutPosition=300, yStrikeoutSize=50)
fb.setupNameTable({
    "copyright": "Part of libass and available under the same license (ISC)",
    "familyName": NAME, "styleName": "Regular", "fullName": NAME,
    "uniqueFontIdentifier": NAME, "psName": NAME.replace(" ", ""), "version": "1.0",
})
fb.setupPost(underlinePosition=-100, underlineThickness=50)
fb.font["COLR"] = buildCOLR(LAYERS, version=0)
fb.font["CPAL"] = buildCPAL([PALETTE])
# always create the same file
fb.font["head"].created = fb.font["head"].modified = 0
fb.font.recalcTimestamp = False
fb.save(sys.argv[1])
