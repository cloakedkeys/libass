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

#ifndef LIBASS_FONT_H
#define LIBASS_FONT_H

#include <stdint.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#if FREETYPE_MAJOR == 2 && FREETYPE_MINOR < 5
// Color bitmaps aren't supported, so no font has any
#define FT_HAS_COLOR(face) 0
#define FT_LOAD_COLOR 0
#define FT_PIXEL_MODE_BGRA FT_PIXEL_MODE_MAX
#endif

typedef struct ass_font ASS_Font;

#include "ass.h"
#include "ass_types.h"
#include "ass_fontselect.h"
#include "ass_cache.h"
#include "ass_outline.h"
#include "ass_arabic_charmap.h"

#define VERTICAL_LOWER_BOUND 0x02f1

#define ASS_FONT_MAX_FACES 10
#define DECO_UNDERLINE     1
#define DECO_STRIKETHROUGH 2
#define DECO_ROTATE        4
#define DECO_ONLY          8    // without the glyph itself

struct ass_font {
    ASS_FontDesc desc;
    ASS_Library *library;
    FT_Library ftlibrary;
    int faces_uid[ASS_FONT_MAX_FACES];
    FT_Face faces[ASS_FONT_MAX_FACES];
    struct hb_font_t *hb_fonts[ASS_FONT_MAX_FACES];
    int n_faces;
    // Faces to be searched for text, in this order. These are the same as if
    // color glyphs were disabled, so some of the others may only be used for emoji.
    int text_faces[ASS_FONT_MAX_FACES];
    int n_text_faces;
    bool is_requested;          // whether faces[0] matched desc.family directly
    // Results for text, only used if color glyphs are enabled. The index is a hash;
    // the size is a prime, as many emoji and symbols only differ in higher bits.
    struct {
        uint32_t symbol;
        uint8_t face_index;
        bool needs_color;
    } text_symbols[1009];
};

void ass_charmap_magic(ASS_Library *library, FT_Face face);
ASS_Font *ass_font_new(ASS_Renderer *render_priv, ASS_FontDesc *desc);
void ass_face_set_size(FT_Face face, double size);
bool ass_face_has_color_bitmaps(FT_Face face);
bool ass_face_has_color(FT_Face face);
int ass_face_find_strike(FT_Face face, double size);
double ass_face_get_em_size(FT_Face face);
int ass_face_get_weight(FT_Face face);
FT_Long ass_face_get_style_flags(FT_Face face);
bool ass_face_is_postscript(FT_Face face);
void ass_font_get_asc_desc(ASS_Font *font, int face_index,
                           int *asc, int *desc);
// Whether to prefer a glyph with inherent colors
typedef enum {
    PRESENTATION_DEFAULT,
    PRESENTATION_TEXT,
    PRESENTATION_COLOR,
} Presentation;

bool ass_is_emoji(uint32_t symbol);
int ass_font_get_index(ASS_FontSelector *fontsel, ASS_Font *font,
                       uint32_t symbol, Presentation presentation, int preferred_face,
                       int *face_index, int *glyph_index, bool *use_color);
uint32_t ass_font_index_magic(FT_Face face, uint32_t symbol);
bool ass_font_get_glyph(ASS_Font *font, int face_index, int index,
                        ASS_Hinting hinting);
bool ass_font_load_strike_metrics(FT_Face face, int glyph_index);
double ass_face_get_strike_shift(FT_Face face);
bool ass_font_load_plain_glyph(ASS_Font *font, int face_index, int glyph_index);
void ass_font_clear(ASS_Font *font);

bool ass_get_rotation_offset(FT_Face face, ASS_Vector *offs);
bool ass_get_glyph_outline(ASS_Outline *outline, int32_t *advance,
                           FT_Face face, unsigned flags);

FT_Face ass_face_open(ASS_Library *lib, FT_Library ftlib, const char *path,
                      const char *postscript_name, int index);
FT_Face ass_face_stream(ASS_Library *lib, FT_Library ftlib, const char *name,
                        const ASS_FontStream *stream, int index);

#endif                          /* LIBASS_FONT_H */
