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

/*
 * Renderer for glyphs of the COLR table, both version 0 and 1
 *
 * HarfBuzz walks through the graph and calls functions for transforms, clips,
 * fills and groups. Fills are drawn right away onto the current layer.
 *
 * Colors are premultiplied sRGB with 16 bits per component. This includes
 * interpolation within gradients and all blend modes. What uses the text color
 * is black, but its part of alpha is tracked separately, so the same result can
 * be used for any color. Only some blend modes need the actual color, as they
 * aren't linear. This is rare and known from ass_colr_get_bounds.
 */

#include "config.h"
#include "ass_compat.h"

#include <float.h>
#include <math.h>

#include "ass_colr.h"
#include "ass_utils.h"

#ifdef USE_COLR

#include <hb-ot.h>

// HarfBuzz limits the depth of the graph to 64, groups need the most memory.
// Extra clip slots allow suspending clip masks while compositing groups.
#define MAX_GROUPS 12
#define MAX_DEPTH (72 + MAX_GROUPS)
#define MAX_STOPS 1024
#define MAX_RAMP_SIZE 1024
// Limit for the number of pixels to be processed, relative to the image size;
// complex emoji need up to about 150
#define MAX_OVERDRAW 512
// Absolute limit, only matters for the largest sizes
#define MAX_BUDGET (INT64_C(1) << 28)
// Number of pixels in a row which are drawn at once
#define BLOCK_SIZE 64
// Costs of rasterizing a clip, expressed as a number of pixels
#define CLIP_COST 256
// Rasterizer uses 26.6 fixed point (64 units per pixel)
#define OUTLINE_SCALE 64
// Limits to keep transformed outlines, ramps, and glyph offsets in safe numeric ranges
#define CLIP_COORD_LIMIT (1 << 24)
#define MAX_GLYPH_OFFSET (1 << 20)
#define MAX_RAMP_POS 1e9f
#define BOUNDS_STOP_CHUNK 16

// (x, y) -> (xx * x + xy * y + dx, yx * x + yy * y + dy)
typedef struct {
    double xx, yx, xy, yy, dx, dy;
} Transform;

typedef struct {
    Transform items[MAX_DEPTH];
    int count;
} TransformStack;

typedef struct {
    ASS_Rect rect;              // empty if nothing is visible
    uint8_t *mask;              // coverage within rect, NULL if complete (except edges)
    ptrdiff_t stride;
    bool has_edge;              // true when mask == NULL and any edge[i] < 255
    uint8_t edge[4];            // left (x_min), right (x_max-1), top (y_min), bottom (y_max-1)
    double exact[4];            // continuous bounds {x0, y0, x1, y1} when mask == NULL
} Clip;

typedef struct {
    ASS_Rect rect;
    uint16_t *pixels;
    uint16_t *text;             // NULL as long as there is none
    bool masked;                // whether push_group suspended an enclosing clip mask
} Layer;

typedef struct {
    ASS_Renderer *render_priv;
    FT_Face face;
    uint16_t text_color[3];     // only used by blend modes which aren't linear
    int64_t budget;             // remaining number of pixels
    // Callbacks can't be aborted, so they do nothing once this is set.
    // Everything that is left is freed at the end.
    bool failed;

    TransformStack transforms;  // from font units to pixels
    Clip clips[MAX_DEPTH];
    Layer layers[MAX_GROUPS];
    int n_clips, n_layers;

    hb_color_stop_t stops[MAX_STOPS];
    // [0..ramp_size] cover [min, max]; +1 and +2 hold EXTEND_PAD colors outside [min, max]
    uint16_t ramp[MAX_RAMP_SIZE + 3][4];
    uint16_t ramp_text[MAX_RAMP_SIZE + 3];
} Painter;


// Helpers

static inline bool rect_is_empty(const ASS_Rect *rect)
{
    return rect->x_min >= rect->x_max || rect->y_min >= rect->y_max;
}

// Signed as positions can be negative
static inline int rect_width(const ASS_Rect *rect)
{
    return rect->x_max - rect->x_min;
}

static inline int rect_height(const ASS_Rect *rect)
{
    return rect->y_max - rect->y_min;
}

static inline size_t rect_area(const ASS_Rect *rect)
{
    return (size_t) rect_width(rect) * rect_height(rect);
}

static ASS_Rect rect_intersect(const ASS_Rect *a, const ASS_Rect *b)
{
    ASS_Rect res = {
        .x_min = FFMAX(a->x_min, b->x_min), .y_min = FFMAX(a->y_min, b->y_min),
        .x_max = FFMIN(a->x_max, b->x_max), .y_max = FFMIN(a->y_max, b->y_max),
    };
    if (rect_is_empty(&res))
        res = (ASS_Rect) {0};
    return res;
}

static inline size_t layer_offset(const Layer *layer, int x, int y)
{
    return (size_t) (y - layer->rect.y_min) * rect_width(&layer->rect) + (x - layer->rect.x_min);
}

/**
 * \brief Account for work to be done.
 * \return false if nothing should be done anymore
 */
static bool charge(Painter *p, int64_t cost)
{
    p->budget -= cost;
    if (p->budget < 0)
        p->failed = true;
    return !p->failed;
}

static bool charge_rect(Painter *p, const ASS_Rect *rect)
{
    return charge(p, rect_area(rect));
}

static bool ensure_text(Painter *p, Layer *layer)
{
    if (!layer->text)
        layer->text = calloc(rect_area(&layer->rect), sizeof(*layer->text));
    if (!layer->text)
        p->failed = true;
    return layer->text;
}

static bool push_layer(Painter *p, ASS_Rect rect)
{
    if (p->n_layers == MAX_GROUPS || !charge_rect(p, &rect)) {
        p->failed = true;
        return false;
    }
    Layer *layer = &p->layers[p->n_layers++];
    *layer = (Layer) { .rect = rect };
    layer->pixels = calloc(FFMAX(rect_area(&rect), 1), 4 * sizeof(*layer->pixels));
    if (!layer->pixels)
        p->failed = true;
    return !p->failed;
}

static void pop_layer(Painter *p)
{
    Layer *layer = &p->layers[--p->n_layers];
    free(layer->pixels);
    free(layer->text);
}

static void pop_clip(Painter *p)
{
    ass_aligned_free(p->clips[--p->n_clips].mask);
}


// Transforms and clips

static Transform transform_combine(const Transform *t, float xx, float yx,
                                   float xy, float yy, float dx, float dy)
{
    return (Transform) {
        .xx = t->xx * xx + t->xy * yx,
        .yx = t->yx * xx + t->yy * yx,
        .xy = t->xx * xy + t->xy * yy,
        .yy = t->yx * xy + t->yy * yy,
        .dx = t->xx * dx + t->xy * dy + t->dx,
        .dy = t->yx * dx + t->yy * dy + t->dy,
    };
}

static inline const Transform *transform_stack_top(const TransformStack *stack)
{
    return &stack->items[stack->count - 1];
}

static void transform_stack_push(TransformStack *stack, bool *failed,
                                 float xx, float yx, float xy, float yy,
                                 float dx, float dy)
{
    if (stack->count == MAX_DEPTH)
        *failed = true;
    if (*failed)
        return;
    stack->items[stack->count] =
        transform_combine(transform_stack_top(stack), xx, yx, xy, yy, dx, dy);
    stack->count++;
}

static void transform_stack_pop(TransformStack *stack, bool failed)
{
    if (!failed)
        stack->count--;
}

static void push_transform_func(hb_paint_funcs_t *funcs, void *data,
                                float xx, float yx, float xy, float yy,
                                float dx, float dy, void *user_data)
{
    Painter *p = data;
    transform_stack_push(&p->transforms, &p->failed, xx, yx, xy, yy, dx, dy);
}

static void pop_transform_func(hb_paint_funcs_t *funcs, void *data, void *user_data)
{
    Painter *p = data;
    transform_stack_pop(&p->transforms, p->failed);
}

