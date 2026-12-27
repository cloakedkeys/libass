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

#include <math.h>

#include "ass_atomic.h"
#include "ass_parse.h"
#include "ass_render.h"

// Bounds both the number of regions in a batch and the time needed to find them
#define MAX_REGIONS 32

// Limits for hostile files, as batches can overlap completely: the number of
// batches and of regions in a frame, and the area of all batches in frames
#define MAX_BATCHES 32
#define MAX_FRAME_REGIONS 128
#define MAX_BATCH_AREA 4

// Images which touch are only put into separate regions if a common one would
// have at least this many times as many pixels
#define MIN_SPLIT_RATIO 2

// Rows blended at once for output with 8 bits, few enough to stay in the cache
#define STRIP_HEIGHT 64

// Pixels of a region, shared by all frames in which it looks the same
typedef struct {
    ASS_RefCount ref_count;
    Bitmap bm;                  // width in bytes
    size_t size;                // of all rows, at least as many as needed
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
    uint16_t rgb[3];
    uint16_t mul[3];            // 0 without inherent colors, as it doesn't matter
    uint32_t padding;
} ImageKey;

typedef struct {
    ASS_Region result;
    PixelBuffer *pixels;
    size_t first_image, n_images;   // range in arrays sorted by region
    int x, y;                   // like dst_x and dst_y, but always relative to the frame
} RegionPriv;

typedef struct {
    ASS_Frame result;
    ASS_RefCount ref_count;
    size_t n_regions;
    RegionPriv regions[];
} FramePriv;

struct ass_compositor {
    ASS_Renderer *renderer;
    ASS_PixelFormat format;             // the default one
    ASS_PixelFormat role_formats[N_ROLES];
    ASS_Vector role_sizes[N_ROLES];     // 0 if it's the same as usual
    void (*convert)(float rgb[3], ASS_ColorSource source, ASS_RegionRole role, void *data);
    void *convert_data;
    uint16_t *color_tables[N_ROLES];    // created when needed, NULL if outdated
    ColorPositions *positions;  // for looking up colors, NULL if not needed yet
    uint16_t positions_mul[3];  // factors they include
    uint64_t last_id;
    Bitmap strip;               // reused buffer, width in bytes

    // Previous result, all NULL if there is none
    FramePriv *frame;
    ImageKey *keys;
    ASS_Image *images;          // keeps keys valid
    int render_id;

