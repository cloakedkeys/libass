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
 * Tests of ass_compositor_set_role_size
 */

#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ass.h"

#define EXIT_SKIPPED 77

#define TS ASS_ROLE_TYPESETTING

static int failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            printf("%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static void *check_alloc(const void *ptr)
{
    if (!ptr) {
        printf("Allocation failed!\n");
        exit(1);
    }
    return (void *) ptr;
}

static void msg_callback(int level, const char *fmt, va_list va, void *data)
{
    (void) data;
    if (level > 4)
        return;
    // Lines don't change, so this means that positions of other sizes were used
    if (strstr(fmt, "height has changed"))
        failures++;
    vprintf(fmt, va);
    printf("\n");
}

static ASS_Library *lib;
static char font_path[4096];

#define LINE(layer, text) \
    "Dialogue: " #layer ",0:00:00.00,0:00:10.00,Default,,0,0,0,," text "\n"

static ASS_Track *create_track(const char *events)
{
    static const char header[] =
        "[Script Info]\n"
        "ScriptType: v4.00+\n"
        "PlayResX: 320\n"
        "PlayResY: 180\n"
        "ScaledBorderAndShadow: yes\n"
        "[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, OutlineColour, BackColour, "
        "BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV\n"
        "Style: Default,Font,20,&H002080F0,&H00604020,&H80102030,1,2,1,2,10,10,10\n"
        "Style: Box,Font,20,&H002080F0,&H00604020,&H00102030,4,0,0,5,0,0,0\n"
        "[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    size_t size = sizeof(header) + strlen(events);
    char *buf = check_alloc(calloc(1, size));
    snprintf(buf, size, "%s%s", header, events);
    ASS_Track *track = check_alloc(ass_read_memory(lib, buf, size - 1, NULL));
    free(buf);
    return track;
}

typedef struct {
    int w, h;           // of the video
    int t, b, l, r;     // margins
    int use_margins;
    double par, line_spacing;
} Settings;

static ASS_Renderer *create_renderer(const Settings *s)
{
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, 320, 180);
    ass_set_frame_size(renderer, s->w + s->l + s->r, s->h + s->t + s->b);
    ass_set_margins(renderer, s->t, s->b, s->l, s->r);
    ass_set_use_margins(renderer, s->use_margins);
    ass_set_pixel_aspect(renderer, s->par);
    ass_set_line_spacing(renderer, s->line_spacing);
    return renderer;
}

static const ASS_Frame *render(ASS_Compositor *comp, ASS_Track *track, int now)
{
    return check_alloc(ass_compositor_render(comp, track, now, NULL));
}

/**
 * \brief Draw all regions with a role.
 * \param x, y where the position (0, 0) of regions is within the picture
 */
static float *draw(const ASS_Frame *frame, int role, int w, int h, int x, int y)
{
    float *out = check_alloc(calloc((size_t) w * h, 4 * sizeof(*out)));
    int n = 0;
    for (const ASS_Region *r = frame->regions; r; r = r->next) {
        if ((int) r->role != role)
            continue;
        n++;
        bool valid = r->dst_x + x >= 0 && r->dst_x + x + r->w <= w &&
                     r->dst_y + y >= 0 && r->dst_y + y + r->h <= h;
        CHECK(valid);
        for (int i = 0; valid && i < r->h; i++) {
            const uint16_t *src = (const uint16_t *)
                ((const char *) r->bitmap + (ptrdiff_t) i * r->stride);
            float *dst = out + 4 * ((size_t) (r->dst_y + y + i) * w + r->dst_x + x);
            for (int k = 0; k < 4 * r->w; k++)
                dst[k] = dst[k] * (1 - src[k | 3] / 65535.0f) + src[k] / 65535.0f;
        }
    }
    CHECK(n);   // otherwise, this wouldn't test anything
    return out;
}

/**
 * \brief Compare what both frames look like. Regions themselves can be different, as
 * they also depend on what is between them.
 */
