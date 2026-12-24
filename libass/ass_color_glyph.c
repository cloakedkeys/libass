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

#include "config.h"
#include "ass_compat.h"

#include <float.h>
#include <math.h>

#include "ass_color_glyph.h"
#include "ass_colr.h"

// Largest size of a bitmap; common ones in fonts are up to 160 pixels
#define MAX_SOURCE_SIZE 1536
// Em sizes used for rendering COLR glyphs, all of them are powers of two
#define MIN_COLR_SIZE 64
#define MAX_COLR_SIZE 1024
// Only matters for huge frames, as larger glyphs are clipped
#define MAX_COLOR_BITMAP_AREA (1 << 26)
// Bounds the work per pixel if a glyph is minified along one direction only
#define MAX_SAMPLES 16
// Larger borders use a smaller version of the glyph
#define MAX_FIELD_PADDING 256
// Precision and range of the ratio between horizontal and vertical border size
#define RATIO_STEPS 32
#define RATIO_MAX (5 * RATIO_STEPS)

// Order of the interleaved components of ColorSource
enum { SRC_ALPHA, SRC_RED, SRC_GREEN, SRC_BLUE, SRC_SHAPE, SRC_TEXT };
// Unused components allow handling whole pixels as uint64_t
#define SRC_SIZE 8


// Glyph sources

// Rounded up, so no pixels get lost at the right and bottom
static inline int level_size(int size, int level)
{
    return (size + (1 << level) - 1) >> level;
}

/*
 * Each level is surrounded by empty pixels, so sampling near the edges doesn't
 * need special treatment. Position (0, 0) is the first pixel after those.
 */
static inline ptrdiff_t level_stride(const ColorSource *src, int level)
{
    return SRC_SIZE * ((ptrdiff_t) level_size(src->w, level) + 2);
}

static inline const uint8_t *level_pixels(const ColorSource *src, int level)
{
    return src->levels[level] + level_stride(src, level) + SRC_SIZE;
}

static inline int total_alpha(const uint8_t *pix)
{
    return FFMIN(pix[SRC_ALPHA] + pix[SRC_TEXT], 255);
}

/**
 * \brief Find out how much of each pixel is covered, regardless of translucency.
 * Pixels at an edge are only recognizable as being partly covered
 * because they are more transparent than their neighbors.
 * Isolated pixels are ignored: Apple Color Emoji uses barely visible ones in
 * the corners to mark the extents, which must not get a border.
 */
static void detect_shape(uint8_t *pixels, ptrdiff_t stride, int w, int h)
{
    const int min_alpha = 8;    // ignore what is hardly visible, e.g. noise
    for (int y = 0; y < h; y++) {
        uint8_t *pix = pixels + y * stride;
        for (int x = 0; x < w; x++, pix += SRC_SIZE) {
            int alpha = total_alpha(pix), max = 0;
            if (alpha < min_alpha || alpha == 255) {
                pix[SRC_SHAPE] = alpha == 255 ? 255 : 0;
                continue;
            }
            for (int i = -1; i <= 1; i++)
                for (int j = -1; j <= 1; j++)
                    if (i || j)
                        max = FFMAX(max, total_alpha(pix + i * stride + j * SRC_SIZE));
            if (max < min_alpha) {
                pix[SRC_SHAPE] = 0;
                continue;
            }
            max = FFMAX(max, alpha);
            pix[SRC_SHAPE] = (255 * alpha + max / 2) / max;
        }
    }
}

/**
 * \param w, h size of dst
 */
static void halve_level(uint8_t *dst, ptrdiff_t dst_stride,
                        const uint8_t *src, ptrdiff_t src_stride, int w, int h)
{
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < SRC_SIZE * w; x++) {
            const uint8_t *pix = src + 2 * (x & -SRC_SIZE) + (x & (SRC_SIZE - 1));
            dst[x] = (pix[0] + pix[SRC_SIZE] +
                      pix[src_stride] + pix[src_stride + SRC_SIZE] + 2) >> 2;
        }
        dst += dst_stride;
        src += 2 * src_stride;
    }
}

/**
 * \brief Allocate all levels.
 * \param src size has to be set already
 * \return size in bytes, 0 if failed
 */
static size_t alloc_source(ColorSource *src)
{
    size_t size = 0, offsets[MAX_COLOR_LEVELS];
    int n_levels = 0;
    do {
        offsets[n_levels] = size;
        size += level_stride(src, n_levels) * (level_size(src->h, n_levels) + 2);
    } while (++n_levels < MAX_COLOR_LEVELS && FFMAX(src->w, src->h) >> n_levels);

    uint8_t *buf = calloc(1, size);
    if (!buf)
        return 0;
    for (int i = 0; i < n_levels; i++)
        src->levels[i] = buf + offsets[i];
    src->n_levels = n_levels;
    return size;
}

/**
 * \brief Calculate everything that depends on the colors of the first level.
 */
static void finish_source(ColorSource *src)
{
    detect_shape(src->levels[0] + level_stride(src, 0) + SRC_SIZE,
                 level_stride(src, 0), src->w, src->h);
    for (int i = 1; i < src->n_levels; i++) {
        ptrdiff_t dst_stride = level_stride(src, i);
        halve_level(src->levels[i] + dst_stride + SRC_SIZE, dst_stride,
                    level_pixels(src, i - 1), level_stride(src, i - 1),
                    level_size(src->w, i), level_size(src->h, i));
    }
}

static size_t load_strike(const ColorSourceHashKey *k, ColorSource *v)
{
    FT_Face face = k->font->faces[k->face_index];
    if (FT_Select_Size(face, k->size) ||
            FT_Load_Glyph(face, k->glyph_index, FT_LOAD_COLOR)) {
        ass_msg(k->font->library, MSGL_WARN,
                "Error loading color glyph, index %d", k->glyph_index);
        return 0;
    }
    const FT_Bitmap *bitmap = &face->glyph->bitmap;
    if (!bitmap->width || !bitmap->rows)
        return 0;   // e.g. space
    if (bitmap->pixel_mode != FT_PIXEL_MODE_BGRA || bitmap->pitch < 0 ||
            bitmap->width > MAX_SOURCE_SIZE || bitmap->rows > MAX_SOURCE_SIZE) {
        ass_msg(k->font->library, MSGL_WARN,
                "Unsupported color glyph, index %d", k->glyph_index);
        return 0;
    }

    v->w = bitmap->width;
    v->h = bitmap->rows;
    v->ppem = FFMAX(face->size->metrics.y_ppem, 1);
    v->left = face->glyph->bitmap_left;
    v->top  = face->glyph->bitmap_top - ass_lrint(ass_face_get_strike_shift(face) * v->ppem);
    size_t size = alloc_source(v);
    if (!size)
        return 0;

    ptrdiff_t stride = level_stride(v, 0);
    uint8_t *pixels = v->levels[0] + stride + SRC_SIZE;
    for (int y = 0; y < v->h; y++) {
        const uint8_t *src = bitmap->buffer + (ptrdiff_t) y * bitmap->pitch;
        uint8_t *dst = pixels + y * stride;
        for (int x = 0; x < v->w; x++, src += 4, dst += SRC_SIZE) {
            dst[SRC_ALPHA] = src[3];
            dst[SRC_RED]   = FFMIN(src[2], src[3]);
            dst[SRC_GREEN] = FFMIN(src[1], src[3]);
            dst[SRC_BLUE]  = FFMIN(src[0], src[3]);
        }
    }
    finish_source(v);
    return size;
}

