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
 * Tests how the role of events is found, and that style overrides depend on it.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ass.h"

// Overrides aren't scaled for this height
#define WIDTH  512
#define HEIGHT 288

#define EXIT_SKIPPED 77

static int failures = 0;
static int n_invalid, n_missing;    // number of warnings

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
    if (level > 2)
        return;
    if (strstr(fmt, "Ignoring invalid"))
        n_invalid++;
    if (strstr(fmt, "no style named"))
        n_missing++;
}

static ASS_Library *lib;

#define INFO \
    "[Script Info]\n" \
    "ScriptType: v4.00+\n" \
    "PlayResX: 512\n" \
    "PlayResY: 288\n"
#define STYLE_FORMAT \
    "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, " \
    "BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, " \
    "BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
#define STYLE(name) \
    "Style: " name ",Font,30,&H00102030,&H00405060,&H00708090,&H00A0B0C0," \
    "0,0,0,0,100,100,0,0,1,2,1,2,20,20,20,1\n"
#define EVENT_FORMAT \
    "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
#define EVENT(style, effect, text) \
    "Dialogue: 0,0:00:00.00,0:00:10.00," style ",,0,0,0," effect "," text "\n"

static ASS_Track *read_track(const char *fmt, ...)
{
    char buf[8192];
    va_list va;
    va_start(va, fmt);
    int len = vsnprintf(buf, sizeof(buf), fmt, va);
    va_end(va);
    if (len < 0 || len >= (int) sizeof(buf)) {
        printf("Script is too long!\n");
        exit(1);
    }
    return check_alloc(ass_read_memory(lib, buf, len, NULL));
}

static ASS_Renderer *create_renderer(const char *font_path)
{
    ASS_Renderer *renderer = check_alloc(ass_renderer_init(lib));
    ass_set_storage_size(renderer, WIDTH, HEIGHT);
    ass_set_frame_size(renderer, WIDTH, HEIGHT);
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    return renderer;
}

/**
 * \brief Get the role of everything at the start, or -1 if there is nothing.
 */
static int get_role(ASS_Compositor *comp, ASS_Track *track)
{
    const ASS_Frame *frame = check_alloc((void *) ass_compositor_render(comp, track, 0, NULL));
    int role = frame->regions ? (int) frame->regions->role : -1;
    for (const ASS_Region *r = frame->regions; r; r = r->next)
        CHECK((int) r->role == role);
    ass_frame_unref(frame);
    return role;
}

enum { D = ASS_ROLE_DIALOGUE, T = ASS_ROLE_TYPESETTING };

