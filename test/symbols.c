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

// Checks which symbols use the colors of a font, and that others don't change

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ass.h"

#define EXIT_SKIPPED 77
#define W 200
#define H 100

// Font without any of these characters
#define PLAIN "Pixel Operator Mono"

#define HEART "\xE2\x9D\xA4"        // U+2764, in all other fonts except for the bold one
#define SUN   "\xE2\x98\x80"        // U+2600, in Test COLR and Test Text (Bold)
#define CLOUD "\xE2\x98\x81"        // U+2601, same but without a plain glyph
#define UMBRELLA "\xE2\x98\x82"     // U+2602, same but also in Test Text (Bold)
#define EMOJI "\xF0\x9F\x98\x81"    // U+1F601, in fonts with colors and Test Text (Bold)
#define EMOJI2 "\xF0\x9F\x98\x82"   // U+1F602, only in fonts with colors
#define AS_TEXT  "\xEF\xB8\x8E"     // U+FE0E
#define AS_EMOJI "\xEF\xB8\x8F"     // U+FE0F

typedef struct {
    ASS_Library *lib;
    ASS_Renderer *renderer;
    ASS_Compositor *comp;
} Context;

static const char *font_dir;
static int n_searches;

static void msg_callback(int level, const char *fmt, va_list va, void *data)
{
    (void) level;
    (void) va;
    (void) data;
    n_searches += !!strstr(fmt, "selecting one more");
}

static bool add_font(ASS_Library *lib, const char *name)
{
    char path[4096];
    snprintf(path, sizeof(path), "%s/%s", font_dir, name);
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return false;
    static char buf[1 << 20];
    size_t size = fread(buf, 1, sizeof(buf), fp);
    fclose(fp);
    ass_add_font(lib, name, buf, size);
    return size;
}

/**
 * \param fonts files, separated by spaces
 * \param fallback family to be used for all missing characters, can be NULL
 */
static bool init(Context *c, const char *fonts, const char *fallback)
{
    c->lib = ass_library_init();
    if (!c->lib)
        return false;
    ass_set_message_cb(c->lib, msg_callback, NULL);
    char list[256];
    snprintf(list, sizeof(list), "%s", fonts);
    for (char *name = strtok(list, " "); name; name = strtok(NULL, " "))
        if (!add_font(c->lib, name))
            return false;
    c->renderer = ass_renderer_init(c->lib);
    if (!c->renderer)
        return false;
    ass_set_storage_size(c->renderer, W, H);
    ass_set_frame_size(c->renderer, W, H);
    ass_set_fonts(c->renderer, NULL, fallback, ASS_FONTPROVIDER_NONE, NULL, 0);
    c->comp = ass_compositor_new(c->renderer, ASS_PIXFMT_RGBA8);
    return c->comp;
}

static void done(Context *c)
{
    ass_compositor_free(c->comp);
    if (c->renderer)
        ass_renderer_done(c->renderer);
    if (c->lib)
        ass_library_done(c->lib);
}

/**
 * \brief Render white text
 * \param before text which is rendered first, but outside of the frame
 */
static ASS_Track *create_track(Context *c, const char *font, const char *before, const char *text)
{
    char script[1024];
    int size = snprintf(script, sizeof(script),
        "[Script Info]\nScriptType: v4.00+\nPlayResX: %d\nPlayResY: %d\n[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, Alignment\n"
        "Style: Default,%s,60,&H00FFFFFF,7\n[Events]\n"
        "Format: Layer, Start, End, Style, Text\n"
        "Dialogue: 0,0:00:00.00,0:00:01.00,Default,{\\pos(-900,-900)}%s\n"
        "Dialogue: 0,0:00:00.00,0:00:01.00,Default,{\\pos(9,9)}%s\n", W, H, font, before, text);
    return ass_read_memory(c->lib, script, size, NULL);
}

/**
 * \return whether something has changed since the last frame
 */
static int render_track(Context *c, ASS_Track *track, bool enable, uint8_t pixels[H][W][4])
{
    int change = 0;
    memset(pixels, 0, W * H * 4);
    if (!track)
        return 0;
    ass_track_set_feature(track, ASS_FEATURE_COLOR_GLYPHS, enable);
    const ASS_Frame *frame = ass_compositor_render(c->comp, track, 0, &change);
    for (const ASS_Region *r = frame ? frame->regions : NULL; r; r = r->next)
        for (int y = 0; y < r->h; y++)
            memcpy(pixels[r->dst_y + y][r->dst_x],
                   (const char *) r->bitmap + y * (ptrdiff_t) r->stride, 4 * r->w);
    ass_frame_unref(frame);
    return change;
}