static Clip clip_from_exact(const double exact[4])
{
    double x0 = exact[0], y0 = exact[1], x1 = exact[2], y1 = exact[3];
    if (!(x0 < x1 && y0 < y1))
        return (Clip) {0};
    const double limit = OUTLINE_MAX;
    ASS_Rect rect = {
        .x_min = FFMINMAX(floor(x0), -limit, limit),
        .y_min = FFMINMAX(floor(y0), -limit, limit),
        .x_max = FFMINMAX(ceil(x1),  -limit, limit),
        .y_max = FFMINMAX(ceil(y1),  -limit, limit),
    };
    if (rect_is_empty(&rect))
        return (Clip) {0};

    Clip clip = {
        .rect = rect,
        .edge = { 255, 255, 255, 255 },
        .exact = { x0, y0, x1, y1 },
    };
    if (rect_width(&rect) == 1) {
        clip.edge[0] = (uint8_t) (FFMINMAX(x1 - x0, 0, 1) * 255 + 0.5);
    } else {
        clip.edge[0] = (uint8_t) (FFMINMAX(rect.x_min + 1 - x0, 0, 1) * 255 + 0.5);
        clip.edge[1] = (uint8_t) (FFMINMAX(x1 - (rect.x_max - 1), 0, 1) * 255 + 0.5);
    }
    if (rect_height(&rect) == 1) {
        clip.edge[2] = (uint8_t) (FFMINMAX(y1 - y0, 0, 1) * 255 + 0.5);
    } else {
        clip.edge[2] = (uint8_t) (FFMINMAX(rect.y_min + 1 - y0, 0, 1) * 255 + 0.5);
        clip.edge[3] = (uint8_t) (FFMINMAX(y1 - (rect.y_max - 1), 0, 1) * 255 + 0.5);
    }
    clip.has_edge = (clip.edge[0] & clip.edge[1] & clip.edge[2] & clip.edge[3]) != 255;
    return clip;
}

static void apply_clip_edges(uint8_t *mask, ptrdiff_t stride,
                             const ASS_Rect *rect, const Clip *parent)
{
    int w = rect_width(rect), h = rect_height(rect);
    if (parent->edge[2] < 255 && rect->y_min == parent->rect.y_min)
        for (int x = 0; x < w; x++)
            mask[x] = (mask[x] * parent->edge[2] + 127) / 255;
    if (parent->edge[3] < 255 && rect->y_max == parent->rect.y_max) {
        uint8_t *row = mask + (h - 1) * stride;
        for (int x = 0; x < w; x++)
            row[x] = (row[x] * parent->edge[3] + 127) / 255;
    }
    if (parent->edge[0] < 255 && rect->x_min == parent->rect.x_min)
        for (int y = 0; y < h; y++)
            mask[y * stride] = (mask[y * stride] * parent->edge[0] + 127) / 255;
    if (parent->edge[1] < 255 && rect->x_max == parent->rect.x_max)
        for (int y = 0; y < h; y++) {
            uint8_t *dst = &mask[y * stride + w - 1];
            *dst = (*dst * parent->edge[1] + 127) / 255;
        }
}

/**
 * \brief Intersect the current clip with an outline and push the result.
 * \param outline in font units, y axis pointing downwards like for ASS_Outline
 */
static void push_outline(Painter *p, const ASS_Outline *outline)
{
    const Clip *parent = &p->clips[p->n_clips - 1];
    Clip *clip = &p->clips[p->n_clips];
    *clip = (Clip) {0};
    p->n_clips++;
    if (!outline->n_points || rect_is_empty(&parent->rect) || !charge(p, CLIP_COST))
        return;

    const Transform *t = transform_stack_top(&p->transforms);
    const double m[2][3] = {
        { OUTLINE_SCALE * t->xx, -OUTLINE_SCALE * t->xy, OUTLINE_SCALE * t->dx },
        { OUTLINE_SCALE * t->yx, -OUTLINE_SCALE * t->yy, OUTLINE_SCALE * t->dy },
    };
    ASS_Outline transformed;
    if (!ass_outline_transform_2d(&transformed, outline, m)) {
        p->failed = true;
        return;
    }
    const BitmapEngine *engine = &p->render_priv->engine;
    RasterizerData *rst = &p->render_priv->state.rasterizer;
    bool res = ass_rasterizer_set_outline(rst, &transformed, false);
    ass_outline_free(&transformed);
    if (!res) {
        p->failed = true;
        return;
    }

    ASS_Rect bbox = {
        .x_min = rst->bbox.x_min >> 6, .y_min = rst->bbox.y_min >> 6,
        .x_max = (rst->bbox.x_max + 63) >> 6, .y_max = (rst->bbox.y_max + 63) >> 6,
    };
    ASS_Rect rect = rect_intersect(&parent->rect, &bbox);
    if (rect_is_empty(&rect) || !charge_rect(p, &rect))
        return;

    size_t tile = (size_t) 1 << engine->tile_order;
    size_t align = (size_t) 1 << engine->align_order;
    size_t w = ass_align(tile, rect_width(&rect));
    size_t h = ass_align(tile, rect_height(&rect));
    ptrdiff_t stride = ass_align(align, w);
    uint8_t *mask = ass_aligned_alloc(align, stride * h, false);
    if (!mask || !ass_rasterizer_fill(engine, rst, mask, rect.x_min, rect.y_min,
                                      (int) w, (int) h, stride)) {
        ass_aligned_free(mask);
        p->failed = true;
        return;
    }
    if (parent->mask) {
        const uint8_t *src = parent->mask +
            (rect.y_min - parent->rect.y_min) * parent->stride +
            rect.x_min - parent->rect.x_min;
        for (int y = 0; y < rect_height(&rect); y++)
            for (int x = 0; x < rect_width(&rect); x++) {
                uint8_t *dst = &mask[y * stride + x];
                *dst = (*dst * src[y * parent->stride + x] + 127) / 255;
            }
    } else if (parent->has_edge) {
        apply_clip_edges(mask, stride, &rect, parent);
    }
    *clip = (Clip) { .rect = rect, .mask = mask, .stride = stride };
}

static bool can_push_clip(Painter *p)
{
    if (p->n_clips == MAX_DEPTH)
        p->failed = true;
    return !p->failed;
}

static void push_loaded_outline(Painter *p, const FT_Outline *src)
{
    ASS_Outline outline;
    ass_outline_clear(&outline);
    if (src && src->n_points) {
        if (!ass_outline_alloc(&outline, 2 * src->n_points, src->n_points) ||
                !ass_outline_convert(&outline, src)) {
            ass_outline_free(&outline);
            p->failed = true;
            return;
        }
    }
    push_outline(p, &outline);
    ass_outline_free(&outline);
}

static void push_glyph(Painter *p, hb_codepoint_t glyph)
{
    if (FT_Load_Glyph(p->face, glyph, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP |
                                      FT_LOAD_IGNORE_TRANSFORM)) {
        p->failed = true;
        return;
    }
    const FT_Outline *src = p->face->glyph->format == FT_GLYPH_FORMAT_OUTLINE ?
        &p->face->glyph->outline : NULL;
    push_loaded_outline(p, src);
}

static void push_clip_glyph_func(hb_paint_funcs_t *funcs, void *data,
                                 hb_codepoint_t glyph, hb_font_t *font, void *user_data)
{
    Painter *p = data;
    if (can_push_clip(p))
        push_glyph(p, glyph);
}

static void push_clip_rectangle_func(hb_paint_funcs_t *funcs, void *data,
                                     float x_min, float y_min, float x_max, float y_max,
                                     void *user_data)
{
    Painter *p = data;
    if (!can_push_clip(p))
        return;

    if (!(x_min < x_max && y_min < y_max)) {
        p->clips[p->n_clips++] = (Clip) {0};
        return;
    }

    const Transform *t = transform_stack_top(&p->transforms);
    const Clip *parent = &p->clips[p->n_clips - 1];
    if (!t->xy && !t->yx && !parent->mask) {
        // Usually this only is the bounding box, so avoid allocating a full mask
        double xa = t->xx * x_min + t->dx, xb = t->xx * x_max + t->dx;
        double ya = t->yy * y_min + t->dy, yb = t->yy * y_max + t->dy;
        double exact[4] = {
            FFMAX(parent->exact[0], FFMIN(xa, xb)),
            FFMAX(parent->exact[1], FFMIN(ya, yb)),
            FFMIN(parent->exact[2], FFMAX(xa, xb)),
            FFMIN(parent->exact[3], FFMAX(ya, yb)),
        };
        p->clips[p->n_clips++] = clip_from_exact(exact);
        return;
    }

    const double limit = CLIP_COORD_LIMIT;
    int32_t x0 = FFMINMAX(x_min, -limit, limit), x1 = FFMINMAX(x_max, -limit, limit);
    int32_t y0 = FFMINMAX(-y_max, -limit, limit), y1 = FFMINMAX(-y_min, -limit, limit);
    ASS_Vector points[] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } };
    char segments[] = {
        OUTLINE_LINE_SEGMENT, OUTLINE_LINE_SEGMENT, OUTLINE_LINE_SEGMENT,
        OUTLINE_LINE_SEGMENT | OUTLINE_CONTOUR_END
    };
    ASS_Outline outline = {
        .n_points = 4, .max_points = 4, .points = points,
        .n_segments = 4, .max_segments = 4, .segments = segments,
    };
    push_outline(p, &outline);
}