static bool same_picture(const ASS_Frame *a, const ASS_Frame *b, int role, const Settings *s,
                         int x, int y)
{
    const int w = s->w + s->l + s->r, h = s->h + s->t + s->b;
    float *p = draw(a, role, w, h, x, y), *q = draw(b, role, w, h, 0, 0);
    float max = 0;
    for (size_t i = 0; i < 4 * (size_t) w * h; i++) {
        float diff = p[i] > q[i] ? p[i] - q[i] : q[i] - p[i];
        max = diff > max ? diff : max;
    }
    free(p);
    free(q);
    return max < 0.0002f;   // blended in another order
}

/**
 * \brief Compare with frames which are completely rendered in the other size.
 */
static void test_sizes(void)
{
    static const char events[] =
        LINE(0, "{\\pos(100,60)\\frz20\\blur2}Sign")
        LINE(0, "Hello\\NWorld")
        LINE(1, "{\\an7\\pos(0,0)\\clip(m 20 10 l 120 10 70 90)\\p1}m 0 0 l 150 0 150 100 0 100")
        LINE(1, "{\\move(-20,30,330,170,0,10000)\\bord4\\shad3\\be2\\fry30}Moving")
        LINE(2, "{\\an5\\pos(200,100)\\org(100,20)\\frx40\\t(0,8000,\\fscx300)}Two\\Nlines")
        LINE(2, "{\\pos(250,150)\\k50}Ka{\\kf200}raoke")
        LINE(3, "{ts}{\\an8}Aligned\\Nsign");

    // All of them result in margins with whole pixels
    static const Settings screens[] = {
        { 320, 180, 0, 0, 0, 0, 0, 0, 0 },
        { 320, 180, 30, 20, 0, 0, 0, 0, 0 },
        { 320, 180, 30, 20, 0, 0, 1, 0, 0 },
        { 320, 180, 0, 0, 40, 20, 1, 0, 4 },
        { 320, 180, -20, -10, -40, -30, 0, 0, 0 },
        { 320, 180, -20, -10, -40, -30, 1, 0, 2 },
        { 320, 240, 10, 10, 20, 20, 1, 1, 0 },
    };
    static const struct {
        int x, y, div;
    } scales[] = { { 2, 2, 1 }, { 1, 1, 2 }, { 1, 1, 1 }, { 3, 3, 2 }, { 2, 1, 1 }, { 1, 2, 2 } };
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        ASS_Renderer *renderer = create_renderer(&screens[i]);
        ASS_Compositor *normal = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
        ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
        // Positions are stored in events, so each renderer needs its own track
        ASS_Track *track = create_track(events);
        for (size_t j = 0; j < sizeof(scales) / sizeof(scales[0]); j++) {
            const int x = scales[j].x, y = scales[j].y, div = scales[j].div;
            Settings other = screens[i];
            // If x and y are different, pixels aren't squares anymore
            other.par = other.par * x / y;   // 0 means it's found automatically
            other.w = other.w * x / div, other.l = other.l * x / div, other.r = other.r * x / div;
            other.h = other.h * y / div, other.t = other.t * y / div, other.b = other.b * y / div;
            other.line_spacing = other.line_spacing * y / div;
            ASS_Renderer *ref_renderer = create_renderer(&other);
            ASS_Compositor *ref = check_alloc(ass_compositor_new(ref_renderer, ASS_PIXFMT_RGBA16));
            ASS_Track *ref_track = create_track(events);

            CHECK(!ass_compositor_set_role_size(comp, TS, other.w, other.h));
            for (int now = 0; now < 10000; now += 3400) {
                const ASS_Frame *a = render(comp, track, now);
                const ASS_Frame *b = render(ref, ref_track, now);
                const ASS_Frame *c = render(normal, track, now);
                bool ok = same_picture(a, b, TS, &other, other.l, other.t);
                bool dialogue = same_picture(a, c, ASS_ROLE_DIALOGUE, &screens[i], 0, 0);
                if (!ok || !dialogue) {
                    printf("wrong %s: screen %d, scale %d, time %d\n",
                           ok ? "dialogue" : "signs", (int) i, (int) j, now);
                    failures++;
                }
                ass_frame_unref(a);
                ass_frame_unref(b);
                ass_frame_unref(c);
            }
            ass_free_track(ref_track);
            ass_compositor_free(ref);
            ass_renderer_done(ref_renderer);
        }
        // Same as if it was never set
        CHECK(!ass_compositor_set_role_size(comp, TS, 0, 0));
        const ASS_Frame *a = render(comp, track, 5000), *b = render(normal, track, 5000);
        CHECK(same_picture(a, b, TS, &screens[i], 0, 0));
        CHECK(same_picture(a, b, ASS_ROLE_DIALOGUE, &screens[i], 0, 0));
        ass_frame_unref(a);
        ass_frame_unref(b);
        ass_compositor_free(comp);
        ass_compositor_free(normal);
        ass_renderer_done(renderer);
        ass_free_track(track);
    }
}

