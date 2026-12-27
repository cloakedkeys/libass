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
 * Tests the behavior of ASS_Compositor using only the public API.
 * Needs the directory with fonts for compare, as nothing is rendered without.
 */

#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ass.h"

#define WIDTH  320
#define HEIGHT 180
#define N_COMPONENTS (4 * WIDTH * HEIGHT)

#define EXIT_SKIPPED 77

static int failures = 0;
static char font_path[4096];

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            printf("%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static void *check_alloc(void *ptr)
{
    if (!ptr) {
        printf("Not enough memory!\n");
        exit(1);
    }
    return ptr;
}

static int n_invalid_tags;

static char last_error[256];

static void msg_callback(int level, const char *fmt, va_list va, void *data)
{
    if (level > 2)
        return;
    char msg[sizeof(last_error)];
    vsnprintf(msg, sizeof(msg), fmt, va);
    if (strstr(msg, "Ignoring invalid"))
        n_invalid_tags++;
    if (level > 1)
        return;
    strcpy(last_error, msg);
    printf("%s\n", msg);
}

// All events consist of drawings: overrides have to be followed by commands
#define EVENT(start, end, overrides_and_drawing) \
    "Dialogue: 0,0:00:" start ".00,0:00:" end ".00,Default,,0,0,0,," \
    "{\\an7\\p1" overrides_and_drawing "\n"

#define TOP_BOX    "\\pos(20,10)}m 0 0 l 60 0 60 30 0 30"
#define TALL_BOX   "\\pos(150,5)}m 0 0 l 10 0 10 170 0 170"
#define WIDE_BOX   "\\pos(10,80)}m 0 0 l 300 0 300 10 0 10"
#define BOTTOM_BOX "\\pos(20,120)}m 0 0 l 90 0 90 30 0 30"

static ASS_Track *create_track(ASS_Library *lib, const char *events)
{
    static const char header[] =
        "[Script Info]\n"
        "ScriptType: v4.00+\n"
        "PlayResX: 320\n"
        "PlayResY: 180\n"
        "[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, OutlineColour, BackColour, BorderStyle, Outline, Shadow\n"
        "Style: Default,Font,20,&H002080F0,&H00604020,&H80102030,1,0,0\n"
        "[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    size_t size = sizeof(header) + strlen(events);
    char *buf = check_alloc(malloc(size));
    snprintf(buf, size, "%s%s", header, events);
    ASS_Track *track = check_alloc(ass_read_memory(lib, buf, size - 1, NULL));
    free(buf);
    return track;
}

static int count_regions(const ASS_Frame *frame)
{
    int n = 0;
    for (const ASS_Region *region = frame->regions; region; region = region->next)
        n++;
    return n;
}

static bool has_overlaps(const ASS_Frame *frame)
{
    for (const ASS_Region *a = frame->regions; a; a = a->next)
        for (const ASS_Region *b = a->next; b; b = b->next)
            if (a->dst_x < b->dst_x + b->w && b->dst_x < a->dst_x + a->w &&
                    a->dst_y < b->dst_y + b->h && b->dst_y < a->dst_y + a->h)
                return true;
    return false;
}

/**
 * \brief Draw all regions. Components are from 0 to 1 and in RGBA order.
 * Also checks everything guaranteed by the API.
 */
static float *flatten(const ASS_Frame *frame)
{
    float *out = check_alloc(calloc(N_COMPONENTS, sizeof(*out)));
    size_t size = frame->format == ASS_PIXFMT_RGBA16 ? 2 : 1;
    for (const ASS_Region *region = frame->regions; region; region = region->next) {
        CHECK(region->id);
        CHECK(region->w > 0 && region->h > 0);
        CHECK(region->dst_x >= 0 && region->dst_x + region->w <= WIDTH);
        CHECK(region->dst_y >= 0 && region->dst_y + region->h <= HEIGHT);
        CHECK(region->stride >= (int) (4 * size) * region->w);
        CHECK(!(region->stride % (4 * size)));
        CHECK(!((uintptr_t) region->bitmap % (4 * size)));

        for (int y = 0; y < region->h; y++) {
            const uint8_t *row =
                (const uint8_t *) region->bitmap + (ptrdiff_t) y * region->stride;
            for (int x = 0; x < 4 * region->w; x++) {
                int k = x % 4;
                if (frame->format == ASS_PIXFMT_BGRA8 && k != 3)
                    k = 2 - k;
                size_t pos = 4 * ((size_t) (region->dst_y + y) * WIDTH +
                                  region->dst_x + x / 4) + k;
                float alpha = size == 2 ?
                    ((const uint16_t *) row)[x | 3] / 65535.0f : row[x | 3] / 255.0f;
                out[pos] = out[pos] * (1 - alpha) + (size == 2 ?
                    ((const uint16_t *) row)[x] / 65535.0f : row[x] / 255.0f);
            }
        }
    }
    for (int i = 0; i < N_COMPONENTS; i++)
        if (out[i] > out[i | 3] + 1e-6) {
            CHECK(!"color larger than alpha");
            break;
        }
    return out;
}

static double srgb_to_linear(double val)
{
    return val <= 0.04045 ? val / 12.92 : pow((val + 0.055) / 1.055, 2.4);
}

static int n_converted;

static void convert_linear(float rgb[3], ASS_ColorSource source,
                           ASS_RegionRole role, void *data)
{
    CHECK(source == ASS_COLOR_SCRIPT);
    CHECK(role == ASS_ROLE_TYPESETTING);
    CHECK(data == &n_converted);
    n_converted++;
    for (int i = 0; i < 3; i++)
        rgb[i] = srgb_to_linear(rgb[i]);
}

static void convert_invalid(float rgb[3], ASS_ColorSource source,
                           ASS_RegionRole role, void *data)
{
    (void) source;
    (void) role;
    (void) data;
    rgb[0] = NAN;
    rgb[1] = 7;
    rgb[2] = -1;
}

// Blend the regular output without any rounding
static double *blend_exact(const ASS_Image *img, bool linear)
{
    double *out = check_alloc(calloc(N_COMPONENTS, sizeof(*out)));
    for (; img; img = img->next) {
        double color[4] = {
            (img->color >> 24) / 255.0,
            (img->color >> 16 & 0xFF) / 255.0,
            (img->color >>  8 & 0xFF) / 255.0,
            1
        };
        for (int i = 0; linear && i < 3; i++)
            color[i] = srgb_to_linear(color[i]);
        double opacity = (255 - (img->color & 0xFF)) / 255.0;
        for (int y = 0; y < img->h; y++)
            for (int x = 0; x < img->w; x++) {
                double k = img->bitmap[(ptrdiff_t) y * img->stride + x] / 255.0 * opacity;
                double *dst = out + 4 * ((size_t) (img->dst_y + y) * WIDTH + img->dst_x + x);
                for (int i = 0; i < 4; i++)
                    dst[i] += (color[i] - dst[i]) * k;
            }
    }
    return out;
}

static void check_pixels(ASS_Renderer *renderer, ASS_Track *track, long long now)
{
    static const struct {
        ASS_PixelFormat format;
        bool linear;
        double max_error;
    } modes[] = {
        { ASS_PIXFMT_RGBA8,  false, 0.6 / 255 },
        { ASS_PIXFMT_BGRA8,  false, 0.6 / 255 },
        { ASS_PIXFMT_RGBA16, false, 0.1 / 255 },
        { ASS_PIXFMT_RGBA16, true,  0.1 / 255 },
    };
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        double *expected =
            blend_exact(ass_render_frame(renderer, track, now, NULL), modes[i].linear);
        ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, modes[i].format));
        if (modes[i].linear)
            ass_compositor_set_color_func(comp, convert_linear, &n_converted);
        const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, now, NULL));
        ass_compositor_free(comp);

        CHECK(frame->format == modes[i].format);
        CHECK(frame->regions);
        float *pixels = flatten(frame);
        double error = 0;
        for (int j = 0; j < N_COMPONENTS; j++)
            error = fmax(error, fabs(pixels[j] - expected[j]));
        // Each of the regions is rounded on its own
        if (error > modes[i].max_error * (has_overlaps(frame) ? 2 : 1)) {
            printf("at %lld ms, mode %d: error of %.3f/255\n", now, (int) i, 255 * error);
            failures++;
        }
        ass_frame_unref(frame);
        free(pixels);
        free(expected);
    }
}

/**
 * \brief Check the result of many overlapping regions, and the limits for them.
 * \param n_regions expected number, or -1
 */
static void check_order(ASS_Renderer *renderer, ASS_Track *track, int n_regions)
{
    double *expected = blend_exact(ass_render_frame(renderer, track, 0, NULL), false);
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, 0, NULL));
    ass_compositor_free(comp);
    float *pixels = flatten(frame);
    double error = 0;
    for (int i = 0; i < N_COMPONENTS; i++)
        error = fmax(error, fabs(pixels[i] - expected[i]));
    int n = 0, n_pixels = 0;
    for (const ASS_Region *region = frame->regions; region; region = region->next) {
        n++;
        n_pixels += region->w * region->h;
    }
    if (error > 0.2 / 255 || n > 128 || n_pixels > 5 * WIDTH * HEIGHT ||
            (n_regions >= 0 && n != n_regions)) {
        printf("%d regions with %d pixels, expected %d; error of %.3f/255\n",
               n, n_pixels, n_regions, 255 * error);
        failures++;
    }
    ass_frame_unref(frame);
    free(pixels);
    free(expected);
}

static void test_pixels(ASS_Library *lib, ASS_Renderer *renderer)
{
    ASS_Track *track = create_track(lib,
        // The last one touches the first, but also overlaps the second
        EVENT("00", "01", "\\1a&H60&\\1c&H0000FF&\\pos(20,20)}m 0 0 l 50 0 50 20 0 20")
        EVENT("00", "01", "\\1a&H60&\\1c&H00FF00&\\pos(110,20)}m 0 0 l 20 0 20 90 0 90")
        EVENT("00", "01", "\\1a&H60&\\1c&HFF0000&\\pos(60,30)}m 0 0 l 90 0 90 15 0 15")
        EVENT("02", "03", "\\bord4\\shad6\\blur3\\frz20\\pos(80,60)}m 0 0 l 90 0 90 40 0 40")
        EVENT("04", "05", "\\clip(m 30 0 l 200 90 30 180)\\bord3\\pos(9,50)}m 0 0 l 150 0 150 50")
        EVENT("06", "07", "\\iclip(m 30 0 l 200 90 30 180)\\bord3\\pos(9,50)}m 0 0 l 150 0 150 50")
        EVENT("08", "09", "\\pos(-50,-50)}m 0 0 l 900 0 900 900 0 900"));
    for (int now = 500; now < 9000; now += 2000)
        check_pixels(renderer, track, now);
    ass_free_track(track);

    // More separate drawings than there can be regions
    char events[60 * 160] = "";
    for (int i = 0; i < 60; i++) {
        size_t len = strlen(events);
        snprintf(events + len, sizeof(events) - len,
                 EVENT("00", "01", "\\1a&H%02X&\\1c&H%06X&\\pos(%d,%d)}m 0 0 l 5 0 5 5 0 5"),
                 4 * i, 0x040201u * i, 5 + 30 * (i % 10), 5 + 28 * (i / 10));
    }
    track = create_track(lib, events);
    check_pixels(renderer, track, 500);
    ass_free_track(track);
}