static void render(Context *c, const char *font, const char *before, const char *text,
                   bool enable, uint8_t pixels[H][W][4])
{
    ASS_Track *track = create_track(c, font, before, text);
    render_track(c, track, enable, pixels);
    if (track)
        ass_free_track(track);
}

static bool is_colored(uint8_t pixels[H][W][4])
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint8_t *pix = pixels[y][x];
            if (abs(pix[0] - pix[3]) > 40 || abs(pix[1] - pix[3]) > 40 || abs(pix[2] - pix[3]) > 40)
                return true;
        }
    return false;
}

static bool is_empty(uint8_t pixels[H][W][4])
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (pixels[y][x][3])
                return false;
    return true;
}

typedef enum {
    SAME,       // as without the feature
    COLOR,
    WHITE,      // there's nothing without the feature, or something else
} Result;

static bool check(const char *fonts, const char *fallback, const char *font,
                  const char *before, const char *text, Result expected)
{
    static uint8_t with[H][W][4], again[H][W][4], without[H][W][4];
    Context c = {0};
    if (!init(&c, fonts, fallback)) {
        done(&c);
        printf("initialization failed\n");
        return false;
    }
    render(&c, font, before, text, false, without);
    render(&c, font, before, text, true, with);
    // Everything is known now, whatever was found
    n_searches = 0;
    render(&c, font, before, text, true, again);
    done(&c);

    const char *error = NULL;
    if (is_empty(with))
        error = "nothing is visible";
    else if (is_colored(with) != (expected == COLOR))
        error = expected == COLOR ? "has no colors" : "has colors";
    else if (!memcmp(with, without, sizeof(with)) != (expected == SAME))
        error = expected == SAME ? "looks different" : "looks the same";
    else if (memcmp(with, again, sizeof(with)))
        error = "looks different the next time";
    else if (n_searches)
        error = "searches for a font each time";
    if (error)
        printf("'%s' after '%s' using %s, %s: %s\n", text, before, font,
               fallback ? fallback : "no fallback", error);
    return !error;
}

/**
 * \brief Check that colors can be switched on and off for a track in use, with
 * the same results as for a new one.
 */
static bool check_switching(const char *fonts, const char *fallback, const char *font,
                            const char *text)
{
    static uint8_t expected[2][H][W][4], pixels[H][W][4];
    bool res = true;
    for (int i = 0; i < 2; i++) {
        Context c = {0};
        if (init(&c, fonts, fallback))
            render(&c, font, "", text, i, expected[i]);
        done(&c);
    }
    bool is_different = memcmp(expected[0], expected[1], sizeof(pixels));

    static const bool steps[] = { false, true, true, false, false, true, false };
    Context c = {0};
    if (init(&c, fonts, fallback)) {
        ASS_Track *track = create_track(&c, font, "", text);
        for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            int change = render_track(&c, track, steps[i], pixels);
            if (memcmp(pixels, expected[steps[i]], sizeof(pixels))) {
                printf("'%s' using %s: wrong after switching, step %d\n", text, font, (int) i);
                res = false;
            }
            // Frames can count as changed even if they look the same after switching
            if (i && (steps[i] == steps[i - 1] ? change : is_different && !change)) {
                printf("'%s' using %s: change is %d in step %d\n", text, font, change, (int) i);
                res = false;
            }
        }
        if (track)
            ass_free_track(track);
    } else {
        printf("initialization failed\n");
        res = false;
    }
    done(&c);
    return res;
}

/**
 * \brief Test ass_track_event_has_emoji(), which doesn't need any fonts
 */