static void test_api(void)
{
    static const Settings screen = { 640, 360, 0, 0, 0, 0, 0, 0, 0 };
    ASS_Renderer *renderer = create_renderer(&screen);
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    ASS_Compositor *other = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    ASS_Track *track = create_track(LINE(0, "{\\pos(100,60)}Sign") LINE(0, "Hello"));

    static const struct {
        int role, w, h;
    } invalid[] = {
        { -1, 320, 180 }, { 2, 320, 180 }, { INT_MAX, 320, 180 }, { INT_MIN, 320, 180 },
        { 2, 0, 0 }, { TS, -1, 180 }, { TS, 320, -1 }, { TS, -320, -180 }, { TS, INT_MIN, INT_MIN },
        { TS, 320, 0 }, { TS, 0, 180 }, { TS, -1, 0 }, { TS, 0, -1 },
        { TS, INT_MAX, 2 }, { TS, 65536, 65536 }, { TS, INT_MAX, INT_MAX },
    };
    // Sizes to use. The normal one is relative to the video as well.
    static const struct {
        int role, w, h, change;
    } steps[] = {
        { TS, 0, 0, 2 }, { TS, 0, 0, 0 }, { TS, 320, 180, 2 }, { TS, 320, 180, 0 },
        { TS, 1280, 720, 2 }, { ASS_ROLE_DIALOGUE, 0, 0, 0 }, { ASS_ROLE_DIALOGUE, 320, 180, 2 },
        { TS, 640, 360, 2 }, { TS, 0, 0, 2 }, { ASS_ROLE_DIALOGUE, 0, 0, 2 }, { TS, 0, 0, 0 },
    };
    const ASS_Frame *expected = render(other, track, 0);
    uint32_t image_w = 0, image_h = 0;
    for (const ASS_Image *img = ass_render_frame(renderer, track, 0, NULL); img; img = img->next)
        image_w = image_w * 31 + img->w, image_h = image_h * 31 + img->h;

    uint64_t id = 0;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        CHECK(!ass_compositor_set_role_size(comp, (ASS_RegionRole) steps[i].role,
                                            steps[i].w, steps[i].h));
        for (int repeat = 0; repeat < 3; repeat++) {
            int change = -1;
            const ASS_Frame *frame = check_alloc(ass_compositor_render(comp, track, i, &change));
            CHECK(change == (repeat ? 0 : steps[i].change));
            CHECK((frame->regions->id > id) == !!change);
            id = frame->regions->id;
            ass_frame_unref(frame);

            // Nothing leaks into other users of the renderer. Without another
            // compositor in between, as that would set its own sizes.
            uint32_t w = 0, h = 0;
            for (const ASS_Image *img = ass_render_frame(renderer, track, i, NULL); img; img = img->next)
                w = w * 31 + img->w, h = h * 31 + img->h;
            CHECK(w == image_w && h == image_h);
            const ASS_Frame *same = check_alloc(ass_compositor_render(other, track, i, &change));
            CHECK(!change);
            CHECK(same->regions->id == expected->regions->id);
            ass_frame_unref(same);

            if (repeat == 1)
                for (size_t j = 0; j < sizeof(invalid) / sizeof(invalid[0]); j++)
                    CHECK(ass_compositor_set_role_size(comp, (ASS_RegionRole) invalid[j].role,
                                                       invalid[j].w, invalid[j].h) == -1);
        }
    }
    ass_frame_unref(expected);

    // Valid, but too large together with the margins
    ass_set_margins(renderer, 179, 180, 319, 320);
    CHECK(!ass_compositor_set_role_size(comp, TS, 40000, 40000));
    const ASS_Frame *frame = render(comp, track, 0);
    CHECK(!frame->regions);
    ass_frame_unref(frame);
    ass_set_margins(renderer, 0, 0, 0, 0);
    CHECK(!ass_compositor_set_role_size(comp, TS, 1, 1));
    ass_frame_unref(render(comp, track, 0));

    // Empty frames
    int change = -1;
    ass_frame_unref(ass_compositor_render(comp, track, 20000, &change));
    CHECK(!ass_compositor_set_role_size(comp, TS, 100, 100));
    ass_frame_unref(ass_compositor_render(comp, track, 20000, &change));
    CHECK(change == 2);
    ass_frame_unref(ass_compositor_render(comp, track, 20000, &change));
    CHECK(change == 0);

    ass_free_track(track);
    ass_compositor_free(other);
    ass_compositor_free(comp);
    ass_renderer_done(renderer);
}