static void pop_clip_func(hb_paint_funcs_t *funcs, void *data, void *user_data)
{
    Painter *p = data;
    if (!p->failed)
        pop_clip(p);
}


// Fills

/**
 * \brief Prepare drawing onto the current layer.
 * \param rect out: area to be drawn
 */
static Layer *begin_fill(Painter *p, ASS_Rect *rect)
{
    if (p->failed)
        return NULL;
    Layer *layer = &p->layers[p->n_layers - 1];
    *rect = rect_intersect(&p->clips[p->n_clips - 1].rect, &layer->rect);
    return !rect_is_empty(rect) && charge_rect(p, rect) ? layer : NULL;
}

// Coverage of the current clip for a row, or NULL if it's complete
static const uint8_t *clip_row(const Painter *p, const ASS_Rect *rect, int y)
{
    const Clip *clip = &p->clips[p->n_clips - 1];
    if (!clip->mask)
        return NULL;
    return clip->mask + (y - clip->rect.y_min) * clip->stride +
        rect->x_min - clip->rect.x_min;
}

/**
 * \brief Get the opacity of pixels within a block.
 * \param mask coverage, or NULL if it's complete (except analytic edges)
 * \return false if there is nothing to be drawn
 */
static bool get_opacity(const Clip *clip, const uint8_t *mask, int x, int y, int n,
                        uint16_t k[BLOCK_SIZE])
{
    if (mask) {
        uint8_t any = 0;
        for (int i = 0; i < n; i++) {
            k[i] = 257 * mask[i];
            any |= mask[i];
        }
        return any;
    }
    uint32_t row_k = 65535;
    if (clip->has_edge) {
        if (clip->edge[2] < 255 && y == clip->rect.y_min)
            row_k = 257u * clip->edge[2];
        if (clip->edge[3] < 255 && y == clip->rect.y_max - 1)
            row_k = 257u * clip->edge[3];
        if (!row_k)
            return false;
    }
    for (int i = 0; i < n; i++)
        k[i] = row_k;
    if (clip->has_edge) {
        if (clip->edge[0] < 255 && x == clip->rect.x_min)
            k[0] = mul_16bit(k[0], 257u * clip->edge[0]);
        if (clip->edge[1] < 255 && x + n == clip->rect.x_max)
            k[n - 1] = mul_16bit(k[n - 1], 257u * clip->edge[1]);
        if (n == 1)
            return k[0] != 0;
        if (n == 2)
            return (k[0] | k[1]) != 0;
    }
    return true;
}

static inline void blend_text(uint16_t *dst, uint32_t alpha, uint32_t text, uint32_t k)
{
    *dst = mul_16bit(*dst, 65535 - mul_16bit(alpha, k)) + mul_16bit(text, k);
}

/**
 * \param text out: part of alpha that uses the text color
 */
static void convert_color(hb_color_t color, bool is_text, uint16_t out[4], uint16_t *text)
{
    uint32_t alpha = 257 * hb_color_get_alpha(color);
    out[0] = is_text ? 0 : mul_16bit(257 * hb_color_get_red(color), alpha);
    out[1] = is_text ? 0 : mul_16bit(257 * hb_color_get_green(color), alpha);
    out[2] = is_text ? 0 : mul_16bit(257 * hb_color_get_blue(color), alpha);
    out[3] = alpha;
    *text = is_text ? alpha : 0;
}

static void fill_solid(Painter *p, hb_color_t color, bool is_text)
{
    ASS_Rect rect;
    Layer *layer = begin_fill(p, &rect);
    if (!layer || (is_text && !ensure_text(p, layer)))
        return;
    const Clip *clip = &p->clips[p->n_clips - 1];
    const BitmapEngine *engine = &p->render_priv->engine;
    uint16_t src[BLOCK_SIZE][4], src_text, k[BLOCK_SIZE];
    convert_color(color, is_text, src[0], &src_text);
    for (int i = 1; i < BLOCK_SIZE; i++)
        memcpy(src[i], src[0], sizeof(src[0]));

    int w = rect_width(&rect);
    for (int y = rect.y_min; y < rect.y_max; y++) {
        const uint8_t *mask = clip_row(p, &rect, y);
        size_t offs = layer_offset(layer, rect.x_min, y);
        for (int x = 0; x < w; x += BLOCK_SIZE, offs += BLOCK_SIZE) {
            int n = FFMIN(w - x, BLOCK_SIZE);
            if (!get_opacity(clip, mask ? mask + x : NULL, rect.x_min + x, y, n, k))
                continue;
            engine->blend_pixels(layer->pixels + 4 * offs, src[0], k, n);
            for (int i = 0; layer->text && i < n; i++)
                blend_text(&layer->text[offs + i], src[0][3], src_text, k[i]);
        }
    }
}

static void color_func(hb_paint_funcs_t *funcs, void *data, hb_bool_t is_foreground,
                       hb_color_t color, void *user_data)
{
    fill_solid(data, color, is_foreground);
}

typedef struct {
    float min, scale;           // converts from offsets to positions within ramp
    int ramp_size;
    hb_paint_extend_t extend;
    bool has_text;
} ColorLine;

/**
 * \brief Convert color stops to a table, which covers everything between the
 * first and last one.
 * \return false if there is nothing to be drawn
 */
static bool init_color_line(Painter *p, hb_color_line_t *src, ColorLine *line)
{
    if (p->failed)
        return false;
    unsigned n = MAX_STOPS;
    unsigned total = hb_color_line_get_color_stops(src, 0, &n, p->stops);
    if (total > MAX_STOPS) {
        p->failed = true;
        return false;
    }
    if (!n)
        return false;

    // Keep the order of stops at the same position
    hb_color_stop_t *stops = p->stops;
    for (unsigned i = 1; i < n; i++) {
        hb_color_stop_t cur = stops[i];
        unsigned j = i;
        for (; j && stops[j - 1].offset > cur.offset; j--)
            stops[j] = stops[j - 1];
        stops[j] = cur;
    }
    float min = stops[0].offset, max = stops[n - 1].offset;
    line->extend = hb_color_line_get_extend(src);
    if (n == 1)     // the same color everywhere, but not all gradients fill everything
        line->extend = HB_PAINT_EXTEND_PAD;
    // A hard edge, but there is nothing that can be repeated
    if (!(max > min) && line->extend != HB_PAINT_EXTEND_PAD)
        return false;

    const ASS_Rect *rect = &p->clips[p->n_clips - 1].rect;
    int size = FFMAX(rect_width(rect), rect_height(rect));
    line->ramp_size = 64;
    while (line->ramp_size < size && line->ramp_size < MAX_RAMP_SIZE)
        line->ramp_size *= 2;
    line->min = min;
    line->scale = max > min ? line->ramp_size / (max - min) : FLT_MAX;
    line->has_text = false;

    unsigned next = 0;
    uint16_t colors[2][4] = {{0}}, text[2] = {0};
    convert_color(stops[0].color, stops[0].is_foreground, colors[1], &text[1]);
    line->has_text |= stops[0].is_foreground;
    float start = min, end = min;
    for (int i = 0; i <= line->ramp_size; i++) {
        float pos = i == line->ramp_size ? max : min + i * (max - min) / line->ramp_size;
        while (next + 1 < n && ((i < line->ramp_size ? pos >= end : pos > end) || !next)) {
            next++;
            start = end;
            end = stops[next].offset;
            memcpy(colors[0], colors[1], sizeof(colors[0]));
            text[0] = text[1];
            convert_color(stops[next].color, stops[next].is_foreground, colors[1], &text[1]);
            line->has_text |= stops[next].is_foreground;
        }
        float k = pos >= end ? 1 : (pos - start) / (end - start);
        for (int j = 0; j < 4; j++)
            p->ramp[i][j] = colors[0][j] + k * ((int) colors[1][j] - colors[0][j]) + 0.5f;
        p->ramp_text[i] = text[0] + k * ((int) text[1] - text[0]) + 0.5f;
        // Interpolation is monotonic, but calculation may not be entirely exact
        for (int j = 0; j < 3; j++)
            p->ramp[i][j] = FFMIN(p->ramp[i][j], p->ramp[i][3]);
        p->ramp_text[i] = FFMIN(p->ramp_text[i], p->ramp[i][3]);
    }
    if (line->extend == HB_PAINT_EXTEND_PAD) {
        // Keep exact outer stop colors separate from interior [min, max] interpolation
        convert_color(stops[0].color, stops[0].is_foreground,
                      p->ramp[line->ramp_size + 1], &p->ramp_text[line->ramp_size + 1]);
        convert_color(stops[n - 1].color, stops[n - 1].is_foreground,
                      p->ramp[line->ramp_size + 2], &p->ramp_text[line->ramp_size + 2]);
        line->has_text |= stops[n - 1].is_foreground;
    }
    return true;
}