static inline uint8_t to_8bit(uint16_t val)
{
    return (val * 255u + 32895) >> 16;      // round(val / 257)
}

static size_t render_colr(ASS_Renderer *render_priv, const ColorSourceHashKey *k,
                          ColorSource *v)
{
    ColrImage image;
    if (!ass_colr_render(render_priv, k->font, k->face_index, k->glyph_index,
                         k->size, MAX_SOURCE_SIZE, &image)) {
        ass_msg(k->font->library, MSGL_WARN,
                "Cannot render color glyph, index %d", k->glyph_index);
        if (!ass_colr_render_text(render_priv, k->font, k->face_index, k->glyph_index,
                                  k->size, MAX_SOURCE_SIZE, &image))
            return 0;
    }

    v->w = image.w;
    v->h = image.h;
    v->ppem = k->size;
    v->left = image.left;
    v->top  = image.top;
    size_t size = alloc_source(v);
    if (size) {
        ptrdiff_t stride = level_stride(v, 0);
        uint8_t *pixels = v->levels[0] + stride + SRC_SIZE;
        const uint16_t *src = image.pixels, *text = image.text;
        for (int y = 0; y < v->h; y++) {
            uint8_t *dst = pixels + y * stride;
            for (int x = 0; x < v->w; x++, src += 4, dst += SRC_SIZE) {
                int alpha = to_8bit(src[3]);
                if (text) {
                    dst[SRC_TEXT] = FFMIN(to_8bit(text[x]), alpha);
                    alpha -= dst[SRC_TEXT];
                }
                dst[SRC_ALPHA] = alpha;
                dst[SRC_RED]   = FFMIN(to_8bit(src[0]), alpha);
                dst[SRC_GREEN] = FFMIN(to_8bit(src[1]), alpha);
                dst[SRC_BLUE]  = FFMIN(to_8bit(src[2]), alpha);
            }
            if (text)
                text += v->w;
        }
        finish_source(v);
    }
    ass_colr_free_image(&image);
    return size;
}

size_t ass_color_source_construct(void *key, void *value, void *priv)
{
    ColorSourceHashKey *k = key;
    ColorSource *v = value;
    memset(v, 0, sizeof(*v));
    size_t size = ass_face_has_color_bitmaps(k->font->faces[k->face_index]) ?
        load_strike(k, v) : render_colr(priv, k, v);
    return FFMAX(size, 1);
}

/**
 * \param ppem size on the screen in pixels per em, only relevant for COLR
 */
static ColorSource *get_source(ASS_Renderer *render_priv, const GlyphHashKey *glyph,
                               double ppem)
{
    FT_Face face = glyph->font->faces[glyph->face_index];
    int size;
    if (ass_face_has_color_bitmaps(face)) {
        size = ass_face_find_strike(face, glyph->size);
    } else {
        size = MIN_COLR_SIZE;
        while (size < ppem && size < MAX_COLR_SIZE)
            size *= 2;
    }
    ColorSourceHashKey key = {
        .font = glyph->font,
        .face_index = glyph->face_index,
        .glyph_index = glyph->glyph_index,
        .size = size,
    };
    ColorSource *src =
        ass_cache_get(render_priv->cache.color_source_cache, &key, render_priv);
    return src && src->n_levels ? src : NULL;
}

bool ass_has_color_glyph(const GlyphHashKey *key)
{
    return key->font->desc.color &&
        (ass_face_has_color_bitmaps(key->font->faces[key->face_index]) ||
         ass_colr_has_glyph(key->font, key->face_index, key->glyph_index));
}

bool ass_color_glyph_init(ASS_Renderer *render_priv, const GlyphHashKey *key,
                          OutlineHashValue *v)
{
    FT_Face face = key->font->faces[key->face_index];
    ColorGlyph *color = &v->color;
    bool is_bitmap = ass_face_has_color_bitmaps(face);
    if (is_bitmap) {
        const ColorSource *src = get_source(render_priv, key, 0);
        if (src) {
            double scale = 1.0 / src->ppem;
            color->src_min[0] =  src->left * scale;
            color->src_min[1] = -src->top  * scale;
            color->src_max[0] = color->src_min[0] + src->w * scale;
            color->src_max[1] = color->src_min[1] + src->h * scale;
        }
    } else if (!ass_colr_get_bounds(key->font, key->face_index, key->glyph_index,
                                    color->src_min, color->src_max)) {
        return false;
    }

    ass_face_set_size(face, key->size);
    if (!(is_bitmap ? ass_font_load_strike_metrics(face, key->glyph_index) :
          ass_font_load_plain_glyph(key->font, key->face_index, key->glyph_index)))
        return false;
    if (!ass_get_glyph_outline(&v->outline[0], &v->advance, face, key->flags | DECO_ONLY))
        return false;

    color->present = true;
    color->map[0][0] = color->map[1][1] = ass_face_get_em_size(face);
    ASS_Vector offs;
    if (key->flags & DECO_ROTATE && ass_get_rotation_offset(face, &offs)) {
        // same as ass_outline_rotate_90
        double (*map)[3] = color->map;
        for (int i = 0; i < 3; i++) {
            double x = map[0][i];
            map[0][i] =  map[1][i];
            map[1][i] = -x;
        }
        map[0][2] += offs.x;
        map[1][2] += offs.y;
    }

    // v->cbox is set by the caller, but only based on the outline
    for (int i = 0; i < 2; i++) {
        double a = color->map[i][2], b = a;
        for (int j = 0; j < 2; j++) {
            a += color->map[i][j] * color->src_min[j];
            b += color->map[i][j] * color->src_max[j];
        }
        color->min[i] = FFMIN(a, b);
        color->max[i] = FFMAX(a, b);
    }
    return true;
}

void ass_color_glyph_init_border(const BorderHashKey *key, double stroker_precision,
                                 OutlineHashValue *v)
{
    double scale[2] = { ldexp(1, key->scale_ord_x), ldexp(1, key->scale_ord_y) };
    double border[2] = {
        key->border.x * stroker_precision, key->border.y * stroker_precision
    };
    ColorGlyph *color = &v->color;
    *color = key->outline->color;
    color->is_border = true;
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 3; j++)
            color->map[i][j] *= scale[i];
        color->min[i] = color->min[i] * scale[i] - border[i];
        color->max[i] = color->max[i] * scale[i] + border[i];
        // Axes of the source can only be swapped, but not rotated freely
        for (int j = 0; j < 2; j++)
            if (color->map[i][j])
                color->border[j] = border[i] / fabs(color->map[i][j]);
    }
}


// Borders