typedef struct {
    double x0, y0, x1, y1;
    double x, y;    // center of gravity
} Area;

/**
 * \brief Get where a region has to be drawn on the screen, as described in ass.h.
 */
static Area get_area(const ASS_Region *full, const Settings *s, int w, int h)
{
    // Without padding, and pixels which are mostly transparent
    int x0 = full->w, y0 = full->h, x1 = 0, y1 = 0;
    double sum = 0, sum_x = 0, sum_y = 0;
    for (int y = 0; y < full->h; y++) {
        const uint16_t *row = (const uint16_t *)
            ((const char *) full->bitmap + (ptrdiff_t) y * full->stride);
        for (int x = 0; x < full->w; x++) {
            sum += row[4 * x + 3];
            sum_x += row[4 * x + 3] * (x + 0.5);
            sum_y += row[4 * x + 3] * (y + 0.5);
            if (row[4 * x + 3] < 0x8000)
                continue;
            x0 = x < x0 ? x : x0, x1 = x >= x1 ? x + 1 : x1;
            y0 = y < y0 ? y : y0, y1 = y + 1;
        }
    }
    CHECK(x0 < x1 && y0 < y1);

    const bool sized = full->role == TS;
    const double scale_x = sized ? (double) s->w / w : 1, left = sized ? s->l : 0;
    const double scale_y = sized ? (double) s->h / h : 1, top = sized ? s->t : 0;
    return (Area) {
        left + (full->dst_x + x0) * scale_x, top + (full->dst_y + y0) * scale_y,
        left + (full->dst_x + x1) * scale_x, top + (full->dst_y + y1) * scale_y,
        left + (full->dst_x + sum_x / sum) * scale_x, top + (full->dst_y + sum_y / sum) * scale_y,
    };
}

static bool is_close(const Area *a, const Area *b, double max, double max_center)
{
    const double d[] = { a->x0 - b->x0, a->y0 - b->y0, a->x1 - b->x1, a->y1 - b->y1,
                         a->x - b->x, a->y - b->y };
    for (int i = 0; i < 6; i++)
        if (fabs(d[i]) > (i < 4 ? max : max_center))
            return false;
    return true;
}

/**
 * \brief Signs in black bars and at the edges of the frame, without whole pixels.
 */