/**
 * \brief Test when images are split into several regions, and their order.
 */
static void test_regions(ASS_Library *lib, ASS_Renderer *renderer)
{
#define BOX(color, x, y, w, h) \
    EVENT("00", "01", "\\1a&H60&\\1c&H" color "&\\pos(" #x "," #y ")}m 0 0 l " \
          #w " 0 " #w " " #h " 0 " #h)
    static const struct {
        const char *events;
        int n_regions;      // 0 if it depends on how much images are padded
    } layouts[] = {
        // Vertical line touching a horizontal one at a corner, or overlapping it
        { BOX("0000FF", 10, 5, 10, 160) BOX("00FF00", 20, 165, 290, 10), 2 },
        { BOX("0000FF", 10, 5, 10, 165) BOX("00FF00", 10, 160, 300, 10), 2 },
        { BOX("0000FF", 150, 5, 10, 170) BOX("00FF00", 10, 80, 300, 10), 2 },
        // The third one fits to the first, but is above the second
        { BOX("0000FF", 150, 5, 10, 170) BOX("00FF00", 10, 80, 300, 10)
          BOX("FF0000", 152, 7, 10, 160), 3 },
        // It's part of the first if it doesn't overlap the second
        { BOX("0000FF", 150, 5, 10, 170) BOX("00FF00", 10, 80, 300, 10)
          BOX("FF0000", 148, 20, 10, 30), 2 },
        // Steps
        { BOX("0000FF", 10, 10, 30, 20) BOX("00FF00", 40, 30, 30, 20)
          BOX("FF0000", 70, 50, 30, 20) BOX("FFFF00", 100, 70, 30, 20)
          BOX("00FFFF", 130, 90, 30, 20) BOX("FF00FF", 160, 110, 30, 20), 0 },
        // Words of a line, and layers of the same text
        { BOX("0000FF", 10, 30, 50, 20) BOX("00FF00", 60, 35, 30, 20)
          BOX("FF0000", 90, 28, 90, 18) BOX("FFFF00", 180, 40, 4, 9), 1 },
        { BOX("0000FF", 10, 30, 90, 20) BOX("00FF00", 12, 32, 86, 16)
          BOX("FF0000", 14, 34, 90, 20), 1 },
        // Not worth it
        { BOX("0000FF", 10, 10, 50, 20) BOX("00FF00", 10, 30, 30, 30), 1 },
    };
    for (size_t i = 0; i < sizeof(layouts) / sizeof(layouts[0]); i++) {
        ASS_Track *track = create_track(lib, layouts[i].events);
        check_pixels(renderer, track, 0);
        ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA8));
        const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, 0, NULL));
        int n_regions = count_regions(frame);
        int n_pixels = 0, x0 = WIDTH, y0 = HEIGHT, x1 = 0, y1 = 0;
        for (const ASS_Region *region = frame->regions; region; region = region->next) {
            n_pixels += region->w * region->h;
            x0 = region->dst_x < x0 ? region->dst_x : x0;
            y0 = region->dst_y < y0 ? region->dst_y : y0;
            x1 = region->dst_x + region->w > x1 ? region->dst_x + region->w : x1;
            y1 = region->dst_y + region->h > y1 ? region->dst_y + region->h : y1;
        }
        if ((layouts[i].n_regions && n_regions != layouts[i].n_regions) ||
                (layouts[i].n_regions != 1 && 2 * n_pixels > (x1 - x0) * (y1 - y0))) {
            printf("layout %d: %d regions with %d pixels\n", (int) i, n_regions, n_pixels);
            failures++;
        }
        ass_frame_unref(frame);
        ass_compositor_free(comp);
        ass_free_track(track);
    }

    // Lines which cross again and again, first with too many parts for a split
    for (int n = 40; n > 1; n -= 11) {
        char events[40 * 160] = "";
        for (int i = 0; i < n; i++) {
            size_t len = strlen(events);
            snprintf(events + len, sizeof(events) - len,
                     EVENT("00", "01", "\\1a&HD0&\\1c&H%06X&\\pos(%d,%d)}m 0 0 l %d 0 %d %d 0 %d"),
                     0x3A5F17u * i & 0xFFFFFF, i % 2 ? 5 : 40 + 5 * i, i % 2 ? 4 * i : 5,
                     i % 2 ? 300 : 3, i % 2 ? 300 : 3, i % 2 ? 3 : 170, i % 2 ? 3 : 170);
        }
        ASS_Track *track = create_track(lib, events);
        check_pixels(renderer, track, 0);
        ass_free_track(track);
    }
}

#define ROLE_EVENT(start, end, text) \
    "Dialogue: 0,0:00:" start ".00,0:00:" end ".00,Default,,0,0,0,," text "\n"
#define ROLE_BOX(tag, color, x, y, w, h) \
    ROLE_EVENT("00", "01", tag "{\\an7\\p1\\1a&H60&\\1c&H" color "&\\pos(" #x "," #y ")}" \
               "m 0 0 l " #w " 0 " #w " " #h " 0 " #h)

// Makes the role of everything visible
static void convert_role(float rgb[3], ASS_ColorSource source,
                         ASS_RegionRole role, void *data)
{
    (void) source;
    (void) data;
    rgb[0] = role == ASS_ROLE_DIALOGUE;
    rgb[1] = 0;
    rgb[2] = role == ASS_ROLE_TYPESETTING;
}

/**
 * \brief Check that regions are only drawn using colors for their role.
 */
static void check_roles(ASS_Renderer *renderer, ASS_Track *track, int expected_regions)
{
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    ass_compositor_set_color_func(comp, convert_role, NULL);
    const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, 0, NULL));
    CHECK(count_regions(frame) == expected_regions);
    for (const ASS_Region *region = frame->regions; region; region = region->next) {
        CHECK(region->role == ASS_ROLE_DIALOGUE || region->role == ASS_ROLE_TYPESETTING);
        int used = region->role == ASS_ROLE_DIALOGUE ? 0 : 2;
        bool ok = true;
        for (int y = 0; y < region->h; y++) {
            const uint16_t *row = (const uint16_t *)
                ((const uint8_t *) region->bitmap + (ptrdiff_t) y * region->stride);
            for (int x = 0; x < region->w; x++, row += 4)
                ok = ok && row[used] == row[3] && !row[1] && !row[2 - used];
        }
        CHECK(ok);
    }
    ass_frame_unref(frame);
    ass_compositor_free(comp);
}

static bool equal_images(const ASS_Image *a, const ASS_Image *b)
{
    for (; a && b; a = a->next, b = b->next) {
        if (a->w != b->w || a->h != b->h || a->dst_x != b->dst_x ||
                a->dst_y != b->dst_y || a->color != b->color || a->type != b->type)
            return false;
        for (int y = 0; y < a->h; y++)
            if (memcmp(a->bitmap + (ptrdiff_t) y * a->stride,
                       b->bitmap + (ptrdiff_t) y * b->stride, a->w))
                return false;
    }
    return !a && !b;
}

static void test_role_tags(ASS_Library *lib, ASS_Renderer *renderer)
{
    static const struct {
        const char *text, *plain;   // plain is the same without the tag, if any
        ASS_RegionRole role;
    } events[] = {
        { "Text", NULL, ASS_ROLE_DIALOGUE },
        { "{\\an8\\b1\\i1}Text", NULL, ASS_ROLE_DIALOGUE },
        { "{\\pos(50,50)}Text", NULL, ASS_ROLE_TYPESETTING },
        { "{\\clip(0,0,300,170)}Text", NULL, ASS_ROLE_TYPESETTING },
        { "{\\p1}m 0 0 l 50 0 50 50", NULL, ASS_ROLE_TYPESETTING },
        { "{ts}Text", "Text", ASS_ROLE_TYPESETTING },
        { "{dialogue}{\\pos(50,50)}Text", "{\\pos(50,50)}Text", ASS_ROLE_DIALOGUE },
        { "{ts}{\\bord3\\shad2}Text", "{\\bord3\\shad2}Text", ASS_ROLE_TYPESETTING },
        // Only the first one counts
        { "{ts}{dialogue}Text", "Text", ASS_ROLE_TYPESETTING },
        // Just comments
        { "{TS}Text", "Text", ASS_ROLE_DIALOGUE },
        { "{ts }Text", "Text", ASS_ROLE_DIALOGUE },
        { "{ ts}Text", "Text", ASS_ROLE_DIALOGUE },
        { "{tsk}Text", "Text", ASS_ROLE_DIALOGUE },
        { "{ts: sign}Text", "Text", ASS_ROLE_DIALOGUE },
        { "{ts\\b1}Text", "{\\b1}Text", ASS_ROLE_DIALOGUE },
        { "{\\b1}{ts}Text", "{\\b1}Text", ASS_ROLE_DIALOGUE },
        { "Te{ts}xt", "Text", ASS_ROLE_DIALOGUE },
        { "\\{ts}Text", NULL, ASS_ROLE_DIALOGUE },
        { "{dialogues}{\\pos(50,50)}Text", "{\\pos(50,50)}Text", ASS_ROLE_TYPESETTING },
        { "{dialogue\\pos(50,50)}Text", "{\\pos(50,50)}Text", ASS_ROLE_TYPESETTING },
    };
    // Margins make it visible if an event isn't laid out as before
    ass_set_margins(renderer, 10, 10, 10, 10);
    ass_set_use_margins(renderer, 1);
    ASS_Renderer *other = check_alloc(ass_renderer_init(lib));
    ass_set_storage_size(other, WIDTH, HEIGHT);
    ass_set_frame_size(other, WIDTH, HEIGHT);
    ass_set_margins(other, 10, 10, 10, 10);
    ass_set_use_margins(other, 1);
    ass_set_fonts(other, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);

    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA8));
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++) {
        char event[256];
        snprintf(event, sizeof(event), ROLE_EVENT("00", "01", "%s"), events[i].text);
        ASS_Track *track = create_track(lib, event);
        const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, 0, NULL));
        if (!frame->regions || frame->regions->role != events[i].role) {
            printf("wrong role: %s\n", events[i].text);
            failures++;
        }
        ass_frame_unref(frame);
        if (events[i].plain) {
            snprintf(event, sizeof(event), ROLE_EVENT("00", "01", "%s"), events[i].plain);
            ASS_Track *plain = create_track(lib, event);
            if (!equal_images(ass_render_frame(renderer, track, 0, NULL),
                              ass_render_frame(other, plain, 0, NULL))) {
                printf("tag changes images: %s\n", events[i].text);
                failures++;
            }
            ass_free_track(plain);
        }
        ass_free_track(track);
    }
    ass_compositor_free(comp);
    ass_renderer_done(other);
    ass_set_use_margins(renderer, 0);
    ass_set_margins(renderer, 0, 0, 0, 0);
}