static void test_headers(ASS_Compositor *comp)
{
#define POS "{\\pos(50,50)}"
    static const struct {
        const char *info, *style, *text;
        int role, n_invalid, n_missing;
    } tests[] = {
        { "", "Sign", "Text", D },
        { "", "Sign", POS "Text", T },
        { "Style Role: Typesetting=Sign", "Sign", "Text", T },
        { "Style Role: Typesetting=Sign", "Default", "Text", D },
        { "Style Role: Dialogue=Sign", "Sign", "Text", D },
        { "Style Role: Dialogue=Sign", "Sign", POS "Text", D },
        { "Style Role: Dialogue=Sign", "Default", POS "Text", T },
        // Tags are more important
        { "Style Role: Typesetting=Sign", "Sign", "{dialogue}Text", D },
        { "Style Role: Typesetting=Sign", "Sign", "{dialogue}" POS "Text", D },
        { "Style Role: Dialogue=Sign", "Sign", "{ts}Text", T },
        { "Style Role: Typesetting=Sign", "Sign", "{\\b1}{dialogue}Text", T },
        // The style of the event is what matters
        { "Style Role: Typesetting=Sign", "Default", "{\\rSign}Text", D },
        { "Style Role: Typesetting=Sign", "Sign", "{\\rDefault}Text", T },
        // Lists
        { "Style Role: Typesetting=Default,Sign", "Sign", "Text", T },
        { "Style Role: Typesetting=Default,Sign", "Default", "Text", T },
        { "Style Role: Typesetting=Default,Sign", "Sign Small", "Text", D },
        { "Style Role:\t typeSETTING \t=\t Sign Small \t,\t Sign \t", "Sign", "Text", T },
        { "Style Role: Typesetting = Sign Small , Sign ", "Sign Small", "Text", T },
        { "Style Role:Typesetting=,, ,Sign,,", "Sign", "Text", T },
        { "Style Role: Typesetting=Sign\nStyle Role: Typesetting=Default", "Sign", "Text", T },
        { "Style Role: Typesetting=Sign\nStyle Role: Typesetting=Default", "Default", "Text", T },
        // The last one wins
        { "Style Role: Typesetting=Sign\nStyle Role: Dialogue=Sign", "Sign", POS "Text", D },
        { "Style Role: Dialogue=Sign\nStyle Role: Typesetting=Sign", "Sign", "Text", T },
        // Names of styles
        { "Style Role: Typesetting=A=B", "A=B", "Text", T },
        { "Style Role: Typesetting=*Sign", "Sign", "Text", T },
        { "Style Role: Typesetting=default", "Default", "Text", T },
        { "Style Role: Typesetting=**DEFAULT", "Default", "Text", T },
        { "Style Role: Typesetting=sign", "Sign", "Text", D, 0, 1 },
        { "Style Role: Typesetting=Sig,Sign,Signs", "Sign", "Text", T, 0, 2 },
        { "Style Role: Typesetting=Sign Small", "Sign", "Text", D },
        // Events without a valid style use the default one
        { "Style Role: Typesetting=Default", "Missing", "Text", T, 0, 2 },
        // Invalid
        { "Style Role: Typesetting=Sign\nStyle Role: Sign=Sign", "Sign", "Text", T, 1 },
        { "Style Role: Typesetting=Sign\nStyle Role: Signs=Sign", "Sign", "Text", T, 1 },
        { "Style Role: Typesetting Sign", "Sign", "Text", D, 1 },
        { "Style Role: =Sign", "Sign", "Text", D, 1 },
        { "Style Role: Typesetting", "Sign", "Text", D, 1 },
        { "Style Role:", "Sign", "Text", D, 1 },
        { "Style Role: Typesetting=", "Sign", "Text", D },
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        // Everything has to be the same if the header comes later
        for (int order = 0; order < 2; order++) {
            n_invalid = n_missing = 0;
            ASS_Track *track = read_track(
                INFO "%s\n[V4+ Styles]\n" STYLE_FORMAT
                STYLE("Default") STYLE("Sign") STYLE("Sign Small") STYLE("A=B")
                "[Script Info]\n%s\n"
                "[Events]\n" EVENT_FORMAT EVENT("%s", "", "%s") EVENT("%s", "", "%s"),
                order ? "" : tests[i].info, order ? tests[i].info : "",
                tests[i].style, tests[i].text, tests[i].style, tests[i].text);
            int role = get_role(comp, track);
            if (role != tests[i].role || n_invalid != tests[i].n_invalid ||
                    n_missing != tests[i].n_missing) {
                printf("wrong role (%d) or warnings (%d, %d), order %d: '%s', %s, %s\n", role,
                       n_invalid, n_missing, order, tests[i].info, tests[i].style, tests[i].text);
                failures++;
            }
            // Unlike with a column, there is no custom format line
            CHECK(track->ScaledBorderAndShadow == 0);
            ass_free_track(track);
        }
    }

    // The implicit style, which is used if there is no other one
    ASS_Track *track = read_track(INFO "Style Role: Typesetting=Default\n"
                                  "[Events]\n" EVENT_FORMAT EVENT("Default", "", "Text"));
    CHECK(get_role(comp, track) == T);
    ass_free_track(track);

    // Styles can be defined repeatedly
    track = read_track(INFO "Style Role: Typesetting=Sign\n"
                       "[V4+ Styles]\n" STYLE_FORMAT STYLE("Sign") STYLE("Sign")
                       "[Events]\n" EVENT_FORMAT EVENT("Sign", "", "Text"));
    CHECK(get_role(comp, track) == T);
    ass_free_track(track);

    // More styles than initially allocated
    char styles[4096] = "";
    for (int i = 0; i < 50; i++)
        snprintf(styles + strlen(styles), sizeof(styles) - strlen(styles), "Style: S%d,Font,30\n", i);
    track = read_track(INFO "Style Role: Typesetting=S45,S3\n"
                       "[V4+ Styles]\nFormat: Name, Fontname, Fontsize\n%s"
                       "[Events]\n" EVENT_FORMAT "%s", styles, EVENT("S45", "", "Text"));
    CHECK(get_role(comp, track) == T);
    ass_free_track(track);
}

/**
 * \brief Test styles which are changed by the application.
 */