static void test_margins(void)
{
    // Not drawings, as these would count as positioned
#define TEXT(align) LINE(0, "{ts}{\\an" #align "\\bord0\\shad0\\fs40}HIH")
    static const char *const events[] = {
        TEXT(2), TEXT(8), TEXT(4), TEXT(6), TEXT(5),
        LINE(0, "{\\an7\\bord0\\shad0\\pos(-100,-100)\\p1}m 0 0 l 600 0 600 600 0 600"),
    };
    static const Settings screens[] = {
        { 640, 360, 61, 58, 0, 0, 1, 0, 0 },    // letterbox
        { 640, 360, 0, 0, 83, 71, 1, 0, 0 },    // pillarbox
        { 640, 360, 61, 58, 0, 0, 0, 0, 0 },
        { 901, 507, -33, -47, -101, -90, 1, 0, 0 },
        { 901, 507, -33, -47, -101, -90, 0, 0, 0 },
        { 533, 300, 7, 0, 0, 13, 1, 0, 0 },
    };
    static const int sizes[][2] = { { 320, 180 }, { 1280, 720 }, { 854, 480 }, { 1920, 1080 } };
    int n_in_bars = 0;
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        const Settings *s = &screens[i];
        ASS_Renderer *renderer = create_renderer(s);
        ASS_Compositor *normal = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
        ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
        for (size_t j = 0; j < sizeof(events) / sizeof(events[0]); j++) {
            ASS_Track *track = create_track(events[j]);
            const ASS_Frame *expected = render(normal, track, 0);
            for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
                const int w = sizes[k][0], h = sizes[k][1];
                CHECK(!ass_compositor_set_role_size(comp, TS, w, h));
                const ASS_Frame *frame = render(comp, track, 0);
                const ASS_Region *a = frame->regions, *b = expected->regions;
                CHECK(a && b && !a->next && !b->next);
                Area area = get_area(a, s, w, h);
                // Without its own size, it's like any other region
                ASS_Region same = *b;
                same.role = ASS_ROLE_DIALOGUE;
                Area ref = get_area(&same, s, w, h);
                double pixel = (double) s->w / w > 1 ? (double) s->w / w : 1;
                // Only rounded to 1/8 pixel, unless something is cut off at the edge of the frame
                bool cut_off = j == 5 || s->l < 0;
                if (!is_close(&area, &ref, pixel, cut_off ? pixel : 0.3)) {
                    printf("wrong position: screen %d, event %d, size %d: "
                           "%.2f %.2f instead of %.2f %.2f\n",
                           (int) i, (int) j, (int) k, area.x, area.y, ref.x, ref.y);
                    failures++;
                }
                n_in_bars += a->dst_y + a->h > h || a->dst_y < 0 || a->dst_x < 0 || a->dst_x + a->w > w;
                // If the video is larger than the frame, there is no gap at the edges
                if (j == 5 && s->l < 0)
                    CHECK(area.x0 < 0.01 && area.y0 < 0.01 && area.x1 > s->w + s->l + s->r - 0.01 &&
                          area.y1 > s->h + s->t + s->b - 0.01);
                // Not larger than the frame, except for a part of a pixel
                CHECK(area.x0 > -pixel && area.y0 > -pixel);
                CHECK(area.x1 < s->w + s->l + s->r + pixel && area.y1 < s->h + s->t + s->b + pixel);
                ass_frame_unref(frame);
            }
            ass_frame_unref(expected);
            ass_free_track(track);
        }
        ass_compositor_free(comp);
        ass_compositor_free(normal);
        ass_renderer_done(renderer);
    }
    CHECK(n_in_bars >= 10);
#undef TEXT
}

/**
 * \brief Lines have to avoid each other, whatever their role is.
 */
