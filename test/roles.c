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
 * Tests how the role and group of events are found, that style overrides depend
 * on roles, and hiding groups.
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

// Overrides aren't scaled for this height
#define WIDTH  512
#define HEIGHT 288

#define EXIT_SKIPPED 77

static int failures = 0;
static int n_invalid, n_missing, n_too_many;    // number of warnings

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
    if (strstr(fmt, "Too many styles"))
        n_too_many++;
    if (strstr(fmt, "no style named"))  // also contained in messages about headers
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
    char buf[16384];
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
    for (int i = 0; role >= 0 && i < track->n_events; i++)
        CHECK((int) ass_track_get_event_role(track, i) == role);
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

static bool is_drawn(ASS_Renderer *renderer, ASS_Track *track)
{
    return ass_render_frame(renderer, track, 0, NULL);
}

/**
 * \brief Check whether the only event of a track is visible.
 */
static bool is_visible(ASS_Renderer *renderer, ASS_Track *track)
{
    bool drawn = is_drawn(renderer, track);
    CHECK(ass_track_is_event_hidden(track, 0) == !drawn);
    return drawn;
}

/**
 * \brief Check that only hiding the expected group has an effect on a track.
 */
static bool check_group(ASS_Renderer *renderer, ASS_Track *track, const char *expected)
{
    static const char *const others[] = { "Dialogue", "Signs", "Songs", "Logos", "Other" };
    bool ok = is_visible(renderer, track);
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        if (!strcmp(others[i], expected))
            continue;
        ok &= !ass_track_set_group_hidden(track, others[i], 1);
        ok &= is_visible(renderer, track);
    }
    ok &= !ass_track_set_group_hidden(track, expected, 1);
    ok &= !is_visible(renderer, track);
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        if (!strcmp(others[i], expected))
            continue;
        ok &= !ass_track_set_group_hidden(track, others[i], 0);
        ok &= !is_visible(renderer, track);
    }
    ok &= !ass_track_set_group_hidden(track, expected, 0);
    ok &= is_visible(renderer, track);
    return ok;
}

/**
 * \brief Check the list of groups, given as "First/Second" without the default ones.
 */
static bool check_list(ASS_Track *track, const char *expected)
{
    char list[256] = "";
    const char *name;
    for (int i = 2; (name = ass_track_get_group(track, i)); i++)
        snprintf(list + strlen(list), sizeof(list) - strlen(list), "%s%s", i > 2 ? "/" : "", name);
    return !strcmp(ass_track_get_group(track, 0), "Dialogue") &&
           !strcmp(ass_track_get_group(track, 1), "Signs") && !strcmp(list, expected);
}