static void test_api(ASS_Compositor *comp)
{
    // Matroska
    static const char private[] =
        INFO "Style Role: Typesetting = Sign, Missing\n"
        "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") STYLE("Sign")
        "[Events]\n" EVENT_FORMAT;
    static const char chunks[2][32] = { "0,0,Sign,,0,0,0,,Text", "1,0,Default,,0,0,0,,Text" };
    n_missing = 0;
    ASS_Track *track = check_alloc(ass_new_track(lib));
    ass_process_codec_private(track, private, sizeof(private) - 1);
    CHECK(n_missing == 0);
    ass_process_chunk(track, chunks[0], (int) strlen(chunks[0]), 0, 1000);
    CHECK(n_missing == 1);
    CHECK(get_role(comp, track) == T);
    ass_flush_events(track);
    ass_process_chunk(track, chunks[1], (int) strlen(chunks[1]), 0, 1000);
    CHECK(n_missing == 1);
    CHECK(get_role(comp, track) == D);
    ass_free_track(track);

    // The default style, as only used if no style is defined
    static const char no_styles[] =
        INFO "Style Role: Typesetting=Default\n[Events]\n" EVENT_FORMAT;
    track = check_alloc(ass_new_track(lib));
    ass_process_codec_private(track, no_styles, sizeof(no_styles) - 1);
    ass_process_chunk(track, chunks[1], (int) strlen(chunks[1]), 0, 1000);
    CHECK(get_role(comp, track) == T);
    ass_free_track(track);

    // Replacing a style also removes its role
    track = read_track(INFO "Style Role: Typesetting=Sign\n"
                       "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") STYLE("Sign")
                       "[Events]\n" EVENT_FORMAT EVENT("Sign", "", "Text"));
    int sid = track->n_styles - 1;
    ASS_Style copy = track->styles[sid];
    track->styles[sid].Name = track->styles[sid].FontName = NULL;
    ass_free_style(track, sid);
    track->n_styles--;
    CHECK(ass_alloc_style(track) == sid);
    track->styles[sid] = copy;
    CHECK(get_role(comp, track) == D);
    ass_free_track(track);

    // A style without a name, and events without a valid style
    track = check_alloc(ass_new_track(lib));
    CHECK(ass_alloc_style(track) == 1);
    static const char named[] = INFO "Style Role: Typesetting=Sign,Default\n"
        "[V4+ Styles]\n" STYLE_FORMAT STYLE("Sign");
    ass_process_data(track, named, sizeof(named) - 1);
    CHECK(track->n_styles == 3 && !track->styles[1].Name);
    track->styles[1].Name = strcpy(check_alloc(ass_malloc(6)), "Added");
    track->styles[1].FontName = strcpy(check_alloc(ass_malloc(5)), "Font");
    track->styles[1].FontSize = 30;
    track->styles[1].ScaleX = track->styles[1].ScaleY = 1;
    static const char events[] = "[Events]\n" EVENT_FORMAT EVENT("Sign", "", "Text");
    ass_process_data(track, events, sizeof(events) - 1);
    CHECK(get_role(comp, track) == T);
    track->events[0].Style = 1;
    CHECK(get_role(comp, track) == D);
    ass_free_track(track);

    // Overrides of the user
    static const struct {
        const char *override, *style, *text;
        int role, n_invalid;
    } tests[] = {
        { "Sign.Role=Typesetting", "Sign", "Text", T },
        { "Sign.Role=Typesetting", "Default", "Text", D },
        { "sign.role= typesetting ", "Sign", "Text", T },
        { "Role=Typesetting", "Default", "Text", T },
        { "Role=Typesetting", "Default", "{dialogue}Text", D },
        { "Role=Dialogue", "Sign", POS "Text", D },
        // Replace the header, which makes this one dialogue
        { "Top.Role=Typesetting", "Top", "Text", T },
        { "Top.Role=", "Top", POS "Text", T },
        { "Top.Role=", "Top", "Text", D },
        { "Role=", "Top", POS "Text", T },
        { "Top.Role=None", "Top", POS "Text", D, 1 },
        { "Role=None", "Top", POS "Text", D, 1 },
        // Together with something else stored in the same place
        { "Sign.PrimaryColour16=&H112233445566&", "Sign", "Text", D },
        { "Top.PrimaryColour16=&H112233445566&", "Top", POS "Text", D },
        { "Top.PrimaryColour=&H112233&", "Top", POS "Text", D },
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        char override[64];
        snprintf(override, sizeof(override), "%s", tests[i].override);
        char *list[] = { override, NULL };
        ass_set_style_overrides(lib, list);
        n_invalid = 0;
        track = read_track(INFO "Style Role: Dialogue=Top\n"
                           "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") STYLE("Sign") STYLE("Top")
                           "[Events]\n" EVENT_FORMAT EVENT("%s", "", "%s"),
                           tests[i].style, tests[i].text);
        int role = get_role(comp, track);
        if (role != tests[i].role || n_invalid != tests[i].n_invalid) {
            printf("wrong role (%d) or warnings (%d): '%s', %s, %s\n", role, n_invalid,
                   tests[i].override, tests[i].style, tests[i].text);
            failures++;
        }
        ass_free_track(track);
    }
    ass_set_style_overrides(lib, NULL);
}