static inline int ramp_index(const ColorLine *line, float t)
{
    int size = line->ramp_size;
    float pos = (t - line->min) * line->scale;
    if (line->extend == HB_PAINT_EXTEND_PAD)
        // Written such that NaN maps to size + 1 (and is masked out by fill_gradient)
        return pos >= 0 ? (pos <= size ? (int) (pos + 0.5f) : size + 2) : size + 1;
    if (!(fabsf(pos) < MAX_RAMP_POS))
        return 0;
    float period = line->extend == HB_PAINT_EXTEND_REFLECT ? 2 * size : size;
    pos -= floorf(pos / period) * period;
    int res = FFMINMAX((int) (pos + 0.5f), 0, (int) period);
    return res > size ? 2 * size - res : res;
}

typedef enum { LINEAR, RADIAL, SWEEP } GradientType;

typedef struct {
    GradientType type;
    double x, y;                // start point or (first) center
    double dx, dy;              // linear: scaled direction, radial: to second center
    double r, dr;               // radial: first radius and difference to the second
    double angle, inv_range;    // sweep
} Gradient;

/**
 * \brief Get positions on the color line for a block of pixels.
 * Loops for slow operations have a constant length and no conditions, as compilers
 * can't use SIMD otherwise.
 * \param x, y position of the first pixel in font units
 * \param dx, dy difference between pixels
 * \param n number of pixels which are needed, all others can be undefined
 * \param pos out: NaN if there is no color
 */
static void get_gradient_pos(const Gradient *g, double x, double y, double dx, double dy,
                             int n, float pos[BLOCK_SIZE])
{
    x -= g->x;
    y -= g->y;
    if (g->type == LINEAR) {
        double start = x * g->dx + y * g->dy, step = dx * g->dx + dy * g->dy;
        for (int i = 0; i < BLOCK_SIZE; i++)
            pos[i] = start + i * step;
        return;
    }
    if (g->type == SWEEP) {
        for (int i = 0; i < n; i++) {
            double angle = atan2(y + i * dy, x + i * dx);
            if (angle < 0)
                angle += 2 * ASS_PI;
            pos[i] = (angle - g->angle) * g->inv_range;
        }
        return;
    }

    // Circles with center t * (dx, dy) and radius r + t * dr through (x, y);
    // the last one drawn is on top, circles with negative radius don't exist
    const double r = g->r, dr = g->dr;
    const double a = g->dx * g->dx + g->dy * g->dy - dr * dr;
    const double size = g->dx * g->dx + g->dy * g->dy + dr * dr;
    const double b_start = x * g->dx + y * g->dy + r * dr, b_step = dx * g->dx + dy * g->dy;
    if (fabs(a) <= 1e-9 * size) {
        for (int i = 0; i < BLOCK_SIZE; i++) {
            double px = x + i * dx, py = y + i * dy, b = b_start + i * b_step;
            double res = b ? (px * px + py * py - r * r) / (2 * b) : NAN;
            pos[i] = r + res * dr >= 0 ? res : NAN;
        }
        return;
    }
    const double inv_a = 1 / a, inv_abs = fabs(inv_a);
    double mid[BLOCK_SIZE], root[BLOCK_SIZE];
    for (int i = 0; i < BLOCK_SIZE; i++) {
        double px = x + i * dx, py = y + i * dy, b = b_start + i * b_step;
        mid[i] = b * inv_a;
        // NaN if there is no such circle
        root[i] = sqrt(b * b - a * (px * px + py * py - r * r)) * inv_abs;
    }
    for (int i = 0; i < BLOCK_SIZE; i++) {
        double res = mid[i] + root[i];
        if (r + res * dr < 0)
            res = mid[i] - root[i];
        pos[i] = r + res * dr >= 0 ? res : NAN;
    }
}

static void fill_gradient(Painter *p, const Gradient *g, const ColorLine *line)
{
    const Transform *t = transform_stack_top(&p->transforms);
    double det = t->xx * t->yy - t->xy * t->yx;
    if (!(fabs(det) > 1e-12))
        return;
    det = 1 / det;
    ASS_Rect rect;
    Layer *layer = begin_fill(p, &rect);
    if (!layer || (line->has_text && !ensure_text(p, layer)))
        return;

    const Clip *clip = &p->clips[p->n_clips - 1];
    const BitmapEngine *engine = &p->render_priv->engine;
    int w = rect_width(&rect);
    for (int y = rect.y_min; y < rect.y_max; y++) {
        const uint8_t *mask = clip_row(p, &rect, y);
        size_t offs = layer_offset(layer, rect.x_min, y);
        double py = y + 0.5 - t->dy;
        for (int x = 0; x < w; x += BLOCK_SIZE, offs += BLOCK_SIZE) {
            int n = FFMIN(w - x, BLOCK_SIZE);
            uint16_t k[BLOCK_SIZE], src[BLOCK_SIZE][4];
            if (!get_opacity(clip, mask ? mask + x : NULL, rect.x_min + x, y, n, k))
                continue;
            float pos[BLOCK_SIZE];
            double px = rect.x_min + x + 0.5 - t->dx;
            get_gradient_pos(g, (t->yy * px - t->xy * py) * det, (t->xx * py - t->yx * px) * det,
                             t->yy * det, -t->yx * det, n, pos);
            for (int i = 0; i < n; i++) {
                int index = ramp_index(line, pos[i]);
                if (ass_isnan(pos[i]))
                    k[i] = 0;
                memcpy(src[i], p->ramp[index], sizeof(src[i]));
                if (layer->text)
                    blend_text(&layer->text[offs + i], src[i][3], p->ramp_text[index], k[i]);
            }
            engine->blend_pixels(layer->pixels + 4 * offs, src[0], k, n);
        }
    }
}

static void linear_gradient_func(hb_paint_funcs_t *funcs, void *data,
                                 hb_color_line_t *color_line,
                                 float x0, float y0, float x1, float y1,
                                 float x2, float y2, void *user_data)
{
    // Colors are constant along the direction to the third point.
    // If there is no such direction or no change, nothing is to be drawn.
    double dx = x1 - x0, dy = y1 - y0;
    double nx = y2 - y0, ny = x0 - x2;
    double scale = dx * nx + dy * ny;
    if (!(fabs(scale) > 1e-6 * (hypot(dx, dy) * hypot(nx, ny))))
        return;
    Gradient g = {
        .type = LINEAR, .x = x0, .y = y0, .dx = nx / scale, .dy = ny / scale,
    };
    ColorLine line;
    if (init_color_line(data, color_line, &line))
        fill_gradient(data, &g, &line);
}

