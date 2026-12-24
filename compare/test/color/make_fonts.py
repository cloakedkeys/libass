#!/usr/bin/env python3
"""Create small fonts with color bitmaps for testing. Requires fontTools.

The same glyphs are stored as CBDT in cbdt.ttf and as sbix in sbix.ttf:
  U+1F600  opaque disc with a gradient
  U+1F601  translucent disc with an opaque rim
  U+1F602  star with sharp tips
  U+2764   heart, also contained in many text fonts
  U+1F44D  square, turns into a triangle if followed by U+1F3FD
In addition, text.ttf contains outlines for A, B, U+05D0, U+2764 and U+1F600.
"""

import math
import struct
import sys
import zlib

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import newTable
from fontTools.ttLib.tables import C_B_D_T_, C_B_L_C_, E_B_L_C_
from fontTools.ttLib.tables.BitmapGlyphMetrics import SmallGlyphMetrics
from fontTools.ttLib.tables.sbixGlyph import Glyph
from fontTools.ttLib.tables.sbixStrike import Strike

SIZES = 64, 32
SAMPLES = 4


def disc(x, y):
    if math.hypot(x, y) < 0.95:
        return 0.5 + x / 2, 0.5 + y / 2, 0.2, 1


def bubble(x, y):
    r = math.hypot(x, y)
    if r < 0.8:
        return 0.3, 0.7, 1, 0.3
    if r < 0.95:
        return 0, 0.2, 0.8, 1


def star(x, y):
    angle = (math.atan2(x, -y) / (2 * math.pi) * 5) % 1
    angle = abs(angle - 0.5) * 2    # 1 at tips, 0 in between
    if math.hypot(x, y) < 0.35 / (1 - 0.64 * angle):
        return 1, 0.8, 0, 1


def heart(x, y):
    x, y = 1.3 * x, 0.2 - 1.3 * y
    if (x * x + y * y - 1) ** 3 < x * x * y ** 3:
        return 0.9, 0.1, 0.1, 1


def square(x, y):
    if max(abs(x), abs(y)) < 0.7:
        return 0.1, 0.6, 0.1, 1


def triangle(x, y):
    if -0.7 < y < 0.7 and abs(x) < (y + 0.7) / 2:
        return 0.5, 0.2, 0.6, 1


