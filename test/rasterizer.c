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

// Tests that cropping a shape at any edges doesn't change the visible part.

#include "config.h"
#include "ass_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ass_rasterizer.h"

// In pixels, multiples of the tile size and of the largest alignment
#define SIZE   64
#define MARGIN 64
#define FULL   (SIZE + 2 * MARGIN)

static bool draw(const BitmapEngine *engine, const ASS_Vector *points, size_t n_points,
                 uint8_t *buf, int pos, int size)
{
    ASS_Outline outline;
    if (!ass_outline_alloc(&outline, n_points, n_points))
        return false;
    for (size_t i = 0; i < n_points; i++) {
        // 26.6 fixed point
        ASS_Vector pt = { points[i].x * 64, points[i].y * 64 };
        ass_outline_add_point(&outline, pt, OUTLINE_LINE_SEGMENT);
    }
    ass_outline_close_contour(&outline);

    RasterizerData rst;
    bool res = ass_rasterizer_init(engine, &rst, 16) &&
               ass_rasterizer_set_outline(&rst, &outline, false) &&
               ass_rasterizer_fill(engine, &rst, buf, pos, pos, size, size, size);
    ass_rasterizer_done(&rst);
    ass_outline_free(&outline);
    return res;
}

int main(void)
{
    // The visible area is from 0 to SIZE
    static const ASS_Vector shapes[][3] = {
        // Left and top, with a corner exactly at the height of the top edge
        { { -10,   0 }, {  40,  30 }, {  50, -10 } },
        { { -30,   0 }, {  80, -40 }, { -20,  40 } },
        { { -20, -20 }, {  50, -10 }, { -10,  50 } },   // left and top
        { {  30,  30 }, {  90,  20 }, {  20,  90 } },   // right and bottom
        { { -60, -10 }, {  70, -20 }, {  30, 120 } },   // all edges
        { {  10,  10 }, {  50,  20 }, {  20,  50 } },   // none
    };
    BitmapEngine engine = ass_bitmap_engine_init(0);
    uint8_t *full = ass_aligned_alloc(64, FULL * FULL, true);
    uint8_t *cropped = ass_aligned_alloc(64, SIZE * SIZE, true);
    int failures = 0;
    for (size_t i = 0; i < sizeof(shapes) / sizeof(shapes[0]); i++) {
        if (!full || !cropped ||
                !draw(&engine, shapes[i], 3, full, -MARGIN, FULL) ||
                !draw(&engine, shapes[i], 3, cropped, 0, SIZE)) {
            printf("Not enough memory!\n");
            return 1;
        }
        int n_wrong = 0;
        // Splitting shapes in a different way can change rounding
        for (int y = 0; y < SIZE; y++)
            for (int x = 0; x < SIZE; x++)
                n_wrong += abs(cropped[y * SIZE + x] -
                               full[(y + MARGIN) * FULL + x + MARGIN]) > 2;
        if (n_wrong) {
            printf("shape %d: %d pixels are wrong\n", (int) i, n_wrong);
            failures++;
        }
    }
    ass_aligned_free(full);
    ass_aligned_free(cropped);
    if (!failures)
        printf("All checks passed\n");
    return failures > 0;
}