static void test_groups(ASS_Renderer *renderer, ASS_Compositor *comp)
{
    static const struct {
        const char *info, *style, *text;
        const char *group, *list;
        int role, n_invalid, n_missing;
    } tests[] = {
        // Default ones
        { "", "Sign", "Text", "Dialogue", "", D },
        { "", "Sign", POS "Text", "Signs", "", T },
        { "", "Sign", "{ts}Text", "Signs", "", T },
        { "", "Sign", "{dialogue}" POS "Text", "Dialogue", "", D },
        { "Style Role: Typesetting=Sign", "Sign", "Text", "Signs", "", T },
        // Those of events, which don't affect the role
        { "", "Sign", "{group:Songs}Text", "Songs", "Songs", D },
        { "", "Sign", "{group:Songs}" POS "Text", "Songs", "Songs", T },
        { "", "Sign", "{group:Songs}{ts}Text", "Songs", "Songs", T },
        { "", "Sign", "{ts}{group:Songs}Text", "Songs", "Songs", T },
        { "", "Sign", "{dialogue}{group:Songs}" POS "Text", "Songs", "Songs", D },
        { "", "Sign", "{group:Songs}{dialogue}" POS "Text", "Songs", "Songs", D },
        { "", "Sign", "{group:Songs}{group:Logos}{ts}{dialogue}Text", "Songs", "Songs", T },
        { "", "Sign", "{group: \t Songs\t }Text", "Songs", "Songs", D },
        { "", "Sign", "{group:sONGS}Text", "Songs", "sONGS", D },
        // Data of automation scripts, as saved by Aegisub
        { "", "Sign", "{=1}{ts}Text", "Signs", "", T },
        { "", "Sign", "{=1=234=5}{dialogue}" POS "Text", "Dialogue", "", D },
        { "", "Sign", "{=0}{group:Songs}{ts}Text", "Songs", "Songs", T },
        { "", "Sign", "{=99999999999999999999}{ts}{group:Songs}Text", "Songs", "Songs", T },
        { "", "Sign", "{=1}Text", "Dialogue", "", D },
        { "", "Sign", "{=1}" POS "{dialogue}Text", "Signs", "", T },
        // Only once, only at the start, and only exactly like this
        { "", "Sign", "{=1}{=2}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{ts}{=1}{group:Songs}Text", "Signs", "", T },
        { "", "Sign", "{=}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{=1=}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{==1}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{=1 }{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{ =1}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{=-1}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{=a}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{=1a}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{=1\\b1}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{=1x{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{=1", "Dialogue", "", D },
        { "", "Sign", "{=", "Dialogue", "", D },
        { "", "Sign", "{group:Songs}{=1}{ts}Text", "Songs", "Songs", D },
        { "", "Sign", " {=1}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{1}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{group:signs}Text", "Signs", "", D },
        { "", "Sign", "{group:Dialogue}" POS "Text", "Dialogue", "", T },
        { "", "Sign", "{group:Song}Text", "Song", "Song", D },
        { "", "Sign", "{group:Songs 2}Text", "Songs 2", "Songs 2", D },
        { "", "Sign", "{group:\xC3\x9C, {group:x}Text", "\xC3\x9C, {group:x", "\xC3\x9C, {group:x", D },
        // Just comments, also everything afterwards
        { "", "Sign", "{group:}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{group: }{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{group:a=b}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{group:a\\b1}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{group:\\pos(50,50)}Text", "Signs", "", T },
        { "", "Sign", "{group}{ts}Text", "Dialogue", "", D },
        { "", "Sign", "{groups:Songs}Text", "Dialogue", "", D },
        { "", "Sign", "{Group:Songs}Text", "Dialogue", "", D },
        { "", "Sign", "{group :Songs}Text", "Dialogue", "", D },
        { "", "Sign", "{ group:Songs}Text", "Dialogue", "", D },
        { "", "Sign", "{x}{group:Songs}Text", "Dialogue", "", D },
        { "", "Sign", "{\\b1}{group:Songs}Text", "Dialogue", "", D },
        { "", "Sign", "Te{group:Songs}xt", "Dialogue", "", D },
        // Those of styles
        { "Style Group: Songs=Sign", "Sign", "Text", "Songs", "Songs", D },
        { "Style Group: Songs=Sign", "Sign", POS "Text", "Songs", "Songs", T },
        { "Style Group: Songs=Sign", "Sign", "{ts}Text", "Songs", "Songs", T },
        { "Style Group: Songs=Sign", "Default", "Text", "Dialogue", "Songs", D },
        { "Style Group: Songs=Sign", "Default", "{\\rSign}Text", "Dialogue", "Songs", D },
        { "Style Group: Songs=Sign", "Sign", "{group:Logos}Text", "Logos", "Songs/Logos", D },
        { "Style Group: Songs=Sign", "Sign", "{group:Dialogue}Text", "Dialogue", "Songs", D },
        { "Style Group:\t Songs \t=\t Default \t,\t Sign \t", "Sign", "Text", "Songs", "Songs", D },
        { "Style Group: Songs=Sign Small,,Sign", "Sign", "Text", "Songs", "Songs", D },
        { "Style Group: Dialogue=Sign", "Sign", POS "Text", "Dialogue", "", T },
        { "Style Group: Songs=A=B", "A=B", "Text", "Songs", "Songs", D },
        { "Style Group: Songs=Sign\nStyle Group: Logos=Sign", "Sign", "Text", "Logos", "Songs/Logos", D },
        { "Style Group: Songs=Default\nStyle Group: songs=Sign", "Sign", "Text", "Songs", "Songs", D },
        { "Style Group: Songs=Sign\nStyle Role: Typesetting=Sign", "Sign", "Text", "Songs", "Songs", T },
        { "Style Role: Typesetting=Sign\nStyle Group: Songs=Sign", "Sign", "Text", "Songs", "Songs", T },
        { "Style Group: Songs=Default,Sig", "Sign", "Text", "Dialogue", "Songs", D, 0, 1 },
        { "Style Group: Songs=", "Sign", "Text", "Dialogue", "Songs", D },
        // Invalid
        { "Style Group: Songs=Sign\nStyle Group: =Sign", "Sign", "Text", "Songs", "Songs", D, 1 },
        { "Style Group: Songs=Sign\nStyle Group: Logos", "Sign", "Text", "Songs", "Songs", D, 1 },
        { "Style Group: Songs=Sign\nStyle Group: a\\b=Sign", "Sign", "Text", "Songs", "Songs", D, 1 },
        { "Style Group: Songs=Sign\nStyle Group: a}=Sign", "Sign", "Text", "Songs", "Songs", D, 1 },
        { "Style Group:", "Sign", "Text", "Dialogue", "", D, 1 },
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        n_invalid = n_missing = 0;
        ASS_Track *track = read_track(
            INFO "%s\n[V4+ Styles]\n" STYLE_FORMAT
            STYLE("Default") STYLE("Sign") STYLE("Sign Small") STYLE("A=B")
            "[Events]\n" EVENT_FORMAT EVENT("%s", "", "%s"),
            tests[i].info, tests[i].style, tests[i].text);
        if (get_role(comp, track) != tests[i].role || n_invalid != tests[i].n_invalid ||
                n_missing != tests[i].n_missing) {
            printf("wrong role or warnings: '%s', %s\n", tests[i].info, tests[i].text);
            failures++;
        }
        if (!check_list(track, tests[i].list)) {
            printf("wrong list of groups: '%s', %s\n", tests[i].info, tests[i].text);
            failures++;
        }
        if (!check_group(renderer, track, tests[i].group)) {
            printf("wrong group: '%s', %s\n", tests[i].info, tests[i].text);
            failures++;
        }
        // Hiding doesn't add groups
        CHECK(check_list(track, tests[i].list));
        ass_free_track(track);
    }

    // Overrides of the user
    static const struct {
        const char *override, *style, *group, *list;
        int n_invalid;
    } overrides[] = {
        { "Sign.Group=Songs", "Sign", "Songs", "Logos/Songs" },
        { "Sign.Group=Songs", "Default", "Dialogue", "Logos/Songs" },
        { "group= songs ", "Default", "Songs", "Logos/songs" },
        { "Top.Group=Songs", "Top", "Songs", "Logos/Songs" },
        { "Top.Group=", "Top", "Dialogue", "Logos" },
        { "Top.Group= ", "Top", "Dialogue", "Logos" },
        { "Top.Group=a\\b", "Top", "Logos", "Logos", 1 },
        { "Top.Role=Typesetting", "Top", "Logos", "Logos" },
    };
    for (size_t i = 0; i < sizeof(overrides) / sizeof(overrides[0]); i++) {
        char override[64];
        snprintf(override, sizeof(override), "%s", overrides[i].override);
        char *list[] = { override, NULL };
        ass_set_style_overrides(lib, list);
        n_invalid = 0;
        ASS_Track *track = read_track(
            INFO "Style Group: Logos=Top\n"
            "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") STYLE("Sign") STYLE("Top")
            "[Events]\n" EVENT_FORMAT EVENT("%s", "", "Text"), overrides[i].style);
        if (!check_list(track, overrides[i].list) || n_invalid != overrides[i].n_invalid ||
                !check_group(renderer, track, overrides[i].group)) {
            printf("wrong group: '%s', %s\n", overrides[i].override, overrides[i].style);
            failures++;
        }
        ass_free_track(track);
    }
    ass_set_style_overrides(lib, NULL);
}

