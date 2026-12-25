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
 * Tests colors of scripts with 16 bits per component.
 */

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

#define EXIT_SKIPPED 77

static int failures = 0;
static int n_warnings, n_missing;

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

static void msg_callback(int level, const char *fmt, va_list va, void *data)
{
    (void) va;
    (void) data;
    if (level <= 2 && strstr(fmt, "Ignoring invalid"))
        n_warnings++;
    if (level <= 2 && strstr(fmt, "no style named"))
        n_missing++;
}

typedef struct {
    uint16_t r, g, b;
} Color;

#define COLOR(r, g, b) ((Color) { r, g, b })
// Same as a color with 8 bits
#define COLOR8(r, g, b) COLOR(257 * (r), 257 * (g), 257 * (b))

static ASS_Library *lib;
static ASS_Renderer *renderer;
static ASS_Compositor *comp;

#define FORMAT \
    "Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, " \
    "BackColour, BorderStyle, Outline, Shadow"
#define FORMAT16 \
    ", PrimaryColour16, SecondaryColour16, OutlineColour16, BackColour16"
#define STYLE8 "&H00102030,&H00405060,&H00708090,&H00A0B0C0,1,0,0"

// Primary, secondary, outline and back color in Deep. None is close to STYLE8.
#define STYLE16 "&H112233445566,&H223344556677,&H334455667788,&H445566778899"
#define PRIMARY16   COLOR(0x5566, 0x3344, 0x1122)
#define SECONDARY16 COLOR(0x6677, 0x4455, 0x2233)
#define OUTLINE16   COLOR(0x7788, 0x5566, 0x3344)
#define BACK16      COLOR(0x8899, 0x6677, 0x4455)

static ASS_Track *create_track_with_info(const char *info, const char *styles, const char *events)
{
    static const char start[] =
        "[Script Info]\n"
        "ScriptType: v4.00+\n"
        "PlayResX: 320\n"
        "PlayResY: 180\n";
    static const char middle[] =
        "\n[Events]\n"
        "Format: Layer, Start, End, Style, Text\n";
    size_t size = sizeof(start) + sizeof(middle) + strlen(info) + strlen(styles) + strlen(events) + 32;
    char *buf = check_alloc(malloc(size));
    int len = snprintf(buf, size, "%s%s\n[V4+ Styles]\n%s%s%s", start, info, styles, middle, events);
    ASS_Track *track = check_alloc(ass_read_memory(lib, buf, len, NULL));
    free(buf);
    return track;
}

static ASS_Track *create_track(const char *styles, const char *events)
{
    return create_track_with_info("", styles, events);
}

static ASS_Track *create_default_track(const char *events)
{
    return create_track(
        "Format: " FORMAT FORMAT16 "\n"
        "Style: Default,Font,40," STYLE8 "\n"
        "Style: Deep,Font,40," STYLE8 "," STYLE16, events);
}

#define BOX "m 0 0 l 100 0 100 50 0 50"
#define EVENT(style, overrides) \
    "Dialogue: 0,0:00:00.00,0:00:10.00," style ",{\\an7\\pos(50,50)\\p1" overrides "}" BOX "\n"

/**
 * \brief Get the color of the topmost region at a position, which has to be opaque.
 */
static Color get_pixel(const ASS_Frame *frame, int x, int y)
{
    Color color = {0};
    bool found = false;
    for (const ASS_Region *r = frame->regions; r; r = r->next) {
        if (x < r->dst_x || x >= r->dst_x + r->w || y < r->dst_y || y >= r->dst_y + r->h)
            continue;
        const uint16_t *pos = (const uint16_t *)
            ((const uint8_t *) r->bitmap + (ptrdiff_t) (y - r->dst_y) * r->stride);
        pos += 4 * (x - r->dst_x);
        CHECK(pos[3] == 65535);
        color = COLOR(pos[0], pos[1], pos[2]);
        found = true;
    }
    CHECK(found);
    return color;
}

static const ASS_Frame *render(ASS_Track *track, long long now, int *change)
{
    return check_alloc((void *) ass_compositor_render(comp, track, now, change));
}

static Color render_pixel(ASS_Track *track, long long now, int x, int y)
{
    const ASS_Frame *frame = render(track, now, NULL);
    Color color = get_pixel(frame, x, y);
    ass_frame_unref(frame);
    return color;
}

