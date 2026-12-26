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
 * Tests of ass_track_color_to_sdr and ass_set_hdr_to_sdr
 */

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
    vprintf(fmt, va);
    printf("\n");
}

static ASS_Library *lib;
static char font_path[4096];

typedef struct {
    float c[3];
} Color;

static Color convert(ASS_TransferFunction transfer, ASS_ColorPrimaries primaries,
                     double white, double peak, float r, float g, float b)
{
    ASS_Track track = {
        .TransferFunction = transfer,
        .ColorPrimaries = primaries,
        .ReferenceWhite = white,
        .PeakLuminance = peak,
    };
    Color color = { { r, g, b } };
    ass_track_color_to_sdr(&track, color.c);
    return color;
}

static bool same_color(Color a, Color b)
{
    return !memcmp(&a, &b, sizeof(a));
}

/**
 * \brief Compare with results of libplacebo, without its gamut mapping.
 * Those for very dark white are calculated separately, as libplacebo makes dark colors black.
 */
static void test_values(void)
{
    static const ASS_TransferFunction transfers[] = { ASS_TRANSFER_PQ, ASS_TRANSFER_HLG };
    enum { PQ, HLG };
    static const struct {
        int transfer;
        ASS_ColorPrimaries primaries;
        double white, peak;
        float in[3];
        int out[3];
    } tests[] = {
        // 203 and 1000 cd/m^2
        { PQ, ASS_PRIMARIES_BT2020, 203, 1000, { 0.5807f, 0.5807f, 0.5807f }, { 212, 212, 212 } },
        { PQ, ASS_PRIMARIES_BT2020, 203, 1000, { 0.7518f, 0.7518f, 0.7518f }, { 255, 255, 255 } },
        { PQ, ASS_PRIMARIES_BT2020, 203, 1000, { 0.45f, 0.40f, 0.38f }, { 158, 105, 97 } },
        { PQ, ASS_PRIMARIES_BT2020, 203, 1000, { 0.50f, 0.45f, 0.40f }, { 190, 130, 100 } },
        { PQ, ASS_PRIMARIES_BT2020, 203, 1000, { 0.40f, 0.20f, 0.20f }, { 139, 0, 24 } },
        { PQ, ASS_PRIMARIES_BT2020, 203, 1000, { 0.25f, 0.30f, 0.72f }, { 0, 18, 255 } },
        // 203 and 10000 cd/m^2
        { PQ, ASS_PRIMARIES_BT2020, 203, 10000, { 0.5807f, 0.5807f, 0.5807f }, { 161, 161, 161 } },
        { PQ, ASS_PRIMARIES_BT2020, 203, 10000, { 0.45f, 0.40f, 0.38f }, { 125, 83, 76 } },
        { PQ, ASS_PRIMARIES_BT2020, 203, 10000, { 0.25f, 0.30f, 0.72f }, { 0, 12, 219 } },
        // Very dark white
        { PQ, ASS_PRIMARIES_BT2020, 48, 10000, { 0.40f, 0.35f, 0.30f }, { 141, 91, 66 } },
        { PQ, ASS_PRIMARIES_BT2020, 1, 10000, { 0.10f, 0.09f, 0.05f }, { 60, 46, 14 } },
        { PQ, ASS_PRIMARIES_BT2020, 1, 10000, { 0.5807f, 0.50f, 0.40f }, { 255, 151, 86 } },
        // Every component depends on the luminance of all
        { HLG, ASS_PRIMARIES_BT2020, 203, 1000, { 0.75f, 0.75f, 0.75f }, { 212, 212, 212 } },
        { HLG, ASS_PRIMARIES_BT2020, 203, 1000, { 0.75f, 0.10f, 0.10f }, { 249, 0, 0 } },
        { HLG, ASS_PRIMARIES_BT2020, 203, 1000, { 0.10f, 0.75f, 0.20f }, { 0, 220, 0 } },
        { HLG, ASS_PRIMARIES_BT2020, 203, 1000, { 0.20f, 0.10f, 0.75f }, { 5, 0, 196 } },
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(*tests); i++) {
        Color res = convert(transfers[tests[i].transfer], tests[i].primaries, tests[i].white,
                            tests[i].peak, tests[i].in[0], tests[i].in[1], tests[i].in[2]);
        for (int k = 0; k < 3; k++) {
            if (lrintf(res.c[k] * 255) == tests[i].out[k])
                continue;
            printf("color %d, component %d: %f instead of %d\n",
                   (int) i, k, res.c[k] * 255, tests[i].out[k]);
            failures++;
        }
    }
}