/**
 * \brief Test that the number of styles in headers is limited.
 */
static void test_many_headers(void)
{
    enum { LIMIT = 4096 };
    for (int too_many = 0; too_many < 2; too_many++) {
        char names[2 * LIMIT + 1] = "";
        for (int i = 0; i < LIMIT - 1 + too_many; i++)
            memcpy(names + 2 * i, "x,", 3);
        n_too_many = 0;
        ASS_Track *track = read_track(
            INFO "Style Role: Typesetting=%sSign\n"
            "[V4+ Styles]\n" STYLE_FORMAT STYLE("Sign")
            "[Events]\n" EVENT_FORMAT EVENT("Sign", "", "Text"), names);
        CHECK(ass_track_get_event_role(track, 0) ==
              (too_many ? ASS_ROLE_DIALOGUE : ASS_ROLE_TYPESETTING));
        CHECK(n_too_many == too_many);
        // Only reported once
        char more[] = "[Script Info]\nStyle Role: Dialogue=x\nStyle Role: Dialogue=x\n";
        ass_process_data(track, more, sizeof(more) - 1);
        CHECK(n_too_many == 1);
        ass_free_track(track);
    }
}

static void test_group_api(ASS_Renderer *renderer)
{
    ASS_Track *track = check_alloc(ass_new_track(lib));
    CHECK(check_list(track, ""));
    CHECK(!ass_track_get_group(track, -1));
    CHECK(!ass_track_get_group(track, INT_MIN));
    CHECK(!ass_track_get_group(track, INT_MAX));

    // Not in the script yet
    CHECK(!ass_track_set_group_hidden(track, " songs\t", 1));
    CHECK(!ass_track_set_group_hidden(track, "G299", 1));
    CHECK(check_list(track, ""));

    static const char private[] =
        INFO "Style Group: Songs=Sign,Missing\n"
        "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") STYLE("Sign")
        "[Events]\n" EVENT_FORMAT;
    n_missing = 0;
    ass_process_codec_private(track, private, sizeof(private) - 1);
    CHECK(check_list(track, "Songs"));

    // Names stay the same while more are added, but there is a limit
    const char *names[2 + 256];
    int n_names = 0;
    for (int i = 0; i < 300; i++) {
        char chunk[64];
        snprintf(chunk, sizeof(chunk), "%d,0,Default,,0,0,0,,{group:G%d}Text", i, i);
        ass_process_chunk(track, chunk, (int) strlen(chunk), 1000 * i, 1000);
        const char *name;
        for (int j = 0; (name = ass_track_get_group(track, j)); j++) {
            if (j == n_names && n_names < 2 + 256)
                names[n_names++] = name;
            CHECK(j < n_names && name == names[j]);
            if (j >= n_names)
                break;
        }
        CHECK(n_names == (i < 255 ? i + 4 : 2 + 256));
        // This works for all of them
        CHECK(!ass_render_frame(renderer, track, 1000 * i, NULL) == (i == 299));
    }
    CHECK(n_missing == 1);
    CHECK(!strcmp(names[2], "Songs") && !strcmp(names[3], "G0") && !strcmp(names[257], "G254"));

    // Neither groups nor what is hidden depends on events
    ass_flush_events(track);
    CHECK(ass_track_get_group(track, 257) == names[257]);
    static const char song[] = "300,0,Sign,,0,0,0,,Text";
    ass_process_chunk(track, song, sizeof(song) - 1, 0, 1000);
    CHECK(!is_drawn(renderer, track));

    // Invalid names don't change anything
    static const char *const invalid[] = { NULL, "", " \t", "Songs=", "So\\ngs", "Songs}" };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        CHECK(ass_track_set_group_hidden(track, invalid[i], 0) < 0);
        CHECK(ass_track_set_group_hidden(track, invalid[i], 1) < 0);
        CHECK(!is_drawn(renderer, track));
    }
    // Repeating it doesn't matter
    CHECK(!ass_track_set_group_hidden(track, "Songs", 1));
    CHECK(!ass_track_set_group_hidden(track, "Songs", 7));
    CHECK(!is_drawn(renderer, track));
    CHECK(!ass_track_set_group_hidden(track, "SONGS", 0));
    CHECK(is_drawn(renderer, track));
    CHECK(!ass_track_set_group_hidden(track, "Songs", 0));
    CHECK(is_drawn(renderer, track));

    // Events added by the application aren't in the list, but can be hidden
    ass_flush_events(track);
    int eid = ass_alloc_event(track);
    CHECK(eid == 0);
    static const char text[] = "{group:Manual}Text";
    track->events[eid].Text = strcpy(check_alloc(ass_malloc(sizeof(text))), text);
    track->events[eid].Duration = 1000;
    CHECK(is_drawn(renderer, track));
    CHECK(!ass_track_set_group_hidden(track, "Manual", 1));
    CHECK(!is_drawn(renderer, track));
    ass_free_track(track);
}

