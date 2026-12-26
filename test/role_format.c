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
 * Tests of ass_compositor_set_role_format
 */

#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ass.h"

#define EXIT_SKIPPED 77

#define DIALOGUE ASS_ROLE_DIALOGUE
#define TS       ASS_ROLE_TYPESETTING

#define N_FORMATS 3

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
static ASS_Renderer *renderer;

#define LINE(layer, text) \
    "Dialogue: " #layer ",0:00:00.00,0:00:10.00,Default,,0,0,0,," text "\n"

static ASS_Track *create_track(const char *events)
{
    static const char header[] =
        "[Script Info]\n"
        "ScriptType: v4.00+\n"
        "PlayResX: 320\n"
        "PlayResY: 180\n"
        "[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, OutlineColour, BackColour, "
        "BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV\n"
        "Style: Default,Font,20,&H002080F0,&H00604020,&H80102030,1,2,1,2,10,10,10\n"
        "[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    size_t size = sizeof(header) + strlen(events);
    char *buf = check_alloc(calloc(1, size));
    snprintf(buf, size, "%s%s", header, events);
    ASS_Track *track = check_alloc(ass_read_memory(lib, buf, size - 1, NULL));
    free(buf);
    return track;
}

static ASS_Compositor *create_compositor(int format)
{
    return check_alloc(ass_compositor_new(renderer, (ASS_PixelFormat) format));
}

static void set_format(ASS_Compositor *comp, ASS_RegionRole role, int format)
{
    CHECK(!ass_compositor_set_role_format(comp, role, (ASS_PixelFormat) format));
}

static const ASS_Frame *render(ASS_Compositor *comp, ASS_Track *track, int now, int *change)
{
    return check_alloc(ass_compositor_render(comp, track, now, change));
}

/**
 * \brief Compare everything except for ids, which are only valid for one compositor.
 */
static bool same_region(const ASS_Region *a, const ASS_Region *b)
{
    if (!a || !b)
        return a == b;
    if (a->w != b->w || a->h != b->h || a->dst_x != b->dst_x || a->dst_y != b->dst_y ||
            a->role != b->role || a->format != b->format)
        return false;
    const size_t size = (a->format == ASS_PIXFMT_RGBA16 ? 8 : 4) * (size_t) a->w;
    if (a->stride < (ptrdiff_t) size)
        return false;
    for (int y = 0; y < a->h; y++)
        if (memcmp((const char *) a->bitmap + y * (ptrdiff_t) a->stride,
                   (const char *) b->bitmap + y * (ptrdiff_t) b->stride, size))
            return false;
    return true;
}

static int n_font_colors;

// Different for each role, component and source
static void convert(float rgb[3], ASS_ColorSource source, ASS_RegionRole role, void *data)
{
    (void) data;
    n_font_colors += source == ASS_COLOR_FONT;
    rgb[0] *= role == TS ? 0.9f : 0.5f;
    rgb[1] *= source == ASS_COLOR_FONT ? 0.7f : 0.4f;
}

/**
 * \brief Regions have to be the same as if their format was used for everything.
 */