static bool equal_images(const ASS_Image *a, const ASS_Image *b)
{
    for (; a && b; a = a->next, b = b->next) {
        if (a->w != b->w || a->h != b->h || a->dst_x != b->dst_x || a->dst_y != b->dst_y ||
                a->color != b->color || a->type != b->type)
            return false;
        for (int y = 0; y < a->h; y++)
            if (memcmp(a->bitmap + (ptrdiff_t) y * a->stride,
                       b->bitmap + (ptrdiff_t) y * b->stride, a->w))
                return false;
    }
    return !a && !b;
}

static const ASS_Style user_style = {
    .FontName = "User",
    .FontSize = 40,
    .PrimaryColour = 0xFF000000,
    .SecondaryColour = 0x00FF0000,
    .OutlineColour = 0x0000FF00,
    .BackColour = 0xFFFF0000,
    .Bold = 1,
    .Underline = 1,
    .ScaleX = 1.25,
    .ScaleY = 1,
    .Spacing = 3,
    .BorderStyle = 1,
    .Outline = 4,
    .Shadow = 3,
    .Alignment = VALIGN_TOP | HALIGN_RIGHT,
    .MarginL = 90,
    .MarginR = 70,
    .MarginV = 50,
    .Blur = 2,
    .Justify = ASS_JUSTIFY_LEFT,
};

/**
 * \brief Do the same as style overrides for a single style.
 * \param positioned whether the event has a position it has to keep
 */
static void apply_user_style(ASS_Style *style, int bits, bool positioned)
{
    const ASS_Style *user = &user_style;
    if (bits & ASS_OVERRIDE_FULL_STYLE) {
        bits |= ASS_OVERRIDE_BIT_STYLE | ASS_OVERRIDE_BIT_ALIGNMENT | ASS_OVERRIDE_BIT_MARGINS |
                ASS_OVERRIDE_BIT_JUSTIFY | ASS_OVERRIDE_BIT_BLUR;
        style->Angle = user->Angle;
    }
    if (bits & (ASS_OVERRIDE_BIT_STYLE | ASS_OVERRIDE_BIT_FONT_SIZE_FIELDS)) {
        style->FontSize = user->FontSize;
        style->Spacing = user->Spacing;
        style->ScaleX = user->ScaleX;
        style->ScaleY = user->ScaleY;
    }
    if (bits & (ASS_OVERRIDE_BIT_STYLE | ASS_OVERRIDE_BIT_COLORS)) {
        style->PrimaryColour = user->PrimaryColour;
        style->SecondaryColour = user->SecondaryColour;
        style->OutlineColour = user->OutlineColour;
        style->BackColour = user->BackColour;
    }
    if (bits & (ASS_OVERRIDE_BIT_STYLE | ASS_OVERRIDE_BIT_ATTRIBUTES)) {
        style->Bold = user->Bold;
        style->Italic = user->Italic;
        style->Underline = user->Underline;
        style->StrikeOut = user->StrikeOut;
    }
    if (bits & (ASS_OVERRIDE_BIT_STYLE | ASS_OVERRIDE_BIT_BORDER)) {
        style->BorderStyle = user->BorderStyle;
        style->Outline = user->Outline;
        style->Shadow = user->Shadow;
    }
    if (bits & ASS_OVERRIDE_BIT_BLUR)
        style->Blur = user->Blur;
    if (bits & ASS_OVERRIDE_BIT_JUSTIFY)
        style->Justify = user->Justify;
    if ((bits & ASS_OVERRIDE_BIT_ALIGNMENT) && !positioned)
        style->Alignment = user->Alignment;
    if ((bits & ASS_OVERRIDE_BIT_MARGINS) && !positioned) {
        style->MarginL = user->MarginL;
        style->MarginR = user->MarginR;
        style->MarginV = user->MarginV;
    }
}