static void radial_gradient_func(hb_paint_funcs_t *funcs, void *data,
                                 hb_color_line_t *color_line,
                                 float x0, float y0, float r0,
                                 float x1, float y1, float r1, void *user_data)
{
    Gradient g = {
        .type = RADIAL, .x = x0, .y = y0, .dx = x1 - x0, .dy = y1 - y0,
        .r = r0, .dr = r1 - r0,
    };
    if (!g.dr && ((!g.dx && !g.dy) || g.r <= 0))
        return;
    ColorLine line;
    if (init_color_line(data, color_line, &line))
        fill_gradient(data, &g, &line);
}

static void sweep_gradient_func(hb_paint_funcs_t *funcs, void *data,
                                hb_color_line_t *color_line, float x0, float y0,
                                float start_angle, float end_angle, void *user_data)
{
    // A negative range simply reverses the direction
    double range = end_angle - start_angle;
    if (fabs(range) < 1e-6) {
        // Nothing can be repeated, even if there is only a single color
        if (hb_color_line_get_extend(color_line) != HB_PAINT_EXTEND_PAD)
            return;
        range = 1e-6;           // a hard edge
    }
    Gradient g = {
        .type = SWEEP, .x = x0, .y = y0, .angle = start_angle, .inv_range = 1 / range,
    };
    ColorLine line;
    if (init_color_line(data, color_line, &line))
        fill_gradient(data, &g, &line);
}


// Groups

static float luminosity(const float c[3])
{
    return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
}

static float saturation(const float c[3])
{
    return FFMAX(FFMAX(c[0], c[1]), c[2]) - FFMIN(FFMIN(c[0], c[1]), c[2]);
}

static void set_luminosity(float c[3], float val)
{
    float diff = val - luminosity(c);
    for (int i = 0; i < 3; i++)
        c[i] += diff;
    float lum = luminosity(c);
    float min = FFMIN(FFMIN(c[0], c[1]), c[2]), max = FFMAX(FFMAX(c[0], c[1]), c[2]);
    for (int i = 0; i < 3; i++) {
        // Due to rounding, all of them can be the same but outside of the range
        if (min < 0 && lum > min)
            c[i] = lum + (c[i] - lum) * lum / (lum - min);
        if (max > 1 && max > lum)
            c[i] = lum + (c[i] - lum) * (1 - lum) / (max - lum);
    }
}

static void set_saturation(float c[3], float val)
{
    float min = FFMIN(FFMIN(c[0], c[1]), c[2]), range = saturation(c);
    for (int i = 0; i < 3; i++)
        c[i] = range > 0 ? (c[i] - min) * val / range : 0;
}

/**
 * \brief Blend functions as defined in "Compositing and Blending" by the W3C.
 * \param s, b colors of source and backdrop, not premultiplied
 */
static void blend_colors(hb_paint_composite_mode_t mode,
                         const float s[3], const float b[3], float res[3])
{
    switch (mode) {
    case HB_PAINT_COMPOSITE_MODE_HSL_HUE:
        memcpy(res, s, 3 * sizeof(*res));
        set_saturation(res, saturation(b));
        set_luminosity(res, luminosity(b));
        return;
    case HB_PAINT_COMPOSITE_MODE_HSL_SATURATION:
        memcpy(res, b, 3 * sizeof(*res));
        set_saturation(res, saturation(s));
        set_luminosity(res, luminosity(b));
        return;
    case HB_PAINT_COMPOSITE_MODE_HSL_COLOR:
        memcpy(res, s, 3 * sizeof(*res));
        set_luminosity(res, luminosity(b));
        return;
    case HB_PAINT_COMPOSITE_MODE_HSL_LUMINOSITY:
        memcpy(res, b, 3 * sizeof(*res));
        set_luminosity(res, luminosity(s));
        return;
    default:
        break;
    }

    for (int i = 0; i < 3; i++) {
        float cs = s[i], cb = b[i];
        switch (mode) {
        case HB_PAINT_COMPOSITE_MODE_MULTIPLY:
            res[i] = cs * cb;
            break;
        case HB_PAINT_COMPOSITE_MODE_SCREEN:
            res[i] = cs + cb - cs * cb;
            break;
        case HB_PAINT_COMPOSITE_MODE_OVERLAY:
            res[i] = cb <= 0.5f ? 2 * cs * cb : 1 - 2 * (1 - cs) * (1 - cb);
            break;
        case HB_PAINT_COMPOSITE_MODE_HARD_LIGHT:
            res[i] = cs <= 0.5f ? 2 * cs * cb : 1 - 2 * (1 - cs) * (1 - cb);
            break;
        case HB_PAINT_COMPOSITE_MODE_DARKEN:
            res[i] = FFMIN(cs, cb);
            break;
        case HB_PAINT_COMPOSITE_MODE_LIGHTEN:
            res[i] = FFMAX(cs, cb);
            break;
        case HB_PAINT_COMPOSITE_MODE_COLOR_DODGE:
            res[i] = cb <= 0 ? 0 : cs >= 1 ? 1 : FFMIN(1, cb / (1 - cs));
            break;
        case HB_PAINT_COMPOSITE_MODE_COLOR_BURN:
            res[i] = cb >= 1 ? 1 : cs <= 0 ? 0 : 1 - FFMIN(1, (1 - cb) / cs);
            break;
        case HB_PAINT_COMPOSITE_MODE_SOFT_LIGHT:
            if (cs <= 0.5f) {
                res[i] = cb - (1 - 2 * cs) * cb * (1 - cb);
            } else {
                float d = cb <= 0.25f ? ((16 * cb - 12) * cb + 4) * cb : sqrtf(cb);
                res[i] = cb + (2 * cs - 1) * (d - cb);
            }
            break;
        case HB_PAINT_COMPOSITE_MODE_DIFFERENCE:
            res[i] = fabsf(cs - cb);
            break;
        case HB_PAINT_COMPOSITE_MODE_EXCLUSION:
            res[i] = cs + cb - 2 * cs * cb;
            break;
        default:
            res[i] = cs;
            break;
        }
    }
}

/**
 * \brief Get factors for Porter-Duff operators.
 * \param sa, da alpha of source and destination
 * \return false for other modes
 */
static bool get_factors(hb_paint_composite_mode_t mode, uint32_t sa, uint32_t da,
                        uint32_t *fs, uint32_t *fd)
{
    const uint32_t one = 65535;
    switch (mode) {
    case HB_PAINT_COMPOSITE_MODE_CLEAR:     *fs = 0;        *fd = 0;        return true;
    case HB_PAINT_COMPOSITE_MODE_SRC:       *fs = one;      *fd = 0;        return true;
    case HB_PAINT_COMPOSITE_MODE_DEST:      *fs = 0;        *fd = one;      return true;
    case HB_PAINT_COMPOSITE_MODE_SRC_OVER:  *fs = one;      *fd = one - sa; return true;
    case HB_PAINT_COMPOSITE_MODE_DEST_OVER: *fs = one - da; *fd = one;      return true;
    case HB_PAINT_COMPOSITE_MODE_SRC_IN:    *fs = da;       *fd = 0;        return true;
    case HB_PAINT_COMPOSITE_MODE_DEST_IN:   *fs = 0;        *fd = sa;       return true;
    case HB_PAINT_COMPOSITE_MODE_SRC_OUT:   *fs = one - da; *fd = 0;        return true;
    case HB_PAINT_COMPOSITE_MODE_DEST_OUT:  *fs = 0;        *fd = one - sa; return true;
    case HB_PAINT_COMPOSITE_MODE_SRC_ATOP:  *fs = da;       *fd = one - sa; return true;
    case HB_PAINT_COMPOSITE_MODE_DEST_ATOP: *fs = one - da; *fd = sa;       return true;
    case HB_PAINT_COMPOSITE_MODE_XOR:       *fs = one - da; *fd = one - sa; return true;
    case HB_PAINT_COMPOSITE_MODE_PLUS:      *fs = one;      *fd = one;      return true;
    default:
        return false;
    }
}

/**
 * \brief Check whether the result can depend on the text color in a way that
 * can't be expressed as a part of alpha.
 */
static bool is_linear(hb_paint_composite_mode_t mode)
{
    uint32_t fs, fd;
    // The sum of colors is limited
    return mode != HB_PAINT_COMPOSITE_MODE_PLUS && get_factors(mode, 0, 0, &fs, &fd);
}