static void test_pixels(bool has_colors)
{
    ASS_Track *track = create_track(
        LINE(0, "{\\pos(100,60)\\frz20\\blur2}Sign")
        LINE(0, "Hello\\NWorld {\\fnTest COLR}\xF0\x9F\x9F\xA0")
        LINE(1, "{\\move(-20,30,330,170,0,10000)\\bord4\\shad3}Moving {\\fnTest COLR}\xF0\x9F\x9F\xA0")
        LINE(1, "{dialogue}{\\pos(230,150)\\clip(m 200 120 l 320 120 260 180)}Clipped")
        LINE(2, "{\\an5\\pos(200,100)\\t(0,8000,\\fscx300\\1c&HFF00FF&)}Larger"));
    ass_track_set_feature(track, ASS_FEATURE_COLOR_GLYPHS, has_colors);

    for (int converted = 0; converted < 2; converted++) {
        // Only this one is changed, so it reuses memory of other formats
        ASS_Compositor *comp[N_FORMATS], *ref[N_FORMATS];
        for (int i = 0; i < N_FORMATS; i++) {
            comp[i] = create_compositor(i);
            ref[i] = create_compositor(i);
            if (converted) {
                ass_compositor_set_color_func(comp[i], convert, NULL);
                ass_compositor_set_color_func(ref[i], convert, NULL);
            }
        }
        for (int i = 0; i < 2 * N_FORMATS * N_FORMATS * N_FORMATS; i++) {
            const int format = i % N_FORMATS;
            const int formats[] = { i / N_FORMATS % N_FORMATS, i / N_FORMATS / N_FORMATS % N_FORMATS };
            const int now = 350 * i % 10000;
            set_format(comp[format], DIALOGUE, formats[DIALOGUE]);
            set_format(comp[format], TS, formats[TS]);
            const ASS_Frame *frame = render(comp[format], track, now, NULL);
            const ASS_Frame *expected[] = {
                render(ref[formats[DIALOGUE]], track, now, NULL),
                render(ref[formats[TS]], track, now, NULL),
            };
            CHECK((int) frame->format == format);
            int n[2] = { 0 };
            bool valid = true;
            const ASS_Region *r = frame->regions;
            const ASS_Region *e[] = { expected[0]->regions, expected[1]->regions };
            for (; r && valid; r = r->next) {
                valid = e[0] && e[1] && same_region(r, e[r->role]);
                n[r->role]++;
                for (int k = 0; k < 2; k++)
                    e[k] = e[k] ? e[k]->next : NULL;
            }
            if (!valid || e[0] || e[1] || !n[0] || !n[1]) {
                printf("format %d, dialogue %d, typesetting %d, converted %d: wrong regions\n",
                       format, formats[DIALOGUE], formats[TS], converted);
                failures++;
            }
            ass_frame_unref(frame);
            ass_frame_unref(expected[0]);
            ass_frame_unref(expected[1]);
        }
        for (int i = 0; i < N_FORMATS; i++) {
            ass_compositor_free(comp[i]);
            ass_compositor_free(ref[i]);
        }
    }
    ass_free_track(track);
}

static void test_api(void)
{
    const int RGBA8 = ASS_PIXFMT_RGBA8, BGRA8 = ASS_PIXFMT_BGRA8, RGBA16 = ASS_PIXFMT_RGBA16;
    const struct {
        int role, format;
    } invalid[] = {
        { -1, RGBA8 }, { 2, RGBA8 }, { INT_MAX, RGBA8 }, { INT_MIN, RGBA8 },
        { TS, -1 }, { TS, N_FORMATS }, { TS, INT_MAX }, { DIALOGUE, INT_MIN },
    };
    const struct {
        int role, format, change;
    } steps[] = {
        { TS, RGBA16, 2 },          // nothing changes, but it's the first frame
        { TS, RGBA16, 0 }, { DIALOGUE, RGBA8, 2 }, { DIALOGUE, RGBA8, 0 }, { TS, BGRA8, 2 },
        { DIALOGUE, BGRA8, 2 }, { TS, RGBA8, 2 }, { DIALOGUE, RGBA16, 2 }, { TS, RGBA16, 2 },
        { DIALOGUE, RGBA16, 0 },
    };
    ASS_Compositor *comp = create_compositor(RGBA16), *other = create_compositor(RGBA16);
    ASS_Track *track = create_track(LINE(0, "{\\pos(100,60)}Sign") LINE(0, "Hello"));
    const ASS_Frame *expected = render(other, track, 0, NULL);

    int formats[] = { RGBA16, RGBA16 };
    uint64_t id = 0;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        set_format(comp, (ASS_RegionRole) steps[i].role, steps[i].format);
        formats[steps[i].role] = steps[i].format;
        for (int repeat = 0; repeat < 2; repeat++) {
            int change = -1;
            const ASS_Frame *frame = render(comp, track, 0, &change);
            CHECK(change == (repeat ? 0 : steps[i].change));
            CHECK((frame->regions->id > id) == !!change);
            id = frame->regions->id;
            CHECK((int) frame->format == RGBA16);
            int n = 0;
            for (const ASS_Region *r = frame->regions; r; r = r->next, n++)
                CHECK((int) r->format == formats[r->role]);
            CHECK(n == 2);
            ass_frame_unref(frame);

            // Others with the same renderer aren't affected
            const ASS_Frame *same = render(other, track, 0, &change);
            CHECK(!change);
            CHECK(same_region(same->regions, expected->regions));
            ass_frame_unref(same);

            // Neither do invalid values have any effect
            for (size_t j = 0; j < sizeof(invalid) / sizeof(invalid[0]); j++)
                CHECK(ass_compositor_set_role_format(comp, (ASS_RegionRole) invalid[j].role,
                                                     (ASS_PixelFormat) invalid[j].format) == -1);
        }
    }
    ass_frame_unref(expected);

    // Empty frames
    int change = -1;
    ass_frame_unref(render(comp, track, 20000, &change));
    set_format(comp, TS, RGBA8);
    ass_frame_unref(render(comp, track, 20000, &change));
    CHECK(change == 2);
    ass_frame_unref(render(comp, track, 20000, &change));
    CHECK(change == 0);

    ass_free_track(track);
    ass_compositor_free(other);
    ass_compositor_free(comp);
}