static void test_arguments(void)
{
    static const ASS_TransferFunction hdr[] = { ASS_TRANSFER_PQ, ASS_TRANSFER_HLG };
    const float r = 0.6f, g = 0.3f, b = 0.4f;
    const Color in = { { r, g, b } };

    ASS_Track track = { .TransferFunction = ASS_TRANSFER_PQ };
    Color color = in;
    ass_track_color_to_sdr(NULL, color.c);
    CHECK(same_color(color, in));
    ass_track_color_to_sdr(&track, NULL);
    ass_track_color_to_sdr(NULL, NULL);

    // Not even clamped
    for (int t = ASS_TRANSFER_DEFAULT; t <= ASS_TRANSFER_LINEAR + 1; t++) {
        if (t == ASS_TRANSFER_PQ || t == ASS_TRANSFER_HLG)
            continue;
        color = convert(t, ASS_PRIMARIES_BT2020, 100, 600, 1.5f, -0.5f, 0.25f);
        CHECK(color.c[0] == 1.5f && color.c[1] == -0.5f && color.c[2] == 0.25f);
    }

    for (int i = 0; i < 2; i++) {
        const ASS_TransferFunction t = hdr[i];
        const ASS_ColorPrimaries p = ASS_PRIMARIES_BT2020;
        const Color ref = convert(t, p, 203, 1000, r, g, b);
        CHECK(!same_color(ref, in));

        // Defaults
        CHECK(same_color(convert(t, ASS_PRIMARIES_DEFAULT, 0, 0, r, g, b), ref));
        CHECK(same_color(convert(t, ASS_PRIMARIES_UNKNOWN, -1, -1, r, g, b), ref));
        CHECK(same_color(convert(t, 100, NAN, NAN, r, g, b), ref));
        for (int k = ASS_PRIMARIES_BT709; k <= ASS_PRIMARIES_BT601_625; k++)
            CHECK((k == ASS_PRIMARIES_BT2020) == same_color(convert(t, k, 0, 0, r, g, b), ref));

        // Limits
        CHECK(same_color(convert(t, p, 0.001, 0, r, g, b), convert(t, p, 1, 0, r, g, b)));
        CHECK(same_color(convert(t, p, 1e9, 0, r, g, b), convert(t, p, 10000, 0, r, g, b)));
        CHECK(same_color(convert(t, p, INFINITY, 0, r, g, b), convert(t, p, 10000, 0, r, g, b)));
        CHECK(same_color(convert(t, p, 0, INFINITY, r, g, b), convert(t, p, 0, 10000, r, g, b)));
        CHECK(same_color(convert(t, p, 0, 0, 2, -1, NAN), convert(t, p, 0, 0, 1, 0, 0)));
        CHECK(same_color(convert(t, p, 0, 0, INFINITY, -INFINITY, 0.5f),
                         convert(t, p, 0, 0, 1, 0, 0.5f)));

        // The peak is at least white, and nothing is compressed then
        CHECK(same_color(convert(t, p, 300, 299, r, g, b), convert(t, p, 300, 300, r, g, b)));
        CHECK(same_color(convert(t, p, 300, 0.001, r, g, b), convert(t, p, 300, 300, r, g, b)));
    }

    // 100 of 200 cd/m^2 are half of the light, so 188 in sRGB
    color = convert(ASS_TRANSFER_PQ, ASS_PRIMARIES_BT709, 200, 200, 0.50808f, 0.50808f, 0.50808f);
    CHECK(lrintf(color.c[0] * 255) == 188);
}

/**
 * \brief Results are always valid, brighter input never gets darker, and only black
 * gets black.
 */