static inline uint32_t add_text_color(uint32_t color, uint32_t text, uint32_t text_color)
{
    return color + mul_16bit(text, text_color);
}

static void composite_pixel(hb_paint_composite_mode_t mode, uint16_t *dst, const uint16_t *src,
                            uint16_t *dst_text, uint16_t src_text, const uint16_t text_color[3])
{
    uint32_t sa = src[3], da = dst[3], fs, fd;
    uint32_t old_text = dst_text ? *dst_text : 0;
    if (mode == HB_PAINT_COMPOSITE_MODE_PLUS && sa + da > 65535 && dst_text) {
        for (int i = 0; i < 3; i++)
            dst[i] = FFMIN(add_text_color(src[i], src_text, text_color[i]) +
                           add_text_color(dst[i], old_text, text_color[i]), 65535);
        dst[3] = 65535;
        *dst_text = 0;
        return;
    }
    if (get_factors(mode, sa, da, &fs, &fd)) {
        for (int i = 0; i < 4; i++) {
            uint32_t val = mul_16bit(src[i], fs) + mul_16bit(dst[i], fd);
            dst[i] = FFMIN(val, 65535);
        }
        if (dst_text)
            *dst_text = FFMIN(mul_16bit(src_text, fs) + mul_16bit(*dst_text, fd), dst[3]);
        for (int i = 0; i < 3; i++)
            dst[i] = FFMIN(dst[i], dst[3]);
        return;
    }

    if (sa && da) {
        float s[3], b[3], res[3];
        for (int i = 0; i < 3; i++) {
            // Both parts were rounded separately, so the sum can exceed alpha.
            // Even the smallest difference would give white a hue.
            s[i] = FFMIN(add_text_color(src[i], src_text, text_color[i]), sa) / (float) sa;
            b[i] = FFMIN(add_text_color(dst[i], old_text, text_color[i]), da) / (float) da;
        }
        blend_colors(mode, s, b, res);
        uint32_t both = mul_16bit(sa, da);
        uint32_t alpha = sa + da - both;
        for (int i = 0; i < 3; i++) {
            uint32_t val = mul_16bit(src[i], 65535 - da) + mul_16bit(dst[i], 65535 - sa) +
                (uint32_t) (FFMINMAX(res[i], 0, 1) * both + 0.5f);
            dst[i] = FFMIN(val, alpha);
        }
        dst[3] = alpha;
    } else if (sa) {
        memcpy(dst, src, 4 * sizeof(*dst));
    }
    // Only what isn't affected by blending
    if (dst_text)
        *dst_text = mul_16bit(src_text, 65535 - da) + mul_16bit(*dst_text, 65535 - sa);
}

static void push_group_func(hb_paint_funcs_t *funcs, void *data, void *user_data)
{
    Painter *p = data;
    if (p->failed)
        return;
    const Clip *clip = &p->clips[p->n_clips - 1];
    bool masked = clip->mask || clip->has_edge;
    if (masked && !can_push_clip(p))
        return;
    if (!push_layer(p, clip->rect))
        return;
    if (masked) {
        // Paint children unmasked within the bounding rect and apply the clip once on pop
        p->layers[p->n_layers - 1].masked = true;
        p->clips[p->n_clips++] = (Clip) {
            .rect = clip->rect,
            .edge = { 255, 255, 255, 255 },
            .exact = { clip->rect.x_min, clip->rect.y_min,
                       clip->rect.x_max, clip->rect.y_max },
        };
    }
}

static void pop_group_func(hb_paint_funcs_t *funcs, void *data,
                           hb_paint_composite_mode_t mode, void *user_data)
{
    Painter *p = data;
    if (p->failed)
        return;
    const Layer *src = &p->layers[p->n_layers - 1];
    Layer *dst = &p->layers[p->n_layers - 2];
    if (src->masked)
        pop_clip(p);
    const Clip *clip = &p->clips[p->n_clips - 1];
    ASS_Rect rect = rect_intersect(&src->rect, &dst->rect);
    if (src->masked)
        rect = rect_intersect(&rect, &clip->rect);
    if (!rect_is_empty(&rect) && charge_rect(p, &rect) &&
            (!src->text || ensure_text(p, dst))) {
        int w = rect_width(&rect);
        for (int y = rect.y_min; y < rect.y_max; y++) {
            const uint8_t *mask = src->masked ? clip_row(p, &rect, y) : NULL;
            size_t src_offs = layer_offset(src, rect.x_min, y);
            size_t dst_offs = layer_offset(dst, rect.x_min, y);
            if (!src->masked) {
                for (int x = 0; x < w; x++, src_offs++, dst_offs++)
                    composite_pixel(mode, dst->pixels + 4 * dst_offs, src->pixels + 4 * src_offs,
                                    dst->text ? &dst->text[dst_offs] : NULL,
                                    src->text ? src->text[src_offs] : 0, p->text_color);
                continue;
            }
            for (int x = 0; x < w; x += BLOCK_SIZE) {
                int n = FFMIN(w - x, BLOCK_SIZE);
                uint16_t k[BLOCK_SIZE];
                if (!get_opacity(clip, mask ? mask + x : NULL, rect.x_min + x, y, n, k)) {
                    src_offs += n;
                    dst_offs += n;
                    continue;
                }
                for (int i = 0; i < n; i++, src_offs++, dst_offs++) {
                    if (!k[i])
                        continue;
                    if (k[i] == 65535) {
                        composite_pixel(mode, dst->pixels + 4 * dst_offs,
                                        src->pixels + 4 * src_offs,
                                        dst->text ? &dst->text[dst_offs] : NULL,
                                        src->text ? src->text[src_offs] : 0, p->text_color);
                        continue;
                    }
                    uint16_t tmp[4];
                    uint16_t *dp = dst->pixels + 4 * dst_offs;
                    memcpy(tmp, dp, sizeof(tmp));
                    uint16_t tmp_text = dst->text ? dst->text[dst_offs] : 0;
                    composite_pixel(mode, tmp, src->pixels + 4 * src_offs,
                                    dst->text ? &tmp_text : NULL,
                                    src->text ? src->text[src_offs] : 0, p->text_color);
                    uint32_t m = k[i], inv_m = 65535 - m;
                    for (int c = 0; c < 4; c++)
                        dp[c] = mul_16bit(dp[c], inv_m) + mul_16bit(tmp[c], m);
                    if (dst->text)
                        dst->text[dst_offs] = mul_16bit(dst->text[dst_offs], inv_m) +
                                              mul_16bit(tmp_text, m);
                }
            }
        }
    }
    if (!p->failed)
        pop_layer(p);
}


// Glyphs

bool ass_colr_has_glyph(const ASS_Font *font, int face_index, int glyph_index)
{
    hb_face_t *face = hb_font_get_face(font->hb_fonts[face_index]);
    return hb_ot_color_glyph_has_paint(face, glyph_index) ||
        hb_ot_color_glyph_get_layers(face, glyph_index, 0, NULL, NULL);
}

/*
 * Bounds are found by walking through the graph too, but only looking at boxes.
 * Clip boxes are assumed to be filled completely, as they are supposed to be
 * tight, so there is no need to look at any outlines within them.
 * This also finds out whether the text color has to be known for rendering.
 */
typedef struct {
    double min[2], max[2];
    bool is_clip_box;           // or within one
} Box;

typedef struct {
    FT_Face face;
    TransformStack transforms;
    Box clips[MAX_DEPTH];
    int n_clips;
    Box res;
    bool has_text[MAX_GROUPS];  // for each group
    int n_groups;
    bool needs_text_color;
    bool failed;
} BoundsFinder;

static Box box_intersect(const Box *a, const Box *b)
{
    Box res = { .is_clip_box = a->is_clip_box || b->is_clip_box };
    for (int i = 0; i < 2; i++) {
        res.min[i] = FFMAX(a->min[i], b->min[i]);
        res.max[i] = FFMIN(a->max[i], b->max[i]);
    }
    return res;
}

static void bounds_push_transform(hb_paint_funcs_t *funcs, void *data,
                                  float xx, float yx, float xy, float yy,
                                  float dx, float dy, void *user_data)
{
    BoundsFinder *b = data;
    transform_stack_push(&b->transforms, &b->failed, xx, yx, xy, yy, dx, dy);
}