/*
 * The distance to the shape is calculated once and works for any border size,
 * so animating it is cheap. If horizontal and vertical size differ, distances
 * are measured in a space stretched such that both are the same.
 *
 * To be accurate for antialiased shapes, the edge within each pixel is
 * approximated by a line segment. The nearest one is found approximately by
 * propagating it from pixel to pixel (8SSEDT).
 */

typedef struct {
    float x, y;                 // center
    float dir_x, dir_y;         // unit vector along the edge
    float half_length;
} EdgeSegment;

/**
 * \brief Get the distance from the center of a pixel to the edge within it.
 * \param nx, ny unit vector orthogonal to the edge
 * \param coverage part of the pixel that's inside
 * \return positive if the center is outside
 */
static float edge_distance(float nx, float ny, float coverage)
{
    float a = fabsf(nx), b = fabsf(ny);
    float max = FFMAX(a, b), min = FFMIN(a, b);
    float corner = 0.5f * min / max;    // area cut off by an edge through a corner
    if (coverage < corner)
        return 0.5f * (max + min) - sqrtf(2 * max * min * coverage);
    if (coverage > 1 - corner)
        return sqrtf(2 * max * min * (1 - coverage)) - 0.5f * (max + min);
    return (0.5f - coverage) * max;
}

/**
 * \param pix shape component of the pixel
 */
static bool get_edge(const uint8_t *pix, ptrdiff_t stride, int x, int y,
                     float scale_x, float scale_y, EdgeSegment *res)
{
    int shape = pix[0];
    if (!shape)
        return false;
    int l = pix[-SRC_SIZE], r = pix[SRC_SIZE];
    int t = pix[-stride], b = pix[stride];
    if (shape == 255 && l && r && t && b)
        return false;

    int tl = pix[-stride - SRC_SIZE], tr = pix[-stride + SRC_SIZE];
    int bl = pix[ stride - SRC_SIZE], br = pix[ stride + SRC_SIZE];
    float nx = tr + br - tl - bl + 1.41421356f * (r - l);
    float ny = bl + br - tl - tr + 1.41421356f * (b - t);
    float len = sqrtf(nx * nx + ny * ny);
    if (len < 1) {  // e.g. isolated pixel, use its center
        *res = (EdgeSegment) { .x = x * scale_x, .y = y * scale_y };
        return true;
    }
    nx /= len;
    ny /= len;

    float dist = edge_distance(nx, ny, shape / 255.0f);
    float dir_x = -ny * scale_x, dir_y = nx * scale_y;
    float stretch = sqrtf(dir_x * dir_x + dir_y * dir_y);
    *res = (EdgeSegment) {
        .x = (x + nx * dist) * scale_x,
        .y = (y + ny * dist) * scale_y,
        .dir_x = dir_x / stretch,
        .dir_y = dir_y / stretch,
        .half_length = 0.5f * stretch / FFMAX(fabsf(nx), fabsf(ny)),
    };
    return true;
}

typedef struct {
    float dist2;                // squared distance to the center of the segment
    float x, y;                 // center of the segment
    int32_t segment;            // or one of the following
} NearestEdge;

enum {
    EDGE_UNKNOWN = -1,
    EDGE_IRRELEVANT = -2,       // so far inside that it can't affect borders
};
#define MAX_INSIDE_DISTANCE 2

static inline void try_edge(NearestEdge *cur, const NearestEdge *other, float x, float y)
{
    float dx = x - other->x, dy = y - other->y;
    float dist2 = dx * dx + dy * dy;
    if (dist2 < cur->dist2) {
        *cur = *other;
        cur->dist2 = dist2;
    }
}

static inline float segment_distance(const EdgeSegment *segment, float x, float y)
{
    float dx = x - segment->x, dy = y - segment->y;
    float along = fabsf(dx * segment->dir_x + dy * segment->dir_y);
    float over = FFMAX(along - segment->half_length, 0);
    float across2 = dx * dx + dy * dy - along * along;
    return sqrtf(FFMAX(across2, 0) + over * over);
}

/**
 * \brief Pass on the nearest edges from the previous row and within a row.
 * \param prev offset of the previous row
 */
static void propagate_row(NearestEdge *row, ptrdiff_t prev, int w,
                          float scale_x, float y, int pad_x)
{
    for (int x = 0; x < w; x++) {
        float pos = (x - pad_x) * scale_x;
        NearestEdge *cur = &row[x];
        if (cur->segment == EDGE_IRRELEVANT)
            continue;
        try_edge(cur, cur + prev - 1, pos, y);
        try_edge(cur, cur + prev,     pos, y);
        try_edge(cur, cur + prev + 1, pos, y);
        try_edge(cur, cur - 1,        pos, y);
    }
    for (int x = w - 1; x >= 0; x--)
        if (row[x].segment != EDGE_IRRELEVANT)
            try_edge(&row[x], &row[x + 1], (x - pad_x) * scale_x, y);
}

/**
 * \param pix shape component of the pixel
 * \param x, y, w, h position and size of the whole shape
 */
static bool is_far_inside(const uint8_t *pix, ptrdiff_t stride, int x, int y, int w, int h)
{
    const int dist = MAX_INSIDE_DISTANCE;
    if (x < dist || y < dist || x >= w - dist || y >= h - dist)
        return false;
    for (int i = -dist; i <= dist; i++)
        if (pix[i * stride] != 255 || pix[i * SRC_SIZE] != 255)
            return false;
    return pix[-stride - SRC_SIZE] == 255 && pix[-stride + SRC_SIZE] == 255 &&
           pix[ stride - SRC_SIZE] == 255 && pix[ stride + SRC_SIZE] == 255;
}

static void ratio_to_scale(int ratio, float *scale_x, float *scale_y)
{
    float scale = exp2f(abs(ratio) / (float) RATIO_STEPS);
    *scale_x = ratio < 0 ? scale : 1;
    *scale_y = ratio > 0 ? scale : 1;
}