static void test_roles(ASS_Library *lib, ASS_Renderer *renderer)
{
#define D(color, x, y, w, h) ROLE_BOX("{dialogue}", color, x, y, w, h)
#define T(color, x, y, w, h) ROLE_BOX("{ts}", color, x, y, w, h)
    static const struct {
        const char *events;
        int n_regions;
    } layouts[] = {
        // Next to each other, touching, and overlapping in both orders
        { D("0000FF", 10, 10, 50, 50) T("00FF00", 100, 10, 50, 50), 2 },
        { D("0000FF", 10, 10, 50, 50) T("00FF00", 60, 10, 50, 50), 2 },
        { D("0000FF", 10, 10, 50, 50) T("00FF00", 30, 30, 50, 50), 2 },
        { T("0000FF", 10, 10, 50, 50) D("00FF00", 30, 30, 50, 50), 2 },
        // The third one can't be joined with the first
        { D("0000FF", 10, 10, 90, 90) T("00FF00", 30, 30, 50, 50)
          D("FF0000", 40, 40, 90, 90), 3 },
        { T("0000FF", 10, 10, 90, 90) D("00FF00", 30, 30, 50, 50)
          T("FF0000", 40, 40, 90, 90), 3 },
        // But it can if it doesn't overlap the second
        { D("0000FF", 10, 10, 90, 90) T("00FF00", 30, 30, 50, 50)
          D("FF0000", 98, 30, 50, 50), 2 },
        { T("0000FF", 10, 10, 90, 90) D("00FF00", 30, 30, 50, 50)
          T("FF0000", 40, 40, 90, 90) D("FFFF00", 5, 5, 290, 160), 4 },
        // Regions of a single batch still can be split
        { T("0000FF", 150, 5, 10, 170) T("00FF00", 10, 80, 300, 10)
          D("FF0000", 5, 5, 290, 160), 3 },
    };
#undef D
#undef T
    for (size_t i = 0; i < sizeof(layouts) / sizeof(layouts[0]); i++) {
        ASS_Track *track = create_track(lib, layouts[i].events);
        check_order(renderer, track, layouts[i].n_regions);
        check_roles(renderer, track, layouts[i].n_regions);
        ass_free_track(track);
    }

    // Random boxes. There are too few to reach any limit.
    unsigned seed = 1;
    for (int n = 0; n < 60; n++) {
        char events[12 * 160] = "";
        for (int i = 0; i < 12; i++) {
            unsigned r[4];
            for (int j = 0; j < 4; j++) {
                seed = seed * 1103515245 + 12345;
                r[j] = seed >> 16 & 0x7FFF;
            }
            size_t len = strlen(events);
            snprintf(events + len, sizeof(events) - len,
                     ROLE_EVENT("00", "01", "%s{\\an7\\p1\\1a&H80&\\1c&H%06X&\\pos(%d,%d)}"
                                "m 0 0 l %d 0 %d %d 0 %d"),
                     r[0] & 64 ? "{ts}" : "{dialogue}", 0x3A5F17u * (i + n) & 0xFFFFFF,
                     r[0] % 57 * 4, r[1] % 120, 5 + r[2] % 90, 5 + r[2] % 90,
                     5 + r[3] % 50, 5 + r[3] % 50);
        }
        ASS_Track *track = create_track(lib, events);
        check_order(renderer, track, -1);
        ass_free_track(track);
    }
}

/**
 * \brief Test that memory is limited if roles alternate very often.
 */
static void test_role_limits(ASS_Library *lib, ASS_Renderer *renderer)
{
    // Boxes covering the whole frame or in the same place, and separate stacks
    for (int mode = 0; mode < 3; mode++) {
        const int n = 2000, size = mode ? 5 : 400;
        size_t len = 0, max_len = n * 160;
        char *events = check_alloc(malloc(max_len));
        for (int i = 0; i < n; i++) {
            int pos = mode == 2 ? i / 8 : 0;
            len += snprintf(events + len, max_len - len,
                            ROLE_EVENT("00", "01", "%s{\\an7\\p1\\1a&HE0&\\1c&H%06X&\\pos(%d,%d)}"
                                       "m 0 0 l %d 0 %d %d 0 %d"),
                            i % 2 ? "{ts}" : "{dialogue}", 0x3A5F17u * i & 0xFFFFFF,
                            pos % 30 * 10, pos / 30 * 10, size, size, size, size);
        }
        ASS_Track *track = create_track(lib, events);
        free(events);
        check_order(renderer, track, -1);
        ass_free_track(track);
    }
}

static void test_role_changes(ASS_Library *lib, ASS_Renderer *renderer)
{
    // Same pixels and order, only the role is different
#define BOX_TEXT "{\\an7\\p1\\pos(20,10)}m 0 0 l 60 0 60 30 0 30"
    ASS_Track *track = create_track(lib,
        ROLE_EVENT("00", "01", "{ts}" BOX_TEXT)
        ROLE_EVENT("01", "02", "{dialogue}" BOX_TEXT)
        ROLE_EVENT("02", "03", "{dialogue}" BOX_TEXT));
    static const struct {
        long long now;
        int change;
        ASS_RegionRole role;
    } steps[] = {
        {    0, 2, ASS_ROLE_TYPESETTING },
        {  500, 0, ASS_ROLE_TYPESETTING },
        { 1000, 2, ASS_ROLE_DIALOGUE },
        { 1500, 0, ASS_ROLE_DIALOGUE },
        { 2500, 0, ASS_ROLE_DIALOGUE },
    };
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA8));
    uint64_t id = 0;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        int change = -1;
        const ASS_Frame *frame = check_alloc((void *)
            ass_compositor_render(comp, track, steps[i].now, &change));
        CHECK(count_regions(frame) == 1);
        CHECK(change == steps[i].change);
        CHECK(frame->regions->role == steps[i].role);
        CHECK((frame->regions->id == id) == !steps[i].change);
        id = frame->regions->id;
        ass_frame_unref(frame);
    }
    ass_compositor_free(comp);
    ass_free_track(track);
}

static void test_changes(ASS_Library *lib, ASS_Renderer *renderer)
{
    ASS_Track *track = create_track(lib,
        EVENT("01", "02", TOP_BOX)
        EVENT("01", "02", BOTTOM_BOX)
        EVENT("02", "03", TOP_BOX)
        EVENT("02", "03", "\\t(\\1c&H00FF00&)" BOTTOM_BOX)
        EVENT("04", "05", "\\move(20,20,120,20)}m 0 0 l 60 0 60 30 0 30")
        EVENT("06", "07", "\\clip(m 30 0 l 200 90 30 180)" TOP_BOX)
        EVENT("06", "07", "\\iclip(m 30 0 l 200 90 30 180)" BOTTOM_BOX)
        EVENT("07", "08", "\\clip(m 40 0 l 200 90 30 180)" TOP_BOX)
        EVENT("07", "08", "\\iclip(m 30 0 l 200 90 30 180)" BOTTOM_BOX)
        EVENT("08", "09", TALL_BOX) EVENT("08", "09", WIDE_BOX)
        EVENT("09", "10", WIDE_BOX) EVENT("09", "10", TALL_BOX)
        EVENT("10", "11", "\\move(20,20,120,20)}m 0 0 l 60 0 60 30 0 30")
        EVENT("10", "11", "\\move(20,120,120,120)}m 0 0 l 60 0 60 30 0 30"));
    static const struct {
        long long now;
        int n_regions, change;
        int n_kept;     // regions with the same id as in the previous frame
    } steps[] = {
        {    0, 0, 2, 0 },
        {    0, 0, 0, 0 },
        { 1000, 2, 2, 0 },
        { 1500, 2, 0, 2 },
        { 2500, 2, 2, 1 },
        { 2600, 2, 2, 1 },
        { 3500, 0, 2, 0 },
        { 4000, 1, 2, 0 },
        { 4100, 1, 1, 1 },  // moves by 10 pixels
        { 6000, 2, 2, 0 },
        { 6500, 2, 0, 2 },  // vector clips
        { 7500, 2, 2, 1 },
        { 8500, 2, 2, 0 },
        { 9500, 2, 2, 2 },  // overlapping regions in a different order
        { 9600, 2, 0, 2 },
        { 10000, 2, 2, 0 },
        { 10100, 2, 1, 2 }, // same content, both move by 10 pixels
    };
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA8));
    const ASS_Frame *prev = NULL;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        int change = -1, n_kept = 0;
        const ASS_Frame *frame = check_alloc((void *)
            ass_compositor_render(comp, track, steps[i].now, &change));
        for (const ASS_Region *a = frame->regions; a; a = a->next)
            for (const ASS_Region *b = prev ? prev->regions : NULL; b; b = b->next)
                if (a->id == b->id) {
                    CHECK(a->bitmap == b->bitmap);
                    n_kept++;
                }
        if (change != steps[i].change || n_kept != steps[i].n_kept ||
                count_regions(frame) != steps[i].n_regions) {
            printf("at %lld ms: change %d, %d of %d regions kept\n", steps[i].now,
                   change, n_kept, count_regions(frame));
            failures++;
        }
        ass_frame_unref(prev);
        prev = frame;
    }
    ass_frame_unref(prev);

    // Everything the pixels depend on besides the track
    int change;
    for (int i = 0; i < 4; i++) {
        if (i == 1)
            ass_compositor_set_color_func(comp, convert_linear, &n_converted);
        if (i == 2)
            ass_set_frame_size(renderer, WIDTH / 2, HEIGHT / 2);
        if (i == 3)
            ass_set_frame_size(renderer, WIDTH, HEIGHT);
        n_converted = 0;
        ass_frame_unref(ass_compositor_render(comp, track, 1500, &change));
        CHECK(change == 2);
        CHECK(!n_converted == !i);
        n_converted = 0;
        ass_frame_unref(ass_compositor_render(comp, track, 1500, &change));
        CHECK(change == 0);
        CHECK(!n_converted);
    }

    ass_compositor_set_color_func(comp, convert_invalid, NULL);
    const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, 1500, NULL));
    float *pixels = flatten(frame);
    for (int i = 0; i < N_COMPONENTS; i += 4)
        if (pixels[i] || pixels[i + 1] != pixels[i + 3] || pixels[i + 2]) {
            CHECK(!"color not clamped");
            break;
        }
    free(pixels);
    ass_frame_unref(frame);

    ass_compositor_free(comp);
    ass_free_track(track);
}