#define LONG_TEXT "Some text which is so long that it needs several lines"

static const struct {
    const char *effect, *text;
    bool positioned;
} layouts[] = {
    { "", "Text", false },
    { "", LONG_TEXT, false },
    { "", "{\\fs25\\1c&H00FFFF&\\an5}Text {\\r}more", false },
    { "", "{\\pos(200,150)}Text", true },
    { "", "{\\pos(200,150)}" LONG_TEXT, true },
    { "", "{\\move(100,100,300,200)\\frz20}Text", true },
    { "", "{\\clip(230,200,290,280)}Text", true },
    { "", "{\\clip(100,150,400,250)}" LONG_TEXT, true },
    { "", "{\\p1}m 0 0 l 50 0 50 50", true },
    { "Banner;20", "Text", true },
};

static const char *const tags[] = { "", "{dialogue}", "{ts}" };
static const char *const headers[] = {
    "", "Style Role: Dialogue=Sign\n", "Style Role: Typesetting=Sign\n",
};

#define N_LAYOUTS (sizeof(layouts) / sizeof(layouts[0]))
#define N_VARIANTS 9    // combinations of tags and headers

static ASS_Track *read_variant(size_t layout, int variant)
{
    return read_track(INFO "%s[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") STYLE("Sign")
                      "[Events]\n" EVENT_FORMAT EVENT("Sign", "%s", "%s%s"),
                      headers[variant % 3], layouts[layout].effect,
                      tags[variant / 3], layouts[layout].text);
}

static void set_layout(ASS_Renderer *renderer, bool moved)
{
    ass_set_margins(renderer, 20 * moved, 30 * moved, 0, 0);
    ass_set_use_margins(renderer, moved);
    ass_set_line_position(renderer, 15 * moved);
}

/**
 * \brief Compare all roles and overrides with a script which already contains
 * the resulting style, rendered without any overrides.
 */
static void test_overrides(ASS_Renderer *renderer, const char *font_path)
{
    static const int all_bits[] = {
        ASS_OVERRIDE_DEFAULT,
        ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE,
        ASS_OVERRIDE_BIT_STYLE,
        ASS_OVERRIDE_BIT_COLORS | ASS_OVERRIDE_BIT_FONT_SIZE_FIELDS,
        ASS_OVERRIDE_BIT_ALIGNMENT,
        ASS_OVERRIDE_BIT_MARGINS | ASS_OVERRIDE_BIT_JUSTIFY,
        ASS_OVERRIDE_BIT_STYLE | ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE | ASS_OVERRIDE_BIT_ALIGNMENT |
            ASS_OVERRIDE_BIT_MARGINS | ASS_OVERRIDE_BIT_JUSTIFY | ASS_OVERRIDE_BIT_BLUR,
        ASS_OVERRIDE_FULL_STYLE,
        ASS_OVERRIDE_FULL_STYLE | ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE,
    };
    enum { N_BITS = sizeof(all_bits) / sizeof(all_bits[0]) };
    ASS_Style user = user_style;
    ass_set_selective_style_override(renderer, &user);

    // One for each role, as changing the scale discards everything in caches
    ASS_Renderer *references[2];
    for (int role = 0; role < 2; role++) {
        references[role] = create_renderer(font_path);
        ass_set_selective_style_override_enabled(references[role], ASS_OVERRIDE_DEFAULT);
    }

    ASS_Track *variants[N_LAYOUTS][N_VARIANTS];
    // What dialogue should look like for each of the bits, typesetting is the first variant
    ASS_Track *dialogue[N_LAYOUTS][N_BITS];
    for (size_t i = 0; i < N_LAYOUTS; i++) {
        for (int v = 0; v < N_VARIANTS; v++)
            variants[i][v] = read_variant(i, v);
        for (int b = 0; b < N_BITS; b++) {
            dialogue[i][b] = read_variant(i, 0);
            apply_user_style(&dialogue[i][b]->styles[dialogue[i][b]->n_styles - 1],
                             all_bits[b], layouts[i].positioned);
        }
    }

    // How often a wrong role would be noticed
    int n_different = 0;
    // Black bars and moved subtitles, which only depend on the position
    for (int c = 0; c < 2 * 2 * N_BITS; c++) {
        const bool moved = c & 1, large = c & 2;
        const int b = c / 4, bits = all_bits[b];
        const double scale = large ? 1.5 : 1;
        ass_set_selective_style_override_enabled(renderer, bits);
        ass_set_font_scale(renderer, scale);
        ass_set_font_scale(references[D], scale);
        ass_set_font_scale(references[T], bits & ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE ? 1 : scale);
        set_layout(renderer, moved);
        set_layout(references[D], moved);
        set_layout(references[T], moved);

        for (size_t i = 0; i < N_LAYOUTS; i++) {
            const ASS_Image *expected[2];
            expected[D] = ass_render_frame(references[D], dialogue[i][b], 3000, NULL);
            expected[T] = ass_render_frame(references[T], variants[i][0], 3000, NULL);
            CHECK(expected[D] && expected[T]);
            n_different += !equal_images(expected[D], expected[T]);
            for (int v = 0; v < N_VARIANTS; v++) {
                int tag_or_header = v / 3 ? v / 3 : v % 3;
                int role = tag_or_header ? tag_or_header == 2 ? T : D :
                           layouts[i].positioned ? T : D;
                if (!equal_images(ass_render_frame(renderer, variants[i][v], 3000, NULL),
                                  expected[role])) {
                    printf("wrong result: bits %d, moved %d, scale %g, header '%s', %s%s\n",
                           bits, moved, scale, headers[v % 3], tags[v / 3], layouts[i].text);
                    failures++;
                }
            }
        }
    }
    CHECK(n_different > 200);

    for (size_t i = 0; i < N_LAYOUTS; i++) {
        for (int v = 0; v < N_VARIANTS; v++)
            ass_free_track(variants[i][v]);
        for (int b = 0; b < N_BITS; b++)
            ass_free_track(dialogue[i][b]);
    }
    ass_renderer_done(references[D]);
    ass_renderer_done(references[T]);
    set_layout(renderer, false);
    ass_set_font_scale(renderer, 1);
}