static uint32_t next_random(uint32_t *state)
{
    *state = *state * 1103515245 + 12345;
    return *state >> 16;
}

/**
 * \brief Compare hidden groups with scripts not containing these events.
 */
static void test_hidden_events(ASS_Renderer *renderer, ASS_Renderer *other)
{
    static const char *const groups[] = { "Dialogue", "Signs", "Songs", "Logos" };
    static const struct {
        const char *style, *text;
        int group;
    } events[] = {
        { "Default", "Hello", 0 },
        { "Default", "Two\\Nlines", 0 },
        { "Default", "{\\an8}Top", 0 },
        { "Default", "{dialogue}{\\clip(0,0,500,280)}Clip", 0 },
        { "Default", "{ts}Aligned", 1 },
        { "Default", "{\\pos(200,250)}Sign", 1 },
        { "Song", "Song", 2 },
        { "Song", "{\\an8\\k20}So{\\k20}ng", 2 },
        { "Default", "{group:songs}More", 2 },
        { "Song", "{group:Logos}Logo", 3 },
        { "Default", "{\\move(0,0,300,200)}", 1 },
    };
    uint32_t state = 1;
    int n_moved = 0, n_steps = 0;
    for (int run = 0; run < 48; run++) {
        const int hidden = run % 16;    // one bit for each group
        bool is_hidden[9];
        char all[2048] = "", visible[2048] = "";
        for (int i = 0; i < 9; i++) {
            const int e = next_random(&state) % (sizeof(events) / sizeof(events[0]));
            const int start = next_random(&state) % 8, end = start + 1 + next_random(&state) % 5;
            char line[160];
            snprintf(line, sizeof(line), "Dialogue: %d,0:00:%02d.00,0:00:%02d.00,%s,,0,0,0,,%s\n",
                     (int) (next_random(&state) % 4 / 3), start, end, events[e].style, events[e].text);
            strncat(all, line, sizeof(all) - strlen(all) - 1);
            is_hidden[i] = hidden >> events[e].group & 1;
            if (!is_hidden[i])
                strncat(visible, line, sizeof(visible) - strlen(visible) - 1);
        }
        const char *const header = INFO "Style Group: Songs=Song\n"
            "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") STYLE("Song") "[Events]\n" EVENT_FORMAT;
        ASS_Track *track = read_track("%s%s", header, all);
        ASS_Track *expected = read_track("%s%s", header, visible);
        ASS_Track *complete = read_track("%s%s", header, all);

        // During playback, as positions depend on earlier frames
        for (int g = 0; g < 4; g++)
            CHECK(!ass_track_set_group_hidden(track, groups[g], hidden >> g & 1));
        for (long long now = 0; now < 13000; now += 500) {
            if (!equal_images(ass_render_frame(renderer, track, now, NULL),
                              ass_render_frame(other, expected, now, NULL))) {
                printf("wrong images: run %d, time %lld\n", run, now);
                failures++;
                break;
            }
        }

        // Show everything again within a frame. Now, positions are like after seeking.
        const long long now = 1000 * (3 + run % 5);
        for (int step = 0; step < 2; step++) {
            for (int g = 0; g < 4; g++)
                CHECK(!ass_track_set_group_hidden(track, groups[g], step && (hidden >> g & 1)));
            ASS_Track *reference = step ? expected : complete;
            // Nothing is known about earlier frames after this
            ass_set_line_position(other, 1);
            ass_set_line_position(other, 0);
            const ASS_Image *a = ass_render_frame(renderer, track, now, NULL);
            const ASS_Image *b = ass_render_frame(other, reference, now, NULL);
            if (!equal_images(a, b)) {
                printf("wrong images after changing groups: run %d, step %d\n", run, step);
                failures++;
            }
            for (; !step && a; a = a->next)
                n_moved += a->dst_y < 200;
        }

        // The same for everything which isn't drawn
        for (int i = 0; i < 9; i++)
            CHECK(ass_track_is_event_hidden(track, i) == is_hidden[i]);
        for (long long now = -500; now < 14000; now += 500) {
            for (int movement = -4; movement <= 4; movement++) {
                long long shift = ass_step_sub(track, now, movement);
                CHECK(shift == ass_step_sub(expected, now, movement));
                n_steps += shift != ass_step_sub(complete, now, movement);
            }
        }
        ass_free_track(complete);
        ass_free_track(expected);
        ass_free_track(track);
    }
    CHECK(n_moved > 50);
    CHECK(n_steps > 1000);
}