static void test_shared_renderer(ASS_Library *lib, ASS_Renderer *renderer)
{
    ASS_Track *track1 = create_track(lib, EVENT("00", "05", TOP_BOX) EVENT("00", "05", BOTTOM_BOX));
    ASS_Track *track2 = create_track(lib, EVENT("00", "05", TOP_BOX));
    ASS_Compositor *comp1 = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_BGRA8));
    ASS_Compositor *comp2 = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    for (int i = 0; i < 5; i++) {
        int change;
        const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp1, track1, i, &change));
        CHECK(change == (i ? 0 : 2));
        CHECK(count_regions(frame) == 2);
        ass_frame_unref(frame);
        frame = check_alloc((void *) ass_compositor_render(comp2, track2, i, &change));
        CHECK(change == (i ? 0 : 2));
        CHECK(count_regions(frame) == 1);
        ass_frame_unref(frame);
        ass_render_frame(renderer, track2, 9000 * (i % 2), NULL);
    }
    ass_compositor_free(comp1);
    ass_compositor_free(comp2);
    ass_free_track(track1);
    ass_free_track(track2);
}

/**
 * \brief Check whether rendering works.
 * \param n_regions expected number of regions, or -1 if it has to fail
 */
static void check_result(int line, ASS_Compositor *comp, ASS_Track *track,
                         int n_regions, int expected_change)
{
    int change = -1;
    const ASS_Frame *frame = ass_compositor_render(comp, track, 0, &change);
    int n = frame ? count_regions(frame) : -1;
    if (n != n_regions || change != expected_change) {
        printf("%s:%d: %d regions and change %d instead of %d and %d\n", __FILE__, line,
               n, change, n_regions, expected_change);
        failures++;
    }
    ass_frame_unref(frame);
}

/**
 * \brief Test that failures are different from frames without regions.
 */
static void test_failures(ASS_Library *lib, const char *font)
{
#define CHECK_RESULT(track, n_regions, change) \
    check_result(__LINE__, comp, track, n_regions, change)
    static const char event[] = ROLE_EVENT("00", "01", "{ts}{\\an7\\p1" TOP_BOX);
    ASS_Library *other_lib = check_alloc(ass_library_init());
    ass_set_message_cb(other_lib, msg_callback, NULL);
    ASS_Track *track = create_track(lib, event);
    ASS_Track *other = create_track(other_lib, event);
    ASS_Track *empty = create_track(lib, "");
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA8));

    // Even if the track is empty, it doesn't work without these
    CHECK_RESULT(empty, -1, 2);
    CHECK(strstr(last_error, "size of the frame"));
    ass_set_frame_size(renderer, WIDTH, HEIGHT);
    CHECK_RESULT(track, -1, 2);
    CHECK_RESULT(empty, -1, 2);
    CHECK(strstr(last_error, "fonts"));
    ass_set_fonts(renderer, font, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    CHECK_RESULT(empty, 0, 2);
    CHECK_RESULT(empty, 0, 0);
    CHECK_RESULT(track, 1, 2);

    // Compared with the last frame, no matter what failed in between
    CHECK_RESULT(other, -1, 2);
    CHECK(strstr(last_error, "library"));
    CHECK_RESULT(track, 1, 0);

    // No space for the video
    ass_set_margins(renderer, HEIGHT, 0, 0, 0);
    CHECK_RESULT(track, 0, 2);
    CHECK_RESULT(track, 0, 0);

    // Only too large together with margins
    ass_set_margins(renderer, 0, 0, 0, 0);
    CHECK(!ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, 40000, 40000));
    CHECK_RESULT(empty, 0, 2);
    ass_set_margins(renderer, 0, 0, WIDTH / 2, 0);
    CHECK_RESULT(track, -1, 2);
    CHECK_RESULT(empty, -1, 2);
    CHECK(strstr(last_error, "size for a role"));
    CHECK(!ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, 0, 0));
    CHECK_RESULT(track, 1, 2);

    ass_set_frame_size(renderer, 0, 0);
    CHECK_RESULT(track, -1, 2);

    ass_compositor_free(comp);
    ass_renderer_done(renderer);
    ass_free_track(track);
    ass_free_track(other);
    ass_free_track(empty);
    ass_library_done(other_lib);
#undef CHECK_RESULT
}

static bool add_font(ASS_Library *lib, const char *dir, const char *name)
{
    char path[4096];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        printf("Cannot open font '%s'\n", path);
        return false;
    }
    static char data[1 << 16];
    size_t size = fread(data, 1, sizeof(data), fp);
    fclose(fp);
    ass_add_font(lib, name, data, size);
    return true;
}

static void convert_by_source(float rgb[3], ASS_ColorSource source,
                           ASS_RegionRole role, void *data)
{
    (void) role;
    ++((int *) data)[source];
    rgb[0] = source == ASS_COLOR_FONT ? srgb_to_linear(rgb[0]) : 0;
    rgb[1] = source == ASS_COLOR_FONT ? srgb_to_linear(rgb[1]) : 0;
    rgb[2] = source == ASS_COLOR_FONT ? srgb_to_linear(rgb[2]) : 0;
}

static float *render_format(ASS_Library *lib, ASS_Renderer *renderer,
                            ASS_PixelFormat format, bool enable, const char *text,
                            void (*convert)(float *, ASS_ColorSource, ASS_RegionRole, void *),
                            void *data)
{
    char event[256];
    snprintf(event, sizeof(event), "Dialogue: 0,0:00:00.00,0:00:01.00,Default,,0,0,0,,"
             "{\\an7%s\\fs100\\fnTest CBDT}%s\n", strstr(text, "\\pos") ? "" : "\\pos(20,20)", text);
    ASS_Track *track = create_track(lib, event);
    CHECK(!ass_track_set_feature(track, ASS_FEATURE_COLOR_GLYPHS, enable));
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, format));
    ass_compositor_set_color_func(comp, convert, data);
    const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, 500, NULL));
    float *pixels = flatten(frame);
    ass_frame_unref(frame);
    ass_compositor_free(comp);
    ass_free_track(track);
    return pixels;
}

static float *render_event(ASS_Library *lib, ASS_Renderer *renderer, bool enable,
                           const char *text, void (*convert)(float *, ASS_ColorSource, ASS_RegionRole, void *),
                           void *data)
{
    return render_format(lib, renderer, ASS_PIXFMT_RGBA16, enable, text, convert, data);
}

// To PQ with a white level of 203 cd/m^2. Changing primaries is left out, as only
// single components of the test glyphs are dark.
static void convert_pq(float rgb[3], ASS_ColorSource source,
                           ASS_RegionRole role, void *data)
{
    (void) source;
    (void) role;
    (void) data;
    for (int i = 0; i < 3; i++) {
        double val = pow(srgb_to_linear(rgb[i]) * 203 / 10000, 2610.0 / 16384);
        rgb[i] = pow((3424.0 / 4096 + 2413.0 / 128 * val) / (1 + 2392.0 / 128 * val), 2523.0 / 32);
    }
}

// Different for each role, and more curved than a table for the other could be
static void convert_by_role(float rgb[3], ASS_ColorSource source,
                            ASS_RegionRole role, void *data)
{
    if (role == ASS_ROLE_TYPESETTING)
        convert_pq(rgb, source, role, data);
}

/**
 * \brief Test that both roles can use different conversions in the same frame.
 */
static void test_role_colors(ASS_Library *lib, ASS_Renderer *renderer)
{
#define EMOJI(tag, x) \
    ROLE_EVENT("00", "01", tag "{\\an7\\fs100\\fnTest CBDT\\pos(" #x ",20)}\xF0\x9F\x98\x81")
    static const char *const events[] = {
        EMOJI("{dialogue}", 10), EMOJI("{ts}", 180),
        EMOJI("{dialogue}", 10) EMOJI("{ts}", 180), EMOJI("{ts}", 180) EMOJI("{dialogue}", 10),
    };
#undef EMOJI
    float *pixels[4];
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    for (int i = 0; i < 4; i++) {
        ASS_Track *track = create_track(lib, events[i]);
        CHECK(!ass_track_set_feature(track, ASS_FEATURE_COLOR_GLYPHS, 1));
        ass_compositor_set_color_func(comp, convert_by_role, NULL);
        const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, 0, NULL));
        ass_free_track(track);
        if (!i && !frame->regions) {
            // Already mentioned by test_color_glyphs
            ass_frame_unref(frame);
            ass_compositor_free(comp);
            return;
        }
        CHECK(count_regions(frame) == (i < 2 ? 1 : 2));
        pixels[i] = flatten(frame);
        ass_frame_unref(frame);
    }
    ass_compositor_free(comp);
    for (int i = 2; i < 4; i++) {
        double error = 0, sum = 0;
        for (int j = 0; j < N_COMPONENTS; j++) {
            error = fmax(error, fabs(pixels[i][j] - fmax(pixels[0][j], pixels[1][j])));
            sum += pixels[i][j];
        }
        CHECK(sum > 1000);
        CHECK(!error);
    }
    for (int i = 0; i < 4; i++)
        free(pixels[i]);
}

#define FACE      "\xF0\x9F\x98\x80" // U+1F600, opaque
#define BUBBLE    "\xF0\x9F\x98\x81" // U+1F601, partly translucent
#define HEART     "\xE2\x9D\xA4"     // U+2764
#define STAR      "\xE2\xAD\x90"     // U+2B50
#define KEYCAP    "\xE2\x83\xA3"     // U+20E3
#define SKIN_TONE "\xF0\x9F\x8F\xBD" // U+1F3FD
#define SELECTOR  "\xEF\xB8\x8F"     // U+FE0F
#define MULTIPLY  "\xF0\x9F\x94\xB4" // U+1F534
#define SCREEN    "\xF0\x9F\x94\xB5" // U+1F535