static void bounds_pop_transform(hb_paint_funcs_t *funcs, void *data, void *user_data)
{
    BoundsFinder *b = data;
    transform_stack_pop(&b->transforms, b->failed);
}

static void bounds_push_box(BoundsFinder *b, float x_min, float y_min,
                            float x_max, float y_max, bool is_clip_box)
{
    if (b->n_clips == MAX_DEPTH)
        b->failed = true;
    if (b->failed)
        return;

    if (!(x_min < x_max && y_min < y_max)) {
        b->clips[b->n_clips++] = (Box) { { 0, 0 }, { 0, 0 }, is_clip_box };
        return;
    }

    const Transform *t = transform_stack_top(&b->transforms);
    Box box = { { DBL_MAX, DBL_MAX }, { -DBL_MAX, -DBL_MAX }, is_clip_box };
    for (int i = 0; i < 4; i++) {
        double x = i & 1 ? x_max : x_min, y = i >> 1 ? y_max : y_min;
        double pos[2] = {
            t->xx * x + t->xy * y + t->dx, t->yx * x + t->yy * y + t->dy
        };
        for (int j = 0; j < 2; j++) {
            box.min[j] = FFMIN(box.min[j], pos[j]);
            box.max[j] = FFMAX(box.max[j], pos[j]);
        }
    }
    b->clips[b->n_clips] = box_intersect(&b->clips[b->n_clips - 1], &box);
    b->n_clips++;
}

static void bounds_push_clip_rectangle(hb_paint_funcs_t *funcs, void *data,
                                       float x_min, float y_min, float x_max, float y_max,
                                       void *user_data)
{
    bounds_push_box(data, x_min, y_min, x_max, y_max, true);
}

static void bounds_push_clip_glyph(hb_paint_funcs_t *funcs, void *data,
                                   hb_codepoint_t glyph, hb_font_t *font, void *user_data)
{
    BoundsFinder *b = data;
    if (b->n_clips == MAX_DEPTH)
        b->failed = true;
    if (b->failed)
        return;
    if (b->clips[b->n_clips - 1].is_clip_box) {
        b->clips[b->n_clips] = b->clips[b->n_clips - 1];
        b->n_clips++;
        return;
    }
    if (FT_Load_Glyph(b->face, glyph, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP |
                                      FT_LOAD_IGNORE_TRANSFORM)) {
        b->failed = true;
        return;
    }
    FT_BBox box = {0};
    if (b->face->glyph->format == FT_GLYPH_FORMAT_OUTLINE)
        FT_Outline_Get_CBox(&b->face->glyph->outline, &box);
    bounds_push_box(b, box.xMin, box.yMin, box.xMax, box.yMax, false);
}

static void bounds_pop_clip(hb_paint_funcs_t *funcs, void *data, void *user_data)
{
    BoundsFinder *b = data;
    if (!b->failed)
        b->n_clips--;
}

static void bounds_push_group(hb_paint_funcs_t *funcs, void *data, void *user_data)
{
    BoundsFinder *b = data;
    if (b->n_groups == MAX_GROUPS)
        b->failed = true;
    if (!b->failed)
        b->has_text[b->n_groups++] = false;
}

static void bounds_pop_group(hb_paint_funcs_t *funcs, void *data,
                             hb_paint_composite_mode_t mode, void *user_data)
{
    BoundsFinder *b = data;
    if (b->failed)
        return;
    bool *has_text = b->has_text + --b->n_groups;
    has_text[-1] |= has_text[0];
    if (has_text[-1] && !is_linear(mode))
        b->needs_text_color = true;
}

static void bounds_fill(BoundsFinder *b, bool is_text)
{
    if (b->failed)
        return;
    b->has_text[b->n_groups - 1] |= is_text;
    const Box *clip = &b->clips[b->n_clips - 1];
    if (!(clip->min[0] < clip->max[0] && clip->min[1] < clip->max[1]))
        return;
    for (int i = 0; i < 2; i++) {
        b->res.min[i] = FFMIN(b->res.min[i], clip->min[i]);
        b->res.max[i] = FFMAX(b->res.max[i], clip->max[i]);
    }
}

static void bounds_fill_gradient(BoundsFinder *b, hb_color_line_t *line)
{
    if (b->failed)
        return;
    hb_color_stop_t stops[BOUNDS_STOP_CHUNK];
    unsigned pos = 0, n;
    bool is_text = false;
    do {
        n = sizeof(stops) / sizeof(stops[0]);
        hb_color_line_get_color_stops(line, pos, &n, stops);
        for (unsigned i = 0; i < n; i++)
            is_text |= stops[i].is_foreground;
        pos += n;
    } while (n && pos < MAX_STOPS);
    bounds_fill(b, is_text);
}

static void bounds_color(hb_paint_funcs_t *funcs, void *data, hb_bool_t is_foreground,
                         hb_color_t color, void *user_data)
{
    bounds_fill(data, is_foreground);
}

static void bounds_linear_gradient(hb_paint_funcs_t *funcs, void *data,
                                   hb_color_line_t *color_line,
                                   float x0, float y0, float x1, float y1,
                                   float x2, float y2, void *user_data)
{
    bounds_fill_gradient(data, color_line);
}

static void bounds_radial_gradient(hb_paint_funcs_t *funcs, void *data,
                                   hb_color_line_t *color_line,
                                   float x0, float y0, float r0,
                                   float x1, float y1, float r1, void *user_data)
{
    bounds_fill_gradient(data, color_line);
}

static void bounds_sweep_gradient(hb_paint_funcs_t *funcs, void *data,
                                  hb_color_line_t *color_line, float x0, float y0,
                                  float start_angle, float end_angle, void *user_data)
{
    bounds_fill_gradient(data, color_line);
}

static hb_paint_funcs_t *get_bounds_funcs(ASS_Renderer *render_priv)
{
    if (render_priv->colr_bounds_funcs)
        return render_priv->colr_bounds_funcs;
    // Returns an immutable object if running out of memory
    hb_paint_funcs_t *funcs = hb_paint_funcs_create();
    if (hb_paint_funcs_is_immutable(funcs))
        return NULL;
    hb_paint_funcs_set_push_transform_func(funcs, bounds_push_transform, NULL, NULL);
    hb_paint_funcs_set_pop_transform_func(funcs, bounds_pop_transform, NULL, NULL);
    hb_paint_funcs_set_push_clip_glyph_func(funcs, bounds_push_clip_glyph, NULL, NULL);
    hb_paint_funcs_set_push_clip_rectangle_func(funcs, bounds_push_clip_rectangle, NULL, NULL);
    hb_paint_funcs_set_pop_clip_func(funcs, bounds_pop_clip, NULL, NULL);
    hb_paint_funcs_set_color_func(funcs, bounds_color, NULL, NULL);
    hb_paint_funcs_set_linear_gradient_func(funcs, bounds_linear_gradient, NULL, NULL);
    hb_paint_funcs_set_radial_gradient_func(funcs, bounds_radial_gradient, NULL, NULL);
    hb_paint_funcs_set_sweep_gradient_func(funcs, bounds_sweep_gradient, NULL, NULL);
    hb_paint_funcs_set_push_group_func(funcs, bounds_push_group, NULL, NULL);
    hb_paint_funcs_set_pop_group_func(funcs, bounds_pop_group, NULL, NULL);
    hb_paint_funcs_make_immutable(funcs);
    render_priv->colr_bounds_funcs = funcs;
    return funcs;
}

