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
 * Tests of blurred events which are drawn on top of each other
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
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

#define MAX_IMAGES 100
#define SQUARE "\\an7\\bord0\\shad0\\p1}m 0 0 l 100 0 100 100 0 100"

static ASS_Library *lib;
static ASS_Renderer *renderer;

typedef struct {
    ASS_Track *track;
    int n;
    ASS_Image *images[MAX_IMAGES];
    int change;
} Script;

static Script create_script(void)
{
    static char header[] =
        "[Script Info]\n"
        "ScriptType: v4.00+\n"
        "PlayResX: 640\n"
        "PlayResY: 360\n"
        "[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, Outline, Shadow, Alignment\n"
        "Style: Default,Font,40,&H00FFFFFF,0,0,7\n"
        "[Events]\n"
        "Format: Layer, Start, End, Style, Text\n";
    Script script = { 0 };
    script.track = check_alloc(ass_read_memory(lib, header, strlen(header), NULL));
    return script;
}

// Frames are 40 ms long
static void add_event(Script *script, int start, int end, const char *fmt, ...)
{
    char text[500], line[600];
    va_list va;
    va_start(va, fmt);
    vsnprintf(text, sizeof(text), fmt, va);
    va_end(va);
    int len = snprintf(line, sizeof(line), "Dialogue: 0,0:00:%02d.%02d,0:00:%02d.%02d,Default,%s\n",
                       start / 25, start % 25 * 4, end / 25, end % 25 * 4, text);
    ass_process_data(script->track, line, len);
    // Otherwise, images can have any order
    int last = script->track->n_events - 1;
    script->track->events[last].ReadOrder = last;
}

static void render(Script *script, int frame)
{
    script->n = 0;
    ASS_Image *img = ass_render_frame(renderer, script->track, frame * 40, &script->change);
    for (; img && script->n < MAX_IMAGES; img = img->next)
        script->images[script->n++] = img;
    CHECK(!img);
}

static int get_pixel(const ASS_Image *img, int x, int y)
{
    return img->bitmap[y * (ptrdiff_t) img->stride + x];
}

static bool same_mask(const ASS_Image *a, const ASS_Image *b)
{
    if (a->w != b->w || a->h != b->h)
        return false;
    for (int y = 0; y < a->h; y++)
        for (int x = 0; x < a->w; x++)
            if (get_pixel(a, x, y) != get_pixel(b, x, y))
                return false;
    return true;
}

/**
 * \brief The sum of many layers has to be as smooth as the shape itself.
 */
static void test_stack(const char *tags, int layers)
{
    Script script = create_script();
    for (int i = 0; i < layers; i++)
        add_event(&script, 0, 25, "{\\pos(170,30)%s\\fscx300\\fscy300" SQUARE, tags);
    render(&script, 0);
    CHECK(script.n == layers);
    if (script.n != layers)
        exit(1);

    const ASS_Image *first = script.images[0];
    int w = first->w, h = first->h, max_diff = 0, different = 0;
    int *sum = check_alloc(calloc(w * h, sizeof(*sum)));
    for (int i = 0; i < layers; i++) {
        const ASS_Image *img = script.images[i];
        CHECK(img->w == w && img->h == h);
        if (img->w != w || img->h != h)
            exit(1);
        different += !same_mask(first, img);
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int val = get_pixel(img, x, y);
                int diff = abs(val - get_pixel(first, x, y));
                max_diff = diff > max_diff ? diff : max_diff;
                sum[y * w + x] += val;
            }
        }
    }
    CHECK(max_diff == 1);
    CHECK(different >= layers * 3 / 4);

    // Transparent and opaque parts have to stay like that
    CHECK(sum[0] == 0 && sum[w * h - 1] == 0);
    CHECK(sum[h / 2 * w + w / 2] == 255 * layers);

    // Without rounding, all of these rows are the same, so this is 0
    int noise = 0;
    for (int y = h / 2 - 20; y < h / 2 + 20; y++) {
        for (int x = 0; x < w - 1; x++) {
            const int *s = sum + y * w + x;
            int val = abs(s[0] - s[1] - s[w] + s[w + 1]);
            noise = val > noise ? val : noise;
        }
    }
    if (noise > 4 + layers / 8) {
        printf("%s: noise of %d layers is %d\n", tags, layers, noise);
        failures++;
    }
    free(sum);
    ass_free_track(script.track);
}