size_t ass_distance_field_construct(void *key, void *value, void *priv)
{
    DistanceFieldHashKey *k = key;
    DistanceField *v = value;
    memset(v, 0, sizeof(*v));

    const ColorSource *src = k->source;
    const uint8_t *shape = level_pixels(src, k->level) + SRC_SHAPE;
    ptrdiff_t shape_stride = level_stride(src, k->level);
    int src_w = level_size(src->w, k->level);
    int src_h = level_size(src->h, k->level);
    int w = src_w + 2 * k->pad_x;
    int h = src_h + 2 * k->pad_y;
    float scale_x, scale_y;
    ratio_to_scale(k->ratio, &scale_x, &scale_y);

    // Add an empty pixel on each side to avoid having to check bounds
    ptrdiff_t stride = w + 2;
    size_t n_nearest = (size_t) stride * (h + 2);
    int16_t *dist = ass_realloc_array(NULL, (size_t) w * h, sizeof(*dist));
    NearestEdge *nearest = ass_realloc_array(NULL, n_nearest, sizeof(*nearest));
    EdgeSegment *segments =
        ass_realloc_array(NULL, (size_t) src_w * src_h, sizeof(*segments));
    if (!dist || !nearest || !segments)
        goto fail;

    for (size_t i = 0; i < n_nearest; i++)
        nearest[i] = (NearestEdge) { FLT_MAX, 1e9, 1e9, EDGE_UNKNOWN };
    NearestEdge *first = nearest + stride + 1;
    int n_segments = 0;
    for (int y = 0; y < src_h; y++)
        for (int x = 0; x < src_w; x++) {
            const uint8_t *pix = shape + y * shape_stride + SRC_SIZE * x;
            NearestEdge *cur = &first[(y + k->pad_y) * stride + x + k->pad_x];
            EdgeSegment *segment = &segments[n_segments];
            if (is_far_inside(pix, shape_stride, x, y, src_w, src_h)) {
                cur->segment = EDGE_IRRELEVANT;
            } else if (get_edge(pix, shape_stride, x, y, scale_x, scale_y, segment)) {
                float dx = x * scale_x - segment->x, dy = y * scale_y - segment->y;
                *cur = (NearestEdge) {
                    dx * dx + dy * dy, segment->x, segment->y, n_segments++
                };
            }
        }
    if (!n_segments)
        goto fail;

    for (int y = 0; y < h; y++)
        propagate_row(first + y * stride, -stride, w,
                      scale_x, (y - k->pad_y) * scale_y, k->pad_x);
    for (int y = h - 1; y >= 0; y--)
        propagate_row(first + y * stride, stride, w,
                      scale_x, (y - k->pad_y) * scale_y, k->pad_x);

    // Larger distances than needed for any border using this field are limited
    float limit = FFMAX(k->pad_x * scale_x, k->pad_y * scale_y) + 2 * FFMAX(scale_x, scale_y);
    v->frac_bits = 0;
    while (v->frac_bits < 10 && ldexpf(limit, v->frac_bits + 1) <= INT16_MAX)
        v->frac_bits++;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int index = first[y * stride + x].segment;
            if (index < 0) {
                // All others can be reached from an edge
                assert(index == EDGE_IRRELEVANT);
                dist[y * w + x] = index == EDGE_IRRELEVANT ?
                    -MAX_INSIDE_DISTANCE * (1 << v->frac_bits) : INT16_MAX;
                continue;
            }
            const EdgeSegment *segment = &segments[index];
            int src_x = x - k->pad_x, src_y = y - k->pad_y;
            float val = segment_distance(segment, src_x * scale_x, src_y * scale_y);
            bool inside = src_x >= 0 && src_y >= 0 && src_x < src_w && src_y < src_h &&
                shape[src_y * shape_stride + SRC_SIZE * src_x] >= 128;
            val = inside ? FFMAX(-val, -MAX_INSIDE_DISTANCE) : val;
            dist[y * w + x] = lrintf(FFMIN(ldexpf(val, v->frac_bits), INT16_MAX));
        }

    free(nearest);
    free(segments);
    v->w = w;
    v->h = h;
    v->dist = dist;
    return (size_t) w * h * sizeof(*dist);

fail:
    free(dist);
    free(nearest);
    free(segments);
    return 1;
}


// Drawing

// Position within the source for a pixel on the screen, and how it changes
typedef struct {
    double x, y;
    double dx[2], dy[2];        // change per pixel to the right and downwards
} SourcePos;

static inline bool get_source_pos(const double inv[3][3], double x, double y, SourcePos *pos)
{
    double z = inv[2][0] * x + inv[2][1] * y + inv[2][2];
    if (!(z > 1e-9))
        return false;           // behind the camera
    z = 1 / z;
    pos->x = (inv[0][0] * x + inv[0][1] * y + inv[0][2]) * z;
    pos->y = (inv[1][0] * x + inv[1][1] * y + inv[1][2]) * z;
    for (int i = 0; i < 2; i++) {
        pos->dx[i] = (inv[0][i] - pos->x * inv[2][i]) * z;
        pos->dy[i] = (inv[1][i] - pos->y * inv[2][i]) * z;
    }
    return true;
}

static bool invert_matrix(double res[3][3], const double m[3][3])
{
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            int i1 = (i + 1) % 3, i2 = (i + 2) % 3;
            int j1 = (j + 1) % 3, j2 = (j + 2) % 3;
            res[i][j] = m[j1][i1] * m[j2][i2] - m[j1][i2] * m[j2][i1];
        }
    double det = m[0][0] * res[0][0] + m[0][1] * res[1][0] + m[0][2] * res[2][0];
    if (!(fabs(det) > 1e-12))
        return false;           // e.g. \fscx0
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            res[i][j] /= det;
    return true;
}

/*
 * Sampling works on all components of a pixel at once by splitting an uint64_t
 * into two groups of four 16-bit values. This is independent of endianness.
 */
#define COMPONENT_MASK 0x00FF00FF00FF00FFULL

static inline uint64_t read_pixel(const uint8_t *pix)
{
    uint64_t res;
    memcpy(&res, pix, sizeof(res));
    return res;
}

static inline uint64_t mix(uint64_t a, uint64_t b, unsigned frac)
{
    const uint64_t round = 0x0080008000800080ULL;
    return ((a * (256 - frac) + b * frac + round) >> 8) & COMPONENT_MASK;
}

typedef struct {
    const uint8_t *pixels;      // including the surrounding empty ones
    ptrdiff_t stride;
    int max_x, max_y;
} Sampler;

/**
 * \param x, y position in 24.8 fixed point relative to the center of the
 *             first empty pixel
 */
static inline void add_sample(uint64_t sum[2], const Sampler *s, int32_t x, int32_t y)
{
    if (x < 0 || y < 0)
        return;
    int32_t x0 = x >> 8, y0 = y >> 8;
    if (x0 > s->max_x || y0 > s->max_y)
        return;
    const uint8_t *pix = s->pixels + y0 * s->stride + SRC_SIZE * x0;
    uint64_t tl = read_pixel(pix), tr = read_pixel(pix + SRC_SIZE);
    pix += s->stride;
    uint64_t bl = read_pixel(pix), br = read_pixel(pix + SRC_SIZE);
    if (!(tl | tr | bl | br))
        return;
    x &= 255;
    y &= 255;
    for (int i = 0; i < 2; i++) {
        uint64_t top    = mix(tl >> 8 * i & COMPONENT_MASK, tr >> 8 * i & COMPONENT_MASK, x);
        uint64_t bottom = mix(bl >> 8 * i & COMPONENT_MASK, br >> 8 * i & COMPONENT_MASK, x);
        sum[i] += mix(top, bottom, y);
    }
}

/**
 * \brief Choose a level such that pixels aren't smaller than those on the
 * screen by a factor of two or more, at least along one direction.
 */
static int choose_level(const ColorSource *src, const SourcePos *center)
{
    double size = FFMIN(hypot(center->dx[0], center->dy[0]),
                        hypot(center->dx[1], center->dy[1]));
    int level = 0;
    while (size >= 2 && level < src->n_levels - 1) {
        size /= 2;
        level++;
    }
    return level;
}

/*
 * Everything below that is done for each pixel uses integers, except for
 * calculating positions with perspective. Positions within the source are
 * 24.8 fixed point, and pixels are processed in blocks. These are aligned to
 * the coordinate system of the glyph and not to the bitmap, so it doesn't
 * matter for the result which part of the glyph the bitmap covers.
 */
