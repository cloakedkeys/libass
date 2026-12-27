#!/usr/bin/env python3
"""Create small fonts with color bitmaps for testing. Requires fontTools.

The same glyphs are stored as CBDT in cbdt.ttf and as sbix in sbix.ttf:
  U+1F600  opaque disc with a gradient; like in Apple Color Emoji, there are
           barely visible pixels in two of the corners
  U+1F601  translucent disc with an opaque rim
  U+1F602  star with sharp tips
  U+2764   heart, also contained in many text fonts
  U+1F44D  square, turns into a triangle if followed by U+1F3FD,
           or by U+200D and U+1F602
  1        same as U+1F44D
  U+2B50   same as U+1F602, turns into a triangle if followed by U+1F3FD
In addition, text.ttf contains outlines for A, B, U+05D0, U+2764 and U+1F600.
text-bold.ttf belongs to the same family, but only has U+2600, U+2602 and U+1F601.

../colr/colr.ttf has a COLR table:
  A        no colors at all
  U+1F600  version 0, one of the layers uses the text color
  U+1F601  translucent radial gradient
  U+1F602  linear gradient, rotated and without clip box
  U+2764   text color multiplied with a gradient
  U+2600   linear gradient
  U+2601   same, but its plain glyph is empty; all until U+260D are the same
  U+1F534  red disc, multiplied with a bar using the text color
  U+1F535  same, but using screen
  U+1F44D  text color outside of a group using source in
  U+1F7E0  sweep gradient, rotated
  U+1F7E1  radial gradient between separate circles, the second one is smaller
  U+1F7E2  radial gradient between circles which touch, so half of it has no color;
           partly uses the text color, as does a bar below it
  U+1F7E3  radial gradient from a large circle to a small one inside of it
  U+1F7E4  same as U+1F7E1, but with a single color
  U+2B50   no colors either, same as A
  1        same as A, turns into U+2764 if followed by U+20E3
"""

import math
import struct
import sys
import zlib

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import newTable
from fontTools.ttLib.tables import C_B_D_T_, C_B_L_C_, E_B_L_C_
from fontTools.ttLib.tables import otTables as ot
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
            if shape is disc and (x, y) in ((size - 1, 0), (0, size - 1)):
                pixel = 0, 0, 0, 40 / 255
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
    order = [".notdef", "space"] + list(GLYPHS) + ["skintone", "zwj"]
    builder = FontBuilder(1024, isTTF=True)
    builder.setupGlyphOrder(order)
    builder.setupCharacterMap({
        0x20: "space", 0x1F600: "disc", 0x1F601: "bubble", 0x1F602: "star",
        0x2764: "heart", 0x1F44D: "square", 0x1F3FD: "skintone",
        0x200D: "zwj", 0x2B50: "star", 0x31: "square",
    })
    builder.setupHorizontalMetrics({g: (512 if g == "space" else 1024, 0) for g in order})
    builder.setupHorizontalHeader(ascent=832, descent=-192)
    builder.setupNameTable({"familyName": name, "styleName": "Regular"})
    builder.setupOS2(sTypoAscender=832, sTypoDescender=-192, usWinAscent=832,
                     usWinDescent=192, yStrikeoutPosition=300, yStrikeoutSize=50)
    builder.setupPost(underlinePosition=-100, underlineThickness=50)
    builder.setupMaxp()
    builder.addOpenTypeFeatures("feature ccmp { sub square skintone by triangle;"
                                   " sub square zwj star by triangle;"
                                   " sub star skintone by triangle; } ccmp;")
    builder.font["head"].created = builder.font["head"].modified = 0
    builder.font.recalcTimestamp = False
    add_images(builder.font, images)
    builder.save(path)


def build_text(style, weight, chars, path):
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
    builder.setupCharacterMap(chars)
    builder.setupGlyf(glyphs)
    builder.setupHorizontalMetrics({
        g: (840, builder.font["glyf"][g].xMin if shapes[g] else 0) for g in shapes})
    builder.setupHorizontalHeader(ascent=832, descent=-192)
    builder.setupNameTable({"familyName": "Test Text", "styleName": style})
    builder.setupOS2(usWeightClass=weight, sTypoAscender=832, sTypoDescender=-192, usWinAscent=832,
                     usWinDescent=192, yStrikeoutPosition=300, yStrikeoutSize=50)
    builder.setupPost(underlinePosition=-100, underlineThickness=50)
    builder.font["head"].created = builder.font["head"].modified = 0
    builder.font.recalcTimestamp = False
    builder.save(path)