// Returns false if there are no color glyphs
static bool test_color_glyphs(ASS_Library *lib, ASS_Renderer *renderer)
{
    static const struct {
        const char *text;
        double factor;      // compared to the first one
    } variants[] = {
        { FACE BUBBLE, 1 },
        { "{\\1c&H00FF00&}" FACE BUBBLE, 1 },
        { "{\\kf50}" FACE BUBBLE, 1 },
        { "{\\alpha&H80&}" FACE BUBBLE, 127 / 255.0 },
        { "{\\clip(m 0 0 l 320 0 320 180 0 180)}" FACE BUBBLE, 1 },
        { "{\\iclip(m 0 0 l 320 0 320 180 0 180)}" FACE BUBBLE, 0 },
    };
    float *expected = NULL;
    for (size_t i = 0; i < sizeof(variants) / sizeof(variants[0]); i++) {
        float *pixels = render_event(lib, renderer, true, variants[i].text, NULL, NULL);
        double error = 0, max = 0;
        for (int j = 0; expected && j < N_COMPONENTS; j++)
            error = fmax(error, fabs(pixels[j] - variants[i].factor * expected[j]));
        for (int j = 0; j < N_COMPONENTS; j++)
            max = fmax(max, pixels[j]);
        if (!i && !max) {
            printf("Color glyphs are missing, FreeType may lack support for PNG\n");
            free(pixels);
            return false;
        }
        if (error > 0.1 / 255) {
            printf("%s: error of %.3f/255\n", variants[i].text, 255 * error);
            failures++;
        }
        if (expected)
            free(pixels);
        else
            expected = pixels;
    }

    // Colors have to be converted without alpha
    int n_calls[2] = {0};
    float *pixels = render_event(lib, renderer, true, "{\\blur2}" FACE BUBBLE,
                                 convert_by_source, n_calls);
    float *original = render_event(lib, renderer, true, "{\\blur2}" FACE BUBBLE, NULL, NULL);
    CHECK(n_calls[ASS_COLOR_FONT] > 0 && n_calls[ASS_COLOR_FONT] < 50000);
    double error = 0;
    for (int i = 0; i < N_COMPONENTS; i++) {
        double alpha = original[i | 3];
        double val = i % 4 == 3 ? alpha : alpha ? alpha * srgb_to_linear(original[i] / alpha) : 0;
        error = fmax(error, fabs(pixels[i] - val));
    }
    if (error > 0.5 / 255) {
        printf("converted colors: error of %.3f/255\n", 255 * error);
        failures++;
    }
    free(pixels);
    free(original);
    free(expected);

    // Interpolation has to be accurate even if the function is extremely steep
    pixels = render_event(lib, renderer, true, FACE BUBBLE, convert_pq, NULL);
    original = render_event(lib, renderer, true, FACE BUBBLE, NULL, NULL);
    error = 0;
    for (int i = 0; i < N_COMPONENTS; i += 4) {
        double alpha = original[i + 3];
        if (!alpha)
            continue;
        float rgb[3];
        for (int j = 0; j < 3; j++)
            rgb[j] = original[i + j] / alpha;
        convert_pq(rgb, ASS_COLOR_FONT, ASS_ROLE_DIALOGUE, NULL);
        for (int j = 0; j < 3; j++)
            error = fmax(error, fabs(pixels[i + j] - alpha * rgb[j]));
    }
    if (error > 0.25 / 255) {
        printf("colors converted to PQ: error of %.3f/255\n", 255 * error);
        failures++;
    }
    free(pixels);
    free(original);

    // Glyphs larger than the frame aren't drawn completely, but the shadow can
    // be visible without the glyph. Compare it with the glyph itself.
    static const char *shadows[][2] = {
        { "{\\fs900\\pos(-60,-150)}", "{\\fs900\\pos(-2060,-150)\\xshad2000\\4a&H00&}" },
        { "{\\fs900\\pos(-60,-150)}", "{\\fs900\\pos(-60,1850)\\yshad-2000\\4a&H00&}" },
        { "{\\fs900\\pos(-60,-150)\\blur5}", "{\\fs900\\pos(2940,-150)\\xshad-3000\\blur5\\4a&H00&}" },
        { "{\\fs900\\pos(-60,-150)\\be20}", "{\\fs900\\pos(2940,-150)\\xshad-3000\\be20\\4a&H00&}" },
    };
    for (size_t i = 0; i < sizeof(shadows) / sizeof(shadows[0]); i++) {
        char text[2][128];
        float *res[2];
        for (int j = 0; j < 2; j++) {
            snprintf(text[j], sizeof(text[j]), "%s" FACE, shadows[i][j]);
            res[j] = render_event(lib, renderer, true, text[j], NULL, NULL);
        }
        double error = 0, max = 0;
        for (int j = 3; j < N_COMPONENTS; j += 4) {
            error = fmax(error, fabs(res[0][j] - res[1][j]));
            max = fmax(max, res[1][j]);
        }
        if (error > 1.1 / 255 || max < 0.99) {
            printf("shadow %d: maximum %.3f, error of %.3f/255\n", (int) i, max, 255 * error);
            failures++;
        }
        free(res[0]);
        free(res[1]);
    }

    // Such fonts must not be used unless enabled
    pixels = render_event(lib, renderer, false, FACE BUBBLE, NULL, NULL);
    for (int i = 0; i < N_COMPONENTS; i += 4)
        if (pixels[i] != 0 && fabs(pixels[i] / pixels[i + 3] - 0xF0 / 255.0) > 0.01) {
            CHECK(!"color glyph despite being disabled");
            break;
        }
    free(pixels);
    return true;
}

/**
 * \brief Compare a tinted event with the same one without \mul.
 * \param factor for red, green and blue
 */
static void check_tint(int line, ASS_Library *lib, ASS_Renderer *renderer, const char *text,
                       const char *plain, const double factor[3])
{
    for (int format = 0; format < 3; format++) {
        const ASS_PixelFormat formats[] = { ASS_PIXFMT_RGBA16, ASS_PIXFMT_RGBA8, ASS_PIXFMT_BGRA8 };
        float *pixels = render_format(lib, renderer, formats[format], true, text, NULL, NULL);
        float *original = render_event(lib, renderer, true, plain, NULL, NULL);
        double error = 0, max = 0;
        for (int i = 0; i < N_COMPONENTS; i++) {
            double val = original[i] * (i % 4 < 3 ? factor[i % 4] : 1);
            error = fmax(error, fabs(pixels[i] - val));
            max = fmax(max, original[i]);
        }
        CHECK(max > 0.3);
        if (error > (format ? 0.51 : 0.02) / 255) {
            printf("%s:%d: '%s', format %d: error of %.3f/255\n", __FILE__, line, text, format, 255 * error);
            failures++;
        }
        free(pixels);
        free(original);
    }
}

#define CHECK_TINT(text, plain, ...) \
    check_tint(__LINE__, lib, renderer, text, plain, (const double[3]) { __VA_ARGS__ })