static bool check_events(void)
{
    static const struct {
        const char *text;
        int expected;
    } events[] = {
        { "", 0 }, { "Text", 0 }, { EMOJI, 1 }, { "Text " EMOJI2 " text", 1 },
        { "\xE2\x8C\x9A", 1 },                       // U+231A, the first one
        { "\xF0\x9F\xAB\xBF", 1 },                   // U+1FAFF, the last one
        { "\xE2\x8C\x99\xF0\x9F\xAC\x80", 0 },      // U+2319 and U+1FB00
        { "\xF0\x9F\x87\xA9\xF0\x9F\x87\xAA", 1 },  // flag
        // Selectors
        { HEART, 0 }, { SUN CLOUD "\xE2\x98\x85\xE2\x99\xAA", 0 }, { HEART AS_EMOJI, 1 },
        { EMOJI AS_TEXT, 0 }, { EMOJI AS_TEXT EMOJI2, 1 }, { HEART AS_TEXT HEART, 0 },
        { "1" AS_EMOJI "\xE2\x83\xA3", 1 }, { "1\xE2\x83\xA3", 0 },
        { "\xE2\x9B\xB9\xE2\x80\x8D\xE2\x99\x82", 1 },      // joined by U+200D
        { "\xE0\xA4\x95\xE0\xA5\x8D\xE2\x80\x8D", 0 },      // same, but Devanagari
        // Comments and tags aren't visible
        { "{" EMOJI "}Text", 0 }, { "Text{" HEART AS_EMOJI "}", 0 }, { "{\\fn" EMOJI "}Text", 0 },
        { "{" EMOJI "}{" EMOJI "}" EMOJI, 1 }, { "{\\b1}" EMOJI "{\\b0}", 1 },
        { EMOJI "{\\b1}" AS_TEXT, 0 }, { HEART "{comment}" AS_EMOJI, 1 },
        // These don't start a comment
        { "{" EMOJI, 1 }, { "\\{" EMOJI "}", 1 }, { "{a}{" EMOJI, 1 }, { "\\N\\h" EMOJI, 1 },
        { "\\\\{" EMOJI "}", 1 }, { "\\a{" EMOJI "}", 0 },
        // Broken UTF-8
        { "\xF0\x9F\x98", 0 }, { "\xF0\x9F" EMOJI, 1 }, { "Text\\", 0 },
    };
    enum { N_EVENTS = sizeof(events) / sizeof(events[0]) };

    ASS_Library *library = ass_library_init();
    ASS_Track *track = library ? ass_new_track(library) : NULL;
    bool res = track && !ass_track_event_has_emoji(NULL, 0) && !ass_track_event_has_emoji(track, 0);
    // Add an event without text at the end
    for (int i = 0; res && i <= N_EVENTS; i++) {
        res = ass_alloc_event(track) == i;
        if (res && i < N_EVENTS)
            res = (track->events[i].Text = strdup(events[i].text));
    }
    if (!res)
        printf("Events can't be tested\n");
    for (int i = -1; res && i <= N_EVENTS + 1; i++) {
        bool valid = i >= 0 && i < N_EVENTS;
        int has_emoji = ass_track_event_has_emoji(track, i);
        if (has_emoji != (valid ? events[i].expected : 0)) {
            printf("Event %d ('%s'): has_emoji is %d\n", i, valid ? events[i].text : "", has_emoji);
            res = false;
        }
    }
    if (track)
        ass_free_track(track);
    if (library)
        ass_library_done(library);
    return res;
}