/**
 * \brief Test stepping through events while some or all of them are hidden.
 */
static void test_steps(void)
{
    ASS_Track *track = read_track(
        INFO "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") "[Events]\n" EVENT_FORMAT
        "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Hello\n"
        "Dialogue: 0,0:00:03.00,0:00:04.00,Default,,0,0,0,,{\\pos(100,60)}Sign\n"
        "Dialogue: 0,0:00:05.00,0:00:06.00,Default,,0,0,0,,{group:Songs}Song\n"
        "Dialogue: 0,0:00:07.00,0:00:08.00,Default,,0,0,0,,World\n");
    static const char *const groups[] = { "Dialogue", "Signs", "Songs" };
    static const struct {
        int hidden;     // one bit for each group
        int now, movement, start;
    } tests[] = {
        // Forward
        { 0, 1500, 1, 3000 }, { 0, 1500, 2, 5000 }, { 0, 1500, 3, 7000 },
        { 2, 1500, 1, 5000 }, { 2, 1500, 2, 7000 }, { 6, 1500, 1, 7000 },
        { 1, 0, 1, 3000 }, { 1, 0, 2, 5000 }, { 5, 0, 1, 3000 }, { 3, 0, 1, 5000 },
        // Backward
        { 0, 7500, -1, 5000 }, { 0, 7500, -2, 3000 }, { 0, 7500, -3, 1000 },
        { 4, 7500, -1, 3000 }, { 4, 7500, -2, 1000 }, { 6, 7500, -1, 1000 },
        { 1, 9000, -1, 5000 }, { 1, 9000, -2, 3000 }, { 3, 9000, -1, 5000 },
        // Fewer events than steps
        { 0, 0, 4, 7000 }, { 0, 0, 5, 7000 }, { 0, 0, 6, 7000 }, { 0, 0, 100, 7000 },
        { 0, 1500, 5, 7000 }, { 6, 0, 3, 7000 }, { 6, 0, 4, 7000 }, { 1, 0, 4, 5000 },
        { 0, 9000, -5, 1000 }, { 0, 9000, -6, 1000 }, { 0, 9000, -100, 1000 },
        { 1, 9000, -3, 3000 }, { 1, 9000, -4, 3000 }, { 3, 9000, -9, 5000 },
        // Start of the current one, or of the last one before if there is none
        { 0, 3500, 0, 3000 }, { 2, 3500, 0, 1000 }, { 0, 5500, 0, 5000 },
        { 4, 5500, 0, 3000 }, { 6, 5500, 0, 1000 }, { 1, 7500, 0, 5000 },
        // Nothing left in this direction
        { 0, 7500, 1, 7500 }, { 1, 5500, 1, 5500 }, { 0, 1500, -1, 1500 },
        { 1, 3500, -1, 3500 }, { 1, 1500, 0, 1500 }, { 3, 3500, 0, 3500 },
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        for (int g = 0; g < 3; g++)
            CHECK(!ass_track_set_group_hidden(track, groups[g], tests[i].hidden >> g & 1));
        long long start = tests[i].now + ass_step_sub(track, tests[i].now, tests[i].movement);
        if (start != tests[i].start) {
            printf("wrong step: hidden %d, time %d, movement %d: %lld instead of %d\n",
                   tests[i].hidden, tests[i].now, tests[i].movement, start, tests[i].start);
            failures++;
        }
    }

    for (int g = 0; g < 3; g++)
        CHECK(!ass_track_set_group_hidden(track, groups[g], 1));
    for (int now = -500; now < 9000; now += 500)
        for (int movement = -5; movement <= 5; movement++)
            CHECK(!ass_step_sub(track, now, movement));
    ass_free_track(track);
}