static void test_tint(ASS_Library *lib, ASS_Renderer *renderer)
{
    float *glyphs = render_event(lib, renderer, true, FACE BUBBLE, NULL, NULL);
    double max = 0;
    for (int i = 0; i < N_COMPONENTS; i++)
        max = fmax(max, glyphs[i]);
    free(glyphs);
    if (!max)
        return;     // already mentioned by test_color_glyphs

    // This is BGR
#define TINT "\\mul&H336699&"
#define TINT_RGB 0x99 / 255., 0x66 / 255., 0x33 / 255.
    CHECK_TINT("{" TINT "}" FACE BUBBLE, FACE BUBBLE, TINT_RGB);
    CHECK_TINT("{" TINT "\\blur2}" FACE BUBBLE, "{\\blur2}" FACE BUBBLE, TINT_RGB);
    CHECK_TINT("{" TINT "\\alpha&H60&}" FACE BUBBLE, "{\\alpha&H60&}" FACE BUBBLE, TINT_RGB);
    CHECK_TINT("{" TINT "\\kf80}" FACE BUBBLE, "{\\kf80}" FACE BUBBLE, TINT_RGB);
    CHECK_TINT("{" TINT "\\clip(m 30 0 l 150 0 90 180)}" FACE BUBBLE,
               "{\\clip(m 30 0 l 150 0 90 180)}" FACE BUBBLE, TINT_RGB);
    CHECK_TINT("{" TINT "\\1c&H00FF00&}" FACE BUBBLE, FACE BUBBLE, TINT_RGB);
    CHECK_TINT("{\\mul&H000000&}" FACE BUBBLE, FACE BUBBLE, 0, 0, 0);

    static const struct {
        const char *tags;
        double factor[3];
        int n_invalid;
    } tests[] = {
        // Default
        { "\\mul&HFFFFFF&",               { 1, 1, 1 } },
        { "\\mul",                        { 1, 1, 1 } },
        { TINT "\\mul",                   { 1, 1, 1 } },
        { TINT "\\r\\fs100\\fnTest CBDT", { 1, 1, 1 } },
        // Valid
        { "\\mul336699",                  { TINT_RGB } },
        { "\\mul&h336699",                { TINT_RGB } },
        { "\\mul(&H336699&)",             { TINT_RGB } },
        { "\\mul&H000000&" TINT,          { TINT_RGB } },
        // Animated until the end of the event, which is rendered in the middle
        { "\\t(0,1000,\\mul&H000000&)",   { 0.5, 0.5, 0.5 } },
        { "\\t(0,1000,2,\\mul&H000000&)", { 0.75, 0.75, 0.75 } },
        { "\\t(\\mul&H0000FF&)",          { 1, 0.5, 0.5 } },
        { TINT "\\t(\\mul&HFFFFFF&)",     { (1 + 0x99 / 255.) / 2, (1 + 0x66 / 255.) / 2, (1 + 0x33 / 255.) / 2 } },
        { TINT "\\t(\\mul)",              { 1, 1, 1 } },
        // Invalid ones are ignored
        { "\\mul&H33669&",                { 1, 1, 1 }, 1 },
        { "\\mul&H00336699&",             { 1, 1, 1 }, 1 },
        { "\\mul&H336699336699&",         { 1, 1, 1 }, 1 },
        { "\\mul&H33669G&",               { 1, 1, 1 }, 1 },
        { "\\mul0x336699",                { 1, 1, 1 }, 1 },
        { "\\mul50",                      { 1, 1, 1 }, 1 },
        { "\\mul0.5",                     { 1, 1, 1 }, 1 },
        { "\\mul-1",                      { 1, 1, 1 }, 1 },
        { "\\mul&H&",                     { 1, 1, 1 }, 1 },
        { "\\multiply&H336699&",          { 1, 1, 1 }, 1 },
        { TINT "\\mul50",                 { TINT_RGB }, 1 },
        { "\\mul50" TINT "\\mul60",       { TINT_RGB }, 1 },
        { "\\t(\\mul50)",                 { 1, 1, 1 }, 1 },
        // Others with similar names
        { "\\cmul&H336699&",              { 1, 1, 1 } },
        { "\\mu&H336699&",                { 1, 1, 1 } },
        { "\\Mul&H336699&",               { 1, 1, 1 } },
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        char text[128];
        snprintf(text, sizeof(text), "{%s}" FACE BUBBLE, tests[i].tags);
        n_invalid_tags = 0;
        check_tint(__LINE__, lib, renderer, text, FACE BUBBLE, tests[i].factor);
        // Once for each track
        if (n_invalid_tags != 3 * tests[i].n_invalid) {
            printf("'%s': %d warnings\n", tests[i].tags, n_invalid_tags);
            failures++;
        }
    }

    // Only some glyphs
    float *pixels = render_event(lib, renderer, true, "{\\mul&H000000&}" FACE "{\\mul}" FACE, NULL, NULL);
    float *original = render_event(lib, renderer, true, FACE FACE, NULL, NULL);
    float *first = render_event(lib, renderer, true, FACE, NULL, NULL);
    int n_black = 0, n_same = 0;
    for (int i = 0; i < N_COMPONENTS; i += 4) {
        CHECK(pixels[i + 3] == original[i + 3]);
        const bool black = first[i + 3] != 0;
        for (int j = 0; j < 3; j++)
            CHECK(pixels[i + j] == (black ? 0 : original[i + j]));
        n_black += black && original[i];
        n_same += !black && original[i];
    }
    CHECK(n_black > 1000 && n_same > 1000);
    free(pixels);
    free(original);
    free(first);

    // Text, borders and shadows don't change
    static const char *const styled[] = {
        "Text", "{\\bord4\\3c&H20FF80&\\shad6\\4c&HFF4000&\\4a&H00&}A" FACE "B",
        ("{\\bord3\\blur3\\3c&HFFFFFF&}" BUBBLE),
    };
    for (size_t i = 0; i < sizeof(styled) / sizeof(styled[0]); i++) {
        static const char *const factors[] = { "000000", "FFFFFF", "336699" };
        float *res[4];
        for (int j = 0; j < 4; j++) {
            char text[160];
            snprintf(text, sizeof(text), j < 3 ? "{\\mul&H%s&}%s" : "%s%s", j < 3 ? factors[j] : "", styled[i]);
            res[j] = render_event(lib, renderer, true, text, NULL, NULL);
        }
        double error = 0, inherent = 0, other = 0;
        for (int j = 0; j < N_COMPONENTS; j++) {
            const double rgb[4] = { TINT_RGB, 1 };
            double own = res[1][j] - res[0][j];     // color of glyphs
            error = fmax(error, fabs(res[0][j] + own * rgb[j % 4] - res[2][j]));
            inherent = fmax(inherent, own);
            if (j % 4 != 3)
                other = fmax(other, res[0][j]);
            CHECK(res[1][j] == res[3][j]);
        }
        CHECK(other > 0.5 && (i ? inherent > 0.3 : !inherent));
        if (error > 0.05 / 255) {
            printf("tint of '%s': error of %.3f/255\n", styled[i], 255 * error);
            failures++;
        }
        for (int j = 0; j < 4; j++)
            free(res[j]);
    }

    // The function for converting colors isn't linear, so the order matters
    pixels = render_event(lib, renderer, true, "{" TINT "}" FACE BUBBLE, convert_pq, NULL);
    original = render_event(lib, renderer, true, FACE BUBBLE, NULL, NULL);
    double error = 0, wrong_order = 0;
    for (int i = 0; i < N_COMPONENTS; i += 4) {
        const double alpha = original[i + 3], factor[3] = { TINT_RGB };
        if (!alpha)
            continue;
        float before[3], after[3];
        for (int j = 0; j < 3; j++) {
            after[j] = original[i + j] / alpha;
            before[j] = after[j] * factor[j];
        }
        convert_pq(before, ASS_COLOR_FONT, ASS_ROLE_DIALOGUE, NULL);
        convert_pq(after, ASS_COLOR_FONT, ASS_ROLE_DIALOGUE, NULL);
        for (int j = 0; j < 3; j++) {
            error = fmax(error, fabs(pixels[i + j] - alpha * before[j]));
            wrong_order = fmax(wrong_order, fabs(alpha * (after[j] * factor[j] - before[j])));
        }
    }
    CHECK(wrong_order > 20 / 255.);
    if (error > 0.25 / 255) {
        printf("tint converted to PQ: error of %.3f/255\n", 255 * error);
        failures++;
    }
    free(pixels);
    free(original);

    // Different factors in the same frame don't affect each other
    static const char *const different[] = { "336699", "000000", "FFFFFF", "0000FF" };
    enum { N_DIFFERENT = sizeof(different) / sizeof(different[0]) };
    float *all = NULL, *sum = check_alloc(calloc(N_COMPONENTS, sizeof(*sum)));
    for (int i = 0; i <= N_DIFFERENT; i++) {
        // Only one of the glyphs is visible, and all of them at the end
        char text[200] = "{\\fscx50\\fscy50}";
        for (int j = 0; j < N_DIFFERENT; j++) {
            size_t len = strlen(text);
            snprintf(text + len, sizeof(text) - len, "{\\alpha&H%s&\\mul&H%s&}" FACE,
                     i == j || i == N_DIFFERENT ? "00" : "FF", different[j]);
        }
        all = render_event(lib, renderer, true, text, convert_pq, NULL);
        if (i == N_DIFFERENT)
            break;
        for (int j = 0; j < N_COMPONENTS; j++)
            sum[j] += all[j];
        free(all);
    }
    CHECK(!memcmp(all, sum, N_COMPONENTS * sizeof(*sum)));
    free(all);
    free(sum);

    // Without color glyphs, it's an unknown tag like in all other renderers
    ASS_Track *tinted = create_track(lib, ROLE_EVENT("00", "01", "{\\an7\\mul50}A{" TINT "}V{\\t(\\mul&H000000&)}A"));
    ASS_Track *plain = create_track(lib, ROLE_EVENT("00", "01", "{\\an7}AVA"));
    ASS_Renderer *other = check_alloc(ass_renderer_init(lib));
    ass_set_storage_size(other, WIDTH, HEIGHT);
    ass_set_frame_size(other, WIDTH, HEIGHT);
    ass_set_fonts(other, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    n_invalid_tags = 0;
    CHECK(equal_images(ass_render_frame(renderer, tinted, 500, NULL), ass_render_frame(other, plain, 500, NULL)));
    CHECK(!n_invalid_tags);
    ass_renderer_done(other);
    ass_free_track(plain);
    ass_free_track(tinted);

    // Changes only matter for glyphs with colors
    static const struct {
        const char *text;
        int change;
    } changes[] = {
        { "{\\fnTest CBDT\\t(\\mul&H000000&)}" FACE, 2 },
        { "{\\fnTest CBDT" TINT "}" FACE, 0 },
        { "{\\t(\\mul&H000000&)}Text", 0 },
    };
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA8));
    for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); i++) {
        char event[160];
        snprintf(event, sizeof(event), ROLE_EVENT("00", "01", "%s"), changes[i].text);
        ASS_Track *track = create_track(lib, event);
        CHECK(!ass_track_set_feature(track, ASS_FEATURE_COLOR_GLYPHS, 1));
        const ASS_Frame *a = check_alloc((void *) ass_compositor_render(comp, track, 200, NULL));
        int change = -1;
        const ASS_Frame *b = check_alloc((void *) ass_compositor_render(comp, track, 700, &change));
        CHECK(a->regions && b->regions && change == changes[i].change);
        CHECK((a->regions->id == b->regions->id) == !changes[i].change);
        ass_frame_unref(a);
        ass_frame_unref(b);
        ass_free_track(track);
    }
    ass_compositor_free(comp);
}

/**
 * \brief Test that output with 8 bits is the one with 16 bits, only rounded.
 */
static void test_rounding(ASS_Library *lib, ASS_Renderer *renderer)
{
    // Everything is higher than the parts blended at once
    static const char *texts[] = {
        "{\\pos(20,3)\\fs170\\bord3\\shad5\\alpha&H30&}" FACE BUBBLE,
        "{\\pos(20,3)\\fs170\\clip(m 30 0 l 200 90 30 180)}" FACE BUBBLE,
        "{\\pos(20,3)\\fs170\\iclip(m 30 9 l 200 90 30 170)\\blur4}" FACE BUBBLE,
        "{\\pos(20,3)\\fs170\\clip(20,63,300,130)}" FACE BUBBLE,
        "{\\pos(20,3)\\fs170}" FACE "{\\p1\\1a&H90&}m 0 0 l 90 0 40 170 0 90",
    };
    static const ASS_PixelFormat formats[] = {
        ASS_PIXFMT_RGBA16, ASS_PIXFMT_RGBA8, ASS_PIXFMT_BGRA8,
    };
    for (size_t i = 0; i < 2 * sizeof(texts) / sizeof(texts[0]); i++) {
        const char *text = texts[i / 2];
        int n_calls[2] = {0};
        float *res[3];
        for (int j = 0; j < 3; j++)
            res[j] = render_format(lib, renderer, formats[j], true, text,
                                   i % 2 ? convert_by_source : NULL, n_calls);
        int n_wrong = 0;
        for (int j = 0; j < N_COMPONENTS; j++) {
            float expected = floorf(res[0][j] * 255 + 0.5f) / 255.0f;
            n_wrong += res[1][j] != expected || res[2][j] != expected;
        }
        if (n_wrong) {
            printf("%s: %d components aren't rounded correctly\n", text, n_wrong);
            failures++;
        }
        for (int j = 0; j < 3; j++)
            free(res[j]);
    }
}

/**
 * \brief Test that \mul doesn't affect parts of glyphs using the color of the text.
 */
static void test_tint_text_color(ASS_Library *lib, ASS_Renderer *renderer)
{
    // Black and white text, without and with \mul
    static const char *const tags[] = {
        "\\1c&H000000&", "\\1c&HFFFFFF&", "\\1c&H000000&\\mul&H000000&", "\\1c&HFFFFFF&\\mul&H000000&",
    };
    float *res[4];
    for (int i = 0; i < 4; i++) {
        char text[128];
        snprintf(text, sizeof(text), "{\\fnTest COLR%s}" FACE, tags[i]);
        res[i] = render_event(lib, renderer, true, text, NULL, NULL);
    }
    double error = 0, max_font = 0, max_text = 0;
    for (int i = 0; i < N_COMPONENTS; i++) {
        if (i % 4 == 3) {
            CHECK(res[0][i] == res[2][i] && res[1][i] == res[3][i]);
            continue;
        }
        const double text = res[1][i] - res[0][i];
        max_font = fmax(max_font, res[0][i]);
        max_text = fmax(max_text, text);
        error = fmax(error, fmax(res[2][i], fabs(res[3][i] - text)));
    }
    for (int i = 0; i < 4; i++)
        free(res[i]);
    if (!max_font)
        return;     // already mentioned by test_text_color
    CHECK(max_font > 0.3 && max_text > 0.3);
    if (error > 0.02 / 255) {
        printf("tint changes the color of the text: error of %.3f/255\n", 255 * error);
        failures++;
    }
}

/**
 * \brief Borders must not be visible through translucent glyphs or text.
 * \param font its glyph for BUBBLE is translucent, but not everywhere the same
 */