int main(int argc, char *argv[])
{
    if (!check_events())
        return 1;

    // Automake doesn't support arguments, but sets srcdir
    char path[3072];
    font_dir = argc > 1 ? argv[1] : NULL;
    if (!font_dir) {
        const char *srcdir = getenv("srcdir");
        snprintf(path, sizeof(path), "%s/compare/test", srcdir ? srcdir : ".");
        font_dir = path;
    }

    // Any color is enough, whichever of these doesn't work
    const char *any = HEART AS_EMOJI HEART;
    static uint8_t pixels[H][W][4];
    Context c = {0};
    bool ready = init(&c, "font1.ttf colr/colr.ttf", NULL);
    if (ready)
        render(&c, "Test COLR", "", any, true, pixels);
    done(&c);
    if (!ready || !is_colored(pixels)) {
        printf("Fonts are missing, or HarfBuzz is too old for COLR, skipping test\n");
        return EXIT_SKIPPED;
    }

    const char *all = "font1.ttf color/text.ttf colr/colr.ttf";
    const char *both = "color/text.ttf color/text-bold.ttf colr/colr.ttf";

    // Symbols use the same font as without colors, even if there are emoji
    bool res = check(all, "Test Text", PLAIN, "", HEART, SAME);
    res &= check(all, "Test Text", PLAIN, EMOJI, HEART, SAME);
    res &= check(all, "Test Text", PLAIN, HEART, EMOJI, COLOR);
    res &= check(all, "Test Text", "Test Text", EMOJI, HEART, SAME);

    // Without colors, fonts found for emoji are also used for the text after
    // them. The first one is used if several of them contain a character.
    res &= check(both, "Test COLR", "Test Text", "", SUN, SAME);
    res &= check(both, "Test COLR", "Test Text", EMOJI2, SUN, SAME);
    res &= check(both, "Test COLR", "Test Text", EMOJI EMOJI2, SUN, SAME);
    res &= check(both, "Test COLR", "Test Text", EMOJI2 EMOJI, SUN, SAME);

    // That can be an emoji font as well
    res &= check(all, "Test COLR", PLAIN, "", HEART, SAME);
    res &= check(all, "Test COLR", PLAIN, "", SUN, SAME);
    res &= check(all, "Test COLR", PLAIN, HEART AS_EMOJI EMOJI, HEART, SAME);

    // Colors can be requested, by selectors or the name of a font
    res &= check(all, "Test Text", PLAIN, HEART, HEART AS_EMOJI, COLOR);
    res &= check(all, "Test COLR", PLAIN, HEART, HEART AS_EMOJI, COLOR);
    res &= check(all, "Test COLR", PLAIN, HEART, HEART AS_TEXT, SAME);
    res &= check(all, "Test COLR", PLAIN, "", EMOJI AS_TEXT, SAME);
    res &= check(all, NULL, "Test COLR", "", HEART, COLOR);
    res &= check(all, NULL, "Test COLR", HEART, HEART AS_TEXT, SAME);
    res &= check(all, "Test COLR", "Test COLR", "", HEART, COLOR);
    // Missing font falling back to a hybrid COLR font stays monochrome, even on name prefix collision
    res &= check(all, "Test COLR", "Missing Font", "", HEART, SAME);
    res &= check(all, "Test COLR", "Test COLR Extra", "", HEART, SAME);
    res &= check(all, "Test COLR", "Test", "", HEART, SAME);

    // Otherwise, nothing would be visible
    res &= check(all, "Test COLR", PLAIN, "", CLOUD, COLOR);
    res &= check(all, "Test COLR", PLAIN, "", CLOUD AS_TEXT, COLOR);
    res &= check(all, "Test Text", PLAIN, "", CLOUD, COLOR);

    // Such a font isn't used for other symbols because of that
    res &= check(all, "Test Text", PLAIN, "", SUN, WHITE);
    res &= check(all, "Test Text", PLAIN, CLOUD, HEART, SAME);
    res &= check(all, "Test Text", PLAIN, SUN, HEART, SAME);
    res &= check(all, "Test Text", PLAIN, SUN CLOUD EMOJI, SUN, WHITE);
    res &= check(both, "Test COLR", "Test Text", CLOUD, UMBRELLA, WHITE);
    // U+2601 to U+260D
    res &= check(all, "Test COLR", PLAIN, CLOUD UMBRELLA "\xE2\x98\x83\xE2\x98\x84\xE2\x98\x85"
                 "\xE2\x98\x86\xE2\x98\x87\xE2\x98\x88\xE2\x98\x89\xE2\x98\x8A\xE2\x98\x8B"
                 "\xE2\x98\x8C\xE2\x98\x8D", HEART, SAME);
    // U+1F534 and U+A5 use the same place in a hash table
    res &= check(all, "Test COLR", PLAIN, "\xF0\x9F\x94\xB4", "\xC2\xA5", SAME);

    res &= check_switching(all, "Test Text", PLAIN, "A" EMOJI HEART);
    res &= check_switching(all, "Test COLR", PLAIN, EMOJI CLOUD SUN);
    res &= check_switching(all, NULL, "Test COLR", HEART);
    res &= check_switching(all, "Test Text", PLAIN, HEART "A");

    // Bitmaps have no plain glyphs, so anything else is better
    const char *bitmaps = "font1.ttf color/cbdt.ttf";
    c = (Context) {0};
    ready = init(&c, bitmaps, NULL);
    if (ready)
        render(&c, "Test CBDT", "", any, true, pixels);
    done(&c);
    if (ready && is_colored(pixels)) {
        res &= check(bitmaps, NULL, PLAIN, "", HEART, COLOR);
        res &= check(bitmaps, "Test CBDT", PLAIN, "", HEART, COLOR);
        res &= check("color/text.ttf color/cbdt.ttf", "Test Text", "Test CBDT", "", HEART, COLOR);
        res &= check("font1.ttf colr/colr.ttf color/cbdt.ttf", "Test CBDT", PLAIN, "", HEART, WHITE);
        res &= check("font1.ttf color/cbdt.ttf color/text.ttf", "Test Text", PLAIN, EMOJI, HEART, SAME);
        res &= check_switching("font1.ttf color/cbdt.ttf color/text.ttf", "Test Text", PLAIN, "A" EMOJI HEART);
    } else {
        printf("Color glyphs are missing, FreeType may lack support for PNG\n");
    }

    printf(res ? "All checks passed\n" : "Some checks failed\n");
    return !res;
}