static void test_curve(void)
{
    static const double lum[] = { 0.5, 1, 3, 10, 48, 100, 203, 400, 1000, 4000, 10000 };
    const int n = sizeof(lum) / sizeof(*lum);
    for (int i = 0; i < 2 * n * n; i++) {
        const ASS_TransferFunction t = i % 2 ? ASS_TRANSFER_HLG : ASS_TRANSFER_PQ;
        const double white = lum[i / 2 % n], peak = lum[i / 2 / n];
        float last = -1;
        bool valid = true;
        for (int k = 0; k <= 400; k++) {
            const float val = k / 400.f;
            const float grey = convert(t, ASS_PRIMARIES_BT2020, white, peak, val, val, val).c[1];
            valid &= grey >= 0 && grey <= 1 && grey >= last - 1e-6f && !k == !grey;
            last = grey;

            const Color color = convert(t, ASS_PRIMARIES_BT2020, white, peak, val, 1 - val, 0.3f);
            for (int c = 0; c < 3; c++)
                valid &= color.c[c] >= 0 && color.c[c] <= 1;
        }
        // The peak becomes white. HLG has at most 1000 cd/m^2.
        if (t == ASS_TRANSFER_PQ || (peak <= 1000 && white <= 1000))
            valid &= last > 0.9999f;
        if (!valid) {
            printf("transfer %d, white %g, peak %g: wrong curve\n", t, white, peak);
            failures++;
        }
    }
}

static float luminance_to_pq(double val)
{
    double x = pow(val / 10000, 2610 / 16384.);
    return pow((3424 / 4096. + 2413 / 128. * x) / (1 + 2392 / 128. * x), 2523 / 32.);
}

/**
 * \brief Only the peak becomes white, even if white is extremely dark compared to it.
 * All components of a color get brighter until then, not only the largest one.
 */
static void test_dark_white(void)
{
    static const double lum[][2] = {
        { 1, 10000 }, { 1, 1000 }, { 1, 100 }, { 5, 10000 }, { 10, 10000 }, { 14, 10000 },
        { 16, 10000 }, { 48, 10000 }, { 203, 1000 }, { 203, 10000 },
    };
    for (size_t i = 0; i < sizeof(lum) / sizeof(*lum); i++) {
        const double white = lum[i][0], peak = lum[i][1];
        Color last = { { -1, -1, -1 } };
        bool valid = true;
        for (int k = 0; k <= 50; k++) {
            // The same hue, with primaries for which it isn't converted
            const double val = peak * pow(k / 50., 3);
            Color color = convert(ASS_TRANSFER_PQ, ASS_PRIMARIES_BT709, white, peak,
                                  luminance_to_pq(val), luminance_to_pq(val / 2),
                                  luminance_to_pq(val / 10));
            for (int c = 0; c < 3; c++)
                valid &= color.c[c] > last.c[c];
            valid &= k == 50 ? color.c[0] > 0.9999f : color.c[0] < 1;
            last = color;
        }
        if (!valid) {
            printf("white %g, peak %g: not all colors get brighter\n", white, peak);
            failures++;
        }
    }
}

#define HDR "Transfer Function: PQ\n"

#define LINE(style, text) \
    "Dialogue: 0,0:00:00.00,0:00:10.00," style ",,0,0,0,," text "\n"

static ASS_Track *create_track(const char *headers, const char *events)
{
    static const char start[] =
        "[Script Info]\n"
        "ScriptType: v4.00+\n"
        "PlayResX: 320\n"
        "PlayResY: 180\n";
    static const char styles[] =
        "[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, "
        "BackColour, BorderStyle, Outline, Shadow, Alignment\n"
        "Style: Default,Font,40,&H0060A0B0,&H00705030,&H00304050,&H40203028,1,3,4,5\n"
        "Style: Box,Font,40,&H0060A0B0,&H00705030,&H00304050,&H40203028,4,3,4,5\n"
        "[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    size_t size = sizeof(start) + strlen(headers) + sizeof(styles) + strlen(events);
    char *buf = check_alloc(calloc(1, size));
    snprintf(buf, size, "%s%s%s%s", start, headers, styles, events);
    ASS_Track *track = check_alloc(ass_read_memory(lib, buf, strlen(buf), NULL));
    free(buf);
    return track;
}

static ASS_Renderer *create_renderer(void)
{
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, 320, 180);
    ass_set_frame_size(renderer, 320, 180);
    return renderer;
}

/**
 * \brief Colors of all images. Everything else has to be the same.
 */
static int get_colors(uint32_t *colors, int max, const ASS_Image *img)
{
    int n = 0;
    for (; img && n < max; img = img->next)
        colors[n++] = img->color;
    CHECK(!img);
    return n;
}