static void test_border_below(ASS_Library *lib, ASS_Renderer *renderer, const char *font)
{
    static const char *const texts[] = { "}" BUBBLE, "\\1a&H80&}" BUBBLE, "\\1a&H80&}" FACE };
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        float *res[2];
        for (int j = 0; j < 2; j++) {
            char text[128];
            snprintf(text, sizeof(text), "{\\fn%s\\bord%d%s", font, 3 * j, texts[i]);
            res[j] = render_event(lib, renderer, true, text, NULL, NULL);
        }
        int n_inside = 0, n_wrong = 0;
        const int dist = 4;
        for (int y = dist; y < HEIGHT - dist; y++)
            for (int x = dist; x < WIDTH - dist; x++) {
                bool inside = true;
                for (int k = -dist; k <= dist; k++)
                    for (int l = -dist; l <= dist; l++)
                        inside &= res[0][4 * ((y + k) * WIDTH + x + l) + 3] > 0;
                size_t offs = 4 * (y * WIDTH + x);
                n_inside += inside;
                n_wrong += inside && memcmp(res[0] + offs, res[1] + offs, 4 * sizeof(float));
            }
        if (!i && !n_inside) {
            // Not supported by FreeType or HarfBuzz, other tests print a message
            free(res[0]);
            free(res[1]);
            return;
        }
        CHECK(n_inside > 1000);
        if (n_wrong) {
            printf("%s, '%s': border is visible at %d of %d pixels\n",
                   font, texts[i], n_wrong, n_inside);
            failures++;
        }
        free(res[0]);
        free(res[1]);
    }
}

/**
 * \brief Test glyphs of a COLR table, parts of which use the text color.
 * pixel = font color + text part * text color
 */
static void test_text_color(ASS_Library *lib, ASS_Renderer *renderer)
{
    static const char *texts[] = {
        FACE, "{\\bord3\\3c&H000000&\\shad4\\4c&H000000&}" FACE, "{\\blur2}" FACE,
        "{\\alpha&H60&}" FACE, "{\\frx40\\fry30\\fscx150}" FACE "A",
    };
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        float *res[3];
        static const char *colors[] = { "000000", "FFFFFF", "336699" };     // BGR
        for (int j = 0; j < 3; j++) {
            char text[128];
            snprintf(text, sizeof(text), "{\\fnTest COLR\\1c&H%s&}%s", colors[j], texts[i]);
            res[j] = render_event(lib, renderer, true, text, NULL, NULL);
        }
        double error = 0, max_font = 0, max_text = 0;
        for (int j = 0; j < N_COMPONENTS; j++) {
            double text = res[1][j] - res[0][j];
            double val = j % 4 == 3 ? 1 : (0x99 - 0x33 * (j % 4)) / 255.0;
            error = fmax(error, fabs(res[0][j] + text * val - res[2][j]));
            if (j % 4 != 3)
                max_font = fmax(max_font, res[0][j]);
            max_text = fmax(max_text, text);
        }
        for (int j = 0; j < 3; j++)
            free(res[j]);
        if (!i && !max_font) {
            printf("Glyphs from COLR are missing, HarfBuzz may be too old\n");
            return;
        }
        CHECK(max_font > 0.3);
        CHECK(max_text > 0.3);
        if (error > 0.1 / 255) {
            printf("%s: error of %.3f/255\n", texts[i], 255 * error);
            failures++;
        }
    }

    // Glyphs without colors aren't affected at all, even within the same font
    float *enabled  = render_event(lib, renderer, true,  "{\\fnTest COLR\\b1\\bord2}A", NULL, NULL);
    float *disabled = render_event(lib, renderer, false, "{\\fnTest COLR\\b1\\bord2}A", NULL, NULL);
    CHECK(!memcmp(enabled, disabled, N_COMPONENTS * sizeof(*enabled)));
    free(enabled);
    free(disabled);

    // If a font only has colors for some of its emoji, use another one for the rest
    static const char *pairs[][2] = {
        { "{\\fnTest COLR}" STAR SELECTOR, "{\\fnTest CBDT}" STAR SELECTOR },
        // Glyphs for parts of sequences don't need colors
        { "{\\fnTest COLR}" "1" SELECTOR KEYCAP, "{\\fnTest COLR}" HEART SELECTOR },
        // Sequences have to use a single font
        { "{\\fnTest COLR}" STAR SKIN_TONE, "{\\fnTest CBDT}" STAR SKIN_TONE },
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        float *a = render_event(lib, renderer, true, pairs[i][0], NULL, NULL);
        float *b = render_event(lib, renderer, true, pairs[i][1], NULL, NULL);
        if (memcmp(a, b, N_COMPONENTS * sizeof(*a))) {
            printf("wrong font for part of sequence or emoji without colors, case %d\n", (int) i);
            failures++;
        }
        free(a);
        free(b);
    }

    // The font remains usable as a regular one
    disabled = render_event(lib, renderer, false, "{\\fnTest COLR\\1c&H000000&}" FACE, NULL, NULL);
    double max_color = 0, max_alpha = 0;
    for (int i = 0; i < N_COMPONENTS; i++)
        *(i % 4 == 3 ? &max_alpha : &max_color) = fmax(i % 4 == 3 ? max_alpha : max_color, disabled[i]);
    CHECK(!max_color && max_alpha == 1);
    free(disabled);
}

/**
 * \brief Test that a gradient with a single color fills the same area as others.
 */
static void test_single_color(ASS_Library *lib, ASS_Renderer *renderer)
{
    float *cone   = render_event(lib, renderer, true, "{\\fnTest COLR}\xF0\x9F\x9F\xA1", NULL, NULL);
    float *single = render_event(lib, renderer, true, "{\\fnTest COLR}\xF0\x9F\x9F\xA4", NULL, NULL);
    // Repeats an empty range, so nothing must be drawn
    float *nothing = render_event(lib, renderer, true, "{\\fnTest COLR}\xF0\x9F\x9F\xA5", NULL, NULL);
    int n_wrong = 0, n_filled = 0, n_repeated = 0;
    for (int i = 3; i < N_COMPONENTS; i += 4) {
        n_filled += single[i] > 0;
        n_wrong += (cone[i] > 0) != (single[i] > 0);
        n_repeated += nothing[i] > 0;
    }
    CHECK(!n_repeated);
    if (!n_filled || n_wrong) {
        printf("gradient with a single color: %d pixels filled, %d wrong\n", n_filled, n_wrong);
        failures++;
    }
    free(cone);
    free(single);
    free(nothing);
}

/**
 * \brief Test glyphs which use the text color in blend modes that aren't linear.
 */
static void test_text_blending(ASS_Library *lib, ASS_Renderer *renderer)
{
    // Both glyphs consist of a disc and a bar, which partly overlap
    static const double disc[3] = { 230, 51, 77 };
    static const struct {
        const char *text;
        double color[3];        // of the bar
        bool screen;
    } tests[] = {
        { "{\\1c&H336699&}" MULTIPLY, { 0x99, 0x66, 0x33 }, false },
        { "{\\1c&HFFFFFF&}" MULTIPLY, { 0xFF, 0xFF, 0xFF }, false },
        { "{\\1c&H336699&}" SCREEN,   { 0x99, 0x66, 0x33 }, true  },
        { "{\\1c&H000000&}" SCREEN,   { 0x00, 0x00, 0x00 }, true  },
        { "{\\1c&HFF8000&\\bord3\\shad3}" SCREEN, { 0x00, 0x80, 0xFF }, true },
        // Before and after changing the color for karaoke
        { "{\\1c&H336699&\\2c&H00FF00&\\k80}A{\\k9}" MULTIPLY, { 0, 0xFF, 0 }, false },
        { "{\\1c&H336699&\\2c&H00FF00&\\k10}A{\\k9}" MULTIPLY, { 0x99, 0x66, 0x33 }, false },
        { "{\\1c&H336699&\\2c&H00FF00&\\kf80}A{\\kf9}" MULTIPLY, { 0, 0xFF, 0 }, false },
        { "{\\1c&H336699&\\2c&H00FF00&\\kf10}A{\\kf9}" MULTIPLY, { 0x99, 0x66, 0x33 }, false },
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        char text[160];
        snprintf(text, sizeof(text), "{\\fnTest COLR}%s", tests[i].text);
        float *pixels = render_event(lib, renderer, true, text, NULL, NULL);
        int n_disc = 0, n_both = 0;
        for (int j = 0; j < N_COMPONENTS; j += 4) {
            bool is_disc = true, is_both = true;
            for (int k = 0; k < 3; k++) {
                double a = disc[k] / 255, b = tests[i].color[k] / 255;
                double both = tests[i].screen ? a + b - a * b : a * b;
                is_disc &= fabs(pixels[j + k] - a) < 1.1 / 255;
                is_both &= fabs(pixels[j + k] - both) < 1.1 / 255;
            }
            n_disc += is_disc;
            n_both += is_both;
        }
        free(pixels);
        if (!i && !n_disc)
            return;     // HarfBuzz is too old, see test_text_color
        if (n_disc < 500 || n_both < 500) {
            printf("%s: %d pixels of the disc and %d of the overlap are right\n",
                   tests[i].text, n_disc, n_both);
            failures++;
        }
    }
}

static uint32_t hash_images(const ASS_Image *img)
{
    uint32_t hash = 0;
    for (; img; img = img->next)
        for (int y = 0; y < img->h; y++)
            for (int x = 0; x < img->w; x++)
                hash = 31 * hash + img->bitmap[(ptrdiff_t) y * img->stride + x];
    return hash;
}

#define TEXT(start, end, text) \
    "Dialogue: 0,0:00:" start ".00,0:00:" end ".00,Default,,0,0,0,,{\\an7\\pos(20,20)}" text "\n"

static ASS_Renderer *create_renderer(ASS_Library *lib, ASS_ShapingLevel shaper)
{
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ass_set_shaper(renderer, shaper);
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, WIDTH, HEIGHT);
    ass_set_frame_size(renderer, WIDTH, HEIGHT);
    return renderer;
}

/**
 * \brief Check that missing glyphs don't affect the ones of other characters,
 * no matter which of them is needed first.
 * The default font only has a glyph for U+0092 in a charmap which isn't Unicode,
 * and for which U+00E9 is a different glyph.
 * \param font name of the font in the script, which has neither of them
 */
static void check_missing_glyphs(ASS_Library *lib, ASS_ShapingLevel shaper, const char *font)
{
    enum { ACUTE, CONTROL, NONE, BOTH, AFTER_CONTROL, N_EVENTS };
    static const char events[] =
        TEXT("00", "01", "\xC3\xA9")                // U+00E9
        TEXT("01", "02", "\xC2\x92")                // U+0092
        TEXT("02", "03", "\xEE\x80\x80")            // U+E000, not in any charmap
        TEXT("03", "04", "\xC2\x92\xC3\xA9")
        TEXT("04", "05", "{\\1a&HFF&}\xC2\x92{\\1a&H00&}\xC3\xA9");
    ASS_Track *track = create_track(lib, events);
    ASS_Style *style = track->styles + track->n_styles - 1;
    free(style->FontName);
    style->FontName = check_alloc(malloc(strlen(font) + 1));
    strcpy(style->FontName, font);

    uint32_t expected[N_EVENTS];
    for (int i = 0; i < N_EVENTS; i++) {
        ASS_Renderer *renderer = create_renderer(lib, shaper);
        expected[i] = hash_images(ass_render_frame(renderer, track, 1000 * i, NULL));
        CHECK(expected[i]);
        ass_renderer_done(renderer);
    }
    CHECK(expected[CONTROL] != expected[ACUTE]);
    CHECK(expected[CONTROL] != expected[NONE]);     // not just a box
    // The width of the first glyph is a whole number of pixels
    CHECK(expected[AFTER_CONTROL] == expected[ACUTE]);

    for (int first = 0; first < N_EVENTS; first++) {
        ASS_Renderer *renderer = create_renderer(lib, shaper);
        for (int i = 0; i < 2 * N_EVENTS; i++) {
            int event = (first + i) % N_EVENTS;
            if (hash_images(ass_render_frame(renderer, track, 1000 * event, NULL)) != expected[event]) {
                printf("font '%s', shaper %d: event %d is wrong if %d is first\n",
                       font, (int) shaper, event, first);
                failures++;
            }
            // Fonts must not be loaded again
            int change = -1;
            ass_render_frame(renderer, track, 1000 * event + 500, &change);
            CHECK(!change);
        }
        ass_renderer_done(renderer);
    }
    ass_free_track(track);
}