#define BLOCK_SIZE 8

/**
 * \brief Find the pixels of a row that can be affected by the source.
 * \param w, h size of the source
 * \param margin how much further than that it reaches
 * \param x0, x1 out: range within the bitmap
 */
static void get_row_span(const Bitmap *bm, int y, const double inv[3][3],
                         double w, double h, double margin, int *x0, int *x1)
{
    // Each of these linear functions has to be positive
    double edges[5][3];
    for (int i = 0; i < 3; i++) {
        edges[0][i] = inv[2][i];
        edges[1][i] = inv[0][i] + margin * inv[2][i];
        edges[2][i] = inv[1][i] + margin * inv[2][i];
        edges[3][i] = (w + margin) * inv[2][i] - inv[0][i];
        edges[4][i] = (h + margin) * inv[2][i] - inv[1][i];
    }
    double min = bm->left, max = bm->left + (double) bm->w;
    for (int i = 0; i < 5; i++) {
        const double *e = edges[i];
        // Largest value within the row of pixels, not only at their centers
        double offs = e[1] * (bm->top + y + 0.5) + e[2] + 0.5 * (fabs(e[0]) + fabs(e[1]));
        if (e[0] > 0)
            min = FFMAX(min, -offs / e[0] - 1);
        else if (e[0] < 0)
            max = FFMIN(max, -offs / e[0] + 1);
        else if (offs < 0)
            max = min;
    }
    *x0 = *x1 = 0;
    if (min < max) {
        *x0 = floor(min) - bm->left;
        *x1 = FFMIN((int) ceil(max) - bm->left, bm->w);
    }
}

// Calculates positions within the source for pixels of a row
typedef struct {
    const double (*inv)[3];
    double scale, offset;       // applied to positions afterwards
    bool perspective;
    // 32.32 fixed point, unused with perspective. Overflows are fine except
    // for the final result, which is close to the source.
    uint64_t dx[2], dy[2], base[2], row[2];
} Positions;

// Pixels are huge compared to the source beyond that
#define MAX_PIXEL_SIZE (1 << 20)

static bool init_positions(Positions *p, const double inv[3][3], double scale, double offset)
{
    *p = (Positions) {
        .inv = inv, .scale = scale, .offset = offset,
        .perspective = inv[2][0] || inv[2][1],
    };
    if (p->perspective)
        return true;
    if (!(inv[2][2] > 0))
        return false;
    for (int i = 0; i < 2; i++) {
        double val[3];
        for (int j = 0; j < 3; j++) {
            val[j] = inv[i][j] / inv[2][2] * scale;
            if (!(fabs(val[j]) < MAX_PIXEL_SIZE))
                return false;
        }
        // Use centers of pixels
        val[2] += 0.5 * (val[0] + val[1]) + offset;
        p->dx[i]   = llrint(ldexp(val[0], 32));
        p->dy[i]   = llrint(ldexp(val[1], 32));
        p->base[i] = llrint(ldexp(val[2], 32)) + (1 << 23);     // for rounding
    }
    return true;
}

static void start_row(Positions *p, int y)
{
    for (int i = 0; i < 2; i++)
        p->row[i] = p->base[i] + p->dy[i] * (uint64_t) (int64_t) y;
}

static inline int32_t to_position(double val)
{
    const double limit = MAX_PIXEL_SIZE;
    return ass_lrint(256 * FFMINMAX(val, -limit, limit));
}

/**
 * \param x, y first pixel, relative to the origin of the glyph
 */
static void get_positions(const Positions *p, int x, int y, int n,
                          int32_t pos_x[BLOCK_SIZE], int32_t pos_y[BLOCK_SIZE])
{
    if (!p->perspective) {
        for (int i = 0; i < n; i++) {
            uint64_t offs = (int64_t) x + i;
            pos_x[i] = (int64_t) (p->row[0] + p->dx[0] * offs) >> 24;
            pos_y[i] = (int64_t) (p->row[1] + p->dx[1] * offs) >> 24;
        }
        return;
    }
    const double (*inv)[3] = p->inv;
    double cy = y + 0.5;
    for (int i = 0; i < n; i++) {
        double cx = x + i + 0.5;
        double z = inv[2][0] * cx + inv[2][1] * cy + inv[2][2];
        z = z > 1e-9 ? p->scale / z : -1;       // behind the camera, see below
        double sx = (inv[0][0] * cx + inv[0][1] * cy + inv[0][2]) * z;
        double sy = (inv[1][0] * cx + inv[1][1] * cy + inv[1][2]) * z;
        pos_x[i] = z > 0 ? to_position(sx + p->offset) : -256 * MAX_PIXEL_SIZE;
        pos_y[i] = z > 0 ? to_position(sy + p->offset) : -256 * MAX_PIXEL_SIZE;
    }
}

/**
 * \brief Get the range of pixels up to the end of the current block.
 */
static inline int block_length(int x, int end)
{
    return FFMIN(BLOCK_SIZE - (x & (BLOCK_SIZE - 1)), end - x);
}

/**
 * \brief Get how the position changes from pixel to pixel for a whole block.
 */
static bool get_footprint(const double inv[3][3], int x, int y, SourcePos *pos)
{
    return get_source_pos(inv, (x & -BLOCK_SIZE) + 0.5 * BLOCK_SIZE, y + 0.5, pos);
}

// Offsets of all samples within a pixel, their number is a power of two
typedef struct {
    int order;
    int32_t x[MAX_SAMPLES * MAX_SAMPLES], y[MAX_SAMPLES * MAX_SAMPLES];
} SamplePattern;

static inline int sample_order(double dx, double dy, double scale)
{
    double size = sqrt(dx * dx + dy * dy) * scale - 0.01;
    int order = 0;
    while (size > 1 << order && 1 << order < MAX_SAMPLES)
        order++;
    return order;
}

static void init_samples(SamplePattern *samples, const SourcePos *pos, double scale)
{
    int ord_x = sample_order(pos->dx[0], pos->dy[0], scale);
    int ord_y = sample_order(pos->dx[1], pos->dy[1], scale);
    int nx = 1 << ord_x, ny = 1 << ord_y;
    samples->order = ord_x + ord_y;
    for (int i = 0; i < nx * ny; i++) {
        double sx = (i % nx + 0.5) / nx - 0.5;
        double sy = (i / nx + 0.5) / ny - 0.5;
        samples->x[i] = to_position((sx * pos->dx[0] + sy * pos->dx[1]) * scale);
        samples->y[i] = to_position((sx * pos->dy[0] + sy * pos->dy[1]) * scale);
    }
}

/**
 * \param dst planes, starting with the shape
 */