static bool is_equal(Color a, Color b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

static void check_color(int line, const char *text, Color color, Color expected)
{
    if (is_equal(color, expected))
        return;
    printf("%s:%d: '%s' is %04X %04X %04X instead of %04X %04X %04X\n", __FILE__, line, text,
           color.r, color.g, color.b, expected.r, expected.g, expected.b);
    failures++;
}

// Closest color with 8 bits
static uint32_t to_8bit(Color color)
{
    return (uint32_t) lround(color.r / 257.) << 24 |
           (uint32_t) lround(color.g / 257.) << 16 |
           (uint32_t) lround(color.b / 257.) << 8;
}

/**
 * \brief Check the color of a box, and also the output without compositor.
 */
static void check_box(int line, const char *style, const char *overrides, long long now,
                      Color expected, int warnings)
{
    char events[512];
    snprintf(events, sizeof(events),
             "Dialogue: 0,0:00:00.00,0:00:10.00,%s,{\\an7\\pos(50,50)\\p1%s}" BOX "\n",
             style, overrides);
    ASS_Track *track = create_default_track(events);
    n_warnings = 0;
    check_color(line, overrides, render_pixel(track, now, 100, 75), expected);
    const ASS_Image *img = ass_render_frame(renderer, track, now, NULL);
    // Only once, no matter how often it's rendered
    if (n_warnings != warnings) {
        printf("%s:%d: '%s' has %d warnings\n", __FILE__, line, overrides, n_warnings);
        failures++;
    }
    if (!img || img->color != to_8bit(expected)) {
        printf("%s:%d: '%s' is %08X without compositor\n", __FILE__, line, overrides,
               img ? (unsigned) img->color : 0);
        failures++;
    }
    ass_free_track(track);
}

#define CHECK_BOX(style, overrides, now, expected) \
    check_box(__LINE__, style, overrides, now, expected, 0)
#define CHECK_INVALID(overrides) \
    check_box(__LINE__, "Default", overrides, 0, COLOR8(1, 2, 3), 1)

static void test_tags(void)
{
    // Formats
    CHECK_BOX("Default", "\\1hc&H123456789ABC&", 0, COLOR(0x9ABC, 0x5678, 0x1234));
    CHECK_BOX("Default", "\\1hc&h123456789abc", 0, COLOR(0x9ABC, 0x5678, 0x1234));
    CHECK_BOX("Default", "\\1hc123456789ABC&", 0, COLOR(0x9ABC, 0x5678, 0x1234));
    CHECK_BOX("Default", "\\1hc123456789ABC", 0, COLOR(0x9ABC, 0x5678, 0x1234));
    CHECK_BOX("Default", "\\1hc&H123456789ABC& ", 0, COLOR(0x9ABC, 0x5678, 0x1234));
    CHECK_BOX("Default", "\\1hc(&H123456789ABC&)", 0, COLOR(0x9ABC, 0x5678, 0x1234));
    CHECK_BOX("Default", "\\1hc&H000000000000&", 0, COLOR(0, 0, 0));
    CHECK_BOX("Default", "\\1hc&HFFFFFFFFFFFF&", 0, COLOR(0xFFFF, 0xFFFF, 0xFFFF));

    // Everything else is ignored
#define FALLBACK "\\1c&H030201&"
    CHECK_INVALID(FALLBACK "\\1hc&H123456789AB&");
    CHECK_INVALID(FALLBACK "\\1hc&H123456789ABCD&");
    CHECK_INVALID(FALLBACK "\\1hc&H123456&");
    CHECK_INVALID(FALLBACK "\\1hc &H123456789ABC&");
    CHECK_INVALID(FALLBACK "\\1hc&H123456789ABG&");
    CHECK_INVALID(FALLBACK "\\1hc&H1234 56789ABC&");
    CHECK_INVALID(FALLBACK "\\1hc&H-23456789ABC&");
    CHECK_INVALID(FALLBACK "\\1hc&H0x3456789ABC&");
    CHECK_INVALID(FALLBACK "\\1hc&&H123456789ABC&");
    CHECK_INVALID(FALLBACK "\\1hc&H123456789ABC&&");
    CHECK_INVALID(FALLBACK "\\1hcH123456789ABC&");
    CHECK_INVALID(FALLBACK "\\1hc&123456789ABC&");
    CHECK_INVALID(FALLBACK "\\1hc&H&");
    CHECK_INVALID(FALLBACK "\\1hc&");
    CHECK_INVALID(FALLBACK "\\t(\\1hc&H123456&)");

    // The last one wins
    CHECK_BOX("Default", FALLBACK "\\1hc&H123456789ABC&", 0, COLOR(0x9ABC, 0x5678, 0x1234));
    CHECK_BOX("Default", "\\1hc&H123456789ABC&\\1c&H030201&", 0, COLOR8(1, 2, 3));
    CHECK_BOX("Default", "\\1hc&H123456789ABC&\\c&H030201&", 0, COLOR8(1, 2, 3));
    CHECK_BOX("Default", "\\1hc&H123456789ABC&\\2c&H030201&\\3c&H030201&\\4c&H030201&", 0,
              COLOR(0x9ABC, 0x5678, 0x1234));

    // Resets
    CHECK_BOX("Default", "\\1hc&H123456789ABC&\\1hc", 0, COLOR8(0x30, 0x20, 0x10));
    CHECK_BOX("Default", "\\1hc&H123456789ABC&\\1c", 0, COLOR8(0x30, 0x20, 0x10));
    CHECK_BOX("Deep", "\\1hc&H123456789ABC&\\1hc", 0, PRIMARY16);
    CHECK_BOX("Deep", "\\1c&H030201&\\1hc", 0, PRIMARY16);
    CHECK_BOX("Deep", "\\1c&H030201&\\1c", 0, PRIMARY16);
    CHECK_BOX("Deep", "\\1c&H030201&\\r", 0, PRIMARY16);
    CHECK_BOX("Deep", "\\rDefault", 0, COLOR8(0x30, 0x20, 0x10));
    CHECK_BOX("Default", "\\1hc&H123456789ABC&\\rDeep", 0, PRIMARY16);
    CHECK_BOX("Default", "\\1hc&H123456789ABC&\\r", 0, COLOR8(0x30, 0x20, 0x10));

    // Alpha is independent
    CHECK_BOX("Default", "\\1hc&H123456789ABC&\\1a&H80&\\alpha&H00&", 0,
              COLOR(0x9ABC, 0x5678, 0x1234));
}

static void test_styles(void)
{
    CHECK_BOX("Deep", "", 0, PRIMARY16);
    CHECK_BOX("Default", "", 0, COLOR8(0x30, 0x20, 0x10));

    static const struct {
        const char *value;
        Color color;
        bool valid;
    } values[] = {
        { "&H123456789ABC",      { 0x9ABC, 0x5678, 0x1234 }, true },
        { "&h123456789abc&",     { 0x9ABC, 0x5678, 0x1234 }, true },
        { "  123456789ABC\t",    { 0x9ABC, 0x5678, 0x1234 }, true },
        // Empty columns aren't set
        { "",                    { 257 * 0x30, 257 * 0x20, 257 * 0x10 }, true },
        { " \t ",                 { 257 * 0x30, 257 * 0x20, 257 * 0x10 }, true },
        { "&H00123456789ABC",    { 257 * 0x30, 257 * 0x20, 257 * 0x10 }, false },
        { "&H123456",            { 257 * 0x30, 257 * 0x20, 257 * 0x10 }, false },
        { "&H123456789AB",       { 257 * 0x30, 257 * 0x20, 257 * 0x10 }, false },
        { "0x123456789ABC",      { 257 * 0x30, 257 * 0x20, 257 * 0x10 }, false },
        { "&H123456789ABX",      { 257 * 0x30, 257 * 0x20, 257 * 0x10 }, false },
        { "20015998341819",      { 257 * 0x30, 257 * 0x20, 257 * 0x10 }, false },
    };
    char styles[512];
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        // The order of the columns doesn't matter
        for (int first = 0; first < 2; first++) {
            if (first)
                snprintf(styles, sizeof(styles),
                         "Format: PrimaryColour16, " FORMAT "\nStyle: %s,Default,Font,40," STYLE8,
                         values[i].value);
            else
                snprintf(styles, sizeof(styles),
                         "Format: " FORMAT ", PrimaryColour16\nStyle: Default,Font,40," STYLE8 ",%s",
                         values[i].value);
            n_warnings = 0;
            ASS_Track *track = create_track(styles, EVENT("Default", ""));
            CHECK(n_warnings == !values[i].valid);
            check_color(__LINE__, styles, render_pixel(track, 0, 100, 75), values[i].color);
            ass_free_track(track);
        }
    }

    // Only some of the columns
    const struct {
        const char *cells;
        Color primary, outline, back;
    } partial[] = {
        { ",,,,", COLOR8(0x30, 0x20, 0x10), COLOR8(0x90, 0x80, 0x70), COLOR8(0xC0, 0xB0, 0xA0) },
        { ",,,&H334455667788,", COLOR8(0x30, 0x20, 0x10), OUTLINE16, COLOR8(0xC0, 0xB0, 0xA0) },
        { ", , \t, &H334455667788 , ", COLOR8(0x30, 0x20, 0x10), OUTLINE16, COLOR8(0xC0, 0xB0, 0xA0) },
        { ",&H112233445566,,,&H445566778899", PRIMARY16, COLOR8(0x90, 0x80, 0x70), BACK16 },
    };
    for (size_t i = 0; i < sizeof(partial) / sizeof(partial[0]); i++) {
        snprintf(styles, sizeof(styles),
                 "Format: " FORMAT FORMAT16 "\nStyle: Default,Font,40," STYLE8 "%s",
                 partial[i].cells);
        n_warnings = 0;
        ASS_Track *track = create_track(styles, EVENT("Default", "\\bord10\\shad20"));
        CHECK(!n_warnings);
        check_color(__LINE__, partial[i].cells, render_pixel(track, 0, 100, 75), partial[i].primary);
        check_color(__LINE__, partial[i].cells, render_pixel(track, 0, 45, 75), partial[i].outline);
        check_color(__LINE__, partial[i].cells, render_pixel(track, 0, 175, 75), partial[i].back);
        ass_free_track(track);
    }

    // More styles than are allocated at once, only some with 16 bits
    char many[60 * 160] = "Format: " FORMAT FORMAT16 "\n", events[60 * 100] = "";
    for (int i = 0; i < 60; i++) {
        size_t len = strlen(many);
        snprintf(many + len, sizeof(many) - len, "Style: S%d,Font,40," STYLE8 "%s%04X\n", i,
                 i % 7 ? "" : ",&H11112222", i % 7 ? 0 : 1000 * i);
        len = strlen(events);
        snprintf(events + len, sizeof(events) - len,
                 "Dialogue: 0,0:00:%02d.00,0:00:%02d.99,S%d,{\\an7\\pos(50,50)\\p1}" BOX "\n", i, i, i);
    }
    ASS_Track *track = create_track(many, events);
    CHECK(track->n_styles == 61);
    for (int i = 0; i < 60; i++)
        check_color(__LINE__, "many", render_pixel(track, 1000 * i, 100, 75),
                    i % 7 ? COLOR8(0x30, 0x20, 0x10) : COLOR(1000 * i, 0x2222, 0x1111));
    ass_free_track(track);
}