/**
 * \brief With an absurd number of layers, the last region contains the rest of both
 * roles. This isn't possible with different formats.
 */
static void test_layers(void)
{
#define BOX "\\an7\\bord0\\shad0\\pos(20,20)\\p1}m 0 0 l 200 0 200 100 0 100"
    enum { N_LAYERS = 100 };
    static const char *const lines[] = {
        LINE(0, "{dialogue}{\\1c&H0000FF&" BOX), LINE(0, "{ts}{\\1c&HFF0000&" BOX),
    };
#undef BOX
    char *events = check_alloc(calloc(N_LAYERS, 200));
    for (int i = 0; i < N_LAYERS; i++)
        strcat(events, lines[i % 2]);
    ASS_Track *track = create_track(events);
    free(events);

    ASS_Compositor *comp = create_compositor(ASS_PIXFMT_RGBA8);
    for (int format = 0; format < N_FORMATS; format++) {
        set_format(comp, TS, format);
        const ASS_Frame *frame = render(comp, track, 0, NULL);
        int n = 0;
        bool pure = true;
        for (const ASS_Region *r = frame->regions; r; r = r->next, n++) {
            // Dialogue is red, and typesetting is blue
            const char *bitmap = (const char *) r->bitmap + r->h / 2 * (ptrdiff_t) r->stride;
            const uint8_t *px = (const uint8_t *) bitmap + r->w / 2 * 4;
            const uint16_t *deep = (const uint16_t *) bitmap + r->w / 2 * 4;
            const bool bgr = r->format == ASS_PIXFMT_BGRA8, is_deep = r->format == ASS_PIXFMT_RGBA16;
            const int red = is_deep ? deep[0] / 257 : px[bgr ? 2 : 0];
            const int blue = is_deep ? deep[2] / 257 : px[bgr ? 0 : 2];
            CHECK((red == 255 && !blue) || (blue == 255 && !red));
            pure &= (red == 255) == (r->role == DIALOGUE);
        }
        CHECK(n > 2 && n < N_LAYERS);
        // Without different formats, the order is more important
        CHECK(pure == (format != ASS_PIXFMT_RGBA8));
        ass_frame_unref(frame);
    }
    ass_compositor_free(comp);
    ass_free_track(track);
}

static bool add_font(const char *dir, const char *name)
{
    char path[4096];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return false;
    fseek(fp, 0, SEEK_END);
    const long size = ftell(fp);
    rewind(fp);
    char *buf = check_alloc(malloc(size));
    const bool res = fread(buf, 1, size, fp) == (size_t) size;
    fclose(fp);
    if (res)
        ass_add_font(lib, name, buf, size);
    free(buf);
    return res;
}

int main(int argc, char *argv[])
{
    if (argc > 2) {
        printf("Usage: %s [<font-directory>]\n", argv[0]);
        return 1;
    }

    // Automake doesn't support arguments, but sets srcdir
    char dir[4000], font_path[4096];
    const char *srcdir = getenv("srcdir");
    if (argv[1])
        snprintf(dir, sizeof(dir), "%s", argv[1]);
    else
        snprintf(dir, sizeof(dir), "%s/compare/test", srcdir ? srcdir : ".");
    snprintf(font_path, sizeof(font_path), "%s/font1.ttf", dir);
    FILE *fp = fopen(font_path, "rb");
    if (!fp) {
        printf("Cannot open font '%s', skipping test\n", font_path);
        return EXIT_SKIPPED;
    }
    fclose(fp);

    lib = check_alloc(ass_library_init());
    ass_set_message_cb(lib, msg_callback, NULL);
    const bool has_colors = add_font(dir, "colr/colr.ttf");
    CHECK(has_colors);
    renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, 320, 180);
    ass_set_frame_size(renderer, 320, 180);

    test_api();
    test_pixels(false);
    CHECK(!n_font_colors);
    test_pixels(true);
    if (!n_font_colors)
        printf("No support for COLR, inherent colors aren't tested\n");
    test_layers();

    ass_renderer_done(renderer);
    ass_library_done(lib);
    if (failures)
        printf("%d checks failed\n", failures);
    return !!failures;
}