static void sample_block(uint8_t *const dst[1 + N_COLOR_PLANES], const Sampler *sampler,
                         const SamplePattern *samples,
                         const int32_t *pos_x, const int32_t *pos_y, int n)
{
    int count = 1 << samples->order;
    for (int i = 0; i < n; i++) {
        uint64_t sum[2] = {0};
        for (int j = 0; j < count; j++)
            add_sample(sum, sampler, pos_x[i] + samples->x[j], pos_y[i] + samples->y[j]);
        if (!(sum[0] | sum[1]))
            continue;

        uint8_t res[SRC_SIZE];
        uint16_t parts[2][4];
        memcpy(parts, sum, sizeof(parts));
        const uint16_t one = 1;
        bool little_endian = *(const uint8_t *) &one;
        for (int j = 0; j < SRC_SIZE; j++)
            res[j] = (parts[little_endian ? j & 1 : ~j & 1][j >> 1] + count / 2) >> samples->order;

        // Both parts of alpha were rounded separately
        uint8_t alpha = FFMIN(res[SRC_ALPHA], 255 - res[SRC_TEXT]);
        dst[0][i] = res[SRC_SHAPE];
        dst[1 + PLANE_TEXT ][i] = res[SRC_TEXT];
        dst[1 + PLANE_ALPHA][i] = alpha;
        dst[1 + PLANE_RED  ][i] = FFMIN(res[SRC_RED],   alpha);
        dst[1 + PLANE_GREEN][i] = FFMIN(res[SRC_GREEN], alpha);
        dst[1 + PLANE_BLUE ][i] = FFMIN(res[SRC_BLUE],  alpha);
    }
}

static void draw_glyph(Bitmap *bm, const ColorSource *src, int level,
                       const double inv[3][3])
{
    const Sampler sampler = {
        .pixels = src->levels[level],
        .stride = level_stride(src, level),
        .max_x = level_size(src->w, level),
        .max_y = level_size(src->h, level),
    };
    double scale = ldexp(1, -level);
    Positions positions;
    SamplePattern samples;
    SourcePos footprint;
    // Pixel centers are at half-integers, but there is one more empty pixel
    if (!init_positions(&positions, inv, scale, 0.5))
        return;
    if (!positions.perspective) {
        if (!get_source_pos(inv, 0, 0, &footprint))
            return;
        init_samples(&samples, &footprint, scale);
    }

    for (int row = 0; row < bm->h; row++) {
        int start, end, y = bm->top + row;
        get_row_span(bm, row, inv, src->w, src->h, 1 / scale, &start, &end);
        start_row(&positions, y);
        end += bm->left;
        for (int n, x = bm->left + start; x < end; x += n) {
            n = block_length(x, end);
            if (positions.perspective) {
                if (!get_footprint(inv, x, y, &footprint))
                    continue;
                init_samples(&samples, &footprint, scale);
            }
            int32_t pos_x[BLOCK_SIZE], pos_y[BLOCK_SIZE];
            get_positions(&positions, x, y, n, pos_x, pos_y);

            ptrdiff_t offs = row * bm->stride + x - bm->left;
            uint8_t *dst[1 + N_COLOR_PLANES] = { bm->buffer + offs };
            for (int i = 0; i < N_COLOR_PLANES; i++)
                dst[1 + i] = bm->color[i].buffer + offs;
            sample_block(dst, &sampler, &samples, pos_x, pos_y, n);
        }
    }
}

/**
 * \brief Interpolate a distance, positions outside are moved to the edge.
 * \param x, y position relative to the center of the first pixel
 * \return distance with 16 more fractional bits, always fits as this is
 * a weighted average of 16-bit values
 */
static inline int32_t sample_distance(const DistanceField *field, int32_t x, int32_t y)
{
    x = FFMINMAX(x, 0, 256 * (field->w - 1) - 1);
    y = FFMINMAX(y, 0, 256 * (field->h - 1) - 1);
    const int16_t *row = field->dist + (ptrdiff_t) (y >> 8) * field->w + (x >> 8);
    x &= 255;
    y &= 255;
    int32_t top = row[0] * (256 - x) + row[1] * x;
    row += field->w;
    int32_t bottom = row[0] * (256 - x) + row[1] * x;
    return top * (256 - y) + bottom * y;
}

/*
 * Coverage of a pixel is its distance to the edge of the border in pixels on
 * the screen, plus 0.5. To convert the distance, find out how much it changes
 * from pixel to pixel. This is measured over a distance of at least about one
 * pixel of the field, as it isn't precise enough otherwise.
 */
typedef struct {
    int32_t size;               // border size, like sample_distance
    int32_t dx[2], dy[2];       // half of the distance used for measuring
    int shift, depth_shift;     // to get at most MAX_GRADIENT
} BorderParams;

// Limited such that sums of two squares are less than 2^22. Up to that, square
// roots in single precision are exact when rounded down.
#define MAX_GRADIENT 1447
// Pixels at least that far from the edge are either 0 or 255 for any gradient
#define MAX_DEPTH 1024

/**
 * \param max_slope how fast distances can change per pixel of the field
 */
static void init_border(BorderParams *params, const DistanceField *field,
                        float max_slope, const SourcePos *pos)
{
    double step[2] = {
        hypot(pos->dx[0], pos->dy[0]), hypot(pos->dx[1], pos->dy[1])
    };
    int zoom = 0;
    while (ldexp(FFMAX(step[0], step[1]), zoom) < 1 && zoom < 8)
        zoom++;
    for (int i = 0; i < 2; i++) {
        params->dx[i] = to_position(ldexp(0.5 * pos->dx[i], zoom));
        params->dy[i] = to_position(ldexp(0.5 * pos->dy[i], zoom));
    }
    double max = ldexp(max_slope * hypot(step[0], step[1]), zoom + field->frac_bits + 16);
    params->shift = zoom;
    while (params->shift < 31 && ldexp(max, -params->shift) > MAX_GRADIENT)
        params->shift++;
    params->depth_shift = params->shift - zoom;
}

static void border_block(uint8_t *dst, const DistanceField *field, const BorderParams *params,
                         const int32_t *pos_x, const int32_t *pos_y, int n)
{
    for (int i = 0; i < n; i++) {
        int32_t x = pos_x[i], y = pos_y[i], grad[2];
        int32_t depth = (params->size - sample_distance(field, x, y)) >> params->depth_shift;
        if (abs(depth) >= MAX_DEPTH) {
            dst[i] = depth > 0 ? 255 : 0;
            continue;
        }
        for (int j = 0; j < 2; j++) {
            int32_t dx = params->dx[j], dy = params->dy[j];
            grad[j] = (sample_distance(field, x + dx, y + dy) >> params->shift) -
                      (sample_distance(field, x - dx, y - dy) >> params->shift);
            grad[j] = FFMINMAX(grad[j], -MAX_GRADIENT, MAX_GRADIENT);
        }
        int32_t len = sqrtf(grad[0] * grad[0] + grad[1] * grad[1]);
        len = FFMAX(len, 1);
        int32_t val = 255 * depth + 128 * len;
        dst[i] = val > 0 ? FFMIN(val / len, 255) : 0;
    }
}

/**
 * \param size border size within the distance field
 */