bool ass_colr_get_bounds(ASS_Renderer *render_priv, const ASS_Font *font,
                         int face_index, int glyph_index,
                         double min[2], double max[2], bool *needs_text_color)
{
    hb_paint_funcs_t *funcs = get_bounds_funcs(render_priv);
    if (!funcs)
        return false;

    FT_Face face = font->faces[face_index];
    // Font units with the y axis pointing downwards
    const Box font_box = {
        { face->bbox.xMin, -face->bbox.yMax }, { face->bbox.xMax, -face->bbox.yMin }, false
    };
    BoundsFinder b = {
        .face = face,
        .transforms = { .items = { { .xx = 1, .yy = -1 } }, .count = 1 },
        .clips = { { { -DBL_MAX, -DBL_MAX }, { DBL_MAX, DBL_MAX }, false } }, .n_clips = 1,
        .res = { { DBL_MAX, DBL_MAX }, { -DBL_MAX, -DBL_MAX }, false },
        .n_groups = 1,
    };
    hb_font_paint_glyph(font->hb_fonts[face_index], glyph_index, funcs, &b,
                        0, HB_COLOR(0, 0, 0, 255));
    if (needs_text_color)
        *needs_text_color = !b.failed && b.needs_text_color;

    // Fills without any clip or with overflowing transforms are infinite
    for (int i = 0; i < 2; i++)
        if (b.failed || !(b.res.min[i] < b.res.max[i]) ||
                !isfinite(b.res.min[i]) || !isfinite(b.res.max[i]) ||
                b.res.min[i] == -DBL_MAX || b.res.max[i] == DBL_MAX) {
            b.res = font_box;
            break;
        }
    double scale = 1.0 / FFMAX(face->units_per_EM, 1);
    for (int i = 0; i < 2; i++) {
        min[i] = b.res.min[i] * scale;
        max[i] = b.res.max[i] * scale;
        if (!(min[i] < max[i]))
            return false;
    }
    return true;
}

/**
 * \param min, max bounds like from ass_colr_get_bounds, changed to pixels
 */
static Painter *create_painter(ASS_Renderer *render_priv, FT_Face face,
                               double min[2], double max[2], int ppem, int max_size)
{
    for (int i = 0; i < 2; i++) {
        // One more pixel for rounding
        min[i] = floor(min[i] * ppem) - 1;
        max[i] = ceil(max[i] * ppem) + 1;
        if (!(max[i] - min[i] <= max_size && fabs(min[i]) < MAX_GLYPH_OFFSET))
            return NULL;
    }

    Painter *p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    p->render_priv = render_priv;
    p->face = face;
    double scale = (double) ppem / FFMAX(face->units_per_EM, 1);
    p->transforms.items[0] = (Transform) { .xx = scale, .yy = -scale };
    p->transforms.count = 1;
    ASS_Rect rect = { min[0], min[1], max[0], max[1] };
    p->clips[0] = (Clip) {
        .rect = rect,
        .edge = { 255, 255, 255, 255 },
        .exact = { rect.x_min, rect.y_min, rect.x_max, rect.y_max },
    };
    p->n_clips = 1;
    p->budget = FFMIN(MAX_OVERDRAW * (int64_t) rect_area(&rect), MAX_BUDGET);
    push_layer(p, rect);
    return p;
}

/**
 * \param image out: result, only valid if there was no failure
 */
static bool finish_painter(Painter *p, ColrImage *image)
{
    Layer *layer = &p->layers[0];
    bool res = !p->failed && p->n_layers == 1;
    if (res) {
        *image = (ColrImage) {
            .left = layer->rect.x_min,
            .top = -layer->rect.y_min,
            .w = rect_width(&layer->rect),
            .h = rect_height(&layer->rect),
            .pixels = layer->pixels,
            .text = layer->text,
        };
        layer->pixels = layer->text = NULL;
    }
    while (p->n_layers)
        pop_layer(p);
    while (p->n_clips)
        pop_clip(p);
    free(p);
    return res;
}

static hb_paint_funcs_t *get_paint_funcs(ASS_Renderer *render_priv)
{
    if (render_priv->colr_paint_funcs)
        return render_priv->colr_paint_funcs;
    // Returns an immutable object if running out of memory
    hb_paint_funcs_t *funcs = hb_paint_funcs_create();
    if (hb_paint_funcs_is_immutable(funcs))
        return NULL;
    hb_paint_funcs_set_push_transform_func(funcs, push_transform_func, NULL, NULL);
    hb_paint_funcs_set_pop_transform_func(funcs, pop_transform_func, NULL, NULL);
    hb_paint_funcs_set_push_clip_glyph_func(funcs, push_clip_glyph_func, NULL, NULL);
    hb_paint_funcs_set_push_clip_rectangle_func(funcs, push_clip_rectangle_func, NULL, NULL);
    hb_paint_funcs_set_pop_clip_func(funcs, pop_clip_func, NULL, NULL);
    hb_paint_funcs_set_color_func(funcs, color_func, NULL, NULL);
    hb_paint_funcs_set_linear_gradient_func(funcs, linear_gradient_func, NULL, NULL);
    hb_paint_funcs_set_radial_gradient_func(funcs, radial_gradient_func, NULL, NULL);
    hb_paint_funcs_set_sweep_gradient_func(funcs, sweep_gradient_func, NULL, NULL);
    hb_paint_funcs_set_push_group_func(funcs, push_group_func, NULL, NULL);
    hb_paint_funcs_set_pop_group_func(funcs, pop_group_func, NULL, NULL);
    hb_paint_funcs_make_immutable(funcs);
    render_priv->colr_paint_funcs = funcs;
    return funcs;
}

bool ass_colr_render(ASS_Renderer *render_priv, const ASS_Font *font, int face_index,
                     int glyph_index, int ppem, uint32_t text_color, int max_size,
                     ColrImage *image)
{
    double min[2], max[2];
    if (!ass_colr_get_bounds(render_priv, font, face_index, glyph_index, min, max, NULL))
        return false;
    hb_paint_funcs_t *funcs = get_paint_funcs(render_priv);
    if (!funcs)
        return false;
    Painter *p = create_painter(render_priv, font->faces[face_index],
                                min, max, ppem, max_size);
    if (p) {
        color_to_rgb16(text_color, p->text_color);
        hb_font_paint_glyph(font->hb_fonts[face_index], glyph_index, funcs, p,
                            0, HB_COLOR(0, 0, 0, 255));
    }
    return p && finish_painter(p, image);
}

bool ass_colr_render_text(ASS_Renderer *render_priv, const ASS_Font *font, int face_index,
                          int glyph_index, int ppem, int max_size, ColrImage *image)
{
    // Bounds of the paint graph can be what is invalid, so don't use them
    FT_Face face = font->faces[face_index];
    if (FT_Load_Glyph(face, glyph_index, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP |
                                         FT_LOAD_IGNORE_TRANSFORM) ||
            face->glyph->format != FT_GLYPH_FORMAT_OUTLINE ||
            !face->glyph->outline.n_points)
        return false;
    FT_BBox box;
    FT_Outline_Get_CBox(&face->glyph->outline, &box);
    double scale = 1.0 / FFMAX(face->units_per_EM, 1);
    double min[2] = { box.xMin * scale, -box.yMax * scale };
    double max[2] = { box.xMax * scale, -box.yMin * scale };
    Painter *p = create_painter(render_priv, face, min, max, ppem, max_size);
    if (!p)
        return false;
    if (!p->failed) {
        push_loaded_outline(p, &face->glyph->outline);
        fill_solid(p, HB_COLOR(0, 0, 0, 255), true);
    }
    return finish_painter(p, image);
}

void ass_colr_free_image(ColrImage *image)
{
    free(image->pixels);
    free(image->text);
}

void ass_colr_done(ASS_Renderer *render_priv)
{
    if (render_priv->colr_paint_funcs) {
        hb_paint_funcs_destroy(render_priv->colr_paint_funcs);
        render_priv->colr_paint_funcs = NULL;
    }
    if (render_priv->colr_bounds_funcs) {
        hb_paint_funcs_destroy(render_priv->colr_bounds_funcs);
        render_priv->colr_bounds_funcs = NULL;
    }
}

#else

bool ass_colr_has_glyph(const ASS_Font *font, int face_index, int glyph_index)
{
    return false;
}

bool ass_colr_get_bounds(ASS_Renderer *render_priv, const ASS_Font *font,
                         int face_index, int glyph_index,
                         double min[2], double max[2], bool *needs_text_color)
{
    return false;
}

bool ass_colr_render(ASS_Renderer *render_priv, const ASS_Font *font, int face_index,
                     int glyph_index, int ppem, uint32_t text_color, int max_size,
                     ColrImage *image)
{
    return false;
}

bool ass_colr_render_text(ASS_Renderer *render_priv, const ASS_Font *font, int face_index,
                          int glyph_index, int ppem, int max_size, ColrImage *image)
{
    return false;
}

void ass_colr_free_image(ColrImage *image)
{
}

void ass_colr_done(ASS_Renderer *render_priv)
{
}

#endif