/**
 * \brief Test that overridden dialogue stays inside of its clip.
 */
static void test_clip(ASS_Renderer *renderer)
{
    ASS_Style user = user_style;
    ass_set_selective_style_override(renderer, &user);
    ass_set_selective_style_override_enabled(renderer, ASS_OVERRIDE_BIT_STYLE |
        ASS_OVERRIDE_BIT_ALIGNMENT | ASS_OVERRIDE_BIT_MARGINS);
    ASS_Track *track = read_track(
        INFO "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default")
        "[Events]\n" EVENT_FORMAT EVENT("Default", "", "{dialogue}{\\clip(230,200,290,280)}Text"));
    bool found = false;
    for (const ASS_Image *img = ass_render_frame(renderer, track, 0, NULL); img; img = img->next) {
        CHECK(img->dst_x >= 230 && img->dst_x + img->w <= 290);
        CHECK(img->dst_y >= 200 && img->dst_y + img->h <= 280);
        if (img->type == IMAGE_TYPE_CHARACTER) {
            found = true;
            CHECK(img->color == user_style.PrimaryColour);
            CHECK(img->h > 30); // taller than any character of the original size
        }
    }
    CHECK(found);
    ass_free_track(track);
}

/**
 * \brief Test that roles don't change anything for a renderer with default settings.
 */
static void test_defaults(const char *font_path)
{
    ASS_Renderer *a = create_renderer(font_path), *b = create_renderer(font_path);
    for (size_t i = 0; i < N_LAYOUTS; i++) {
        ASS_Track *plain = read_variant(i, 0);
        const ASS_Image *expected = ass_render_frame(b, plain, 3000, NULL);
        for (int v = 1; v < N_VARIANTS; v++) {
            ASS_Track *track = read_variant(i, v);
            CHECK(equal_images(ass_render_frame(a, track, 3000, NULL), expected));
            ass_free_track(track);
        }
        ass_free_track(plain);
    }
    ass_renderer_done(b);
    ass_renderer_done(a);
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
    ASS_Renderer *renderer = create_renderer(font_path);
    ASS_Compositor *comp = check_alloc(ass_compositor_new(renderer, ASS_PIXFMT_RGBA8));

    test_headers(comp);
    test_api(comp);
    test_defaults(font_path);
    test_overrides(renderer, font_path);
    test_clip(renderer);

    ass_compositor_free(comp);
    ass_renderer_done(renderer);
    ass_library_done(lib);
    if (failures)
        printf("%d checks failed\n", failures);
    return !!failures;
}