static void draw_border(Bitmap *bm, const DistanceField *field, float size,
                        float max_slope, const double inv[3][3])
{
    Positions positions;
    SourcePos footprint;
    BorderParams params = { .size = lrintf(ldexpf(size, field->frac_bits + 16)) };
    if (!init_positions(&positions, inv, 1, -0.5))
        return;
    if (!positions.perspective) {
        if (!get_source_pos(inv, 0, 0, &footprint))
            return;
        init_border(&params, field, max_slope, &footprint);
    }

    for (int row = 0; row < bm->h; row++) {
        // The field is large enough, so there is no border outside of it
        int start, end, y = bm->top + row;
        get_row_span(bm, row, inv, field->w, field->h, 0, &start, &end);
        start_row(&positions, y);
        end += bm->left;
        for (int n, x = bm->left + start; x < end; x += n) {
            n = block_length(x, end);
            if (positions.perspective) {
                if (!get_footprint(inv, x, y, &footprint))
                    continue;
                init_border(&params, field, max_slope, &footprint);
            }
            int32_t pos_x[BLOCK_SIZE], pos_y[BLOCK_SIZE];
            get_positions(&positions, x, y, n, pos_x, pos_y);
            border_block(bm->buffer + row * bm->stride + x - bm->left,
                         field, &params, pos_x, pos_y, n);
        }
    }
}

static const DistanceField *get_field(ASS_Renderer *render_priv, ColorSource *src,
                                      const double border[2], int *level,
                                      int pad[2], float *size, float *max_slope)
{
    // Limit the size of the field, details don't matter for such large borders
    while (ldexp(FFMAX(border[0], border[1]), -*level) > MAX_FIELD_PADDING &&
           *level < src->n_levels - 1)
        ++*level;

    double x = ldexp(border[0], -*level), y = ldexp(border[1], -*level);
    if (!(FFMAX(x, y) <= 4 * MAX_FIELD_PADDING))
        return NULL;
    int ratio = x <= 0 ? -RATIO_MAX : y <= 0 ? RATIO_MAX :
        FFMINMAX(ass_lrint(RATIO_STEPS * log2(x / y)), -RATIO_MAX, RATIO_MAX);
    float scale_x, scale_y;
    ratio_to_scale(ratio, &scale_x, &scale_y);
    *size = FFMAX(x, y);
    *max_slope = FFMAX(scale_x, scale_y);
    // Rounded up to be reused by similar sizes
    pad[0] = ass_align(4, ceilf(*size / scale_x) + 2);
    pad[1] = ass_align(4, ceilf(*size / scale_y) + 2);

    DistanceFieldHashKey key = {
        .source = src,
        .level = *level,
        .ratio = ratio,
        .pad_x = pad[0],
        .pad_y = pad[1],
    };
    DistanceField *field =
        ass_cache_get(render_priv->cache.distance_field_cache, &key, render_priv);
    return field && field->dist ? field : NULL;
}

// Same as in ass_outline_transform_3d
static inline void project(const double m[3][3], double x, double y, double res[2])
{
    double z = 1 / FFMAX(m[2][0] * x + m[2][1] * y + m[2][2], 0.1);
    for (int i = 0; i < 2; i++)
        res[i] = (m[i][0] * x + m[i][1] * y + m[i][2]) * z;
}

/**
 * \brief Get the largest size at which any part of the glyph appears.
 * \param m transforms from the source to screen pixels
 */
static double get_screen_size(const ColorGlyph *color, const double m[3][3])
{
    double res = 0, corners[4][2];
    for (int i = 0; i < 4; i++)
        project(m, i & 1  ? color->src_max[0] : color->src_min[0],
                   i >> 1 ? color->src_max[1] : color->src_min[1], corners[i]);
    static const int edges[4][3] = { { 0, 1, 0 }, { 2, 3, 0 }, { 0, 2, 1 }, { 1, 3, 1 } };
    for (int i = 0; i < 4; i++) {
        const double *a = corners[edges[i][0]], *b = corners[edges[i][1]];
        int axis = edges[i][2];
        double size = color->src_max[axis] - color->src_min[axis];
        if (size > 0)
            res = FFMAX(res, hypot(b[0] - a[0], b[1] - a[1]) / size);
    }
    return res;
}

static ColorSource *find_source(ASS_Renderer *render_priv, OutlineHashValue *outline,
                                double ppem)
{
    const OutlineHashKey *key = ass_cache_key(outline);
    while (key->type == OUTLINE_BORDER)
        key = ass_cache_key(key->u.border.outline);
    if (key->type != OUTLINE_GLYPH)
        return NULL;
    return get_source(render_priv, &key->u.glyph, ppem);
}

static bool rasterize_outlines(RenderContext *state, Bitmap *bm,
                               const OutlineHashValue *outline, const double m[3][3])
{
    if (!outline->outline[0].n_points && !outline->outline[1].n_points)
        return false;
    ASS_Outline ol[2];
    ass_outline_transform_3d(&ol[0], &outline->outline[0], m);
    ass_outline_transform_3d(&ol[1], &outline->outline[1], m);
    bool res = ass_outline_to_bitmap(state, bm, &ol[0], &ol[1]);
    ass_outline_free(&ol[0]);
    ass_outline_free(&ol[1]);
    return res;
}

// Draw decorations on top of the glyph
static void add_text(Bitmap *bm, const Bitmap *text)
{
    // The bitmap doesn't always contain everything
    int x0 = FFMAX(bm->left - text->left, 0), x1 = FFMIN(bm->left + bm->w - text->left, text->w);
    int y0 = FFMAX(bm->top  - text->top,  0), y1 = FFMIN(bm->top  + bm->h - text->top,  text->h);
    for (int y = y0; y < y1; y++) {
        const uint8_t *src = text->buffer + y * text->stride;
        ptrdiff_t offs = (y + text->top - bm->top) * bm->stride + text->left + x0 - bm->left;
        for (int x = x0; x < x1; x++, offs++) {
            bm->buffer[offs] = FFMAX(bm->buffer[offs], src[x]);
            if (!bm->color)
                continue;
            for (int i = 0; i < N_COLOR_PLANES; i++) {
                uint8_t *dst = &bm->color[i].buffer[offs];
                *dst = (*dst * (255 - src[x]) + 127) / 255;
            }
            // Both parts of alpha were rounded separately
            uint8_t *text = &bm->color[PLANE_TEXT].buffer[offs];
            *text = FFMIN(*text + src[x], 255 - bm->color[PLANE_ALPHA].buffer[offs]);
        }
    }
}