static void test_missing_glyphs(const char *dir)
{
    // Don't use additional fonts for other tests
    ASS_Library *lib = check_alloc(ass_library_init());
    ass_set_message_cb(lib, msg_callback, NULL);
    CHECK(add_font(lib, dir, "color/text.ttf"));
    check_missing_glyphs(lib, ASS_SHAPING_SIMPLE, "Unavailable");
    check_missing_glyphs(lib, ASS_SHAPING_COMPLEX, "Unavailable");
    check_missing_glyphs(lib, ASS_SHAPING_SIMPLE, "Test Text");
    check_missing_glyphs(lib, ASS_SHAPING_COMPLEX, "Test Text");
    ass_library_done(lib);
}

static void test_box_type(ASS_Library *lib, ASS_Renderer *renderer)
{
    ASS_Track *track = create_track(lib, TEXT("00", "01", "A"));
    track->styles[track->n_styles - 1].BorderStyle = 4;
    const ASS_Image *img = ass_render_frame(renderer, track, 0, NULL);
    CHECK(img && img->type == IMAGE_TYPE_SHADOW);
    CHECK(img && img->next && img->next->type == IMAGE_TYPE_CHARACTER);
    ass_free_track(track);
}

/**
 * \brief Test drawings without any points, which must not affect other text.
 * Their size can't be calculated, which is only noticed by sanitizers.
 */
static void test_empty_drawings(ASS_Library *lib, ASS_Renderer *renderer)
{
    static const char *const drawings[] = { "m", "x", "l 5", "m 3", "b 1 2 3", "p c", "0 0" };
    ASS_Renderer *other = create_renderer(lib, ASS_SHAPING_COMPLEX);
    ASS_Track *plain = create_track(lib, ROLE_EVENT("00", "01", "{\\an7}AB"));
    const ASS_Image *expected = ass_render_frame(other, plain, 0, NULL);
    CHECK(expected);
    for (size_t i = 0; i < sizeof(drawings) / sizeof(drawings[0]); i++) {
        char event[128];
        snprintf(event, sizeof(event), ROLE_EVENT("00", "01", "{\\an7\\p1}%s{\\p0}AB"), drawings[i]);
        ASS_Track *track = create_track(lib, event);
        if (!equal_images(ass_render_frame(renderer, track, 0, NULL), expected)) {
            printf("wrong images with the drawing '%s'\n", drawings[i]);
            failures++;
        }
        ass_free_track(track);
    }
    ass_free_track(plain);
    ass_renderer_done(other);
}

/**
 * \brief Memory of old frames is reused, which must not be visible.
 */
static void test_reused_memory(ASS_Library *lib, ASS_Renderer *renderer, ASS_PixelFormat format)
{
    enum { N_FRAMES = 60, N_HELD = 4 };
    // One region changes its size, one only its color, one never changes, and
    // one only exists for some time
    ASS_Track *track = create_track(lib,
        EVENT("00", "02", "\\t(0,1000,\\fscx20\\fscy250)\\t(1000,2000,\\fscx300\\fscy40)" TOP_BOX)
        EVENT("00", "03", "\\t(\\1c&H00FF00&\\1a&HC0&)" BOTTOM_BOX)
        EVENT("00", "03", "\\pos(200,120)}m 0 0 l 90 0 90 30 0 30")
        EVENT("01", "02", "\\move(200,20,220,40)}m 0 0 l 60 0 0 40"));
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, format));
    const ASS_Frame *held[N_HELD] = {0};
    float *expected[N_HELD] = {0};
    for (int i = 0; i < N_FRAMES + N_HELD; i++) {
        // Hold some frames for a while, and none at all in between
        int pos = i % N_HELD;
        if (held[pos]) {
            float *pixels = flatten(held[pos]);
            CHECK(!memcmp(pixels, expected[pos], N_COMPONENTS * sizeof(*pixels)));
            free(pixels);
            free(expected[pos]);
            ass_frame_unref(held[pos]);
            held[pos] = NULL;
        }
        if (i >= N_FRAMES)
            continue;

        ASS_Compositor *fresh = check_alloc(ass_compositor_new(renderer, format));
        const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(fresh, track, 55 * i, NULL));
        float *pixels = flatten(frame);
        ass_frame_unref(frame);
        ass_compositor_free(fresh);

        frame = check_alloc((void *) ass_compositor_render(comp, track, 55 * i, NULL));
        float *result = flatten(frame);
        CHECK(!memcmp(pixels, result, N_COMPONENTS * sizeof(*pixels)));
        free(result);
        if (i / 10 % 2) {
            held[pos] = frame;
            expected[pos] = pixels;
        } else {
            free(pixels);
            ass_frame_unref(frame);
        }
    }
    ass_compositor_free(comp);
    ass_free_track(track);
}

/**
 * \brief Test clipping of color glyphs within a frame of the maximum width.
 */
static void test_huge_frame(ASS_Library *lib, const char *font)
{
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, INT_MAX, 1);
    ass_set_frame_size(renderer, INT_MAX, 1);
    ass_set_pixel_aspect(renderer, 1);
    static const struct {
        const char *tags;
        bool visible;
    } tests[] = {
        // Larger than the frame. Most of it is on the left, so clipping needs
        // more than the width.
        { "\\pos(-110000,0)\\fscx20000000\\fscy1500000", true },
        // Smaller, and completely or partly on the left
        { "\\pos(-1000,0)\\fscx20000\\fscy1000", false },
        { "\\pos(-100,0)\\fscx20000\\fscy1000", true },
        { "\\pos(-100,0)\\fscx20000\\fscy1000\\clip(2147483647,0,2147483647,100)", false },
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        char script[1024];
        int size = snprintf(script, sizeof(script),
            "[Script Info]\n"
            "ScriptType: v4.00+\n"
            "PlayResX: 2147483647\n"
            "PlayResY: 100\n"
            "[V4+ Styles]\n"
            "Format: Name, Fontname, Fontsize\n"
            "Style: Default,Test CBDT,100\n"
            "[Events]\n"
            "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:00.00,0:00:01.00,Default,,0,0,0,,{\\an7%s}" FACE "\n", tests[i].tags);
        ASS_Track *track = check_alloc(ass_read_memory(lib, script, size, NULL));
        ass_track_set_feature(track, ASS_FEATURE_COLOR_GLYPHS, 1);
        if (!!ass_render_frame(renderer, track, 0, NULL) != tests[i].visible) {
            printf("huge frame: '%s' is%s visible\n", tests[i].tags, tests[i].visible ? " not" : "");
            failures++;
        }
        ass_free_track(track);
    }
    ass_renderer_done(renderer);
}

int main(int argc, char *argv[])
{
    if (argc > 2) {
        printf("Usage: %s [<font-directory>]\n", argv[0]);
        return 1;
    }

    // Automake doesn't support arguments, but sets srcdir
    char path[3072];
    char *font = font_path;
    const char *dir = argv[1];
    if (!dir) {
        const char *srcdir = getenv("srcdir");
        snprintf(path, sizeof(path), "%s/compare/test", srcdir ? srcdir : ".");
        dir = path;
    }
    snprintf(font, sizeof(font_path), "%s/font1.ttf", dir);
    FILE *fp = fopen(font, "rb");
    if (!fp) {
        printf("Cannot open font '%s', skipping test\n", font);
        return EXIT_SKIPPED;
    }
    fclose(fp);

    ass_frame_unref(NULL);
    CHECK(!ass_frame_ref(NULL));
    ass_compositor_free(NULL);
    CHECK(!ass_compositor_new(NULL, ASS_PIXFMT_RGBA8));

    ASS_Library *lib = check_alloc(ass_library_init());
    ass_set_message_cb(lib, msg_callback, NULL);
    bool has_color_font = add_font(lib, dir, "color/cbdt.ttf");
    bool has_colr_font = add_font(lib, dir, "colr/colr.ttf");
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, WIDTH, HEIGHT);
    ass_set_frame_size(renderer, WIDTH, HEIGHT);
    CHECK(!ass_compositor_new(renderer, (ASS_PixelFormat) 99));

    test_missing_glyphs(dir);
    test_box_type(lib, renderer);
    test_empty_drawings(lib, renderer);
    test_pixels(lib, renderer);
    test_regions(lib, renderer);
    test_role_tags(lib, renderer);
    test_roles(lib, renderer);
    test_role_limits(lib, renderer);
    test_role_changes(lib, renderer);
    test_changes(lib, renderer);
    test_shared_renderer(lib, renderer);
    test_failures(lib, font);
    test_reused_memory(lib, renderer, ASS_PIXFMT_RGBA8);
    test_reused_memory(lib, renderer, ASS_PIXFMT_RGBA16);
    if (has_color_font) {
        test_color_glyphs(lib, renderer);
        // Everything cached belongs to the old fonts
        ass_set_fonts(renderer, font, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
        if (test_color_glyphs(lib, renderer))
            test_huge_frame(lib, font);
        test_border_below(lib, renderer, "Test CBDT");
        test_rounding(lib, renderer);
        test_tint(lib, renderer);
        test_role_colors(lib, renderer);
    }

    if (has_colr_font) {
        test_text_color(lib, renderer);
        test_single_color(lib, renderer);
        test_border_below(lib, renderer, "Test COLR");
        test_text_blending(lib, renderer);
        test_tint_text_color(lib, renderer);
    }

    // Frames can outlive everything else
    ASS_Track *track = create_track(lib, EVENT("00", "01", TOP_BOX));
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA8));
    const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, 0, NULL));
    CHECK(ass_frame_ref(frame) == frame);
    ass_frame_unref(frame);
    ass_compositor_free(comp);
    ass_free_track(track);
    ass_renderer_done(renderer);
    ass_library_done(lib);
    float *pixels = flatten(frame);
    size_t center = 4 * (25 * WIDTH + 50);
    CHECK(pixels[center + 3] == 1);
    free(pixels);
    ass_frame_unref(frame);

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("All checks passed\n");
    return 0;
}