static uint32_t convert_color(const ASS_Track *track, uint32_t color)
{
    float rgb[3];
    for (int i = 0; i < 3; i++)
        rgb[i] = (color >> (24 - 8 * i) & 0xFF) / 255.f;
    ass_track_color_to_sdr(track, rgb);
    color &= 0xFF;
    for (int i = 0; i < 3; i++)
        color |= (uint32_t) lrintf(rgb[i] * 255) << (24 - 8 * i);
    return color;
}

/**
 * \brief Which colors of ass_render_frame are converted.
 */
static void test_render(void)
{
    enum { MAX = 64 };
    static const struct {
        const char *headers, *events;
        int n_colors;   // different ones
        bool converted;
    } tests[] = {
        // Text, border and shadow, both colors of karaoke, and a box with its shadow
        { HDR, LINE("Default", "{ts}Text"), 3, true },
        { HDR, LINE("Default", "{ts}{\\kf1000}Text"), 4, true },
        { HDR, LINE("Default", "{ts}{\\ko1000}Text{\\k100}Text"), 4, true },
        { HDR, LINE("Box", "{ts}Text"), 3, true },
        { HDR, LINE("Default", "{ts}{\\fad(0,20000)}Text"), 3, true },
        { "Transfer Function: HLG\n", LINE("Default", "{\\pos(100,100)}Text"), 3, true },
        // Never dialogue, and nothing else
        { HDR, LINE("Default", "{dialogue}Text"), 3, false },
        { HDR, LINE("Box", "Text"), 3, false },
        { "", LINE("Default", "{ts}Text"), 3, false },
        { "Transfer Function: SDR\nColor Primaries: BT.2020\n",
          LINE("Default", "{ts}Text"), 3, false },
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(*tests); i++) {
        ASS_Track *track = create_track(tests[i].headers, tests[i].events);
        ASS_Renderer *renderer = create_renderer();
        uint32_t before[MAX], after[MAX];
        // Boxes are created for each frame, so they always count as changed
        const bool box = strstr(tests[i].events, ",Box,");
        int change;
        int n = get_colors(before, MAX, ass_render_frame(renderer, track, 5000, NULL));
        int n_colors = 0;
        for (int k = 0; k < n; k++) {
            int j = 0;
            while (before[j] != before[k])
                j++;
            n_colors += j == k;
        }
        CHECK(n_colors == tests[i].n_colors);

        // Off by default
        ass_set_hdr_to_sdr(renderer, 0);
        ass_render_frame(renderer, track, 5000, &change);
        CHECK(!change || box);

        ass_set_hdr_to_sdr(renderer, 1);
        const ASS_Image *images = ass_render_frame(renderer, track, 5000, &change);
        CHECK(change == (tests[i].converted ? 2 : 0) || box);
        CHECK(get_colors(after, MAX, images) == n);
        for (int k = 0; k < n; k++) {
            CHECK(after[k] == (tests[i].converted ? convert_color(track, before[k]) : before[k]));
            CHECK(!tests[i].converted || after[k] != before[k]);
        }

        // Any other value, but nothing changes
        ass_set_hdr_to_sdr(renderer, 2);
        ass_render_frame(renderer, track, 5000, &change);
        CHECK(!change || box);

        ass_set_hdr_to_sdr(renderer, 0);
        images = ass_render_frame(renderer, track, 5000, &change);
        CHECK(change == (tests[i].converted ? 2 : 0) || box);
        CHECK(get_colors(after, MAX, images) == n && !memcmp(before, after, n * sizeof(*after)));

        ass_renderer_done(renderer);
        ass_free_track(track);
    }
}

/**
 * \brief Colors with 16 bits are only rounded once, after converting them.
 */
static void test_deep_colors(void)
{
    ASS_Renderer *renderer = create_renderer();
    ass_set_hdr_to_sdr(renderer, 1);
    int different = 0;
    for (int val = 0x6040; val < 0xA000; val += 0x07F1) {
        char event[256];
        snprintf(event, sizeof(event),
                 LINE("Default", "{ts}{\\bord0\\shad0\\1hc&H%04X%04X%04X&}Text"),
                 val, val, val);
        ASS_Track *track = create_track(HDR, event);
        float rgb[3] = { val / 65535.f, val / 65535.f, val / 65535.f };
        ass_track_color_to_sdr(track, rgb);
        const uint32_t expected = lrintf(rgb[0] * 255) * 0x01010100U;
        const ASS_Image *img = check_alloc(ass_render_frame(renderer, track, 0, NULL));
        CHECK(img->color == expected);
        const uint32_t rounded = lrint(val / 257.) * 0x01010100U;
        different += convert_color(track, rounded) != expected;
        ass_free_track(track);
    }
    CHECK(different);   // otherwise, this wouldn't test anything
    ass_renderer_done(renderer);
}