bool ass_color_glyph_to_bitmap(RenderContext *state, Bitmap *bm,
                               OutlineHashValue *outline, const double m[3][3],
                               const ASS_Rect *clip)
{
    ASS_Renderer *render_priv = state->renderer;
    const BitmapEngine *engine = &render_priv->engine;
    const ColorGlyph *color = &outline->color;

    // Transform from the source to screen pixels
    double full[3][3], inv[3][3];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++)
            full[i][j] = m[i][0] * color->map[0][j] + m[i][1] * color->map[1][j];
        full[i][2] += m[i][2];
    }
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 3; j++)
            full[i][j] /= 64;

    double border[2] = {0};
    ColorSource *src = find_source(render_priv, outline, get_screen_size(color, full));
    if (src) {
        // Now that the size is known, switch to pixels of the source
        double scale = 1.0 / src->ppem;
        for (int i = 0; i < 3; i++) {
            full[i][2] += (full[i][0] * src->left - full[i][1] * src->top) * scale;
            full[i][0] *= scale;
            full[i][1] *= scale;
        }
        for (int i = 0; i < 2; i++)
            border[i] = color->border[i] * src->ppem;
        if (!invert_matrix(inv, full))
            src = NULL;
    }

    Bitmap text;
    bool has_text = rasterize_outlines(state, &text, outline, m);
    ASS_Rect rect;
    rectangle_reset(&rect);
    if (has_text)
        rectangle_update(&rect, text.left, text.top, text.left + text.w, text.top + text.h);
    if (src) {
        double margin[2] = { border[0] + 1, border[1] + 1 };
        for (int i = 0; i < 4; i++) {
            double pos[2];
            project(full, i & 1  ? src->w + margin[0] : -margin[0],
                          i >> 1 ? src->h + margin[1] : -margin[1], pos);
            if (!(fabs(pos[0]) < OUTLINE_MAX >> 6 && fabs(pos[1]) < OUTLINE_MAX >> 6))
                goto fail;
            // Add 1 pixel for ass_shift_bitmap
            rectangle_update(&rect, floor(pos[0]), floor(pos[1]),
                             (int) ceil(pos[0]) + 1, (int) ceil(pos[1]) + 1);
        }
    }
    if (rect.x_min >= rect.x_max || rect.y_min >= rect.y_max)
        goto fail;
    double center_x = 0.5 * (rect.x_min + rect.x_max);
    double center_y = 0.5 * (rect.y_min + rect.y_max);
    if (clip)
        ass_clip_bitmap_rect(&rect, clip);
    int32_t w = rect.x_max - rect.x_min, h = rect.y_max - rect.y_min;
    if (w > MAX_COLOR_BITMAP_AREA / h) {
        ass_msg(render_priv->library, MSGL_WARN,
                "Color glyph too large: %dx%dpx", w, h);
        goto fail;
    }
    if (!ass_alloc_bitmap(engine, bm, w, h, true))
        goto fail;
    bm->left = rect.x_min;
    bm->top  = rect.y_min;

    bool is_border = color->is_border;
    if (!is_border && !ass_alloc_color_planes(engine, bm)) {
        ass_free_bitmap(bm);
        goto fail;
    }
    SourcePos center;
    if (src && get_source_pos(inv, center_x, center_y, &center)) {
        int level = choose_level(src, &center);
        if (is_border) {
            int pad[2];
            float size = 0, max_slope = 1;
            const DistanceField *field =
                get_field(render_priv, src, border, &level, pad, &size, &max_slope);
            for (int i = 0; i < 2; i++)
                for (int j = 0; j < 3; j++)
                    inv[i][j] = ldexp(inv[i][j], -level) + pad[i] * inv[2][j];
            if (field)
                draw_border(bm, field, size, max_slope, inv);
        } else {
            draw_glyph(bm, src, level, inv);
        }
    }
    if (has_text) {
        add_text(bm, &text);
        ass_free_bitmap(&text);
    }
    return true;

fail:
    if (has_text)
        ass_free_bitmap(&text);
    return false;
}


// Runs

void ass_combine_color_planes(const BitmapEngine *engine, Bitmap *dst,
                              const BitmapRef *bitmaps, size_t n_bitmaps)
{
    bool has_color = false;
    for (size_t i = 0; i < n_bitmaps; i++)
        has_color |= bitmaps[i].bm && bitmaps[i].bm->color;
    if (!has_color || !ass_alloc_color_planes(engine, dst))
        return;

    // Like for text alone, coverage of overlapping glyphs is added up, but
    // it's limited. The topmost glyph goes first, others get what is left.
    for (size_t i = n_bitmaps; i-- > 0;) {
        const Bitmap *src = bitmaps[i].bm;
        if (!src)
            continue;
        int offs_x = bitmaps[i].pos.x + src->left - dst->left;
        int offs_y = bitmaps[i].pos.y + src->top  - dst->top;
        int x0 = FFMAX(-offs_x, 0), x1 = FFMIN(dst->w - offs_x, src->w);
        int y0 = FFMAX(-offs_y, 0), y1 = FFMIN(dst->h - offs_y, src->h);
        for (int y = y0; y < y1; y++) {
            ptrdiff_t src_offs = y * src->stride + x0;
            ptrdiff_t dst_offs = (offs_y + y) * dst->stride + offs_x + x0;
            for (int x = x0; x < x1; x++, src_offs++, dst_offs++) {
                int val[N_COLOR_PLANES] = {0};
                if (src->color) {
                    for (int j = 0; j < N_COLOR_PLANES; j++)
                        val[j] = src->color[j].buffer[src_offs];
                } else {
                    val[PLANE_TEXT] = src->buffer[src_offs];
                }
                int sum = val[PLANE_TEXT] + val[PLANE_ALPHA];
                if (!sum)
                    continue;
                int left = 255 - dst->color[PLANE_TEXT].buffer[dst_offs] -
                    dst->color[PLANE_ALPHA].buffer[dst_offs];
                for (int j = 0; j < N_COLOR_PLANES; j++)
                    dst->color[j].buffer[dst_offs] +=
                        sum <= left ? val[j] : val[j] * left / sum;
            }
        }
    }
}

bool ass_is_translucent(const Bitmap *bm)
{
    if (!bm->color)
        return false;
    for (int y = 0; y < bm->h; y++) {
        ptrdiff_t offs = y * bm->stride;
        for (int x = 0; x < bm->w; x++, offs++)
            // Allow for some inaccuracy
            if (bm->buffer[offs] == 255 &&
                    bm->color[PLANE_TEXT].buffer[offs] +
                    bm->color[PLANE_ALPHA].buffer[offs] < 250)
                return true;
    }
    return false;
}

void ass_synth_blur_color(const BitmapEngine *engine, Bitmap *bm, int be,
                          double blur_r2x, double blur_r2y, ASS_ScratchBuffer *scratch)
{
    Bitmap *color = bm->color;
    bm->color = NULL;
    ass_synth_blur(engine, bm, be, blur_r2x, blur_r2y, scratch);
    bm->color = color;
    if (!color)
        return;

    for (int i = 0; i < N_COLOR_PLANES; i++) {
        ass_synth_blur(engine, &color[i], be, blur_r2x, blur_r2y, scratch);
        // Blurring can fail for some of them only
        if (color[i].w != bm->w || color[i].h != bm->h ||
                color[i].left != bm->left || color[i].top != bm->top) {
            ass_free_color_planes(bm);
            return;
        }
    }
    // Each plane was rounded separately
    for (int y = 0; y < bm->h; y++) {
        ptrdiff_t offs = y * bm->stride;
        for (int x = 0; x < bm->w; x++, offs++) {
            uint8_t *alpha = &color[PLANE_ALPHA].buffer[offs];
            *alpha = FFMIN(*alpha, 255 - color[PLANE_TEXT].buffer[offs]);
            for (int i = PLANE_RED; i <= PLANE_BLUE; i++)
                color[i].buffer[offs] = FFMIN(color[i].buffer[offs], *alpha);
        }
    }
}