def build_colr():
    def polygon(*contours):
        pen = TTGlyphPen(None)
        for contour in contours:
            pen.moveTo(contour[0])
            for point in contour[1:]:
                pen.lineTo(point)
            pen.closePath()
        return pen.glyph()

    def circle(x, y, radius, n=32):
        return [(round(x - radius * math.cos(2 * math.pi * i / n)),
                 round(y + radius * math.sin(2 * math.pi * i / n))) for i in range(n)]

    def star_points():
        return [(round(500 + r * math.sin(math.pi * i / 5)),
                 round(320 + r * math.cos(math.pi * i / 5)))
                for i, r in enumerate((480, 190) * 5)]

    glyphs = {
        ".notdef": polygon(), "space": polygon(), "skintone": polygon(),
        "A": polygon([(60, 0), (420, 800), (780, 0), (600, 0), (420, 450), (240, 0)]),
        "face": polygon(circle(500, 320, 480)), "bubble": polygon(circle(500, 320, 480)),
        "star": polygon(star_points()), "heart": polygon(circle(500, 320, 480)),
        "thumb": polygon(circle(500, 320, 480)),
        "multiply": polygon(circle(500, 320, 480)), "screen": polygon(circle(500, 320, 480)),
        "sweep": polygon(circle(500, 320, 480)), "cone": polygon(circle(500, 320, 480)),
        "touching": polygon(circle(500, 320, 480)), "nested": polygon(circle(500, 320, 480)),
        "single": polygon(circle(500, 320, 480)), "nothing": polygon(circle(500, 320, 480)),
        "sun": polygon(circle(500, 320, 480)), "cloud": polygon(),
        "disc": polygon(circle(500, 320, 480)),
        "eyes": polygon(circle(330, 450, 90), circle(670, 450, 90),
                        [(250, 200), (750, 200), (750, 100), (250, 100)]),
        "bar": polygon([(150, 700), (850, 700), (850, 250), (150, 250)]),
    }

    def gradient(kind, stops, extend="pad", **args):
        return {"Format": kind, **args, "ColorLine": {"Extend": extend, "ColorStop": [
            {"StopOffset": pos, "PaletteIndex": index, "Alpha": alpha}
            for pos, index, alpha in stops]}}

    def shape(glyph, paint):
        return {"Format": ot.PaintFormat.PaintGlyph, "Glyph": glyph, "Paint": paint}

    def solid(index, alpha=1.0):
        return {"Format": ot.PaintFormat.PaintSolid, "PaletteIndex": index, "Alpha": alpha}

    def group(mode, source, backdrop):
        return {"Format": ot.PaintFormat.PaintComposite, "CompositeMode": mode,
                "SourcePaint": source, "BackdropPaint": backdrop}

    linear, radial = ot.PaintFormat.PaintLinearGradient, ot.PaintFormat.PaintRadialGradient
    sweep = ot.PaintFormat.PaintSweepGradient
    text = 0xFFFF
    fill = gradient(linear, [(0, 1, 1.0), (1, 2, 1.0)], x0=20, y0=0, x1=980, y1=0, x2=20, y2=100)
    color_glyphs = {
        "face": [("disc", 0), ("eyes", text)],
        "bubble": shape("disc", gradient(
            radial, [(0, 1, 0.1), (0.8, 1, 0.4), (0.8, 1, 1.0), (1, 2, 1.0)],
            x0=500, y0=320, r0=0, x1=500, y1=320, r1=480)),
        "star": {"Format": ot.PaintFormat.PaintRotateAroundCenter, "angle": 15,
                 "centerX": 500, "centerY": 320, "Paint": shape("star", fill)},
        "heart": group("multiply", shape("bar", solid(text, 0.7)), shape("disc", fill)),
        "sun": shape("disc", fill), "cloud": shape("disc", fill),
        "thumb": {"Format": ot.PaintFormat.PaintColrLayers, "Layers": [
            group("src_in", shape("disc", fill), shape("bar", solid(0, 0.8))),
            shape("eyes", solid(text, 0.5))]},
        "multiply": group("multiply", shape("bar", solid(text)), shape("disc", solid(2))),
        "screen": group("screen", shape("bar", solid(text)), shape("disc", solid(2))),
        "sweep": {"Format": ot.PaintFormat.PaintRotateAroundCenter, "angle": 25,
                  "centerX": 500, "centerY": 320, "Paint": shape("disc", gradient(
                      sweep, [(0, 1, 1.0), (0.5, 0, 0.6), (1, 2, 1.0)], "reflect",
                      centerX=450, centerY=250, startAngle=40, endAngle=160))},
        "cone": shape("disc", gradient(
            radial, [(0, 1, 1.0), (0.6, text, 0.8), (1, 2, 1.0)],
            x0=300, y0=200, r0=220, x1=650, y1=450, r1=60)),
        "touching": {"Format": ot.PaintFormat.PaintColrLayers, "Layers": [
            shape("disc", solid(2, 0.6)), shape("bar", solid(text, 0.5)),
            shape("star", gradient(
                radial, [(0, text, 0.9), (0.5, 0, 0.7), (1, 1, 1.0)],
                x0=350, y0=320, r0=50, x1=450, y1=320, r1=150))]},
        "nested": shape("disc", gradient(
            radial, [(0, 1, 1.0), (0.7, 0, 1.0), (1, 2, 0.5)],
            x0=500, y0=320, r0=450, x1=600, y1=400, r1=80)),
        "single": shape("disc", gradient(
            radial, [(0, 1, 1.0)], "reflect", x0=300, y0=200, r0=220, x1=650, y1=450, r1=60)),
        "nothing": shape("disc", gradient(
            sweep, [(0, 1, 1.0)], "repeat", centerX=500, centerY=320, startAngle=90, endAngle=90)),
    }
    builder = FontBuilder(1024, isTTF=True)
    builder.setupGlyphOrder(list(glyphs))
    builder.setupCharacterMap({0x20: "space", 0x41: "A", 0x1F600: "face", 0x1F601: "bubble",
                               0x1F602: "star", 0x2764: "heart", 0x1F44D: "thumb",
                               0x2600: "sun", **{c: "cloud" for c in range(0x2601, 0x260E)},
                               0x1F534: "multiply", 0x1F535: "screen",
                               0x1F7E0: "sweep", 0x1F7E1: "cone", 0x1F7E2: "touching",
                               0x1F7E3: "nested", 0x1F7E4: "single", 0x1F7E5: "nothing",
                               0x2B50: "A", 0x31: "A", 0x20E3: "skintone",
                               0x1F3FD: "skintone"})
    builder.setupGlyf(glyphs)
    builder.setupHorizontalMetrics({
        g: (840 if g in "A" else 1024, getattr(builder.font["glyf"][g], "xMin", 0))
        for g in glyphs})
    builder.setupHorizontalHeader(ascent=832, descent=-192)
    builder.setupNameTable({"familyName": "Test COLR", "styleName": "Regular"})
    builder.setupOS2(sTypoAscender=832, sTypoDescender=-192, usWinAscent=832,
                     usWinDescent=192, yStrikeoutPosition=300, yStrikeoutSize=50)
    builder.setupPost(underlinePosition=-100, underlineThickness=50)
    builder.addOpenTypeFeatures("feature ccmp { sub A skintone by heart; } ccmp;")
    builder.setupCOLR(color_glyphs, clipBoxes={"bubble": (20, -160, 980, 800)})
    builder.setupCPAL([[(1, 0.8, 0.1, 1), (0.1, 0.3, 0.9, 1), (0.9, 0.2, 0.3, 1)]])
    builder.font["head"].created = builder.font["head"].modified = 0
    builder.font.recalcTimestamp = False
    builder.save("../colr/colr.ttf")


def main():
    images = {size: {name: draw(shape, size) for name, shape in GLYPHS.items()}
              for size in sorted(SIZES)}
    build("Test CBDT", "cbdt.ttf", add_cbdt, images)
    build("Test SBIX", "sbix.ttf", add_sbix, images)
    build_text("Regular", 400, {0x20: "space", 0x41: "A", 0x42: "B", 0x5D0: "alef",
                                0x2764: "heart", 0x1F600: "face"}, "text.ttf")
    build_text("Bold", 700, {0x2600: "heart", 0x2602: "heart", 0x1F601: "heart"}, "text-bold.ttf")
    build_colr()


if __name__ == "__main__":
    sys.exit(main())