def draw(shape, size):
    rows = b""
    for y in range(size):
        rows += b"\0"
        for x in range(size):
            total = [0] * 4
            for i in range(SAMPLES ** 2):
                sx = (x + (i % SAMPLES + 0.5) / SAMPLES) / size * 2 - 1
                sy = (y + (i // SAMPLES + 0.5) / SAMPLES) / size * 2 - 1
                r, g, b, a = shape(sx, sy) or (0, 0, 0, 0)
                total = [t + c for t, c in zip(total, (r * a, g * a, b * a, a))]
            alpha = total[3]
            pixel = [c / alpha if alpha else 0 for c in total[:3]] + [alpha / SAMPLES ** 2]
            rows += bytes(round(255 * min(c, 1)) for c in pixel)

    def chunk(tag, data):
        data = tag + data
        return struct.pack(">I", len(data) - 4) + data + struct.pack(">I", zlib.crc32(data))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


GLYPHS = {
    "disc": disc, "bubble": bubble, "star": star,
    "heart": heart, "square": square, "triangle": triangle,
}


def add_cbdt(font, images):
    cblc, cbdt = newTable("CBLC"), newTable("CBDT")
    cblc.version = cbdt.version = 3.0
    cblc.strikes, cbdt.strikeData = [], []
    for size, glyphs in images.items():
        data = {}
        for name, png in glyphs.items():
            glyph = C_B_D_T_.cbdt_bitmap_format_17(b"", font)
            glyph.metrics = metrics = SmallGlyphMetrics()
            metrics.height = metrics.width = metrics.Advance = size
            metrics.BearingX, metrics.BearingY = 0, size * 13 // 16
            glyph.imageData = png
            data[name] = glyph
        cbdt.strikeData.append(data)

        strike = E_B_L_C_.Strike()
        table = strike.bitmapSizeTable
        for direction in "hori", "vert":
            line = E_B_L_C_.SbitLineMetrics()
            line.ascender, line.descender = size * 13 // 16, -(size * 3 // 16)
            line.widthMax = size
            for field in ("caretSlopeNumerator", "caretSlopeDenominator", "caretOffset",
                          "minOriginSB", "minAdvanceSB", "maxBeforeBL", "minAfterBL",
                          "pad1", "pad2"):
                setattr(line, field, 0)
            setattr(table, direction, line)
        table.colorRef = 0
        table.ppemX = table.ppemY = size
        table.bitDepth, table.flags = 32, 1
        index = C_B_L_C_.table_C_B_L_C_.getIndexFormatClass(None, 1)(b"", font)
        index.indexFormat, index.imageFormat = 1, 17
        index.names = list(glyphs)
        ids = [font.getGlyphID(name) for name in index.names]
        index.firstGlyphIndex, index.lastGlyphIndex = min(ids), max(ids)
        strike.indexSubTables = [index]
        cblc.strikes.append(strike)
    font["CBLC"], font["CBDT"] = cblc, cbdt


def add_sbix(font, images):
    font["sbix"] = sbix = newTable("sbix")
    sbix.version, sbix.flags = 1, 1
    for size, glyphs in images.items():
        strike = Strike(ppem=size, resolution=72)
        for name, png in glyphs.items():
            strike.glyphs[name] = Glyph(
                glyphName=name, graphicType="png ", imageData=png,
                originOffsetX=0, originOffsetY=-(size * 3 // 16))
        sbix.strikes[size] = strike


def build(name, path, add_images, images):
    order = [".notdef", "space"] + list(GLYPHS) + ["skintone"]
    builder = FontBuilder(1024, isTTF=True)
    builder.setupGlyphOrder(order)
    builder.setupCharacterMap({
        0x20: "space", 0x1F600: "disc", 0x1F601: "bubble", 0x1F602: "star",
        0x2764: "heart", 0x1F44D: "square", 0x1F3FD: "skintone",
    })
    builder.setupHorizontalMetrics({g: (512 if g == "space" else 1024, 0) for g in order})
    builder.setupHorizontalHeader(ascent=832, descent=-192)
    builder.setupNameTable({"familyName": name, "styleName": "Regular"})
    builder.setupOS2(sTypoAscender=832, sTypoDescender=-192, usWinAscent=832,
                     usWinDescent=192, yStrikeoutPosition=300, yStrikeoutSize=50)
    builder.setupPost(underlinePosition=-100, underlineThickness=50)
    builder.setupMaxp()
    builder.addOpenTypeFeatures("feature ccmp { sub square skintone by triangle; } ccmp;")
    builder.font["head"].created = builder.font["head"].modified = 0
    builder.font.recalcTimestamp = False
    add_images(builder.font, images)
    builder.save(path)


def build_text():
    shapes = {
        ".notdef": [],
        "space": [],
        "A": [[(60, 0), (420, 800), (780, 0), (600, 0), (420, 450), (240, 0)]],
        "B": [[(100, 0), (100, 800), (700, 800), (700, 0)],
              [(250, 150), (550, 150), (550, 650), (250, 650)]],
        "alef": [[(100, 0), (100, 200), (600, 800), (750, 800), (750, 600), (250, 0)]],
        "heart": [[(420, 0), (60, 500), (240, 750), (420, 600), (600, 750), (780, 500)]],
        "face": [[(60, 0), (60, 700), (780, 700), (780, 0)],
                 [(200, 100), (640, 100), (640, 250), (200, 250)]],
    }
    glyphs = {}
    for name, contours in shapes.items():
        pen = TTGlyphPen(None)
        for contour in contours:
            pen.moveTo(contour[0])
            for point in contour[1:]:
                pen.lineTo(point)
            pen.closePath()
        glyphs[name] = pen.glyph()
    builder = FontBuilder(1024, isTTF=True)
    builder.setupGlyphOrder(list(shapes))
    builder.setupCharacterMap({0x20: "space", 0x41: "A", 0x42: "B", 0x5D0: "alef",
                               0x2764: "heart", 0x1F600: "face"})
    builder.setupGlyf(glyphs)
    builder.setupHorizontalMetrics({
        g: (840, builder.font["glyf"][g].xMin if shapes[g] else 0) for g in shapes})
    builder.setupHorizontalHeader(ascent=832, descent=-192)
    builder.setupNameTable({"familyName": "Test Text", "styleName": "Regular"})
    builder.setupOS2(sTypoAscender=832, sTypoDescender=-192, usWinAscent=832,
                     usWinDescent=192, yStrikeoutPosition=300, yStrikeoutSize=50)
    builder.setupPost(underlinePosition=-100, underlineThickness=50)
    builder.font["head"].created = builder.font["head"].modified = 0
    builder.font.recalcTimestamp = False
    builder.save("text.ttf")


def main():
    images = {size: {name: draw(shape, size) for name, shape in GLYPHS.items()}
              for size in sorted(SIZES)}
    build("Test CBDT", "cbdt.ttf", add_cbdt, images)
    build("Test SBIX", "sbix.ttf", add_sbix, images)
    build_text()


if __name__ == "__main__":
    sys.exit(main())