static void test_collisions(void)
{
    // Boxes, so that there is no padding
#define BOX "{\\bord0\\shad0\\p1}m 0 0 l 200 0 200 21 0 21"
    static const char *const events[] = {
        LINE(0, "{ts}" BOX) LINE(0, BOX) LINE(0, "{ts}" BOX) LINE(0, BOX),
        LINE(0, BOX) LINE(0, "{ts}" BOX) LINE(0, "{ts}" BOX) LINE(0, "{ts}" BOX),
        LINE(0, "{\\an8}" BOX) LINE(0, "{ts}{\\an8}" BOX) LINE(0, "{\\an8}" BOX),
        LINE(0, "{ts}" BOX) LINE(0, "{ts}" BOX) LINE(0, "{ts}" BOX),
    };
#undef BOX
    static const Settings screens[] = {
        { 640, 360, 0, 0, 0, 0, 0, 0, 0 },
        { 640, 360, 61, 58, 0, 0, 1, 0, 0 },
        { 901, 507, -13, -7, -101, -90, 0, 0, 0 },
    };
    static const int sizes[][2] = { { 320, 180 }, { 1280, 720 }, { 854, 480 }, { 1920, 1080 } };
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        const Settings *s = &screens[i];
        ASS_Renderer *renderer = create_renderer(s);
        ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
        for (size_t j = 0; j < sizeof(events) / sizeof(events[0]); j++) {
            for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
                const int w = sizes[k][0], h = sizes[k][1];
                CHECK(!ass_compositor_set_role_size(comp, TS, w, h));
                ASS_Track *track = create_track(events[j]);
                double pixel = (double) s->w / w > 1 ? (double) s->w / w : 1;
                double height = 0;
                for (int now = 0; now < 300; now += 100) {
                    int change = -1;
                    const ASS_Frame *frame =
                        check_alloc(ass_compositor_render(comp, track, now, &change));
                    CHECK(change == (now ? 0 : 2));     // they keep their position
                    double top = 1e9, bottom = -1e9, sum = 0;
                    for (const ASS_Region *a = frame->regions; a; a = a->next) {
                        Area p = get_area(a, s, w, h);
                        top = p.y0 < top ? p.y0 : top;
                        bottom = p.y1 > bottom ? p.y1 : bottom;
                        sum += p.y1 - p.y0;
                        for (const ASS_Region *b = a->next; b; b = b->next) {
                            Area q = get_area(b, s, w, h);
                            double common = (p.y1 < q.y1 ? p.y1 : q.y1) - (p.y0 > q.y0 ? p.y0 : q.y0);
                            if (common > 0.51 * pixel) {
                                printf("lines overlap by %.2f: screen %d, events %d, size %d\n",
                                       common, (int) i, (int) j, (int) k);
                                failures++;
                            }
                        }
                    }
                    // No large gaps either
                    CHECK(bottom - top < sum + 8 * pixel);
                    CHECK(!now || height == bottom - top);
                    height = bottom - top;
                    ass_frame_unref(frame);
                }
                CHECK(height > (j == 2 || j == 3 ? 3 : 4) * 21 * s->h / 180.0 - 4 * pixel);
                ass_free_track(track);
            }
        }
        ass_compositor_free(comp);
        ass_renderer_done(renderer);
    }
}

/**
 * \brief Events in a common area have to keep their order, and roles stay separate.
 */