/**
 * \brief Test ass_track_is_event_hidden() for anything unusual. The normal cases
 * are part of all tests for groups.
 */
static void test_event_hidden(ASS_Renderer *renderer, ASS_Compositor *comp)
{
    CHECK(!ass_track_get_group(NULL, 0));
    CHECK(!ass_track_get_group(NULL, -1));
    CHECK(ass_track_set_group_hidden(NULL, "Dialogue", 1) < 0);
    CHECK(!ass_track_is_event_hidden(NULL, 0));

    // No events, no renderer
    ASS_Track *track = check_alloc(ass_new_track(lib));
    CHECK(!ass_track_set_group_hidden(track, "Dialogue", 1));
    CHECK(!ass_track_is_event_hidden(track, 0));
    CHECK(!ass_track_is_event_hidden(track, -1));
    CHECK(!ass_step_sub(track, 0, 1));
    ass_free_track(track);

    track = read_track(INFO "Style Group: Songs=Sign\n"
        "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") STYLE("Sign") "[Events]\n" EVENT_FORMAT
        EVENT("Default", "", "Hello") EVENT("Sign", "", "Song"));
    const int songs = track->events[1].Style;
    static const int invalid[] = { -1, INT_MIN, 2, INT_MAX };
    for (int hidden = 0; hidden < 2; hidden++) {
        CHECK(!ass_track_set_group_hidden(track, "Dialogue", hidden));
        CHECK(!ass_track_set_group_hidden(track, "Songs", hidden));
        CHECK(ass_track_is_event_hidden(track, 0) == hidden);
        CHECK(ass_track_is_event_hidden(track, 1) == hidden);
        for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
            CHECK(!ass_track_is_event_hidden(track, invalid[i]));
    }

    // Events of the application without text, or with a style which doesn't exist
    static const struct {
        int style;  // -2 for the one with a group
        const char *effect, *group;
        int role;
    } events[] = {
        { 0, NULL, "Dialogue", D }, { 0, "", "Dialogue", D }, { 0, "Banner;10", "Signs", T },
        { -2, NULL, "Songs", D }, { -2, "Banner;10", "Songs", T },
        { -1, NULL, "Dialogue", D }, { INT_MIN, NULL, "Dialogue", D }, { 99, NULL, "Dialogue", D },
        { INT_MAX, "Banner;10", "Signs", T },
    };
    static const char *const groups[] = { "Dialogue", "Signs", "Songs" };
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++) {
        ass_flush_events(track);
        int eid = ass_alloc_event(track);
        CHECK(eid == 0 && !track->events[0].Text);
        track->events[0].Start = 1000;
        track->events[0].Duration = 1000;
        track->events[0].Style = events[i].style == -2 ? songs : events[i].style;
        if (events[i].effect)
            track->events[0].Effect =
                strcpy(check_alloc(ass_malloc(strlen(events[i].effect) + 1)), events[i].effect);
        for (int text = 0; text < 2; text++) {
            for (int g = 0; g < 3; g++) {
                const int hidden = !strcmp(groups[g], events[i].group);
                for (int j = 0; j < 3; j++)
                    CHECK(!ass_track_set_group_hidden(track, groups[j], j == g));
                CHECK(ass_track_is_event_hidden(track, 0) == hidden);
                CHECK((int) ass_track_get_event_role(track, 0) == events[i].role);
                CHECK(ass_step_sub(track, 0, 1) == (hidden ? 0 : 1000));
                // Negative styles aren't supported by the renderer
                if (track->events[0].Style >= 0 && !text)
                    CHECK(!ass_render_frame(renderer, track, 1500, NULL));
            }
            if (!text)
                track->events[0].Text = strcpy(check_alloc(ass_malloc(1)), "");
        }
    }
    ass_free_track(track);

    // Only valid effects make it a sign, with the same result as for rendering
    size_t n_drawn = 0;
    static const struct {
        const char *effect;
        bool sign;
    } effects[] = {
        { "", false }, { "Banner", false }, { "Banner;", true }, { "Banner;0", true },
        { "Banner;10;1;5;7;9", true }, { "banner;10", false }, { " Banner;10", true },
        { "Scroll up", false }, { "Scroll up;", false }, { "Scroll up;0;300", false },
        { "Scroll up;0;300;", true }, { "Scroll up;0;300;5", true }, { "Scroll up;;;", true },
        { "Scroll down;0;300", false }, { "Scroll down;0;300;5;0;1", true },
        { "Scroll left;0;300;5", false }, { "Karaoke", false }, { "x;1;2;3", false },
    };
    for (size_t i = 0; i < sizeof(effects) / sizeof(effects[0]); i++) {
        track = read_track(INFO "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default")
                           "[Events]\n" EVENT_FORMAT
                           "Dialogue: 0,0:00:00.00,0:01:00.00,Default,,0,0,0,%s,Text\n", effects[i].effect);
        const int role = effects[i].sign ? T : D;
        bool drawn = false, wrong = false;
        // Some scroll fast, others slowly
        for (int now = 100; now <= 1000; now += 900) {
            const ASS_Frame *frame =
                check_alloc((void *) ass_compositor_render(comp, track, now, NULL));
            drawn |= !!frame->regions;
            wrong |= frame->regions && (int) frame->regions->role != role;
            ass_frame_unref(frame);
        }
        if (wrong) {
            printf("wrong role: '%s'\n", effects[i].effect);
            failures++;
        }
        CHECK((int) ass_track_get_event_role(track, 0) == role);
        n_drawn += drawn;
        CHECK(!ass_track_set_group_hidden(track, ass_track_get_group(track, 1 - role), 1));
        CHECK(!ass_track_is_event_hidden(track, 0));
        CHECK(!ass_track_set_group_hidden(track, ass_track_get_group(track, role), 1));
        CHECK(ass_track_is_event_hidden(track, 0));
        ass_free_track(track);
    }
    // One of them scrolls within an empty area
    CHECK(n_drawn == sizeof(effects) / sizeof(effects[0]) - 1);
}

