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

#ifndef LIBASS_COLR_H
#define LIBASS_COLR_H

#include "ass_render.h"

// Can be disabled by the compiler flag -DDISABLE_COLR for testing
#if HB_VERSION_ATLEAST(7, 0, 0) && !defined(DISABLE_COLR)
#define USE_COLR
#endif

// Result of rendering a glyph, position like in FT_GlyphSlotRec
typedef struct {
    int left, top, w, h;
    uint16_t *pixels;           // premultiplied R, G, B, A
    uint16_t *text;             // part of A using the text color, can be NULL
} ColrImage;

/**
 * \brief Check for a glyph with a paint graph or layers.
 */
bool ass_colr_has_glyph(const ASS_Font *font, int face_index, int glyph_index);

/**
 * \brief Get what may be covered by a glyph.
 * \param min, max out: relative to the em size, y axis pointing downwards
 * \param needs_text_color out: whether the text color matters for rendering,
 * as it's used within a blend mode which isn't linear. Can be NULL.
 */
bool ass_colr_get_bounds(ASS_Renderer *render_priv, const ASS_Font *font,
                         int face_index, int glyph_index,
                         double min[2], double max[2], bool *needs_text_color);

/**
 * \brief Render a glyph.
 * \param ppem em size in pixels
 * \param text_color in the format of ASS_Image, alpha is ignored. Only has an
 * effect if it's needed, see ass_colr_get_bounds.
 * \param max_size maximum width and height of the result
 * \return false if the glyph is invalid, too complex or memory is exhausted
 */
bool ass_colr_render(ASS_Renderer *render_priv, const ASS_Font *font, int face_index,
                     int glyph_index, int ppem, uint32_t text_color, int max_size,
                     ColrImage *image);

/**
 * \brief Like ass_colr_render, but only use the outline of the glyph itself.
 */
bool ass_colr_render_text(ASS_Renderer *render_priv, const ASS_Font *font, int face_index,
                          int glyph_index, int ppem, int max_size, ColrImage *image);

void ass_colr_free_image(ColrImage *image);
void ass_colr_done(ASS_Renderer *render_priv);

#endif /* LIBASS_COLR_H */
