/*
 * Copyright (C) 2026 libass contributors
 *
 * This file is part of libass.
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

// Checks the shape of translucent glyphs, and which are treated as such

#include "config.h"
#include "ass_compat.h"

#include <stdio.h>
#include <string.h>

#include "ass_render.h"
#include "ass_color_glyph.h"

enum { W = 20, H = 10 };

/**
 * \brief Check the shape of a glyph in which all rows are the same.
 * \param alpha, expected 0 for all other pixels
 * \param center alpha of a single pixel in the third column
 */
static bool check_shape(const uint8_t alpha[W], int center, const uint8_t expected[W],
                        int center_expected)
{
    static uint8_t buf[(H + 2) * (W + 2) * SRC_SIZE];
    const ptrdiff_t stride = (W + 2) * SRC_SIZE;
    uint8_t *pixels = buf + stride + SRC_SIZE;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t *pix = pixels + y * stride + x * SRC_SIZE;
            int val = x == 2 && y == H / 2 ? center : alpha[x];
            // Both parts count
            pix[SRC_TEXT] = val / 3;
            pix[SRC_ALPHA] = val - val / 3;
        }
    ass_detect_shape(pixels, stride, W, H);
    // Upper and lower edge are different
    bool res = true;
    for (int x = 0; x < W; x++) {
        int shape = pixels[H / 2 * stride + x * SRC_SIZE + SRC_SHAPE];
        int val = x == 2 ? center_expected : expected[x];
        if (shape != val) {
            printf("column %d with alpha %d: shape is %d instead of %d\n",
                   x, x == 2 ? center : alpha[x], shape, val);
            res = false;
        }
    }
    return res;
}

static bool check_shapes(void)
{
    // Edges have a width of 1 or 2 pixels
    bool res = check_shape((uint8_t[W]) { 0, 100, 255, 255, 255, 255, 200 }, 255,
                           (uint8_t[W]) { 0, 100, 255, 255, 255, 255, 200 }, 255);
    res &= check_shape((uint8_t[W]) { 40, 150, 255, 255, 255, 200, 50 }, 255,
                       (uint8_t[W]) { 68, 150, 255, 255, 255, 200, 64 }, 255);
    // The glyph itself is translucent
    res &= check_shape((uint8_t[W]) { 0, 60, 60, 60, 60, 30 }, 60,
                       (uint8_t[W]) { 0, 255, 255, 255, 255, 128 }, 255);
    // Gradient, and a gap between two layers
    res &= check_shape((uint8_t[W]) { 255, 255, 255, 254, 250, 200, 100, 150, 151, 151, 151, 151 }, 255,
                       (uint8_t[W]) { 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }, 255);
    res &= check_shape((uint8_t[W]) { 255, 255, 255, 255, 190, 255, 255, 255 }, 255,
                       (uint8_t[W]) { 255, 255, 255, 255, 255, 255, 255, 255 }, 255);
    // Brighter than all others, but at an edge
    res &= check_shape((uint8_t[W]) { 0, 0, 80, 80, 80, 80 }, 90,
                       (uint8_t[W]) { 0, 0, 255, 227, 255, 255 }, 255);
    // Isolated pixel, and what is hardly visible
    res &= check_shape((uint8_t[W]) { 0 }, 100, (uint8_t[W]) { 0 }, 0);
    res &= check_shape((uint8_t[W]) { 7, 255, 255, 255, 7, 7, 7 }, 255,
                       (uint8_t[W]) { 0, 255, 255, 255 }, 255);
    return res;
}

/**
 * \brief Check a glyph which is opaque, except for a rectangle.
 * \param alpha for the rectangle
 * \param text part of alpha which uses the text color
 */
static bool check_translucent(const BitmapEngine *engine, int x0, int y0, int x1, int y1,
                              int alpha, int text, bool expected)
{
    Bitmap bm;
    if (!ass_alloc_bitmap(engine, &bm, W, H, true) || !ass_alloc_color_planes(engine, &bm))
        return false;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            bool inside = x >= x0 && x < x1 && y >= y0 && y < y1;
            size_t offs = y * bm.stride + x;
            bm.buffer[offs] = 255;
            bm.color[PLANE_TEXT].buffer[offs] = inside ? text : 0;
            bm.color[PLANE_ALPHA].buffer[offs] = inside ? alpha - text : 255;
        }
    bool res = ass_is_translucent(&bm);
    ass_free_bitmap(&bm);
    if (res != expected)
        printf("(%d, %d) to (%d, %d), alpha %d, text %d: %s\n", x0, y0, x1, y1, alpha, text,
               res ? "translucent" : "opaque");
    return res == expected;
}

int main(void)
{
    BitmapEngine engine = ass_bitmap_engine_init(ASS_CPU_FLAG_ALL);
    bool res = check_shapes();
    res &= check_translucent(&engine, 0, 0, 0, 0, 0, 0, false);
    // Areas, also at the edges and in the corners
    res &= check_translucent(&engine, 0, 0, W, H, 128, 0, true);
    res &= check_translucent(&engine, 5, 4, 8, 7, 200, 0, true);
    res &= check_translucent(&engine, 0, 0, 3, 3, 200, 0, true);
    res &= check_translucent(&engine, W - 3, H - 3, W, H, 200, 0, true);
    res &= check_translucent(&engine, 5, 4, 8, 7, 200, 100, true);
    // Gaps between layers
    res &= check_translucent(&engine, 0, 4, W, 6, 191, 0, false);
    res &= check_translucent(&engine, 7, 0, 9, H, 191, 100, false);
    // Small, but clearly visible
    res &= check_translucent(&engine, 5, 4, 7, 6, 128, 0, true);
    res &= check_translucent(&engine, W - 2, H - 2, W, H, 128, 64, true);
    // Notch between two parts
    res &= check_translucent(&engine, 5, 0, 6, H, 100, 0, false);
    // Not visible
    res &= check_translucent(&engine, 0, 0, W, H, 252, 0, false);
    res &= check_translucent(&engine, 0, 0, W, H, 255, 128, false);
    if (res)
        printf("All checks passed\n");
    return !res;
}
