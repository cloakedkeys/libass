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

#include "ass_atomic.h"
#include "ass_parse.h"
#include "ass_render.h"

// Bounds both the number of regions in a frame and the time needed to find them
#define MAX_REGIONS 32

// Pixels of a region, shared by all frames in which it looks the same
typedef struct {
    ASS_RefCount ref_count;
    Bitmap bm;                  // width in bytes
} PixelBuffer;

/*
 * Everything the pixels drawn by an image depend on. Pointers are only used as
 * identifiers, so the image has to be kept alive as long as its key is in use.
 * There must not be any padding, as keys are compared using memcmp.
 */
typedef struct {
    uint64_t source, clip;
    int64_t offset;
    int32_t clip_x, clip_y;
    uint32_t clip_inverse;
    uint32_t color;
    int32_t x, y, w, h;         // position is relative to the region
} ImageKey;

typedef struct {
    ASS_Region result;
    PixelBuffer *pixels;
    size_t first_image, n_images;   // range in arrays sorted by region
} RegionPriv;

typedef struct {
    ASS_Frame result;
    ASS_RefCount ref_count;
    size_t n_regions;
    RegionPriv regions[MAX_REGIONS];
} FramePriv;

struct ass_compositor {
    ASS_Renderer *renderer;
    ASS_PixelFormat format;
    void (*convert)(float rgb[3], ASS_ColorSource source, void *data);
    void *convert_data;
    uint64_t last_id;

    // Previous result, all NULL if there is none
    FramePriv *frame;
    ImageKey *keys;
    ASS_Image *images;          // keeps keys valid
    int render_id;
};


// Regions

static inline bool is_empty(const ASS_Image *img)
{
    return img->w <= 0 || img->h <= 0;
}

static inline Rect image_rect(const ASS_Image *img)
{
    return (Rect) {
        .x0 = img->dst_x,
        .y0 = img->dst_y,
        .x1 = img->dst_x + img->w,
        .y1 = img->dst_y + img->h,
    };
}

static inline bool rects_touch(const Rect *a, const Rect *b)
{
    return a->x0 <= b->x1 && b->x0 <= a->x1 &&
           a->y0 <= b->y1 && b->y0 <= a->y1;
}

static inline Rect rect_union(const Rect *a, const Rect *b)
{
    return (Rect) {
        .x0 = FFMIN(a->x0, b->x0),
        .y0 = FFMIN(a->y0, b->y0),
        .x1 = FFMAX(a->x1, b->x1),
        .y1 = FFMAX(a->y1, b->y1),
    };
}

static inline int64_t rect_area(const Rect *r)
{
    return (int64_t) (r->x1 - r->x0) * (r->y1 - r->y0);
}

/**
 * \brief Find the rectangle that grows the least when extended to cover rect.
 */
static size_t cheapest_rect(const Rect *rects, size_t n_rects, const Rect *rect)
{
    size_t best = 0;
    int64_t best_growth = INT64_MAX;
    for (size_t i = 0; i < n_rects; i++) {
        Rect merged = rect_union(&rects[i], rect);
        int64_t growth = rect_area(&merged) - rect_area(&rects[i]);
        if (growth < best_growth) {
            best_growth = growth;
            best = i;
        }
    }
    return best;
}

/**
 * \brief Add a rectangle, merging it with all others it touches.
 * The results never overlap, so the order of drawing them doesn't matter,
 * and together they are never larger than the frame.
 * \return new number of rectangles
 */
static size_t add_rect(Rect *rects, size_t n_rects, Rect rect)
{
    while (true) {
        size_t i = 0;
        while (i < n_rects && !rects_touch(&rects[i], &rect))
            i++;
        if (i == n_rects) {
            if (n_rects < MAX_REGIONS)
                break;
            i = cheapest_rect(rects, n_rects, &rect);
        }
        // The merged rectangle may touch further ones, so check it again
        rect = rect_union(&rects[i], &rect);
        rects[i] = rects[--n_rects];
    }
    rects[n_rects] = rect;
    return n_rects + 1;
}

/**
 * \brief Find the only region an image touches, which contains it completely.
 */
static RegionPriv *find_region(FramePriv *frame, const Rect *rects, const ASS_Image *img)
{
    Rect rect = image_rect(img);
    size_t i = 0;
    while (!rects_touch(&rects[i], &rect)) {
        i++;
        assert(i < frame->n_regions);
    }
    return &frame->regions[i];
}