static void test_style_headers(void)
{
#define PRIMARY8    COLOR8(0x30, 0x20, 0x10)
#define SECONDARY8  COLOR8(0x60, 0x50, 0x40)
#define OUTLINE8    COLOR8(0x90, 0x80, 0x70)
#define BACK8       COLOR8(0xC0, 0xB0, 0xA0)
#define P16 "Style PrimaryColour16: &H112233445566&=Sign"
#define OTHER16 COLOR(0x9ABC, 0x5678, 0x1234)
    const struct {
        const char *info;
        Color primary, secondary, outline, back;
        int n_warnings, n_missing;
    } tests[] = {
        { "", PRIMARY8, SECONDARY8, OUTLINE8, BACK8 },
        { P16, PRIMARY16, SECONDARY8, OUTLINE8, BACK8 },
        { "Style SecondaryColour16: &H223344556677&=Sign", PRIMARY8, SECONDARY16, OUTLINE8, BACK8 },
        { "Style OutlineColour16: &H334455667788&=Sign", PRIMARY8, SECONDARY8, OUTLINE16, BACK8 },
        { "Style BackColour16: &H445566778899&=Sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK16 },
        { P16 "\nStyle SecondaryColour16: &H223344556677&=Sign\nStyle OutlineColour16: "
          "&H334455667788&=Sign\nStyle BackColour16: &H445566778899&=Sign",
          PRIMARY16, SECONDARY16, OUTLINE16, BACK16 },
        // Values
        { "Style PrimaryColour16:112233445566=Sign", PRIMARY16, SECONDARY8, OUTLINE8, BACK8 },
        { "Style PrimaryColour16: \t &h12345678abcd& \t = \t Default \t , Sign ",
          COLOR(0xABCD, 0x5678, 0x1234), SECONDARY8, OUTLINE8, BACK8 },
        { "Style PrimaryColour16: &H112233&=Sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK8, 1 },
        { "Style PrimaryColour16: &H00112233445566&=Sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK8, 1 },
        { "Style PrimaryColour16: 0x112233445566=Sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK8, 1 },
        { "Style PrimaryColour16: =Sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK8, 1 },
        { "Style PrimaryColour16: &H112233445566&", PRIMARY8, SECONDARY8, OUTLINE8, BACK8, 1 },
        { "Style PrimaryColour16:", PRIMARY8, SECONDARY8, OUTLINE8, BACK8, 1 },
        { P16 "\nStyle PrimaryColour16: x=Sign", PRIMARY16, SECONDARY8, OUTLINE8, BACK8, 1 },
        // Names of styles
        { "Style PrimaryColour16: &H112233445566&=", PRIMARY8, SECONDARY8, OUTLINE8, BACK8 },
        { "Style PrimaryColour16: &H112233445566&=Default", PRIMARY8, SECONDARY8, OUTLINE8, BACK8 },
        { "Style PrimaryColour16: &H112233445566&=sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK8, 0, 1 },
        { P16 "\nStyle PrimaryColour16: &H123456789ABC&=Sign", OTHER16, SECONDARY8, OUTLINE8, BACK8 },
        { "Style PrimaryColour16: &H123456789ABC&=Sign\n" P16, PRIMARY16, SECONDARY8, OUTLINE8, BACK8 },
        // Together with other headers for the same style
        { P16 "\nStyle Role: Typesetting=Sign\nStyle Group: Songs=Sign",
          PRIMARY16, SECONDARY8, OUTLINE8, BACK8 },
        // Unknown headers are just ignored
        { "Style PrimaryColour: &H112233445566&=Sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK8 },
        { "Style primarycolour16: &H112233445566&=Sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK8 },
        { "Style PrimaryColour16 : &H112233445566&=Sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK8 },
        { "Style PrimaryColour16", PRIMARY8, SECONDARY8, OUTLINE8, BACK8 },
        { "Style ", PRIMARY8, SECONDARY8, OUTLINE8, BACK8 },
        { "PrimaryColour16: &H112233445566&=Sign", PRIMARY8, SECONDARY8, OUTLINE8, BACK8 },
    };
    static const char styles[] = "Format: " FORMAT "\nStyle: Default,Font,40," STYLE8
                                 "\nStyle: Sign,Font,40," STYLE8 "\n";
    static const char events[] = EVENT("Sign", "\\bord10\\shad20\\kf1000");
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        // It doesn't matter if styles already are defined
        for (int later = 0; later < 2; later++) {
            char buf[1024];
            snprintf(buf, sizeof(buf), "%s[Script Info]\n%s\n", styles, later ? tests[i].info : "");
            n_warnings = n_missing = 0;
            ASS_Track *track = create_track_with_info(later ? "" : tests[i].info, buf, events);
            CHECK(n_warnings == tests[i].n_warnings && n_missing == tests[i].n_missing);
            check_color(__LINE__, tests[i].info, render_pixel(track, 5000, 60, 75), tests[i].primary);
            check_color(__LINE__, tests[i].info, render_pixel(track, 5000, 140, 75), tests[i].secondary);
            check_color(__LINE__, tests[i].info, render_pixel(track, 5000, 45, 75), tests[i].outline);
            check_color(__LINE__, tests[i].info, render_pixel(track, 5000, 175, 75), tests[i].back);
            // Not visible to the application
            CHECK(track->styles[track->n_styles - 1].PrimaryColour == 0x30201000);
            ass_free_track(track);
        }
    }

    // Headers are more important than columns
    for (int later = 0; later < 2; later++) {
        ASS_Track *track = create_track_with_info(
            later ? "" : "Style PrimaryColour16: &H123456789ABC&=Deep",
            later ? "Format: " FORMAT FORMAT16 "\nStyle: Deep,Font,40," STYLE8 "," STYLE16
                    "\n[Script Info]\nStyle PrimaryColour16: &H123456789ABC&=Deep" :
                    "Format: " FORMAT FORMAT16 "\nStyle: Deep,Font,40," STYLE8 "," STYLE16,
            EVENT("Deep", "\\bord10"));
        check_color(__LINE__, "header and column", render_pixel(track, 0, 100, 75), OTHER16);
        check_color(__LINE__, "header and column", render_pixel(track, 0, 45, 75), OUTLINE16);
        ass_free_track(track);
    }

    // Forced colors and changes by the application are used instead
    char forced[] = "Sign.PrimaryColour=&H00030201";
    char *list[] = { forced, NULL };
    for (int i = 0; i < 2; i++) {
        const Color expected = i ? COLOR8(1, 2, 3) : PRIMARY16;
        ass_set_style_overrides(lib, i ? list : NULL);
        ASS_Track *track = create_track_with_info(P16, styles, EVENT("Sign", ""));
        check_color(__LINE__, "forced", render_pixel(track, 0, 100, 75), expected);
        ASS_Style *style = track->styles + track->n_styles - 1;
        style->PrimaryColour |= 0x40;
        const ASS_Image *img = ass_render_frame(renderer, track, 0, NULL);
        CHECK(img && img->color == (to_8bit(expected) | 0x40));
        style->PrimaryColour = 0x04050600;
        check_color(__LINE__, "changed", render_pixel(track, 0, 100, 75), COLOR8(4, 5, 6));
        ass_free_track(track);
    }
    ass_set_style_overrides(lib, NULL);
}

// Changes by the application
static void test_api(void)
{
    ASS_Track *track = create_default_track(EVENT("Deep", ""));
    int sid = track->n_styles - 1;
    ASS_Style *style = track->styles + sid;
    CHECK(style->PrimaryColour == 0x30201000);
    check_color(__LINE__, "unchanged", render_pixel(track, 0, 100, 75), PRIMARY16);
    style->PrimaryColour = 0x01020300;
    check_color(__LINE__, "changed", render_pixel(track, 0, 100, 75), COLOR8(1, 2, 3));
    CHECK(style->PrimaryColour == 0x01020300);
    ass_free_track(track);

    // Only the alpha
    track = create_default_track(EVENT("Deep", ""));
    track->styles[sid].PrimaryColour |= 0x80;
    ASS_Image *img = ass_render_frame(renderer, track, 0, NULL);
    CHECK(img && img->color == (to_8bit(PRIMARY16) | 0x80));

    // A new style using the same memory doesn't get old colors
    ass_free_style(track, sid);
    track->n_styles--;
    CHECK(ass_alloc_style(track) == sid);
    style = track->styles + sid;
    style->Name = check_alloc(calloc(1, 5));
    style->FontName = check_alloc(calloc(1, 5));
    style->FontSize = 40;
    style->PrimaryColour = 0x30201000;
    style->ScaleX = style->ScaleY = 1;
    check_color(__LINE__, "new style", render_pixel(track, 0, 100, 75), COLOR8(0x30, 0x20, 0x10));
    ass_free_track(track);

    // Selective overrides only replace colors of styles
    static const struct {
        const char *overrides;
        int bits;
        Color color;
    } cases[] = {
        { "",                        0,                       { 0x5566, 0x3344, 0x1122 } },
        { "",                        ASS_OVERRIDE_BIT_COLORS, { 257 * 1, 257 * 2, 257 * 3 } },
        { "",                        ASS_OVERRIDE_BIT_STYLE,  { 257 * 1, 257 * 2, 257 * 3 } },
        { "\\1hc",                   ASS_OVERRIDE_BIT_COLORS, { 257 * 1, 257 * 2, 257 * 3 } },
        { "\\r",                     ASS_OVERRIDE_BIT_COLORS, { 257 * 1, 257 * 2, 257 * 3 } },
        // Same as for \1c
        { "\\1c&H060504&",           ASS_OVERRIDE_BIT_COLORS, { 257 * 4, 257 * 5, 257 * 6 } },
        { "\\1hc&H060605050404&",    ASS_OVERRIDE_BIT_COLORS, { 257 * 4, 257 * 5, 257 * 6 } },
    };
    ASS_Style user = {
        .FontName = "Font", .FontSize = 40, .ScaleX = 1, .ScaleY = 1, .BorderStyle = 1,
        .PrimaryColour = 0x01020300,
    };
    ass_set_selective_style_override(renderer, &user);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        // Events with positions or drawings aren't overridden
        char events[256];
        snprintf(events, sizeof(events),
                 "Dialogue: 0,0:00:00.00,0:00:10.00,Deep,{\\an7%s}H\n", cases[i].overrides);
        track = create_default_track(events);
        ass_set_selective_style_override_enabled(renderer, cases[i].bits);
        const ASS_Frame *frame = render(track, 0, NULL);
        int n_opaque = 0;
        for (const ASS_Region *r = frame->regions; r; r = r->next)
            for (int y = 0; y < r->h; y++) {
                const uint16_t *row = (const uint16_t *)
                    ((const uint8_t *) r->bitmap + (ptrdiff_t) y * r->stride);
                for (int x = 0; x < 4 * r->w; x += 4) {
                    if (row[x + 3] != 65535)
                        continue;
                    Color color = { row[x], row[x + 1], row[x + 2] };
                    if (!n_opaque++)
                        check_color(__LINE__, cases[i].overrides, color, cases[i].color);
                }
            }
        CHECK(n_opaque);
        ass_frame_unref(frame);
        ass_free_track(track);
    }

    // Even if the color is the same as the fallback of the style
    user.PrimaryColour = 0x30201000;
    ass_set_selective_style_override(renderer, &user);
    ass_set_selective_style_override_enabled(renderer, ASS_OVERRIDE_BIT_COLORS);
    track = create_default_track("Dialogue: 0,0:00:00.00,0:00:10.00,Deep,{\\an7}H\n");
    const ASS_Frame *frame = render(track, 0, NULL);
    Color color = {0};
    for (const ASS_Region *r = frame->regions; r; r = r->next)
        for (int y = 0; y < r->h; y++) {
            const uint16_t *row = (const uint16_t *)
                ((const uint8_t *) r->bitmap + (ptrdiff_t) y * r->stride);
            for (int x = 0; x < 4 * r->w; x += 4)
                if (row[x + 3] == 65535)
                    color = COLOR(row[x], row[x + 1], row[x + 2]);
        }
    check_color(__LINE__, "same as fallback", color, COLOR8(0x30, 0x20, 0x10));
    ass_frame_unref(frame);
    ass_free_track(track);
    ass_set_selective_style_override_enabled(renderer, 0);

    // Forced styles
    static const struct {
        char *list[3];
        Color color;
    } forced[] = {
        { { "Deep.PrimaryColour=&H00030201" }, { 257 * 1, 257 * 2, 257 * 3 } },
        // It's replaced even if it's the same as the fallback
        { { "PrimaryColour=&H00102030" }, { 257 * 0x30, 257 * 0x20, 257 * 0x10 } },
        { { "Deep.PrimaryColour16=&H123456789ABC" }, { 0x9ABC, 0x5678, 0x1234 } },
        { { "PrimaryColour=&H00030201", "PrimaryColour16=&H123456789ABC" }, { 0x9ABC, 0x5678, 0x1234 } },
        { { "PrimaryColour16=&H123456789ABC", "PrimaryColour=&H00030201" }, { 257 * 1, 257 * 2, 257 * 3 } },
        { { "PrimaryColour16=&H123456" }, { 0x5566, 0x3344, 0x1122 } },
        { { "SecondaryColour=&H00030201" }, { 0x5566, 0x3344, 0x1122 } },
    };
    for (size_t i = 0; i < sizeof(forced) / sizeof(forced[0]); i++) {
        char buf[2][64];
        char *list[3] = {0};
        for (int j = 0; j < 2 && forced[i].list[j]; j++) {
            snprintf(buf[j], sizeof(buf[j]), "%s", forced[i].list[j]);
            list[j] = buf[j];
        }
        ass_set_style_overrides(lib, list);
        track = create_default_track(EVENT("Deep", ""));
        ass_process_force_style(track);
        check_color(__LINE__, forced[i].list[0], render_pixel(track, 0, 100, 75), forced[i].color);
        ass_free_track(track);
    }
    ass_set_style_overrides(lib, NULL);
}

// Every place where the different colors are used
static void test_uses(void)
{
    // Karaoke
    ASS_Track *track = create_default_track(EVENT("Deep", "\\kf200"));
    check_color(__LINE__, "\\kf left", render_pixel(track, 1000, 60, 75), PRIMARY16);
    check_color(__LINE__, "\\kf right", render_pixel(track, 1000, 140, 75), SECONDARY16);
    ass_free_track(track);
    track = create_default_track(EVENT("Default", "\\kf200\\1hc&H100110021003&\\2hc&H100410051006&"));
    check_color(__LINE__, "\\kf left", render_pixel(track, 1000, 60, 75), COLOR(0x1003, 0x1002, 0x1001));
    check_color(__LINE__, "\\kf right", render_pixel(track, 1000, 140, 75), COLOR(0x1006, 0x1005, 0x1004));
    ass_free_track(track);
    track = create_default_track(EVENT("Deep", "\\kt100\\k100"));
    check_color(__LINE__, "\\k before", render_pixel(track, 500, 100, 75), SECONDARY16);
    check_color(__LINE__, "\\k after", render_pixel(track, 1500, 100, 75), PRIMARY16);
    ass_free_track(track);

    // Border and shadow
    track = create_default_track(EVENT("Deep", "\\bord10\\shad20"));
    check_color(__LINE__, "border", render_pixel(track, 0, 45, 75), OUTLINE16);
    check_color(__LINE__, "shadow", render_pixel(track, 0, 175, 75), BACK16);
    ass_free_track(track);
    track = create_default_track(EVENT("Deep",
        "\\bord10\\shad20\\3hc&H100110021003&\\4hc&H100410051006&\\iclip(0,0,1,1)"));
    check_color(__LINE__, "\\3hc", render_pixel(track, 0, 45, 75), COLOR(0x1003, 0x1002, 0x1001));
    check_color(__LINE__, "\\4hc", render_pixel(track, 0, 175, 75), COLOR(0x1006, 0x1005, 0x1004));
    ass_free_track(track);

    // Box around the whole event
    track = create_track(
        "Format: " FORMAT FORMAT16 "\n"
        "Style: Deep,Font,40,&H0,&H0,&H0,&H0,4,0,10," STYLE16,
        "Dialogue: 0,0:00:00.00,0:00:05.00,Deep,{\\an5}H\n"
        "Dialogue: 0,0:00:05.00,0:00:10.00,Deep,{\\an5\\4hc&H100410051006&}H\n");
    for (int now = 0; now < 10000; now += 5000) {
        const ASS_Frame *frame = render(track, now, NULL);
        CHECK(frame->regions);
        if (frame->regions)
            check_color(__LINE__, "box",
                        get_pixel(frame, frame->regions->dst_x + 1, frame->regions->dst_y + 1),
                        now ? COLOR(0x1006, 0x1005, 0x1004) : BACK16);
        ass_frame_unref(frame);
    }
    ass_free_track(track);

    // Glyphs which are only different with 16 bits, and would be the same run otherwise
    track = create_default_track(
        "Dialogue: 0,0:00:00.00,0:00:10.00,Default,"
        "{\\an7\\1hc&H100010001000&}H{\\1hc&H100010001001&}H\n");
    const ASS_Frame *frame = render(track, 0, NULL);
    int count[2] = {0};
    for (const ASS_Region *r = frame->regions; r; r = r->next)
        for (int y = 0; y < r->h; y++) {
            const uint16_t *row = (const uint16_t *)
                ((const uint8_t *) r->bitmap + (ptrdiff_t) y * r->stride);
            for (int x = 0; x < 4 * r->w; x += 4) {
                if (row[x + 3] != 65535)
                    continue;
                CHECK(row[x] == 0x1000 || row[x] == 0x1001);
                count[row[x] == 0x1001]++;
            }
        }
    CHECK(count[0] && count[1]);
    ass_frame_unref(frame);
    ass_free_track(track);
}

static void test_changes(void)
{
    ASS_Track *track = create_default_track(
#define CHANGE(start, end, color) \
        "Dialogue: 0,0:00:0" start ".00,0:00:0" end ".00,Default," \
        "{\\an7\\pos(50,50)\\p1\\1hc" color "}" BOX "\n"
        CHANGE("0", "1", "&H100010001000&") CHANGE("1", "2", "&H100010001000&")
        CHANGE("2", "3", "&H100010001001&") CHANGE("3", "4", "&H100010011001&"));
    static const int expected[] = { 2, 0, 2, 2 };
    uint64_t last_id = 0;
    for (int i = 0; i < 4; i++) {
        int change = -1;
        const ASS_Frame *frame = render(track, 1000 * i, &change);
        CHECK(change == expected[i]);
        CHECK(frame->regions && !frame->regions->next);
        if (frame->regions) {
            CHECK((frame->regions->id != last_id) == !!expected[i]);
            last_id = frame->regions->id;
        }
        ass_frame_unref(frame);
    }
    ass_free_track(track);
}

static double interpolate(int from, int to, double pos)
{
    return from + (to - from) * pos;
}

static void check_animation(const char *overrides, Color from, Color to)
{
    char events[512];
    snprintf(events, sizeof(events),
             "Dialogue: 0,0:00:00.00,0:00:10.00,Default,{\\an7\\pos(50,50)\\p1%s}" BOX "\n", overrides);
    ASS_Track *track = create_default_track(events);
    double error = 0;
    int n_changes = 0;
    Color last = {0};
    for (int now = 0; now <= 1000; now += 5) {
        Color color = render_pixel(track, now, 100, 75);
        double pos = now / 1000.;
        error = fmax(error, fabs(color.r - interpolate(from.r, to.r, pos)));
        error = fmax(error, fabs(color.g - interpolate(from.g, to.g, pos)));
        error = fmax(error, fabs(color.b - interpolate(from.b, to.b, pos)));
        n_changes += now && !is_equal(color, last);
        last = color;
    }
    // Only rounded once, and never the same twice
    if (error > 0.501 || n_changes != 200) {
        printf("'%s': error of %g, %d changes\n", overrides, error, n_changes);
        failures++;
    }
    ass_free_track(track);
}

static void test_animations(void)
{
    // Less than two steps with 8 bits
    check_animation("\\1hc&H100010001000&\\t(0,1000,\\1hc&H110010C81200&)",
                    COLOR(0x1000, 0x1000, 0x1000), COLOR(0x1200, 0x10C8, 0x1100));
    check_animation("\\1hc&HFFFF00000000&\\t(0,1000,\\1hc&H0000FFFF8000&)",
                    COLOR(0, 0, 0xFFFF), COLOR(0x8000, 0xFFFF, 0));
    // From and to a color with 8 bits
    check_animation("\\1c&H030201&\\t(0,1000,\\1hc&H040003000200&)",
                    COLOR8(1, 2, 3), COLOR(0x200, 0x300, 0x400));
    check_animation("\\1hc&H040003000300&\\t(0,1000,\\1c&H030201&)",
                    COLOR(0x300, 0x300, 0x400), COLOR8(1, 2, 3));
    // Including the color for other renderers
    check_animation("\\1c&H101010&\\1hc&H100010001000&\\t(0,1000,\\1c&H111012&\\1hc&H110010C81200&)",
                    COLOR(0x1000, 0x1000, 0x1000), COLOR(0x1200, 0x10C8, 0x1100));
    check_animation("\\1c&H030201&\\t(0,1000,\\3c&H0&\\1c&H040302&\\2hc&H000000000000&\\1hc&H040003000200&)",
                    COLOR8(1, 2, 3), COLOR(0x200, 0x300, 0x400));
    // But not if they aren't in the same \t, or in between
    CHECK_BOX("Default", "\\1c&H000000&\\t(0,1000,\\1c&HFFFFFF&)\\t(0,1000,\\1hc&HFFFFFFFFFFFF&)", 500,
              COLOR(0xBFBF, 0xBFBF, 0xBFBF));
    CHECK_BOX("Default", "\\1c&H000000&\\t(0,1000,\\1c&HFFFFFF&\\1c\\1hc&HFFFFFFFFFFFF&)", 500,
              COLOR(0x9818, 0x9010, 0x8808));
    CHECK_BOX("Default", "\\1c&H000000&\\t(0,1000,\\1c&HFFFFFF&\\r\\1hc&HFFFFFFFFFFFF&)", 500,
              COLOR(0x9818, 0x9010, 0x8808));
    CHECK_BOX("Default", "\\1hc&H100010001000&\\t(1000,2000,\\1c&H030201&)", 0,
              COLOR(0x1000, 0x1000, 0x1000));
    CHECK_BOX("Default", "\\1hc&H100010001000&\\t(1000,2000,\\1c&H030201&)", 2000, COLOR8(1, 2, 3));
    // Commas, parentheses and values which aren't a number
    CHECK_BOX("Default", "\\t(0,1000,2,\\1hc(&H000000000000&)\\1c&H030201&)", 1000, COLOR8(1, 2, 3));
    CHECK_BOX("Default", "\\t(0,1000,-1,\\1hc&H000000000000&)", 0, COLOR(0, 0, 0));
}

// Perceptually uniform color of ITU-R BT.2124 for BT.2020 colors using PQ
static void pq_to_itp(const double rgb[3], double itp[3])
{
    const double m1 = 2610 / 16384., m2 = 2523 / 32., c1 = 3424 / 4096., c2 = 2413 / 128., c3 = 2392 / 128.;
    static const double rgb2lms[3][3] = {
        { 1688 / 4096., 2146 / 4096.,  262 / 4096. },
        {  683 / 4096., 2951 / 4096.,  462 / 4096. },
        {   99 / 4096.,  309 / 4096., 3688 / 4096. },
    };
    double linear[3], lms[3];
    for (int i = 0; i < 3; i++) {
        double val = pow(rgb[i], 1 / m2);
        linear[i] = pow(fmax(val - c1, 0) / (c2 - c3 * val), 1 / m1);
    }
    for (int i = 0; i < 3; i++) {
        double val = 0;
        for (int j = 0; j < 3; j++)
            val += rgb2lms[i][j] * linear[j];
        val = pow(val, m1);
        lms[i] = pow((c1 + c2 * val) / (1 + c3 * val), m2);
    }
    itp[0] = (lms[0] + lms[1]) / 2;
    itp[1] = (6610 * lms[0] - 13613 * lms[1] + 7003 * lms[2]) / 4096 / 2;
    itp[2] = (17933 * lms[0] - 17390 * lms[1] - 543 * lms[2]) / 4096;
}

/**
 * \brief Check that all values with less bits are preserved exactly.
 * \param with_8bit use \1c instead for comparison
 * \return maximum delta E ITP
 */
static double check_values(int bits, bool with_8bit)
{
    enum { MAX_EVENTS = 4096, EVENT_SIZE = 128 };
    int max = (1 << bits) - 1, n_events = max + 1;
    char *events = check_alloc(malloc(MAX_EVENTS * EVENT_SIZE));
    size_t len = 0;
    // Different values for each component
#define VALUE(i, k) (((i) * (2 * (k) + 1) + 37 * (k)) & max)
    for (int i = 0; i < n_events; i++) {
        char color[32];
        unsigned val[3];
        for (int k = 0; k < 3; k++)
            val[k] = lround(VALUE(i, k) * (with_8bit ? 255. : 65535.) / max);
        snprintf(color, sizeof(color), with_8bit ? "\\1c&H%02X%02X%02X&" : "\\1hc&H%04X%04X%04X&",
                 val[2], val[1], val[0]);
        len += snprintf(events + len, MAX_EVENTS * EVENT_SIZE - len,
                        "Dialogue: 0,0:00:%02d.%02d,0:00:%02d.%02d,Default,{\\an7\\p1%s}m 0 0 l 8 0 8 8 0 8\n",
                        i / 100, i % 100, (i + 1) / 100, (i + 1) % 100, color);
    }
    ASS_Track *track = create_default_track(events);
    free(events);

    double max_error = 0;
    int n_wrong = 0;
    for (int i = 0; i < n_events; i++) {
        Color color = render_pixel(track, 10 * i, 4, 4);
        const uint16_t res[3] = { color.r, color.g, color.b };
        double expected[3], actual[3], itp[2][3];
        for (int k = 0; k < 3; k++) {
            n_wrong += lround(res[k] * (double) max / 65535) != VALUE(i, k);
            expected[k] = VALUE(i, k) / (double) max;
            actual[k] = res[k] / 65535.;
        }
        pq_to_itp(expected, itp[0]);
        pq_to_itp(actual, itp[1]);
        double sum = 0;
        for (int k = 0; k < 3; k++)
            sum += (itp[0][k] - itp[1][k]) * (itp[0][k] - itp[1][k]);
        max_error = fmax(max_error, 720 * sqrt(sum));
    }
    printf("%d-bit PQ with %s: %d of %d components wrong, delta E ITP up to %.4f\n",
           bits, with_8bit ? "\\1c" : "\\1hc", n_wrong, 3 * n_events, max_error);
    CHECK(with_8bit == !!n_wrong);
    ass_free_track(track);
    return max_error;
}

// 10-bit and 12-bit PQ as in ITU-R BT.2100
static void test_pq(void)
{
    CHECK(check_values(10, false) < 0.02);
    CHECK(check_values(12, false) < 0.02);
    CHECK(check_values(10, true) > 1);

    // Many colors within a few steps with 8 bits
    char events[100 * 128] = "";
    size_t len = 0;
    for (int i = 0; i < 100; i++)
        len += snprintf(events + len, sizeof(events) - len,
                        "Dialogue: 0,0:00:00.00,0:00:10.00,Default,"
                        "{\\an7\\pos(%d,0)\\p1\\1hc&H%04X%04X%04X&}m 0 0 l 3 0 3 9 0 9\n",
                        3 * i, 0x8000 + 3 * i, 0x8000 + 2 * i, 0x8000 + i);
    ASS_Track *track = create_default_track(events);
    const ASS_Frame *frame = render(track, 0, NULL);
    for (int i = 0; i < 100; i++)
        check_color(__LINE__, "gradient", get_pixel(frame, 3 * i + 1, 4),
                    COLOR(0x8000 + i, 0x8000 + 2 * i, 0x8000 + 3 * i));
    ass_frame_unref(frame);
    ass_free_track(track);
}

int main(int argc, char *argv[])
{
    if (argc > 2) {
        printf("Usage: %s [<font-directory>]\n", argv[0]);
        return 1;
    }

    // Automake doesn't support arguments, but sets srcdir
    char font[4096];
    const char *srcdir = getenv("srcdir");
    if (argv[1])
        snprintf(font, sizeof(font), "%s/font1.ttf", argv[1]);
    else
        snprintf(font, sizeof(font), "%s/compare/test/font1.ttf", srcdir ? srcdir : ".");
    FILE *fp = fopen(font, "rb");
    if (!fp) {
        printf("Cannot open font '%s', skipping test\n", font);
        return EXIT_SKIPPED;
    }
    fclose(fp);

    lib = check_alloc(ass_library_init());
    ass_set_message_cb(lib, msg_callback, NULL);
    renderer = check_alloc(ass_renderer_init(lib));
    ass_set_fonts(renderer, font, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, WIDTH, HEIGHT);
    ass_set_frame_size(renderer, WIDTH, HEIGHT);
    comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA16));

    test_tags();
    test_styles();
    test_style_headers();
    test_api();
    test_uses();
    test_changes();
    test_animations();
    test_pq();

    ass_compositor_free(comp);
    ass_renderer_done(renderer);
    ass_library_done(lib);
    if (failures)
        printf("%d checks failed\n", failures);
    return failures ? 1 : 0;
}