/**
 * \brief Test ass_track_get_event_role() for anything unusual. The normal cases
 * are part of all tests for roles.
 */
static void test_event_role(void)
{
    CHECK((int) ass_track_get_event_role(NULL, 0) == D);
    ASS_Track *track = check_alloc(ass_new_track(lib));
    CHECK((int) ass_track_get_event_role(track, 0) == D);
    ass_free_track(track);

    // Different events in the same track. The first and the last one are signs, so
    // reading the wrong event is noticed.
    static const int roles[] = { T, D, T, D, T, D, T, D, T };
    enum { N_ROLES = sizeof(roles) / sizeof(roles[0]) };
    track = read_track(INFO "Style Role: Typesetting=Sign\n"
        "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") STYLE("Sign") "[Events]\n" EVENT_FORMAT
        EVENT("Default", "", POS "Text") EVENT("Default", "", "Text") EVENT("Sign", "", "Text")
        EVENT("Sign", "", "{group:Songs}{dialogue}" POS "Text")
        EVENT("Default", "", "{group:Dialogue}{ts}Text")
        // Nothing else in the text
        EVENT("Default", "", "{=1}") EVENT("Sign", "", "{=1}") EVENT("Sign", "", "{=1}{dialogue}")
        EVENT("Default", "", "{\\p1}m 0 0 l 9 9"));
    CHECK(track->n_events == N_ROLES);
    static const int invalid[] = { -1, INT_MIN, N_ROLES, INT_MAX };
    for (int hidden = 0; hidden < 2; hidden++) {
        // Hiding a group doesn't change the role
        CHECK(!ass_track_set_group_hidden(track, "Dialogue", hidden));
        CHECK(!ass_track_set_group_hidden(track, "Signs", hidden));
        for (int i = 0; i < N_ROLES; i++)
            CHECK((int) ass_track_get_event_role(track, i) == roles[i]);
        for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
            CHECK((int) ass_track_get_event_role(track, invalid[i]) == D);
    }

    // An event without text still has the role of its style
    ass_flush_events(track);
    CHECK(ass_alloc_event(track) == 0 && !track->events[0].Text);
    for (int i = 0; i < track->n_styles; i++) {
        track->events[0].Style = i;
        CHECK((int) ass_track_get_event_role(track, 0) ==
              (strcmp(track->styles[i].Name, "Sign") ? D : T));
    }
    ass_free_track(track);
}