static ImageKey image_key(const ASS_Image *img, const ASS_Region *region)
{
    const ASS_ImagePriv *priv = (const ASS_ImagePriv *) img;
    ImageKey key = {
        .color = img->color,
        .x = img->dst_x - region->dst_x,
        .y = img->dst_y - region->dst_y,
        .w = img->w,
        .h = img->h,
    };
    if (priv->clip) {
        // The buffer is specific to this frame, but not what it was made from
        key.source = (uintptr_t) priv->unclipped;
        key.offset = img->bitmap - priv->buffer;
        key.clip = (uintptr_t) priv->clip;
        key.clip_x = priv->clip_x;
        key.clip_y = priv->clip_y;
        key.clip_inverse = priv->clip_inverse;
    } else if (priv->source) {
        key.source = (uintptr_t) img->bitmap;
    } // otherwise it's a solid box, see add_background
    return key;
}

/**
 * \brief Set up the regions of a frame, but not their pixels.
 * \param keys array for the keys of all images, will be sorted by region
 * \param sorted like keys, but for the images themselves
 */
static void init_regions(FramePriv *frame, const ASS_Image *images,
                         ImageKey *keys, const ASS_Image **sorted)
{
    Rect rects[MAX_REGIONS];
    for (const ASS_Image *img = images; img; img = img->next)
        if (!is_empty(img))
            frame->n_regions = add_rect(rects, frame->n_regions, image_rect(img));

    for (const ASS_Image *img = images; img; img = img->next)
        if (!is_empty(img))
            find_region(frame, rects, img)->n_images++;

    size_t n_images = 0;
    for (size_t i = 0; i < frame->n_regions; i++) {
        RegionPriv *region = &frame->regions[i];
        region->result.w = rects[i].x1 - rects[i].x0;
        region->result.h = rects[i].y1 - rects[i].y0;
        region->result.dst_x = rects[i].x0;
        region->result.dst_y = rects[i].y0;
        region->first_image = n_images;
        n_images += region->n_images;
        region->n_images = 0;
        if (i)
            frame->regions[i - 1].result.next = &region->result;
    }
    if (frame->n_regions)
        frame->result.regions = &frame->regions[0].result;

    for (const ASS_Image *img = images; img; img = img->next) {
        if (is_empty(img))
            continue;
        RegionPriv *region = find_region(frame, rects, img);
        size_t pos = region->first_image + region->n_images++;
        keys[pos] = image_key(img, &region->result);
        sorted[pos] = img;
    }
}


// Pixels

static PixelBuffer *alloc_pixels(const BitmapEngine *engine, const ASS_Region *region,
                                 int bytes_per_pixel, bool zero)
{
    if (region->w > INT_MAX / bytes_per_pixel)
        return NULL;
    PixelBuffer *pixels = malloc(sizeof(*pixels));
    if (!pixels)
        return NULL;
    if (!ass_alloc_bitmap(engine, &pixels->bm, bytes_per_pixel * region->w,
                          region->h, zero)) {
        free(pixels);
        return NULL;
    }
    ass_refcount_init(&pixels->ref_count);
    return pixels;
}

static void unref_pixels(PixelBuffer *pixels)
{
    if (!pixels || !ass_refcount_dec(&pixels->ref_count))
        return;
    ass_free_bitmap(&pixels->bm);
    free(pixels);
}

/**
 * \brief Blend a mask of a single color onto premultiplied 16-bit pixels.
 * Rounding is monotonic, so color components never exceed alpha.
 * \param dst_stride distance between rows in pixel components
 * \param color components in the order of the output format
 * \param opacity from 0 to 255
 */
static void blend_mask(uint16_t *restrict dst, ptrdiff_t dst_stride,
                       const uint8_t *restrict src, ptrdiff_t src_stride,
                       size_t width, size_t height,
                       const uint16_t color[4], unsigned opacity)
{
    // Scale such that src = opacity = 255 results in 65535 << 8
    const uint32_t mul = (opacity * (257 << 8) + 127) / 255;

    for (size_t y = 0; y < height; y++) {
        for (size_t x = 0; x < width; x++) {
            uint32_t k = src[x] * mul >> 8;
            for (int i = 0; i < 4; i++) {
                uint32_t val = dst[4 * x + i] * (65535 - k) + color[i] * k + 32767;
                // equivalent to val / 65535
                dst[4 * x + i] = (val + (val >> 16) + 1) >> 16;
            }
        }
        dst += dst_stride;
        src += src_stride;
    }
}