static void test_order(void)
{
#define FULL(color) "{\\an7\\bord0\\shad0\\1c&H" color "&\\pos(0,0)\\p1}m 0 0 l 320 0 320 180 0 180"
    static const Settings screen = { 320, 180, 0, 0, 0, 0, 0, 0, 0 };
    ASS_Renderer *renderer = create_renderer(&screen);
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    ASS_Track *track = create_track(
        LINE(0, FULL("0000FF")) LINE(1, "{dialogue}" FULL("00FF00"))
        LINE(2, FULL("0000FF")) LINE(3, "{dialogue}" FULL("00FF00")));
    // The area is limited, but not for something in the size of the video
    static const int sizes[][2] = { { 0, 0 }, { 160, 90 }, { 1280, 720 }, { 1920, 1080 }, { 3840, 2160 } };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        CHECK(!ass_compositor_set_role_size(comp, TS, sizes[i][0], sizes[i][1]));
        const ASS_Frame *frame = render(comp, track, 0);
        const ASS_Region *region = frame->regions;
        for (int n = 0; n < 4; n++) {
            CHECK(region && (int) region->role == (n % 2 ? ASS_ROLE_DIALOGUE : TS));
            if (!region)
                break;
            const uint16_t *pixel = region->bitmap;
            CHECK(pixel[3] == 65535 && pixel[n % 2] == 65535);
            const bool sign = !(n % 2) && sizes[i][0];
            CHECK(region->w == (sign ? sizes[i][0] : 320) && region->h == (sign ? sizes[i][1] : 180));
            region = region->next;
        }
        CHECK(!region);
        ass_frame_unref(frame);
    }
    ass_free_track(track);

    // They only touch on the screen, but could be drawn in any order without that
    track = create_track(
        LINE(0, "{dialogue}{\\an7\\bord0\\shad0\\pos(0,0)\\p1}m 0 0 l 50 0 50 50 0 50")
        LINE(1, "{\\an7\\bord0\\shad0\\pos(100,0)\\p1}m 0 0 l 50 0 50 50 0 50")
        LINE(2, "{dialogue}{\\an7\\bord0\\shad0\\pos(120,0)\\p1}m 0 0 l 50 0 50 50 0 50"));
    CHECK(!ass_compositor_set_role_size(comp, TS, 1280, 720));
    const ASS_Frame *frame = render(comp, track, 0);
    // In its own pixels, the sign wouldn't overlap the last one
    const ASS_Region *last = frame->regions;
    while (last && last->next)
        last = last->next;
    CHECK(last && last->role == ASS_ROLE_DIALOGUE && last->dst_x > 100);
    ass_frame_unref(frame);
    ass_free_track(track);

    // Far too many layers. The order can be wrong, but not the pixels.
    const int n = 600;
    size_t len = 0, max_len = n * 200;
    char *events = check_alloc(malloc(max_len));
    for (int i = 0; i < n; i++)
        len += snprintf(events + len, max_len - len,
                        "Dialogue: %d,0:00:00.00,0:00:10.00,Default,,0,0,0,,%s{\\an7\\bord0\\shad0"
                        "\\pos(%d,%d)\\p1}m 0 0 l 200 0 200 100 0 100\n",
                        i, i % 2 ? "{dialogue}" : "", i % 7, i % 5);
    track = create_track(events);
    free(events);
    for (size_t i = 1; i < sizeof(sizes) / sizeof(sizes[0]) - 1; i++) {
        const int w = sizes[i][0], h = sizes[i][1];
        CHECK(!ass_compositor_set_role_size(comp, TS, w, h));
        frame = render(comp, track, 0);
        int n_regions = 0;
        double area[2] = {0};
        for (const ASS_Region *r = frame->regions; r; r = r->next) {
            n_regions++;
            area[r->role] += (double) r->w * r->h;
            // Everything is in the upper left part of 206 * 104 pixels. Bitmaps
            // have some padding.
            CHECK(r->w <= (r->role == TS ? w * 207 / 320 : 206) + 34);
            CHECK(r->h <= (r->role == TS ? h * 105 / 180 : 104) + 34);
        }
        CHECK(n_regions >= 2 && n_regions <= 128);
        CHECK(area[0] && area[TS]);
        CHECK(area[0] + area[TS] <= 6.0 * (w > 320 ? w * h : 320 * 180));
        ass_frame_unref(frame);
    }
    ass_free_track(track);
    ass_compositor_free(comp);
    ass_renderer_done(renderer);
#undef FULL
}

/**
 * \brief Valid, but absurd frames, whose coordinates are close to the limits.
 */
