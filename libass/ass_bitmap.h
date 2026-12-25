/*
 * Copyright (C) 2006 Evgeniy Stepanov <eugeni.stepanov@gmail.com>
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

#ifndef LIBASS_BITMAP_H
#define LIBASS_BITMAP_H

#include <stdbool.h>
#include <ft2build.h>
#include FT_GLYPH_H

#include "ass.h"
#include "ass_outline.h"
#include "ass_bitmap_engine.h"
#include "ass_utils.h"

typedef struct bitmap {
    int32_t left, top;
    int32_t w, h;         // width, height
    ptrdiff_t stride;
    uint8_t *buffer;      // h * stride buffer
    struct bitmap *color; // NULL or array of N_COLOR_PLANES bitmaps, see below
} Bitmap;

/*
 * Color planes of bitmaps which contain glyphs with inherent colors
 *
 * They all have the same position, size and stride as the bitmap itself, which
 * contains the shape regardless of colors and translucency. Pixels consist of
 * text, which gets its color later on, and of parts with inherent colors:
 *     color = text * text_color + (red, green, blue)
 *     alpha = text + alpha <= 255
 * Hence, inherent colors are premultiplied, i. e. never larger than alpha.
 */
enum {
    PLANE_TEXT,
    PLANE_ALPHA,
    PLANE_RED,
    PLANE_GREEN,
    PLANE_BLUE,
    N_COLOR_PLANES
};

bool ass_alloc_bitmap(const BitmapEngine *engine, Bitmap *bm, int32_t w, int32_t h, bool zero);
bool ass_realloc_bitmap(const BitmapEngine *engine, Bitmap *bm, int32_t w, int32_t h);
bool ass_copy_bitmap(const BitmapEngine *engine, Bitmap *dst, const Bitmap *src);
void ass_free_bitmap(Bitmap *bm);

/**
 * \brief Reduce the area of a bitmap to what is needed. This keeps at least
 * one pixel, as positions of other glyphs depend on whether a bitmap exists.
 * \param rect not empty
 */
void ass_clip_bitmap_rect(ASS_Rect *rect, const ASS_Rect *clip);

// adds empty planes to an existing bitmap
bool ass_alloc_color_planes(const BitmapEngine *engine, Bitmap *bm);
void ass_free_color_planes(Bitmap *bm);

struct render_context;

bool ass_outline_to_bitmap(struct render_context *state, Bitmap *bm,
                           ASS_Outline *outline1, ASS_Outline *outline2);

void ass_synth_blur(const BitmapEngine *engine, Bitmap *bm,
                    int be, double blur_r2x, double blur_r2y, int dither,
                    ASS_ScratchBuffer *scratch);

// Number of different ways to round the result
#define N_BLUR_DITHER 16

bool ass_gaussian_blur(const BitmapEngine *engine, Bitmap *bm,
                       double r2x, double r2y, int dither, ASS_ScratchBuffer *scratch);
void ass_shift_bitmap(Bitmap *bm, int shift_x, int shift_y);
void ass_fix_outline(Bitmap *bm_g, Bitmap *bm_o);

#endif                          /* LIBASS_BITMAP_H */