static void convert_16to8(Bitmap *dst, const Bitmap *src)
{
    for (int32_t y = 0; y < dst->h; y++) {
        uint8_t *restrict out = dst->buffer + y * dst->stride;
        const uint16_t *restrict in =
            (const uint16_t *) (src->buffer + y * src->stride);
        for (int32_t x = 0; x < dst->w; x++)
            out[x] = (in[x] * 255u + 32895) >> 16;  // round(in / 257)
    }
}

static void get_color(const ASS_Compositor *comp, uint32_t color, uint16_t out[4])
{
    float rgb[3] = { _r(color) / 255.f, _g(color) / 255.f, _b(color) / 255.f };
    if (comp->convert)
        comp->convert(rgb, ASS_COLOR_SCRIPT, comp->convert_data);

    bool bgr = comp->format == ASS_PIXFMT_BGRA8;
    for (int i = 0; i < 3; i++) {
        // Written such that NaN becomes 0
        float val = rgb[i] > 0 ? FFMIN(rgb[i], 1) : 0;
        out[bgr ? 2 - i : i] = val * 65535 + 0.5f;
    }
    out[3] = 65535;
}

/**
 * \brief Blend all images of a region.
 * Uses 16 bits per component, as with 8 bits the rounding errors of many
 * faint layers add up to clearly visible differences.
 */
static PixelBuffer *blend_region(const ASS_Compositor *comp, const RegionPriv *region,
                                 const ASS_Image **images)
{
    const BitmapEngine *engine = &comp->renderer->engine;
    PixelBuffer *pixels = alloc_pixels(engine, &region->result, 8, true);
    if (!pixels)
        return NULL;

    uint16_t *buf = (uint16_t *) pixels->bm.buffer;
    ptrdiff_t stride = pixels->bm.stride / 2;
    for (size_t i = 0; i < region->n_images; i++) {
        const ASS_Image *img = images[i];
        int x = img->dst_x - region->result.dst_x;
        int y = img->dst_y - region->result.dst_y;
        assert(x >= 0 && x + img->w <= region->result.w);
        assert(y >= 0 && y + img->h <= region->result.h);

        uint16_t color[4];
        get_color(comp, img->color, color);
        blend_mask(buf + y * stride + 4 * x, stride, img->bitmap, img->stride,
                   img->w, img->h, color, 255 - _a(img->color));
    }
    if (comp->format == ASS_PIXFMT_RGBA16)
        return pixels;

    PixelBuffer *result = alloc_pixels(engine, &region->result, 4, false);
    if (result)
        convert_16to8(&result->bm, &pixels->bm);
    unref_pixels(pixels);
    return result;
}


// Frames

const ASS_Frame *ass_frame_ref(const ASS_Frame *frame)
{
    if (frame)
        ass_refcount_inc(&((FramePriv *) frame)->ref_count);
    return frame;
}

void ass_frame_unref(const ASS_Frame *frame)
{
    FramePriv *priv = (FramePriv *) frame;
    if (!priv || !ass_refcount_dec(&priv->ref_count))
        return;
    for (size_t i = 0; i < priv->n_regions; i++)
        unref_pixels(priv->regions[i].pixels);
    free(priv);
}

ASS_Compositor *ass_compositor_new(ASS_Renderer *renderer, ASS_PixelFormat format)
{
    if (!renderer)
        return NULL;
    if (format != ASS_PIXFMT_RGBA8 && format != ASS_PIXFMT_BGRA8 &&
            format != ASS_PIXFMT_RGBA16)
        return NULL;
    ASS_Compositor *comp = calloc(1, sizeof(*comp));
    if (!comp)
        return NULL;
    comp->renderer = renderer;
    comp->format = format;
    return comp;
}

static void forget_frame(ASS_Compositor *comp)
{
    if (comp->frame)
        ass_frame_unref(&comp->frame->result);
    comp->frame = NULL;
    free(comp->keys);
    comp->keys = NULL;
    ass_images_unref(comp->images);
    comp->images = NULL;
}

void ass_compositor_free(ASS_Compositor *comp)
{
    if (!comp)
        return;
    forget_frame(comp);
    free(comp);
}

void ass_compositor_set_color_func(ASS_Compositor *comp,
                                   void (*convert)(float rgb[3],
                                                   ASS_ColorSource source,
                                                   void *data),
                                   void *data)
{
    comp->convert = convert;
    comp->convert_data = data;
    forget_frame(comp);
}