static void test_limits(void)
{
    // The content is far to the left, so everything visible is far to the right of it
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, 320, 180);
    ass_set_use_margins(renderer, 1);
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    ASS_Track *track = create_track(
        "Dialogue: 0,0:00:00.00,0:00:10.00,Box,,0,0,0,,{ts}{\\an6\\shad3}Right\n");
    for (int i = 0; i < 2; i++) {
        const int far_away = i ? 2147483000 : 2147480000;
        ass_set_frame_size(renderer, 1000, 100);
        ass_set_margins(renderer, 0, 0, -far_away, far_away);
        CHECK(!ass_compositor_set_role_size(comp, TS, 1000, 100));
        const ASS_Frame *frame = render(comp, track, 0);
        // Either it's right, or not possible
        CHECK((frame->regions == NULL) == i);
        for (const ASS_Region *r = frame->regions; r; r = r->next)
            CHECK(r->dst_x > far_away && r->dst_x <= INT_MAX - r->w);
        ass_frame_unref(frame);
    }
    ass_free_track(track);

    // One pixel is as large as the whole screen. All events overlap.
    track = create_track(
        "Dialogue: 0,0:00:00.00,0:00:10.00,Box,,0,0,0,,{ts}{\\shad3200}I\n"
        LINE(1, "{dialogue}{\\an7\\bord0\\shad0\\pos(0,0)\\p10}m 0 0 l 1 0 1 92160 0 92160")
        "Dialogue: 2,0:00:00.00,0:00:10.00,Box,,0,0,0,,{ts}{\\shad3200}I\n");
    // With 1 on both sides, a second overflow can hide the first one.
    for (int left = 0; left < 2; left++) {
        ass_set_margins(renderer, 0, 0, left, 2 - left);
        ass_set_frame_size(renderer, INT_MAX, 1);
        CHECK(!ass_compositor_set_role_size(comp, TS, 1, 1));
        const ASS_Frame *frame = render(comp, track, 0);
        int n = 0;
        for (const ASS_Region *r = frame->regions; r; r = r->next, n++) {
            CHECK((int) r->role == (n % 2 ? ASS_ROLE_DIALOGUE : TS));
            CHECK(n % 2 || (r->dst_x == -left && r->dst_y == 0 && r->w == 2 + left && r->h == 1));
        }
        CHECK(n == 3);
        ass_frame_unref(frame);
    }
    ass_free_track(track);
    ass_compositor_free(comp);
    ass_renderer_done(renderer);
}

/**
 * \brief The reason for all of this: no gaps between signs.
 */
static void test_seams(void)
{
    ASS_Track *track = create_track(
        LINE(0, "{\\an7\\bord0\\shad0\\pos(20,20)\\p1}m 0 0 l 81 0 81 60 0 60")
        LINE(0, "{\\an7\\bord0\\shad0\\pos(101,20)\\p1}m 0 0 l 80 0 80 60 0 60"));
    static const Settings screen = { 480, 270, 33, 21, 17, 0, 0, 0, 0 };
    ASS_Renderer *renderer = create_renderer(&screen);
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    for (int sized = 0; sized < 2; sized++) {
        CHECK(!ass_compositor_set_role_size(comp, TS, sized * 320, sized * 180));
        const ASS_Frame *frame = render(comp, track, 0);
        const ASS_Region *region = frame->regions;
        CHECK(region && !region->next);
        const uint16_t *row = (const uint16_t *)
            ((const char *) region->bitmap + region->h / 2 * (ptrdiff_t) region->stride);
        int min = 65535;
        for (int x = region->w / 4; x < region->w * 3 / 4; x++)
            min = row[4 * x + 3] < min ? row[4 * x + 3] : min;
        if (sized) {
            static const Settings video = { 320, 180, 0, 0, 0, 0, 0, 0, 0 };
            Area area = get_area(region, &video, 320, 180);
            CHECK(area.x0 == 20 && area.y0 == 20 && area.x1 == 181 && area.y1 == 80);
        }
        CHECK(sized ? min > 64000 : min < 58000);
        ass_frame_unref(frame);
    }
    ass_compositor_free(comp);
    ass_renderer_done(renderer);
    ass_free_track(track);
}

int main(int argc, char *argv[])
{
    if (argc > 2) {
        printf("Usage: %s [<font-directory>]\n", argv[0]);
        return 1;
    }

    // Automake doesn't support arguments, but sets srcdir
    const char *srcdir = getenv("srcdir");
    if (argv[1])
        snprintf(font_path, sizeof(font_path), "%s/font1.ttf", argv[1]);
    else
        snprintf(font_path, sizeof(font_path), "%s/compare/test/font1.ttf", srcdir ? srcdir : ".");
    FILE *fp = fopen(font_path, "rb");
    if (!fp) {
        printf("Cannot open font '%s', skipping test\n", font_path);
        return EXIT_SKIPPED;
    }
    fclose(fp);

    lib = check_alloc(ass_library_init());
    ass_set_message_cb(lib, msg_callback, NULL);
    test_api();
    test_sizes();
    test_margins();
    test_collisions();
    test_order();
    test_limits();
    test_seams();
    ass_library_done(lib);
    if (failures)
        printf("%d checks failed\n", failures);
    return !!failures;
}