/**
 * \brief Test what is reported if groups are changed while playback is paused.
 */
static void test_group_changes(ASS_Renderer *renderer, ASS_Compositor *comp)
{
    ASS_Track *track = read_track(
        INFO "[V4+ Styles]\n" STYLE_FORMAT STYLE("Default") "[Events]\n" EVENT_FORMAT
        EVENT("Default", "", "{group:Songs}Song") EVENT("Default", "", "Hello")
        EVENT("Default", "", "{\\pos(100,60)}Sign"));
    static const struct {
        const char *group;
        int hidden, change, n_images;
    } steps[] = {
        { "Logos", 0, 2, 3 },   // first frame
        { "Logos", 0, 0, 3 },
        { "Logos", 1, 0, 3 },   // nothing visible
        { "Songs", 1, 2, 2 },
        { "Songs", 1, 0, 2 },
        { "Dialogue", 1, 2, 1 },
        { "Dialogue", 0, 2, 2 },
        { "Songs", 0, 2, 3 },
        { "Signs", 1, 2, 2 },
        { "Signs", 0, 2, 3 },
    };
    int song_y = 0, hello_y = 0;
    uint64_t last_id = 0;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        CHECK(!ass_track_set_group_hidden(track, steps[i].group, steps[i].hidden));
        int change = -1;
        const ASS_Frame *frame =
            check_alloc((void *) ass_compositor_render(comp, track, 5000, &change));
        uint64_t max_id = 0;
        for (const ASS_Region *r = frame->regions; r; r = r->next)
            max_id = r->id > max_id ? r->id : max_id;
        // Hidden regions are gone, so everything shown again is new
        CHECK(change == steps[i].change);
        CHECK(steps[i].hidden || !change || max_id > last_id);
        last_id = max_id > last_id ? max_id : last_id;
        ass_frame_unref(frame);

        // The compositor has already used this renderer, so nothing has changed
        const ASS_Image *img = ass_render_frame(renderer, track, 5000, &change);
        CHECK(change == 0);
        int n = 0, bottom = 0;
        for (; img; img = img->next) {
            n += img->type == IMAGE_TYPE_CHARACTER;
            bottom = img->dst_y > bottom ? img->dst_y : bottom;
        }
        CHECK(n == steps[i].n_images);
        if (i == 0)
            song_y = bottom;
        if (i == 3)
            hello_y = bottom;
    }
    // Hello took the place of the song. Both have letters of the same height.
    CHECK(song_y && song_y == hello_y);

    // Without compositor
    int change = -1;
    for (int hidden = 0; hidden < 4; hidden++) {
        CHECK(!ass_track_set_group_hidden(track, "Songs", hidden & 1));
        ass_render_frame(renderer, track, 5000, &change);
        CHECK(change == (hidden ? 2 : 0));
        ass_render_frame(renderer, track, 5000, &change);
        CHECK(change == 0);
    }
    ass_free_track(track);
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
    ass_set_selective_style_override_enabled(renderer, ASS_OVERRIDE_DEFAULT);

    ASS_Renderer *other = create_renderer(font_path);
    test_groups(renderer, comp);
    test_many_headers();
    test_group_api(renderer);
    test_hidden_events(renderer, other);
    test_steps();
    test_event_hidden(renderer, comp);
    test_event_role();
    test_group_changes(renderer, comp);
    ass_renderer_done(other);

    ass_compositor_free(comp);
    ass_renderer_done(renderer);
    ass_library_done(lib);
    if (failures)
        printf("%d checks failed\n", failures);
    return !!failures;
}
