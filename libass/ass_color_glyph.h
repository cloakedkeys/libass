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

#ifndef LIBASS_COLOR_GLYPH_H
#define LIBASS_COLOR_GLYPH_H

#include "ass_render.h"

/**
 * \brief Check whether a glyph has inherent colors which are to be used.
 */
bool ass_has_color_glyph(const GlyphHashKey *key);

/**
 * \brief Set up decorations, advance and size of a color glyph.
 */
bool ass_color_glyph_init(ASS_Renderer *render_priv, const GlyphHashKey *key,
                          OutlineHashValue *v);

/**
 * \brief Set up the border of a color glyph.
 * \param key describes the border
 */
void ass_color_glyph_init_border(const BorderHashKey *key, double stroker_precision,
                                 OutlineHashValue *v);

/**
 * \brief Draw a color glyph or its border, including decorations.
 * \param m transforms outline coordinates to 26.6 screen coordinates
 * \param clip only draw this part, NULL for everything
 * \param text_color has to be 0 unless needed by the glyph
 */
bool ass_color_glyph_to_bitmap(RenderContext *state, Bitmap *bm,
                               OutlineHashValue *outline, const double m[3][3],
                               const ASS_Rect *clip, uint32_t text_color);

/**
 * \brief Combine the color planes of several bitmaps. Later ones are on top.
 * \param dst bitmap in which the shapes already have been combined
 */
void ass_combine_color_planes(const BitmapEngine *engine, Bitmap *dst,
                              const BitmapRef *bitmaps, size_t n_bitmaps);

/**
 * \brief Find out how much of each pixel is covered, regardless of translucency.
 * Pixels at an edge are only recognizable as being partly covered
 * because they are more transparent than their neighbors.
 * Within a glyph, this is just a change of its translucency.
 * Isolated pixels are ignored: Apple Color Emoji uses barely visible ones in
 * the corners to mark the extents, which must not get a border.
 * \param pixels first one of a source, surrounded by an empty pixel on each side
 */
void ass_detect_shape(uint8_t *pixels, ptrdiff_t stride, int w, int h);

/**
 * \brief Check for glyphs which are translucent themselves, e.g. of a bubble.
 */
bool ass_is_translucent(const Bitmap *bm);

/**
 * \brief Like ass_synth_blur, but also handles color planes.
 */
void ass_synth_blur_color(const BitmapEngine *engine, Bitmap *bm, int be,
                          double blur_r2x, double blur_r2y, int dither,
                          ASS_ScratchBuffer *scratch);

#endif /* LIBASS_COLOR_GLYPH_H */