/**
 * \brief Find a region of the previous frame with the same pixels.
 * \param keys keys of the images in the region
 * \param used regions which already have been found, will be updated.
 *             Reusing each only once ensures that none gets lost unnoticed.
 */
static const RegionPriv *find_unchanged(const ASS_Compositor *comp, const RegionPriv *region,
                                        const ImageKey *keys, bool used[MAX_REGIONS])
{
    if (!comp->frame)
        return NULL;

    const ASS_Region *cur = &region->result;
    size_t found = MAX_REGIONS;
    for (size_t i = 0; i < comp->frame->n_regions; i++) {
        const RegionPriv *old = &comp->frame->regions[i];
        if (used[i] || old->n_images != region->n_images ||
                old->result.w != cur->w || old->result.h != cur->h ||
                memcmp(comp->keys + old->first_image, keys,
                       region->n_images * sizeof(*keys)))
            continue;
        found = i;
        // Prefer one which hasn't moved
        if (old->result.dst_x == cur->dst_x && old->result.dst_y == cur->dst_y)
            break;
    }
    if (found == MAX_REGIONS)
        return NULL;
    used[found] = true;
    return &comp->frame->regions[found];
}

/**
 * \brief Set the pixels of all regions, reusing previous ones if possible.
 * \param change out: see ass_compositor_render
 */
static bool fill_regions(ASS_Compositor *comp, FramePriv *frame,
                         const ImageKey *keys, const ASS_Image **images, int *change)
{
    bool used[MAX_REGIONS] = {0};
    *change = comp->frame && comp->frame->n_regions == frame->n_regions ? 0 : 2;
    for (size_t i = 0; i < frame->n_regions; i++) {
        RegionPriv *region = &frame->regions[i];
        ASS_Region *result = &region->result;
        const RegionPriv *old =
            find_unchanged(comp, region, keys + region->first_image, used);
        if (old) {
            region->pixels = old->pixels;
            ass_refcount_inc(&region->pixels->ref_count);
            result->id = old->result.id;
            if (old->result.dst_x != result->dst_x || old->result.dst_y != result->dst_y)
                *change = FFMAX(*change, 1);
        } else {
            region->pixels = blend_region(comp, region, images + region->first_image);
            if (!region->pixels)
                return false;
            result->id = ++comp->last_id;
            *change = 2;
        }
        result->bitmap = region->pixels->bm.buffer;
        result->stride = region->pixels->bm.stride;
    }
    return true;
}

const ASS_Frame *ass_compositor_render(ASS_Compositor *comp, ASS_Track *track,
                                       long long now, int *detect_change)
{
    ASS_Renderer *renderer = comp->renderer;
    int change = 2;
    ASS_Image *images = ass_render_frame(renderer, track, now, NULL);
    if (comp->render_id != renderer->render_id)
        forget_frame(comp);

    // Most frames of a video are empty
    if (!images && comp->frame && !comp->frame->n_regions) {
        if (detect_change)
            *detect_change = 0;
        return ass_frame_ref(&comp->frame->result);
    }

    size_t n_images = 0;
    for (const ASS_Image *img = images; img; img = img->next)
        n_images++;
    ImageKey *keys = ass_realloc_array(NULL, n_images, sizeof(*keys));
    const ASS_Image **sorted = ass_realloc_array(NULL, n_images, sizeof(*sorted));
    FramePriv *frame = calloc(1, sizeof(*frame));
    if (!keys || !sorted || !frame) {
        free(frame);
        goto fail;
    }

    ass_refcount_init(&frame->ref_count);
    frame->result.format = comp->format;
    init_regions(frame, images, keys, sorted);
    if (!fill_regions(comp, frame, keys, sorted, &change)) {
        ass_frame_unref(&frame->result);
        goto fail;
    }
    free(sorted);

    forget_frame(comp);
    ass_images_ref(images);
    comp->images = images;
    comp->keys = keys;
    comp->frame = frame;
    comp->render_id = renderer->render_id;

    if (detect_change)
        *detect_change = change;
    return ass_frame_ref(&frame->result);

fail:
    ass_msg(renderer->library, MSGL_ERR, "Failed to allocate frame");
    free(keys);
    free(sorted);
    if (detect_change)
        *detect_change = 2;
    return NULL;
}