static void check_color(float rgb[3], ASS_ColorSource source, ASS_RegionRole role, void *data)
{
    (void) source;
    int *calls = data;
    // One of the original colors
    CHECK(role == ASS_ROLE_TYPESETTING);
    CHECK(lrintf(rgb[0] * 255) == 0xB0 || lrintf(rgb[0] * 255) == 0x50 ||
          lrintf(rgb[0] * 255) == 0x28);
    ++*calls;
}

static bool same_frame(const ASS_Frame *a, const ASS_Frame *b)
{
    const ASS_Region *p = a->regions, *q = b->regions;
    for (; p && q; p = p->next, q = q->next) {
        if (p->w != q->w || p->h != q->h || p->dst_x != q->dst_x || p->dst_y != q->dst_y)
            return false;
        for (int y = 0; y < p->h; y++)
            if (memcmp((const char *) p->bitmap + (ptrdiff_t) y * p->stride,
                       (const char *) q->bitmap + (ptrdiff_t) y * q->stride, 8 * (size_t) p->w))
                return false;
    }
    return !p && !q;
}

/**
 * \brief ASS_Compositor always gets the original colors, also with a shared renderer.
 */
static void test_compositor(void)
{
    ASS_Track *track = create_track(HDR, LINE("Default", "{ts}Text"));
    ASS_Renderer *renderer = create_renderer();
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));
    uint32_t original[8], converted[8], colors[8];
    int n = get_colors(original, 8, ass_render_frame(renderer, track, 0, NULL));
    CHECK(n > 0);
    const ASS_Frame *ref = check_alloc(ass_compositor_render(comp, track, 0, NULL));

    // Changing any setting resets the renderer
    int change;
    ass_frame_unref(ass_compositor_render(comp, track, 0, &change));
    CHECK(!change);
    ass_set_hdr_to_sdr(renderer, 1);
    ass_frame_unref(ass_compositor_render(comp, track, 0, &change));
    CHECK(change == 2);

    CHECK(get_colors(converted, 8, ass_render_frame(renderer, track, 0, NULL)) == n);
    CHECK(memcmp(original, converted, n * sizeof(*original)));
    int calls = 0;
    for (int i = 0; i < 4; i++) {
        const ASS_Frame *frame = check_alloc(ass_compositor_render(comp, track, 0, NULL));
        if (i < 2)
            CHECK(same_frame(ref, frame));
        ass_frame_unref(frame);
        // Still enabled for everything else
        CHECK(get_colors(colors, 8, ass_render_frame(renderer, track, 0, NULL)) == n);
        CHECK(!memcmp(colors, converted, n * sizeof(*colors)));
        if (i == 1)
            ass_compositor_set_color_func(comp, check_color, &calls);
    }
    CHECK(calls);

    ass_frame_unref(ref);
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

    test_values();
    test_arguments();
    test_curve();
    test_dark_white();

    // Automake doesn't support arguments, but sets srcdir
    const char *srcdir = getenv("srcdir");
    if (argv[1])
        snprintf(font_path, sizeof(font_path), "%s/font1.ttf", argv[1]);
    else
        snprintf(font_path, sizeof(font_path), "%s/compare/test/font1.ttf", srcdir ? srcdir : ".");
    FILE *fp = fopen(font_path, "rb");
    if (!fp) {
        printf("Cannot open font '%s', skipping test\n", font_path);
        return failures ? 1 : EXIT_SKIPPED;
    }
    fclose(fp);

    lib = check_alloc(ass_library_init());
    ass_set_message_cb(lib, msg_callback, NULL);
    test_render();
    test_deep_colors();
    test_compositor();
    ass_library_done(lib);
    if (failures)
        printf("%d checks failed\n", failures);
    return !!failures;
}
