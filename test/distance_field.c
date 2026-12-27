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

// Tests that distances to straight edges don't depend on the direction of the edge.

#include "config.h"
#include "ass_compat.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "ass_render.h"
#include "ass_color_glyph.h"

size_t ass_distance_field_construct(void *key, void *value, void *priv);

#define SIZE 32
#define HALF (SIZE / 2)
#define PAD  4

int main(void)
{
    static uint8_t pixels[SIZE + 2][SIZE + 2][SRC_SIZE];
    int failures = 0;
    // An opaque square without one of its quarters
    for (int quarter = 0; quarter < 4; quarter++) {
        int right = quarter & 1, bottom = quarter >> 1;
        for (int y = 0; y < SIZE; y++)
            for (int x = 0; x < SIZE; x++)
                pixels[y + 1][x + 1][SRC_SHAPE] =
                    x / HALF == right && y / HALF == bottom ? 0 : 255;

        ColorSource src = { .w = SIZE, .h = SIZE, .n_levels = 1, .levels = { pixels[0][0] } };
        DistanceFieldHashKey key = { .source = &src, .pad_x = PAD, .pad_y = PAD };
        DistanceField field;
        ass_distance_field_construct(&key, &field, NULL);
        if (!field.dist) {
            printf("Not enough memory!\n");
            return 1;
        }

        // Along the horizontal and the vertical edge of the missing quarter,
        // in the middle and thus far away from all corners
        int middle_x = right  ? SIZE - HALF / 2 : HALF / 2;
        int middle_y = bottom ? SIZE - HALF / 2 : HALF / 2;
        for (int i = -3; i < 3; i++) {
            // From outside to inside, relative to the edge
            double expected = FFMAX(-(i + 0.5), -2);
            int x = right  ? HALF - 1 - i : HALF + i;
            int y = bottom ? HALF - 1 - i : HALF + i;
            double scale = 1 << field.frac_bits;
            double horz = field.dist[(y + PAD) * field.w + middle_x + PAD] / scale;
            double vert = field.dist[(middle_y + PAD) * field.w + x + PAD] / scale;
            if (fabs(horz - expected) > 0.01 || fabs(vert - expected) > 0.01) {
                printf("quarter %d: distances %.3f and %.3f instead of %.1f\n",
                       quarter, horz, vert, expected);
                failures++;
            }
        }
        free(field.dist);
    }
    return failures ? 1 : 0;
}