/**
 * \brief Events without overlap have to use the same mask, so that it's only blurred once.
 */
static void test_separate(void)
{
    // The last one doesn't touch the first two, but is on top of the third
    Script script = create_script();
    add_event(&script, 0, 25, "{\\pos(50,130)\\blur4" SQUARE);
    add_event(&script, 0, 25, "{\\pos(250,130)\\blur4" SQUARE);
    add_event(&script, 0, 25, "{\\pos(450,130)\\blur4" SQUARE);
    add_event(&script, 0, 25, "{\\pos(460,130)\\blur4" SQUARE);
    render(&script, 0);
    CHECK(script.n == 4);
    if (script.n == 4) {
        CHECK(same_mask(script.images[0], script.images[1]));
        CHECK(same_mask(script.images[0], script.images[2]));
        CHECK(!same_mask(script.images[0], script.images[3]));
    }
    ass_free_track(script.track);

    // Gradients are often made of clipped events. Their parts have to be the same as without.
    script = create_script();
    add_event(&script, 25, 50, "{\\pos(270,130)\\blur10" SQUARE);
    for (int i = 0; i < 36; i++)
        add_event(&script, 0, 25, "{\\pos(270,130)\\blur10\\clip(0,%d,640,%d)" SQUARE,
                  i * 10, i * 10 + 10);
    render(&script, 0);
    unsigned char *parts[360] = { 0 };
    int left = 0, height = 0;
    for (int i = 0; i < script.n; i++) {
        const ASS_Image *img = script.images[i];
        left = img->dst_x;
        for (int y = 0; y < img->h; y++) {
            CHECK(!parts[img->dst_y + y]);
            parts[img->dst_y + y] = check_alloc(malloc(img->w));
            memcpy(parts[img->dst_y + y], img->bitmap + y * (ptrdiff_t) img->stride, img->w);
            height++;
        }
    }
    render(&script, 25);
    CHECK(script.n == 1);
    if (script.n == 1) {
        const ASS_Image *img = script.images[0];
        CHECK(img->dst_x == left && img->h == height);
        for (int y = 0; y < img->h; y++) {
            const unsigned char *part = parts[img->dst_y + y];
            CHECK(part && !memcmp(part, img->bitmap + y * (ptrdiff_t) img->stride, img->w));
        }
    }
    for (int i = 0; i < 360; i++)
        free(parts[i]);
    ass_free_track(script.track);
}

/**
 * \brief Nothing may change from frame to frame if the script doesn't.
 */
static void test_time(void)
{
    // Signs are often split into frames
    Script script = create_script();
    for (int i = 0; i < 5; i++)
        for (int layer = 0; layer < 3; layer++)
            add_event(&script, i, i + 1, "{\\pos(270,130)\\blur10" SQUARE);
    for (int i = 0; i < 5; i++) {
        render(&script, i);
        CHECK(script.n == 3);
        CHECK(!script.change == !!i);
    }
    ass_free_track(script.track);

    // Something else at another position
    script = create_script();
    add_event(&script, 5, 10, "{\\pos(20,20)\\blur2" SQUARE);
    for (int layer = 0; layer < 3; layer++)
        add_event(&script, 0, 15, "{\\pos(400,200)\\blur4" SQUARE);
    render(&script, 0);
    unsigned char *masks[3] = { 0 };
    for (int i = 0; i < script.n && i < 3; i++)
        masks[i] = script.images[i]->bitmap;
    render(&script, 5);
    CHECK(script.n == 4);
    if (script.n == 4)
        for (int i = 0; i < 3; i++)
            CHECK(script.images[i + 1]->bitmap == masks[i]);
    ass_free_track(script.track);
}

int main(int argc, char *argv[])
{
    if (argc > 2) {
        printf("Usage: %s [<font-directory>]\n", argv[0]);
        return 1;
    }

    // Automake doesn't support arguments, but sets srcdir
    char font_path[4096];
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
    renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, 640, 360);
    ass_set_frame_size(renderer, 640, 360);

    test_stack("\\blur4", 32);
    test_stack("\\blur15", 16);
    test_stack("\\blur15", 80);
    test_separate();
    test_time();

    ass_renderer_done(renderer);
    ass_library_done(lib);
    if (failures)
        printf("%d checks failed\n", failures);
    return !!failures;
}