    // Pixels of the frame before that one. Their memory is reused unless somebody
    // still has it, as getting it from the system each time is slow if it's large.
    PixelBuffer *spare[MAX_FRAME_REGIONS];
    size_t n_spare;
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

static inline int64_t common_area(const Rect *a, const Rect *b)
{
    int w = FFMIN(a->x1, b->x1) - FFMAX(a->x0, b->x0);
    int h = FFMIN(a->y1, b->y1) - FFMAX(a->y0, b->y0);
    return w > 0 && h > 0 ? (int64_t) w * h : 0;
}

/*
 * Images with the same role. Batches are drawn one after another.
 */
typedef struct {
    ASS_RegionRole role;
    Rect rect;                  // contains all images
    size_t n_images;
} Batch;

/**
 * \brief Convert to pixels of the screen, to compare it with other roles.
 * What is outside of it because of rounding is cut off.
 */
static Rect screen_rect(const ASS_Renderer *renderer, ASS_RegionRole role, const Rect *rect)
{
    const FrameGeometry *frame = &renderer->role_frames[role];
    if (frame->scale_x == 1 && frame->scale_y == 1 && !frame->offset_x && !frame->offset_y)
        return *rect;
    const double w = renderer->frame.width, h = renderer->frame.height;
    double x0 = floor((rect->x0 - frame->offset_x) / frame->scale_x);
    double y0 = floor((rect->y0 - frame->offset_y) / frame->scale_y);
    double x1 = ceil((rect->x1 - frame->offset_x) / frame->scale_x);
    double y1 = ceil((rect->y1 - frame->offset_y) / frame->scale_y);
    return (Rect) {
        FFMINMAX(x0, 0, w), FFMINMAX(y0, 0, h), FFMINMAX(x1, 0, w), FFMINMAX(y1, 0, h),
    };
}

static bool can_mix_roles(const ASS_Compositor *comp)
{
    const FrameGeometry *frames = comp->renderer->role_frames;
    for (int role = 0; role < N_ROLES; role++)
        if (frames[role].scale_x != 1 || frames[role].scale_y != 1 ||
                frames[role].offset_x || frames[role].offset_y ||
                comp->role_formats[role] != comp->role_formats[0])
            return false;
    return true;
}

static bool is_covered(const ASS_Renderer *renderer, const Batch *batch,
                       ASS_RegionRole role, const Rect *rect)
{
    Rect a = screen_rect(renderer, batch->role, &batch->rect);
    Rect b = screen_rect(renderer, role, rect);
    return common_area(&a, &b);
}

/**
 * \brief Add an image to one of the batches, or as a new one.
 * \param area total area of all batches, will be updated
 * \return index of the batch
 */
static size_t batch_image(Batch batches[MAX_BATCHES], size_t *n_batches,
                          const ASS_Compositor *comp, const ASS_Image *img,
                          int64_t *area, int64_t max_area)
{
    const ASS_Renderer *renderer = comp->renderer;
    Rect rect = image_rect(img);
    ASS_RegionRole role = ((const ASS_ImagePriv *) img)->role;

    // It has to be drawn after everything it overlaps
    size_t i = *n_batches;
    while (i && batches[i - 1].role != role && !is_covered(renderer, &batches[i - 1], role, &rect))
        i--;
    bool found = i && batches[i - 1].role == role;
    size_t pos = found ? i - 1 : *n_batches;

    Rect merged = found ? rect_union(&batches[pos].rect, &rect) : rect;
    int64_t new_area = *area + rect_area(&merged) -
        (found ? rect_area(&batches[pos].rect) : 0);
    if (*n_batches && (pos == MAX_BATCHES || new_area > max_area)) {
        // Keep the order at least. Only the last batch can still grow, so
        // together they are never larger than the limit and one more frame.
        *area = max_area;
        pos = *n_batches - 1;
        if (!can_mix_roles(comp)) {
            // Different pixels can't be mixed, so use the last one of each role
            // instead. Roles always alternate, so only the first can be missing.
            if (batches[pos].role != role)
                pos = pos ? pos - 1 : *n_batches;
        }
        merged = pos < *n_batches ? rect_union(&batches[pos].rect, &rect) : rect;
    } else {
        *area = new_area;
    }

    if (pos == *n_batches)
        batches[(*n_batches)++] = (Batch) { .role = role };
    batches[pos].rect = merged;
    batches[pos].n_images++;
    return pos;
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
 * The results never overlap, and together they are never larger than the frame.
 * \return new number of rectangles
 */
static size_t add_rect(Rect *rects, size_t n_rects, size_t max_rects, Rect rect)
{
    while (true) {
        size_t i = 0;
        while (i < n_rects && !rects_touch(&rects[i], &rect))
            i++;
        if (i == n_rects) {
            if (n_rects < max_rects)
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
 * \brief Find the only rectangle an image touches, which contains it completely.
 */
static size_t find_rect(const Rect *rects, size_t n_rects, const ASS_Image *img)
{
    Rect rect = image_rect(img);
    size_t i = 0;
    while (!rects_touch(&rects[i], &rect)) {
        i++;
        assert(i < n_rects);
    }
    return i;
}

/*
 * Way to split one of the rectangles, e.g. if a vertical line of text touches a
 * horizontal one. The parts can overlap, so they have to be drawn in order.
 */
typedef struct {
    size_t n_parts;             // MAX_REGIONS + 1 if there would be too many
    Rect rects[MAX_REGIONS];
    int64_t used[MAX_REGIONS];  // pixels known to be covered by images
} Split;

/**
 * \brief Add an image to one of the parts, or as a new one.
 * \return index of the part
 */
static size_t split_image(Split *split, const ASS_Image *img)
{
    if (split->n_parts > MAX_REGIONS)
        return 0;

    Rect rect = image_rect(img);
    size_t best = split->n_parts;
    int64_t best_growth = INT64_MAX;
    for (size_t i = split->n_parts; i--;) {
        Rect merged = rect_union(&split->rects[i], &rect);
        int64_t area = rect_area(&merged);
        int64_t growth = area - rect_area(&split->rects[i]);
        int64_t common = common_area(&split->rects[i], &rect);
        int64_t used = split->used[i] + rect_area(&rect) - common;
        if (rects_touch(&split->rects[i], &rect) && growth < best_growth &&
                (!growth || area < MIN_SPLIT_RATIO * used)) {
            best = i;
            best_growth = growth;
        }
        // It has to be drawn after everything it overlaps
        if (common)
            break;
    }

    if (best < split->n_parts) {
        split->used[best] += rect_area(&rect) - common_area(&split->rects[best], &rect);
        split->rects[best] = rect_union(&split->rects[best], &rect);
        return best;
    }
    if (split->n_parts++ < MAX_REGIONS) {
        split->used[best] = rect_area(&rect);
        split->rects[best] = rect;
    }
    return best;
}

/**
 * \brief Check whether splitting a rectangle is worth it.
 */
static bool use_split(const Split *split, const Rect *rect, size_t max_parts)
{
    if (split->n_parts < 2 || split->n_parts > max_parts)
        return false;
    int64_t area = 0;
    for (size_t i = 0; i < split->n_parts; i++)
        area += rect_area(&split->rects[i]);
    return rect_area(rect) >= MIN_SPLIT_RATIO * area;
}

/**
 * \brief Find rectangles for the regions of a batch.
 * \param rects result, in the order of drawing
 * \param max_rects maximum number of rectangles
 * \param images all of them must not be empty
 * \param index out: index of the rectangle for each image
 * \return number of rectangles
 */
static size_t find_rects(Rect *rects, size_t max_rects, const ASS_Image *const *images,
                         size_t n_images, uint8_t *index)
{
    Rect separate[MAX_REGIONS];
    size_t n_separate = 0;
    for (size_t i = 0; i < n_images; i++)
        n_separate = add_rect(separate, n_separate, max_rects, image_rect(images[i]));

    Split splits[MAX_REGIONS];
    for (size_t i = 0; i < n_separate; i++)
        splits[i].n_parts = 0;
    for (size_t i = 0; i < n_images; i++)
        index[i] = split_image(&splits[find_rect(separate, n_separate, images[i])], images[i]);

    size_t n_rects = 0, first[MAX_REGIONS];
    bool used[MAX_REGIONS];
    for (size_t i = 0; i < n_separate; i++) {
        first[i] = n_rects;
        used[i] = use_split(&splits[i], &separate[i],
                            max_rects - n_rects - (n_separate - i - 1));
        size_t n_parts = used[i] ? splits[i].n_parts : 1;
        memcpy(rects + n_rects, used[i] ? splits[i].rects : &separate[i],
               n_parts * sizeof(*rects));
        n_rects += n_parts;
    }

    for (size_t i = 0; i < n_images; i++) {
        size_t rect = find_rect(separate, n_separate, images[i]);
        index[i] = first[rect] + (used[rect] ? index[i] : 0);
    }
    return n_rects;
}

static inline bool has_inherent_colors(const ASS_Image *img)
{
    const ASS_ImagePriv *priv = (const ASS_ImagePriv *) img;
    return priv->source && img->type == IMAGE_TYPE_CHARACTER && priv->source->bm.color;
}

static ImageKey image_key(const ASS_Image *img, const RegionPriv *region)
{
    const ASS_ImagePriv *priv = (const ASS_ImagePriv *) img;
    ImageKey key = {
        .color = img->color,
        .x = img->dst_x - region->x,
        .y = img->dst_y - region->y,
        .w = img->w,
        .h = img->h,
        .rgb = { priv->rgb[0], priv->rgb[1], priv->rgb[2] },
    };
    if (has_inherent_colors(img))
        memcpy(key.mul, priv->mul, sizeof(key.mul));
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
 * \brief Create a frame and set up its regions, but not their pixels.
 * \param keys array for the keys of all images, will be sorted by region
 * \param sorted like keys, but for the images themselves
 * \param grouped temporary array with an element for each image
 * \param index temporary array with an element for each image
 * \return NULL on failure
 */
static FramePriv *create_frame(const ASS_Compositor *comp, const ASS_Image *images,
                               ImageKey *keys, const ASS_Image **sorted,
                               const ASS_Image **grouped, uint8_t *index)
{
    // Most frames only have a single batch
    Batch batches[MAX_BATCHES];
    size_t n_batches = 0, n_images = 0;
    const FrameGeometry *frames = comp->renderer->role_frames;
    int64_t area = 0, max_area = 0;
    for (int role = 0; role < N_ROLES; role++)
        max_area = FFMAX(max_area, MAX_BATCH_AREA *
                         (int64_t) frames[role].width * frames[role].height);
    for (const ASS_Image *img = images; img; img = img->next)
        if (!is_empty(img))
            index[n_images++] = batch_image(batches, &n_batches, comp, img, &area, max_area);

    size_t pos[MAX_FRAME_REGIONS];
    for (size_t i = 0, first = 0; i < n_batches; i++) {
        pos[i] = first;
        first += batches[i].n_images;
    }
    size_t img_pos = 0;
    for (const ASS_Image *img = images; img; img = img->next)
        if (!is_empty(img))
            grouped[pos[index[img_pos++]]++] = img;

    Rect rects[MAX_FRAME_REGIONS];
    ASS_RegionRole roles[MAX_FRAME_REGIONS];
    size_t n_regions = 0;
    for (size_t i = 0, first = 0; i < n_batches; i++) {
        // Leave at least one for each of the others
        size_t max_rects = MAX_FRAME_REGIONS - n_regions - (n_batches - i - 1);
        size_t n_rects = find_rects(rects + n_regions, FFMIN(max_rects, MAX_REGIONS),
                                    grouped + first, batches[i].n_images, index + first);
        for (size_t j = 0; j < batches[i].n_images; j++)
            index[first + j] += n_regions;
        for (size_t j = 0; j < n_rects; j++)
            roles[n_regions + j] = batches[i].role;
        first += batches[i].n_images;
        n_regions += n_rects;
    }

    FramePriv *frame = calloc(1, sizeof(*frame) + n_regions * sizeof(*frame->regions));
    if (!frame)
        return NULL;
    ass_refcount_init(&frame->ref_count);
    frame->result.format = comp->format;
    frame->n_regions = n_regions;
    if (n_regions)
        frame->result.regions = &frame->regions[0].result;

    for (size_t i = 0; i < n_images; i++)
        frame->regions[index[i]].n_images++;
    for (size_t i = 0, first = 0; i < n_regions; i++) {
        RegionPriv *region = &frame->regions[i];
        region->result.w = rects[i].x1 - rects[i].x0;
        region->result.h = rects[i].y1 - rects[i].y0;
        region->result.dst_x = region->x = rects[i].x0;
        region->result.dst_y = region->y = rects[i].y0;
        region->result.role = roles[i];
        region->result.format = comp->role_formats[roles[i]];
        if (comp->role_sizes[roles[i]].x) {
            region->result.dst_x -= frames[roles[i]].left_margin;
            region->result.dst_y -= frames[roles[i]].top_margin;
        }
        region->first_image = pos[i] = first;
        first += region->n_images;
        if (i)
            frame->regions[i - 1].result.next = &region->result;
    }
    for (size_t i = 0; i < n_images; i++) {
        size_t dst = pos[index[i]]++;
        keys[dst] = image_key(grouped[i], &frame->regions[index[i]]);
        sorted[dst] = grouped[i];
    }
    return frame;
}


// Pixels

/**
 * \brief Take the memory of a spare buffer if it has about the right size.
 */
static PixelBuffer *reuse_pixels(ASS_Compositor *comp, int32_t w, int32_t h, bool zero)
{
    size_t stride = ass_align((size_t) 1 << comp->renderer->engine.align_order, w);
    for (size_t i = 0; i < comp->n_spare; i++) {
        PixelBuffer *pixels = comp->spare[i];
        size_t max_h = pixels->size / stride;
        if (max_h < h || max_h / 2 > h || !ass_refcount_is_unique(&pixels->ref_count))
            continue;
        comp->spare[i] = comp->spare[--comp->n_spare];
        pixels->bm.w = w;
        pixels->bm.h = h;
        pixels->bm.stride = stride;
        if (zero)
            memset(pixels->bm.buffer, 0, stride * h);
        return pixels;
    }
    return NULL;
}

static PixelBuffer *alloc_pixels(ASS_Compositor *comp, const ASS_Region *region,
                                 int bytes_per_pixel, bool zero)
{
    if (region->w > INT_MAX / bytes_per_pixel)
        return NULL;
    PixelBuffer *pixels = reuse_pixels(comp, bytes_per_pixel * region->w, region->h, zero);
    if (pixels)
        return pixels;
    pixels = malloc(sizeof(*pixels));
    if (!pixels)
        return NULL;
    if (!ass_alloc_bitmap(&comp->renderer->engine, &pixels->bm,
                          bytes_per_pixel * region->w, region->h, zero)) {
        free(pixels);
        return NULL;
    }
    pixels->size = (size_t) pixels->bm.stride * region->h;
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
 * \param out components in the order of the output format
 */
static void convert_color(const ASS_Compositor *comp, float rgb[3],
                          ASS_ColorSource source, ASS_RegionRole role, uint16_t out[3])
{
    if (comp->convert)
        comp->convert(rgb, source, role, comp->convert_data);

    bool bgr = comp->role_formats[role] == ASS_PIXFMT_BGRA8;
    for (int i = 0; i < 3; i++) {
        // Written such that NaN becomes 0
        float val = rgb[i] > 0 ? FFMIN(rgb[i], 1) : 0;
        out[bgr ? 2 - i : i] = val * 65535 + 0.5f;
    }
}

static void get_color(const ASS_Compositor *comp, const ASS_Image *img,
                      ASS_RegionRole role, uint16_t out[4])
{
    const ASS_ImagePriv *priv = (const ASS_ImagePriv *) img;
    float rgb[3];
    for (int i = 0; i < 3; i++)
        rgb[i] = priv->rgb[i] / 65535.f;
    convert_color(comp, rgb, ASS_COLOR_SCRIPT, role, out);
    out[3] = 65535;
}

// Inverse of the positions described in ass_bitmap_engine.h
static inline float table_to_color(float pos)
{
    return pos < 0.4f ? 1.5625f * pos * pos : 1.25f * pos - 0.25f;
}

static bool init_color_table(ASS_Compositor *comp, ASS_RegionRole role)
{
    if (comp->color_tables[role])
        return true;
    const int size = COLOR_TABLE_SIZE;
    uint16_t *table = ass_realloc_array(NULL, size * size * size, 4 * sizeof(*table));
    if (!table)
        return false;
    for (int i = 0; i < size * size * size; i++) {
        float rgb[3] = {
            table_to_color(i / (size * size) / (size - 1.f)),
            table_to_color(i / size % size   / (size - 1.f)),
            table_to_color(i % size          / (size - 1.f)),
        };
        convert_color(comp, rgb, ASS_COLOR_FONT, role, table + 4 * i);
        table[4 * i + 3] = 0;
    }
    comp->color_tables[role] = table;
    return true;
}

static void free_color_tables(ASS_Compositor *comp)
{
    for (int i = 0; i < N_ROLES; i++) {
        free(comp->color_tables[i]);
        comp->color_tables[i] = NULL;
    }
}

/**
 * \brief Set up everything needed for converting inherent colors.
 * \param mul factors for red, green and blue, applied before converting
 */
static bool init_conversion(ASS_Compositor *comp, ASS_RegionRole role, const uint16_t mul[3])
{
    if (!init_color_table(comp, role))
        return false;

    ColorPositions *positions = comp->positions;
    if (!positions) {
        positions = malloc(sizeof(*positions));
        if (!positions)
            return false;
        positions->inverse_root[0] = 0;
        for (int alpha = 1; alpha < 256; alpha++)
            positions->inverse_root[alpha] = sqrtf(255.f / alpha) * (1 << 12) + 0.5f;
    }

    static const int steps[3] = { COLOR_TABLE_SIZE * COLOR_TABLE_SIZE, COLOR_TABLE_SIZE, 1 };
    for (int i = 0; i < 3; i++) {
        if (comp->positions && comp->positions_mul[i] == mul[i])
            continue;
        for (int val = 0; val < 256; val++) {
            uint16_t root = sqrtf(val / 255.f * (mul[i] / 65535.f)) * 65535 + 0.5f;
            positions->root[i][val] = root;
            positions->opaque[i][val] = get_color_position(root, steps[i]);
        }
        comp->positions_mul[i] = mul[i];
    }
    comp->positions = positions;
    return true;
}

/**
 * \brief Get what an image has been created from, before any vector clip.
 */
static const Bitmap *get_source(const ASS_Image *img, ptrdiff_t *offset, int *clip_y)
{
    const ASS_ImagePriv *priv = (const ASS_ImagePriv *) img;
    const Bitmap *bm = &priv->source->bm;
    const uint8_t *pixels = img->bitmap;
    *clip_y = 0;
    if (priv->clip) {
        // Rows can have been removed after applying the clip
        *clip_y = (int) ((img->bitmap - priv->buffer) / img->stride);
        pixels = priv->unclipped + *clip_y * bm->stride;
    }
    *offset = pixels - bm->buffer;
    return bm;
}

/**
 * \brief Same as MixColorsFunc, but also multiplies inherent colors.
 * \param mul factors in the order of the output format
 */
static void mix_tinted_colors(uint16_t *dst, const uint8_t *const src[N_COLOR_PLANES],
                              const uint16_t text_color[4], const uint16_t mul[3], int width)
{
    for (int x = 0; x < width; x++, dst += 4) {
        uint32_t text = src[0][x], alpha = src[1][x];
        for (int i = 0; i < 3; i++)
            dst[i] = mul_16bit(257 * src[2 + i][x], mul[i]) + mul_16bit(257 * text, text_color[i]);
        dst[3] = 257 * (text + alpha);
    }
}

/**
 * \brief Combine opacity with a vector clip.
 * \param x, y position within the image before removing any rows
 */
static void get_clip(const ASS_ImagePriv *priv, int x, int y, int width,
                     uint32_t opacity, uint16_t *out)
{
    const Bitmap *clip = priv->clip;
    int cy = y - priv->clip_y;
    for (int i = 0; i < width; i++) {
        int cx = x + i - priv->clip_x;
        uint32_t val = 0;
        if (cx >= 0 && cy >= 0 && cx < clip->w && cy < clip->h)
            val = clip->buffer[cy * clip->stride + cx];
        out[i] = mul_16bit(opacity, 257 * (priv->clip_inverse ? 255 - val : val));
    }
}

/**
 * \brief Blend text including glyphs with inherent colors.
 * As long as the result is rounded monotonically, colors never exceed alpha.
 * \param dst position of the first of the rows
 */
static void blend_color_image(const ASS_Compositor *comp, ASS_RegionRole role,
                              uint16_t *dst, ptrdiff_t dst_stride,
                              const ASS_Image *img, int first_row, int n_rows)
{
    const BitmapEngine *engine = &comp->renderer->engine;
    const ASS_ImagePriv *priv = (const ASS_ImagePriv *) img;
    const Bitmap *clip = priv->clip;
    ptrdiff_t offset;
    int clip_row;
    const Bitmap *bm = get_source(img, &offset, &clip_row);
    uint16_t text_color[4];
    get_color(comp, img, role, text_color);
    const uint32_t opacity = 257 * (255 - _a(img->color));

    // Planes in the order of the output format
    static const uint8_t orders[2][N_COLOR_PLANES] = {
        { PLANE_TEXT, PLANE_ALPHA, PLANE_RED,  PLANE_GREEN, PLANE_BLUE },
        { PLANE_TEXT, PLANE_ALPHA, PLANE_BLUE, PLANE_GREEN, PLANE_RED  },
    };
    const bool bgr = comp->role_formats[role] == ASS_PIXFMT_BGRA8;
    const uint8_t *order = orders[bgr];
    const uint16_t mul[3] = { priv->mul[bgr ? 2 : 0], priv->mul[1], priv->mul[bgr ? 0 : 2] };
    const bool tinted = (mul[0] & mul[1] & mul[2]) != 0xFFFF;
    enum { MAX_WIDTH = 64 };
    static const uint8_t empty[MAX_WIDTH];
    uint16_t src[4 * MAX_WIDTH], k[MAX_WIDTH];
    for (int i = 0; i < MAX_WIDTH; i++)
        k[i] = opacity;

    for (int y = first_row; y < first_row + n_rows; y++) {
        for (int x = 0; x < img->w; x += MAX_WIDTH) {
            int width = FFMIN(img->w - x, MAX_WIDTH);
            const uint8_t *planes[N_COLOR_PLANES];
            for (int i = 0; i < N_COLOR_PLANES; i++)
                planes[i] = bm->color[order[i]].buffer + offset + y * bm->stride + x;
            if (clip)
                get_clip(priv, x, y + clip_row, width, opacity, k);
            if (comp->convert) {
                const uint8_t *const text[] = { planes[0], planes[1], empty, empty, empty };
                engine->mix_colors(src, text, text_color, width);
                const uint8_t *const colors[] =
                    { planes[1], planes[bgr ? 4 : 2], planes[3], planes[bgr ? 2 : 4] };
                engine->add_converted_colors(src, colors, comp->color_tables[role],
                                             comp->positions, width);
            } else if (tinted) {
                mix_tinted_colors(src, planes, text_color, mul, width);
            } else {
                engine->mix_colors(src, planes, text_color, width);
            }
            engine->blend_pixels(dst + 4 * x, src, k, width);
        }
        dst += dst_stride;
    }
}

/**
 * \brief Blend the parts of images within some rows of a region.
 * \param buf zeroed buffer for these rows
 * \param stride distance between rows in pixel components
 */
static bool blend_rows(ASS_Compositor *comp, const RegionPriv *region,
                       const ASS_Image **images, uint16_t *buf, ptrdiff_t stride,
                       int first_row, int n_rows)
{
    const BitmapEngine *engine = &comp->renderer->engine;
    // Not the one of the image, as all pixels need to have the same color space
    ASS_RegionRole role = region->result.role;
    for (size_t i = 0; i < region->n_images; i++) {
        const ASS_Image *img = images[i];
        int x = img->dst_x - region->x;
        int y = img->dst_y - region->y;
        assert(x >= 0 && x + img->w <= region->result.w);
        assert(y >= 0 && y + img->h <= region->result.h);

        int top = FFMAX(y, first_row);
        int height = FFMIN(y + img->h, first_row + n_rows) - top;
        if (height <= 0)
            continue;
        uint16_t *dst = buf + (top - first_row) * stride + 4 * x;

        if (has_inherent_colors(img)) {
            if (comp->convert &&
                    !init_conversion(comp, role, ((const ASS_ImagePriv *) img)->mul))
                return false;
            blend_color_image(comp, role, dst, stride, img, top - y, height);
            continue;
        }

        uint16_t color[4];
        get_color(comp, img, role, color);
        engine->blend_mask(dst, stride, img->bitmap + (top - y) * img->stride,
                           img->stride, img->w, height, color, 255 - _a(img->color));
    }
    return true;
}

/**
 * \brief Blend all images of a region.
 * Uses 16 bits per component, as with 8 bits the rounding errors of many
 * faint layers add up to clearly visible differences.
 */
static PixelBuffer *blend_region(ASS_Compositor *comp, const RegionPriv *region,
                                 const ASS_Image **images)
{
    const BitmapEngine *engine = &comp->renderer->engine;
    const int w = region->result.w, h = region->result.h;
    bool deep = region->result.format == ASS_PIXFMT_RGBA16;
    PixelBuffer *pixels = alloc_pixels(comp, &region->result, deep ? 8 : 4, deep);
    if (!pixels)
        return NULL;
    Bitmap *bm = &pixels->bm;

    if (deep) {
        if (!blend_rows(comp, region, images, (uint16_t *) bm->buffer, bm->stride / 2, 0, h))
            goto fail;
        return pixels;
    }

    if (w > INT_MAX / 8)
        goto fail;
    if (comp->strip.w < 8 * w &&
            !ass_realloc_bitmap(engine, &comp->strip, 8 * w, STRIP_HEIGHT))
        goto fail;
    uint16_t *strip = (uint16_t *) comp->strip.buffer;
    size_t stride = ass_align((size_t) 1 << engine->align_order, 8 * w);
    for (int top = 0; top < h; top += STRIP_HEIGHT) {
        int height = FFMIN(h - top, STRIP_HEIGHT);
        memset(strip, 0, stride * height);
        if (!blend_rows(comp, region, images, strip, stride / 2, top, height))
            goto fail;
        for (int y = 0; y < height; y++)
            engine->round_to_8bit(bm->buffer + (top + y) * bm->stride,
                                  strip + y * (stride / 2), bm->w);
    }
    return pixels;

fail:
    unref_pixels(pixels);
    return NULL;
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

static bool is_supported(ASS_PixelFormat format)
{
    return format == ASS_PIXFMT_RGBA8 || format == ASS_PIXFMT_BGRA8 ||
           format == ASS_PIXFMT_RGBA16;
}

ASS_Compositor *ass_compositor_new(ASS_Renderer *renderer, ASS_PixelFormat format)
{
    if (!renderer || !is_supported(format))
        return NULL;
    ASS_Compositor *comp = calloc(1, sizeof(*comp));
    if (!comp)
        return NULL;
    comp->renderer = renderer;
    comp->format = format;
    for (int role = 0; role < N_ROLES; role++)
        comp->role_formats[role] = format;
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

static void free_spare(ASS_Compositor *comp)
{
    while (comp->n_spare)
        unref_pixels(comp->spare[--comp->n_spare]);
}

/**
 * \brief Replace the spare buffers by those of the previous frame, so none is
 * kept if it wasn't needed.
 */
static void replace_spare(ASS_Compositor *comp)
{
    free_spare(comp);
    for (size_t i = 0; comp->frame && i < comp->frame->n_regions; i++) {
        PixelBuffer *pixels = comp->frame->regions[i].pixels;
        ass_refcount_inc(&pixels->ref_count);
        comp->spare[comp->n_spare++] = pixels;
    }
}

void ass_compositor_free(ASS_Compositor *comp)
{
    if (!comp)
        return;
    forget_frame(comp);
    free_spare(comp);
    free_color_tables(comp);
    free(comp->positions);
    ass_free_bitmap(&comp->strip);
    free(comp);
}

void ass_compositor_set_color_func(ASS_Compositor *comp,
                                   void (*convert)(float rgb[3],
                                                   ASS_ColorSource source,
                                                   ASS_RegionRole role,
                                                   void *data),
                                   void *data)
{
    comp->convert = convert;
    comp->convert_data = data;
    free_color_tables(comp);
    forget_frame(comp);
}

int ass_compositor_set_role_size(ASS_Compositor *comp, ASS_RegionRole role, int w, int h)
{
    if ((int) role < 0 || (int) role >= N_ROLES || w < 0 || h < 0 || !w != !h ||
            (w && w > FFMIN(INT_MAX, SIZE_MAX) / h))
        return -1;
    ASS_Vector *size = &comp->role_sizes[role];
    if (size->x != w || size->y != h) {
        *size = (ASS_Vector) { w, h };
        // Even the same pixels would be somewhere else
        forget_frame(comp);
    }
    return 0;
}

int ass_compositor_set_role_format(ASS_Compositor *comp, ASS_RegionRole role,
                                   ASS_PixelFormat format)
{
    if ((int) role < 0 || (int) role >= N_ROLES || !is_supported(format))
        return -1;
    if (comp->role_formats[role] != format) {
        comp->role_formats[role] = format;
        // It uses the order of the components
        free(comp->color_tables[role]);
        comp->color_tables[role] = NULL;
        forget_frame(comp);
    }
    return 0;
}

/**
 * \brief Find a region of the previous frame with the same pixels.
 * \param keys keys of the images in the region
 * \param used regions which already have been found, will be updated.
 *             Reusing each only once ensures that none gets lost unnoticed.
 */
static const RegionPriv *find_unchanged(const ASS_Compositor *comp, const RegionPriv *region,
                                        const ImageKey *keys, bool used[MAX_FRAME_REGIONS])
{
    if (!comp->frame)
        return NULL;

    const ASS_Region *cur = &region->result;
    size_t found = MAX_FRAME_REGIONS;
    for (size_t i = 0; i < comp->frame->n_regions; i++) {
        const RegionPriv *old = &comp->frame->regions[i];
        if (used[i] || old->n_images != region->n_images ||
                old->result.w != cur->w || old->result.h != cur->h ||
                old->result.role != cur->role ||
                memcmp(comp->keys + old->first_image, keys,
                       region->n_images * sizeof(*keys)))
            continue;
        // Prefer one which hasn't moved, and otherwise keep the order
        bool same_pos = old->result.dst_x == cur->dst_x && old->result.dst_y == cur->dst_y;
        if (same_pos || found == MAX_FRAME_REGIONS)
            found = i;
        if (same_pos)
            break;
    }
    if (found == MAX_FRAME_REGIONS)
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
    bool used[MAX_FRAME_REGIONS] = {0};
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
            // As regions can overlap, their order matters too
            if (old != &comp->frame->regions[i])
                *change = 2;
            else if (old->result.dst_x != result->dst_x || old->result.dst_y != result->dst_y)
                *change = FFMAX(*change, 1);
        } else {
            region->pixels = blend_region(comp, region, images + region->first_image);
            if (!region->pixels)
                return false;
            result->id = ++comp->last_id;
            *change = 2;
        }
        result->bitmap = region->pixels->bm.buffer;
        result->stride = (int) region->pixels->bm.stride;
    }
    return true;
}

const ASS_Frame *ass_compositor_render(ASS_Compositor *comp, ASS_Track *track,
                                       long long now, int *detect_change)
{
    ASS_Renderer *renderer = comp->renderer;
    int change = 2;
    // The renderer can be used by others too, so only set this temporarily
    memcpy(renderer->role_sizes, comp->role_sizes, sizeof(comp->role_sizes));
    bool hdr_to_sdr = renderer->settings.hdr_to_sdr;
    renderer->settings.hdr_to_sdr = false;
    ASS_Image *images = ass_render_frame(renderer, track, now, NULL);
    renderer->settings.hdr_to_sdr = hdr_to_sdr;
    memset(renderer->role_sizes, 0, sizeof(renderer->role_sizes));
    if (renderer->start_error) {
        ass_msg(renderer->library, MSGL_ERR, "Failed to render frame: %s",
                renderer->start_error);
        if (detect_change)
            *detect_change = 2;
        return NULL;
    }
    if (comp->render_id != renderer->render_id)
        forget_frame(comp);

    // Most frames of a video are empty
    if (!images && comp->frame && !comp->frame->n_regions) {
        free_spare(comp);
        if (detect_change)
            *detect_change = 0;
        return ass_frame_ref(&comp->frame->result);
    }

    size_t n_images = 0;
    for (const ASS_Image *img = images; img; img = img->next)
        n_images++;
    ImageKey *keys = ass_realloc_array(NULL, n_images, sizeof(*keys));
    const ASS_Image **sorted = ass_realloc_array(NULL, n_images, sizeof(*sorted));
    const ASS_Image **grouped = ass_realloc_array(NULL, n_images, sizeof(*grouped));
    uint8_t *index = ass_realloc_array(NULL, n_images, sizeof(*index));
    FramePriv *frame = NULL;
    if (keys && sorted && grouped && index)
        frame = create_frame(comp, images, keys, sorted, grouped, index);
    if (!frame)
        goto fail;
    if (!fill_regions(comp, frame, keys, sorted, &change)) {
        ass_frame_unref(&frame->result);
        goto fail;
    }
    free(sorted);
    free(grouped);
    free(index);

    replace_spare(comp);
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
    free(grouped);
    free(index);
    if (detect_change)
        *detect_change = 2;
    return NULL;
}
