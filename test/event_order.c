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
 * Test of the order of lines from ass_process_data()
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ass.h"

#define EXIT_SKIPPED 77

static void msg_callback(int level, const char *fmt, va_list va, void *data)
{
    (void) data;
    if (level > 4)
        return;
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

/**
 * \brief Lines have to be sorted by their layer, and in the order they were added otherwise.
 */
static int check_order(ASS_Library *lib, ASS_Renderer *renderer, int n_lines, int n_layers)
{
    char buf[300];
    ASS_Track *track = check_alloc(ass_new_track(lib));
    int len = snprintf(buf, sizeof(buf),
        "[Script Info]\nPlayResX: 320\nPlayResY: 180\n"
        "[V4+ Styles]\nFormat: Name, Fontname, Fontsize\nStyle: Default,Font,20\n"
        "[Events]\nFormat: Layer, Start, End, Style, Text\n");
    ass_process_data(track, buf, len);
    for (int i = 0; i < n_lines; i++) {
        len = snprintf(buf, sizeof(buf),
            "Dialogue: %d,0:00:00.00,0:00:01.00,Default,"
            "{\\an7\\pos(100,50)\\bord0\\shad0\\1c&H%02X&\\p1}m 0 0 l 50 0 50 50 0 50\n",
            i % n_layers, i);
        ass_process_data(track, buf, len);
    }

    ASS_Image *img = ass_render_frame(renderer, track, 0, NULL);
    int errors = 0;
    for (int layer = 0; layer < n_layers; layer++) {
        for (int i = layer; i < n_lines; i += n_layers) {
            // The number of the line is the red component
            if (!img || (int) (img->color >> 24) != i)
                errors++;
            img = img ? img->next : NULL;
        }
    }
    ass_free_track(track);
    if (errors || img) {
        printf("%d lines in %d layers: %d are at the wrong position\n",
               n_lines, n_layers, errors);
        return 1;
    }
    return 0;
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
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_frame_size(renderer, 320, 180);

    int failures = 0;
    for (int n = 2; n <= 100; n++)
        for (int n_layers = 1; n_layers <= 3; n_layers++)
            failures += check_order(lib, renderer, n, n_layers);

    ass_renderer_done(renderer);
    ass_library_done(lib);
    return !!failures;
}
