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
 * Tests using the same track with several renderers, as the positions of lines
 * are stored in the track.
 */

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ass.h"

#define EXIT_SKIPPED 77

static char font_path[4096];
static int n_warnings, failures;

static void msg_callback(int level, const char *fmt, va_list va, void *data)
{
    (void) data;
    if (level > 4)
        return;
    if (strstr(fmt, "height has changed"))
        n_warnings++;
    vprintf(fmt, va);
    printf("\n");
}

static void *check_alloc(void *ptr)
{
    if (!ptr) {
        printf("Allocation failed!\n");
        exit(1);
    }
    return ptr;
}

static ASS_Track *create_track(ASS_Library *lib)
{
    // Both lines are at the bottom, so the second one is above the first
    static const char script[] =
        "[Script Info]\nPlayResX: 320\nPlayResY: 180\n"
        "[V4+ Styles]\nFormat: Name, Fontname, Fontsize\nStyle: Default,Font,20\n"
        "[Events]\nFormat: Start, End, Style, Text\n"
        "Dialogue: 0:00:00.00,0:00:03.00,Default,First\n"
        "Dialogue: 0:00:00.00,0:00:09.00,Default,Second\n";
    char buf[sizeof(script)];
    memcpy(buf, script, sizeof(script));
    return check_alloc(ass_read_memory(lib, buf, sizeof(script) - 1, NULL));
}

static ASS_Renderer *create_renderer(ASS_Library *lib, int w, int h)
{
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_frame_size(renderer, w, h);
    return renderer;
}

/**
 * \brief Get the position of the upper line.
 */
static int get_top(ASS_Renderer *renderer, ASS_Track *track, long long now)
{
    int top = INT_MAX;
    for (ASS_Image *img = ass_render_frame(renderer, track, now, NULL); img; img = img->next)
        top = img->dst_y < top ? img->dst_y : top;
    return top;
}

static void check(int line, int top, int expected)
{
    if (top == expected && top != INT_MAX)
        return;
    printf("line %d: position %d instead of %d\n", line, top, expected);
    failures++;
}

int main(int argc, char *argv[])
{
    if (argc > 2) {
        printf("Usage: %s [<font-directory>]\n", argv[0]);
        return 1;
    }

    // Automake doesn't support arguments, but sets srcdir
    const char *srcdir = getenv("srcdir");
    if (argc == 2)
        snprintf(font_path, sizeof(font_path), "%s/font1.ttf", argv[1]);
    else
        snprintf(font_path, sizeof(font_path), "%s/compare/test/font1.ttf", srcdir ? srcdir : ".");
    FILE *fp = fopen(font_path, "rb");
    if (!fp) {
        printf("Cannot open font '%s', skipping test\n", font_path);
        return EXIT_SKIPPED;
    }
    fclose(fp);

    ASS_Library *lib = check_alloc(ass_library_init());
    ass_set_message_cb(lib, msg_callback, NULL);

    // What it has to be like, using a new track each time
    int both[2], single[2];
    for (int i = 0; i < 2; i++) {
        ASS_Renderer *renderer = create_renderer(lib, 320 << i, 180 << i);
        ASS_Track *track = create_track(lib);
        both[i] = get_top(renderer, track, 1000);
        // It stays there while using the same renderer
        check(__LINE__, get_top(renderer, track, 5000), both[i]);
        ass_free_track(track);
        track = create_track(lib);
        single[i] = get_top(renderer, track, 5000);
        ass_free_track(track);
        ass_renderer_done(renderer);
        if (both[i] >= single[i]) {
            printf("Lines don't affect each other\n");
            failures++;
        }
    }

    // One after another, set up in the same way
    ASS_Track *track = create_track(lib);
    for (int i = 0; i < 4; i++) {
        ASS_Renderer *renderer = create_renderer(lib, 320, 180);
        check(__LINE__, get_top(renderer, track, 1000), both[0]);
        ass_renderer_done(renderer);
        renderer = create_renderer(lib, 320, 180);
        check(__LINE__, get_top(renderer, track, 5000), single[0]);
        ass_renderer_done(renderer);
    }

    // At the same time, with different sizes
    ASS_Renderer *renderers[2];
    for (int i = 0; i < 2; i++)
        renderers[i] = create_renderer(lib, 320 << i, 180 << i);
    for (int i = 0; i < 8; i++)
        check(__LINE__, get_top(renderers[i % 2], track, 1000), both[i % 2]);
    for (int i = 0; i < 2; i++)
        ass_renderer_done(renderers[i]);

    ass_free_track(track);
    ass_library_done(lib);
    if (n_warnings) {
        printf("%d wrong warnings\n", n_warnings);
        failures++;
    }
    return !!failures;
}
