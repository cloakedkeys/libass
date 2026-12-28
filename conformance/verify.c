/*
 * Copyright (C) 2026 libass contributors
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
 * Standalone C99 conformance runner for the ASS HDR, Wide Color Gamut, Role
 * Separation, Groups & Color Glyph Extension Specification (v1.3).
 *
 * Usage: conformance_verify <vectors-dir> <font-path>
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

/* Normative ABI layout assertions (Section 7) */
typedef char check_track_abi[offsetof(ASS_Track, ColorPrimaries) >
                             offsetof(ASS_Track, LayoutResY) ? 1 : -1];
typedef char check_peak_abi[offsetof(ASS_Track, PeakLuminance) >
                            offsetof(ASS_Track, ReferenceWhite) ? 1 : -1];
typedef char check_region_abi[offsetof(ASS_Region, role) >
                              offsetof(ASS_Region, next) ? 1 : -1];
#if LIBASS_VERSION >= 0x01705007
typedef char check_format_abi[offsetof(ASS_Region, format) >
                              offsetof(ASS_Region, role) ? 1 : -1];
#endif

typedef struct {
    uint16_t r, g, b;
} RGB16;

#define RGB16_VAL(r, g, b) ((RGB16) { (r), (g), (b) })
#define RGB8_VAL(r, g, b)  RGB16_VAL(257 * (r), 257 * (g), 257 * (b))

static int g_checks = 0;
static int g_failures = 0;
static int g_dup_warnings = 0;
static int g_invalid_warnings = 0;

static void check_cond(int line, const char *vector, const char *expr, bool ok)
{
    g_checks++;
    if (!ok) {
        fprintf(stderr, "FAIL [%s] verify.c:%d: %s\n", vector, line, expr);
        g_failures++;
    }
}

#define CHECK(vec, cond) check_cond(__LINE__, (vec), #cond, !!(cond))

static void msg_cb(int level, const char *fmt, va_list va, void *data)
{
    (void) va;
    (void) data;
    if (level <= 2) {
        if (strstr(fmt, "Duplicate"))
            g_dup_warnings++;
        if (strstr(fmt, "Ignoring invalid"))
            g_invalid_warnings++;
    }
}

static ASS_Track *load_vector(ASS_Library *lib, const char *dir, const char *name)
{
    char path[4096];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    g_dup_warnings = 0;
    g_invalid_warnings = 0;
    ASS_Track *track = ass_read_file(lib, path, NULL);
    if (!track) {
        fprintf(stderr, "FAIL [%s]: could not load '%s'\n", name, path);
        g_failures++;
    }
    return track;
}

static RGB16 sample_opaque_pixel(const ASS_Frame *frame, const char *vec,
                                 int x, int y, bool *found_out)
{
    RGB16 out = {0, 0, 0};
    bool found = false;
    for (const ASS_Region *r = frame->regions; r; r = r->next) {
        if (x < r->dst_x || x >= r->dst_x + r->w ||
            y < r->dst_y || y >= r->dst_y + r->h)
            continue;
        const uint16_t *px = (const uint16_t *)
            ((const uint8_t *) r->bitmap + (ptrdiff_t) (y - r->dst_y) * r->stride);
        px += 4 * (x - r->dst_x);
        if (px[3] == 65535) {
            out = RGB16_VAL(px[0], px[1], px[2]);
            found = true;
        }
    }
    if (found_out)
        *found_out = found;
    else
        CHECK(vec, found);
    return out;
}

static void check_rgb16(int line, const char *vec, const char *label,
                        RGB16 actual, RGB16 expected)
{
    g_checks++;
    if (actual.r != expected.r || actual.g != expected.g || actual.b != expected.b) {
        fprintf(stderr, "FAIL [%s] verify.c:%d (%s): got (%04X,%04X,%04X), expected (%04X,%04X,%04X)\n",
                vec, line, label,
                actual.r, actual.g, actual.b,
                expected.r, expected.g, expected.b);
        g_failures++;
    }
}

#define CHECK_RGB(vec, label, act, exp) check_rgb16(__LINE__, (vec), (label), (act), (exp))

static uint32_t nearest_8bit(RGB16 c)
{
    uint32_t r = (c.r * 255u + 32767u) / 65535u;
    uint32_t g = (c.g * 255u + 32767u) / 65535u;
    uint32_t b = (c.b * 255u + 32767u) / 65535u;
    return (r << 24) | (g << 16) | (b << 8);
}

/* ITU-R BT.2124 DeltaE_ITP for BT.2020 PQ signals in [0, 1] */
static double bt2124_delta_e_itp(const double a[3], const double b[3])
{
    const double m1 = 2610.0 / 16384.0;
    const double m2 = 2523.0 / 32.0;
    const double c1 = 3424.0 / 4096.0;
    const double c2 = 2413.0 / 128.0;
    const double c3 = 2392.0 / 128.0;
    static const double rgb2lms[3][3] = {
        { 1688.0 / 4096.0, 2146.0 / 4096.0,  262.0 / 4096.0 },
        {  683.0 / 4096.0, 2951.0 / 4096.0,  462.0 / 4096.0 },
        {   99.0 / 4096.0,  309.0 / 4096.0, 3688.0 / 4096.0 },
    };
    const double *inputs[2] = { a, b };
    double itp[2][3];
    for (int p = 0; p < 2; p++) {
        double lin[3], lms[3];
        for (int i = 0; i < 3; i++) {
            double v = pow(inputs[p][i], 1.0 / m2);
            lin[i] = pow(fmax(v - c1, 0.0) / (c2 - c3 * v), 1.0 / m1);
        }
        for (int i = 0; i < 3; i++) {
            double s = 0.0;
            for (int j = 0; j < 3; j++)
                s += rgb2lms[i][j] * lin[j];
            double ym = pow(s, m1);
            lms[i] = pow((c1 + c2 * ym) / (1.0 + c3 * ym), m2);
        }
        itp[p][0] = 0.5 * (lms[0] + lms[1]);
        itp[p][1] = 0.5 * (6610.0 * lms[0] - 13613.0 * lms[1] + 7003.0 * lms[2]) / 4096.0;
        itp[p][2] = (17933.0 * lms[0] - 17390.0 * lms[1] - 543.0 * lms[2]) / 4096.0;
    }
    double d0 = itp[0][0] - itp[1][0];
    double d1 = itp[0][1] - itp[1][1];
    double d2 = itp[0][2] - itp[1][2];
    return 720.0 * sqrt(d0 * d0 + d1 * d1 + d2 * d2);
}

static void role_convert_cb(float rgb[3], ASS_ColorSource source,
                            ASS_RegionRole role, void *data)
{
    int *counts = data;
    if (source == ASS_COLOR_SCRIPT)
        counts[role]++;
    if (role == ASS_ROLE_TYPESETTING) {
        rgb[0] = 0.25f;
        rgb[1] = 0.50f;
        rgb[2] = 0.75f;
    }
}

static void verify_01_headers_valid(ASS_Library *lib, const char *dir)
{
    const char *v = "01_headers_valid";
    ASS_Track *t = load_vector(lib, dir, "01_headers_valid.ass");
    if (!t)
        return;
    CHECK(v, t->ColorPrimaries == ASS_PRIMARIES_BT2020);
    CHECK(v, t->TransferFunction == ASS_TRANSFER_PQ);
    CHECK(v, t->ColorMatch == ASS_COLOR_MATCH_VIDEO);
    CHECK(v, t->ReferenceWhite == 203.0);
    CHECK(v, t->YCbCrMatrix == YCBCR_DEFAULT);
    CHECK(v, g_dup_warnings == 0);
    ass_free_track(t);
}

static void verify_02_headers_edge_cases(ASS_Library *lib, const char *dir)
{
    const char *v = "02_headers_edge_cases";
    ASS_Track *t = load_vector(lib, dir, "02_headers_edge_cases.ass");
    if (!t)
        return;
    CHECK(v, t->YCbCrMatrix == YCBCR_BT709_TV);
    CHECK(v, t->ColorPrimaries == ASS_PRIMARIES_UNKNOWN);
    CHECK(v, t->TransferFunction == ASS_TRANSFER_HLG);
    CHECK(v, t->ColorMatch == ASS_COLOR_MATCH_DEFAULT);
    CHECK(v, t->ReferenceWhite == 0.0);
    CHECK(v, g_dup_warnings == 4);
    ass_free_track(t);
}

static void verify_03_roles(ASS_Library *lib, ASS_Compositor *comp, const char *dir)
{
    const char *v = "03_roles_tags_and_fallback";
    ASS_Track *t = load_vector(lib, dir, "03_roles_tags_and_fallback.ass");
    if (!t)
        return;
    static const ASS_RegionRole expected[10] = {
        ASS_ROLE_DIALOGUE,    /* 0s: plain */
        ASS_ROLE_TYPESETTING, /* 1s: \pos */
        ASS_ROLE_TYPESETTING, /* 2s: {ts} */
        ASS_ROLE_DIALOGUE,    /* 3s: {dialogue}\pos */
        ASS_ROLE_DIALOGUE,    /* 4s: {TS} comment */
        ASS_ROLE_DIALOGUE,    /* 5s: {ts } comment */
        ASS_ROLE_DIALOGUE,    /* 6s: {tsk} comment */
        ASS_ROLE_DIALOGUE,    /* 7s: {\b1}{ts} */
        ASS_ROLE_TYPESETTING, /* 8s: {dialogue\pos} */
        ASS_ROLE_TYPESETTING, /* 9s: {ts}{dialogue} */
    };
    for (int i = 0; i < 10; i++) {
        const ASS_Frame *f = ass_compositor_render(comp, t, 1000 * i + 500, NULL);
        CHECK(v, f && f->regions);
        for (const ASS_Region *r = f ? f->regions : NULL; r; r = r->next)
            CHECK(v, r->role == expected[i]);
        ass_frame_unref(f);
    }
    ass_free_track(t);
}

static void verify_04_zorder(ASS_Library *lib, ASS_Compositor *comp, const char *dir)
{
    const char *v = "04_roles_zorder_and_overlap";
    ASS_Track *t = load_vector(lib, dir, "04_roles_zorder_and_overlap.ass");
    if (!t)
        return;

    /* t=0.5s: D -> T -> D overlapping sandwich must keep 3 distinct ordered regions */
    const ASS_Frame *f = ass_compositor_render(comp, t, 500, NULL);
    CHECK(v, f && f->regions && f->regions->next && f->regions->next->next &&
          !f->regions->next->next->next);
    if (f && f->regions && f->regions->next && f->regions->next->next) {
        CHECK(v, f->regions->role == ASS_ROLE_DIALOGUE);
        CHECK(v, f->regions->next->role == ASS_ROLE_TYPESETTING);
        CHECK(v, f->regions->next->next->role == ASS_ROLE_DIALOGUE);
    }
    ass_frame_unref(f);

    /* t=1.5s -> t=2.5s: identical box changing role T -> D must report detect_change = 2 */
    int change = -1;
    f = ass_compositor_render(comp, t, 1500, &change);
    CHECK(v, f && f->regions && f->regions->role == ASS_ROLE_TYPESETTING);
    uint64_t id1 = f && f->regions ? f->regions->id : 0;
    ass_frame_unref(f);

    change = -1;
    f = ass_compositor_render(comp, t, 2500, &change);
    CHECK(v, change == 2);
    CHECK(v, f && f->regions && f->regions->role == ASS_ROLE_DIALOGUE);
    CHECK(v, f && f->regions && f->regions->id != id1);
    ass_frame_unref(f);

    /* t=3.5s: per-role color conversion */
    int counts[2] = { 0, 0 };
    ass_compositor_set_color_func(comp, role_convert_cb, counts);
    f = ass_compositor_render(comp, t, 3500, NULL);
    CHECK(v, f && f->regions && f->regions->next);
    CHECK(v, counts[ASS_ROLE_DIALOGUE] > 0 && counts[ASS_ROLE_TYPESETTING] > 0);
    if (f) {
        CHECK_RGB(v, "dialogue unchanged",
                  sample_opaque_pixel(f, v, 30, 40, NULL), RGB8_VAL(0x80, 0x80, 0x80));
        CHECK_RGB(v, "typesetting converted",
                  sample_opaque_pixel(f, v, 170, 40, NULL),
                  RGB16_VAL(16384, 32768, 49151));
    }
    ass_frame_unref(f);
    ass_compositor_set_color_func(comp, NULL, NULL);
    ass_free_track(t);
}

static void verify_05_color16_tags(ASS_Library *lib, ASS_Renderer *renderer,
                                   ASS_Compositor *comp, const char *dir)
{
    const char *v = "05_color16_tags_and_fallback";
    ASS_Track *t = load_vector(lib, dir, "05_color16_tags_and_fallback.ass");
    if (!t)
        return;

    static const RGB16 expected[7] = {
        { 0x9ABC, 0x5678, 0x1234 }, /* 0s: fallback + \1hc */
        { 0x9ABC, 0x5678, 0x1234 }, /* 1s: bare lowercase hex */
        { 257 * 1, 257 * 2, 257 * 3 }, /* 2s: \1c after \1hc */
        { 257 * 0x30, 257 * 0x20, 257 * 0x10 }, /* 3s: empty \1hc reset */
        { 257 * 1, 257 * 2, 257 * 3 }, /* 4s: malformed 11-digit */
        { 257 * 1, 257 * 2, 257 * 3 }, /* 5s: malformed non-hex */
        { 0x9ABC, 0x5678, 0x1234 }, /* 6s: alpha independence */
    };
    g_invalid_warnings = 0;
    for (int i = 0; i < 7; i++) {
        const ASS_Frame *f = ass_compositor_render(comp, t, 1000 * i + 500, NULL);
        CHECK(v, f != NULL);
        if (f)
            CHECK_RGB(v, "compositor", sample_opaque_pixel(f, v, 80, 70, NULL), expected[i]);
        ass_frame_unref(f);

        const ASS_Image *img = ass_render_frame(renderer, t, 1000 * i + 500, NULL);
        CHECK(v, img && img->color == nearest_8bit(expected[i]));
    }
    CHECK(v, g_invalid_warnings >= 1);
    ass_free_track(t);
}

static void verify_06_color16_styles(ASS_Library *lib, ASS_Renderer *renderer,
                                     ASS_Compositor *comp, const char *dir)
{
    const char *v = "06_color16_style_headers";
    ASS_Track *t = load_vector(lib, dir, "06_color16_style_headers.ass");
    if (!t)
        return;

    /* One warning for each of the empty and invalid headers, none for the others */
    CHECK(v, g_invalid_warnings == 4);
    /* The colors themselves MUST NOT be visible in ASS_Style */
    for (int i = 0; i < t->n_styles; i++) {
        if (t->styles[i].Name && strcmp(t->styles[i].Name, "Default") != 0)
            CHECK(v, t->styles[i].PrimaryColour == 0x30201000);
    }

    const ASS_Frame *f = ass_compositor_render(comp, t, 500, NULL);
    CHECK_RGB(v, "Plain8", sample_opaque_pixel(f, v, 80, 70, NULL), RGB8_VAL(0x30, 0x20, 0x10));
    ass_frame_unref(f);

    f = ass_compositor_render(comp, t, 1500, NULL);
    CHECK_RGB(v, "Deep16", sample_opaque_pixel(f, v, 80, 70, NULL), RGB16_VAL(0x5566, 0x3344, 0x1122));
    ass_frame_unref(f);

    f = ass_compositor_render(comp, t, 2500, NULL);
    CHECK_RGB(v, "Deep16 empty \\1c", sample_opaque_pixel(f, v, 80, 70, NULL), RGB16_VAL(0x5566, 0x3344, 0x1122));
    ass_frame_unref(f);

    f = ass_compositor_render(comp, t, 3500, NULL);
    CHECK_RGB(v, "Partial16 fill", sample_opaque_pixel(f, v, 80, 70, NULL), RGB8_VAL(0x30, 0x20, 0x10));
    CHECK_RGB(v, "Partial16 outline", sample_opaque_pixel(f, v, 45, 70, NULL), RGB16_VAL(0x7788, 0x5566, 0x3344));
    ass_frame_unref(f);

    f = ass_compositor_render(comp, t, 4500, NULL);
    CHECK_RGB(v, "Repeated", sample_opaque_pixel(f, v, 80, 70, NULL), RGB16_VAL(0x9ABC, 0x5678, 0x1234));
    ass_frame_unref(f);

    /* Find Deep16 style and test C API alpha-only vs RGB mutation */
    int deep_sid = -1;
    for (int i = 0; i < t->n_styles; i++) {
        if (t->styles[i].Name && strcmp(t->styles[i].Name, "Deep16") == 0)
            deep_sid = i;
    }
    CHECK(v, deep_sid >= 0);
    if (deep_sid >= 0) {
        /* Alpha-only mutation preserves 16-bit RGB */
        t->styles[deep_sid].PrimaryColour |= 0x40;
        const ASS_Image *img = ass_render_frame(renderer, t, 1500, NULL);
        CHECK(v, img && img->color == (nearest_8bit(RGB16_VAL(0x5566, 0x3344, 0x1122)) | 0x40));

        /* RGB mutation overrides 16-bit style color cleanly */
        t->styles[deep_sid].PrimaryColour = 0x05060700;
        f = ass_compositor_render(comp, t, 1500, NULL);
        CHECK_RGB(v, "C API RGB mutation", sample_opaque_pixel(f, v, 80, 70, NULL), RGB8_VAL(5, 6, 7));
        ass_frame_unref(f);
    }
    ass_free_track(t);

    /* Columns with these names MUST be ignored. Not in the vector, as Aegisub couldn't open it. */
    char script[] =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 320\nPlayResY: 180\n"
        "[V4+ Styles]\nFormat: Name, Fontname, Fontsize, PrimaryColour, PrimaryColour16\n"
        "Style: Column,Font,40,&H00102030,&H112233445566\n"
        "[Events]\nFormat: Layer, Start, End, Style, Text\n"
        "Dialogue: 0,0:00:00.00,0:00:01.00,Column,{\\an7\\pos(50,50)\\p1}m 0 0 l 80 0 80 50 0 50\n";
    g_invalid_warnings = 0;
    t = ass_read_memory(lib, script, sizeof(script) - 1, NULL);
    CHECK(v, t != NULL);
    if (!t)
        return;
    CHECK(v, g_invalid_warnings == 0);
    f = ass_compositor_render(comp, t, 500, NULL);
    CHECK_RGB(v, "column", sample_opaque_pixel(f, v, 80, 70, NULL), RGB8_VAL(0x30, 0x20, 0x10));
    ass_frame_unref(f);
    ass_free_track(t);
}

static void verify_07_animations(ASS_Library *lib, ASS_Compositor *comp, const char *dir)
{
    const char *v = "07_color16_animations_and_karaoke";
    ASS_Track *t = load_vector(lib, dir, "07_color16_animations_and_karaoke.ass");
    if (!t)
        return;

    /* t=500ms: midpoint of \t(\1c...\1hc...) MUST be 50% (0x1100), not 75% (0x1180) */
    const ASS_Frame *f = ass_compositor_render(comp, t, 500, NULL);
    CHECK_RGB(v, "\\t single-anim midpoint",
              sample_opaque_pixel(f, v, 80, 70, NULL), RGB16_VAL(0x1100, 0x1100, 0x1100));
    ass_frame_unref(f);

    /* t=2000ms: \kf 16-bit sweep */
    f = ass_compositor_render(comp, t, 2000, NULL);
    CHECK_RGB(v, "\\kf left", sample_opaque_pixel(f, v, 60, 75, NULL), RGB16_VAL(0x1003, 0x1002, 0x1001));
    CHECK_RGB(v, "\\kf right", sample_opaque_pixel(f, v, 140, 75, NULL), RGB16_VAL(0x1006, 0x1005, 0x1004));
    ass_frame_unref(f);

    /* t=3500ms: \3hc border & \4hc shadow */
    f = ass_compositor_render(comp, t, 3500, NULL);
    CHECK_RGB(v, "\\3hc border", sample_opaque_pixel(f, v, 45, 75, NULL), RGB16_VAL(0x1003, 0x1002, 0x1001));
    CHECK_RGB(v, "\\4hc shadow", sample_opaque_pixel(f, v, 175, 75, NULL), RGB16_VAL(0x1006, 0x1005, 0x1004));
    ass_frame_unref(f);

    /* t=4500ms: BorderStyle=4 box with BackColour16 */
    f = ass_compositor_render(comp, t, 4500, NULL);
    CHECK(v, f && f->regions);
    if (f && f->regions) {
        CHECK_RGB(v, "BorderStyle=4 box",
                  sample_opaque_pixel(f, v, f->regions->dst_x + 1, f->regions->dst_y + 1, NULL),
                  RGB16_VAL(0x8899, 0x6677, 0x4455));
    }
    ass_frame_unref(f);

    /* t=5500ms -> t=6500ms: 16-bit-only change within same 8-bit bucket -> detect_change=2 */
    int change = -1;
    f = ass_compositor_render(comp, t, 5500, &change);
    uint64_t id_a = f && f->regions ? f->regions->id : 0;
    ass_frame_unref(f);

    change = -1;
    f = ass_compositor_render(comp, t, 6500, &change);
    CHECK(v, change == 2);
    CHECK(v, f && f->regions && f->regions->id != id_a);
    ass_frame_unref(f);

    /* t=7500ms: sub-8-bit run splitting */
    f = ass_compositor_render(comp, t, 7500, NULL);
    int seen[2] = { 0, 0 };
    if (f) {
        for (const ASS_Region *r = f->regions; r; r = r->next) {
            for (int y = 0; y < r->h; y++) {
                const uint16_t *row = (const uint16_t *)
                    ((const uint8_t *) r->bitmap + (ptrdiff_t) y * r->stride);
                for (int x = 0; x < 4 * r->w; x += 4) {
                    if (row[x + 3] == 65535) {
                        if (row[x] == 0x1000) seen[0]++;
                        if (row[x] == 0x1001) seen[1]++;
                    }
                }
            }
        }
    }
    CHECK(v, seen[0] > 0 && seen[1] > 0);
    ass_frame_unref(f);
    ass_free_track(t);
}

static void verify_08_bt2100_pq(ASS_Library *lib, ASS_Compositor *comp, const char *dir)
{
    const char *v = "08_bt2100_pq_precision";
    ASS_Track *t = load_vector(lib, dir, "08_bt2100_pq_precision.ass");
    if (!t)
        return;

    const ASS_Frame *f = ass_compositor_render(comp, t, 500, NULL);
    CHECK(v, f && f->regions);
    if (f) {
        static const struct {
            int bits;
            int code[3];
        } patches[8] = {
            { 10, {    0,    0,    0 } },
            { 10, {  154,  154,  154 } },
            { 10, {  520,  520,  520 } },
            { 10, {  594,  594,  594 } },
            { 10, {  692,  692,  692 } },
            { 10, {  769,  769,  769 } },
            { 10, {  923,  923,  923 } },
            { 12, { 3077, 1234,  409 } },
        };
        double max_de = 0.0;
        for (int i = 0; i < 8; i++) {
            RGB16 px = sample_opaque_pixel(f, v, 40 * i + 20, 45, NULL);
            int max_code = (1 << patches[i].bits) - 1;
            uint16_t comps[3] = { px.r, px.g, px.b };
            double exp_pq[3], act_pq[3];
            for (int c = 0; c < 3; c++) {
                long recovered = lround((double) comps[c] * max_code / 65535.0);
                CHECK(v, recovered == patches[i].code[c]);
                exp_pq[c] = (double) patches[i].code[c] / max_code;
                act_pq[c] = (double) comps[c] / 65535.0;
            }
            double de = bt2124_delta_e_itp(exp_pq, act_pq);
            if (de > max_de)
                max_de = de;
        }
        CHECK(v, max_de < 0.02);

        /* Verify 16-step sub-8-bit PQ gradient ramp is strictly monotonic */
        uint16_t prev = 0;
        for (int i = 0; i < 16; i++) {
            RGB16 px = sample_opaque_pixel(f, v, 20 * i + 10, 130, NULL);
            uint16_t expected = (uint16_t) (0x8000 + 16 * i);
            CHECK_RGB(v, "PQ gradient step", px, RGB16_VAL(expected, expected, expected));
            if (i > 0)
                CHECK(v, px.r > prev);
            prev = px.r;
        }
    }
    ass_frame_unref(f);
    ass_free_track(t);
}

static void verify_09_player_ref(ASS_Library *lib, ASS_Renderer *renderer,
                                 ASS_Compositor *comp, const char *dir)
{
    const char *v = "09_hdr_player_reference";
    ASS_Track *t = load_vector(lib, dir, "09_hdr_player_reference.ass");
    if (!t)
        return;

    CHECK(v, t->ColorPrimaries == ASS_PRIMARIES_BT2020);
    CHECK(v, t->TransferFunction == ASS_TRANSFER_PQ);
    CHECK(v, t->ColorMatch == ASS_COLOR_MATCH_VIDEO);
    CHECK(v, t->ReferenceWhite == 203.0);
    CHECK(v, g_invalid_warnings == 0);

    ass_set_storage_size(renderer, 1920, 1080);
    ass_set_frame_size(renderer, 1920, 1080);

    /* Render at t=1000ms (fading dialogue at 50% covered by solid & 50% HDR signs) */
    const ASS_Frame *f = ass_compositor_render(comp, t, 1000, NULL);
    CHECK(v, f && f->format == ASS_PIXFMT_RGBA16 && f->regions);
    bool has_dialogue = false, has_typesetting = false, premult_ok = true;
    if (f) {
        for (const ASS_Region *r = f->regions; r; r = r->next) {
            if (r->role == ASS_ROLE_DIALOGUE)
                has_dialogue = true;
            if (r->role == ASS_ROLE_TYPESETTING)
                has_typesetting = true;
            for (int y = 0; y < r->h; y++) {
                const uint16_t *row = (const uint16_t *)
                    ((const uint8_t *) r->bitmap + (ptrdiff_t) y * r->stride);
                for (int x = 0; x < 4 * r->w; x += 4) {
                    if (row[x] > row[x + 3] || row[x + 1] > row[x + 3] || row[x + 2] > row[x + 3])
                        premult_ok = false;
                }
            }
        }
        CHECK_RGB(v, "solid HDR covering box",
                  sample_opaque_pixel(f, v, 600, 960, NULL), RGB16_VAL(0xC06C, 0x9020, 0x3010));
    }
    CHECK(v, has_dialogue && has_typesetting);
    CHECK(v, premult_ok);
    ass_frame_unref(f);
    ass_free_track(t);
}

static void verify_10_style_headers_overrides(ASS_Library *lib, ASS_Renderer *renderer,
                                              ASS_Compositor *comp, const char *dir)
{
    const char *v = "10_style_headers_and_overrides";
    CHECK(v, ass_library_version() >= 0x01705002);

    ASS_Track *t = load_vector(lib, dir, "10_style_headers_and_overrides.ass");
    if (!t)
        return;

    CHECK(v, t->ColorPrimaries == ASS_PRIMARIES_BT2020);
    CHECK(v, t->TransferFunction == ASS_TRANSFER_PQ);
    CHECK(v, t->ReferenceWhite == 203.0);
    CHECK(v, t->PeakLuminance == 4000.0);
    CHECK(v, t->ScaledBorderAndShadow == 0);
    CHECK(v, g_invalid_warnings == 0);

    /* t=0.5s: Style PrimaryColour16 / OutlineColour16 + Style Role: Typesetting */
    const ASS_Frame *f = ass_compositor_render(comp, t, 500, NULL);
    CHECK(v, f && f->regions && f->regions->role == ASS_ROLE_TYPESETTING);
    if (f) {
        CHECK_RGB(v, "Style PrimaryColour16 fill",
                  sample_opaque_pixel(f, v, 100, 75, NULL), RGB16_VAL(0x5566, 0x3344, 0x1122));
        CHECK_RGB(v, "Style OutlineColour16 border",
                  sample_opaque_pixel(f, v, 45, 75, NULL), RGB16_VAL(0x7788, 0x5566, 0x3344));
    }
    ass_frame_unref(f);

    /* Roles across t=1.5s..4.5s */
    static const ASS_RegionRole expected[4] = {
        ASS_ROLE_TYPESETTING, /* 1.5s: Style Role: Typesetting=Sign Small */
        ASS_ROLE_DIALOGUE,    /* 2.5s: Style Role: Dialogue=TopDlg with \pos */
        ASS_ROLE_DIALOGUE,    /* 3.5s: {dialogue} overrides Style Role: Typesetting=Sign */
        ASS_ROLE_TYPESETTING, /* 4.5s: {ts} overrides Style Role: Dialogue=TopDlg */
    };
    for (int i = 0; i < 4; i++) {
        f = ass_compositor_render(comp, t, 1500 + 1000 * i, NULL);
        CHECK(v, f && f->regions);
        for (const ASS_Region *r = f ? f->regions : NULL; r; r = r->next)
            CHECK(v, r->role == expected[i]);
        ass_frame_unref(f);
    }

    /* Selective style overrides follow role while preserving explicit pos/clip */
    ASS_Style user = {
        .FontName = "Font",
        .PrimaryColour = 0x00FF0000,
        .Alignment = VALIGN_SUB | HALIGN_LEFT,
        .MarginL = 90,
        .MarginR = 90,
        .MarginV = 90,
    };
    ass_set_selective_style_override(renderer, &user);
    ass_set_selective_style_override_enabled(renderer, ASS_OVERRIDE_DEFAULT);
    const ASS_Image *ref_pos = ass_render_frame(renderer, t, 2500, NULL);
    int orig_pos_y = -1;
    for (const ASS_Image *img = ref_pos; img; img = img->next) {
        if (img->type == IMAGE_TYPE_CHARACTER) {
            orig_pos_y = img->dst_y;
            break;
        }
    }
    CHECK(v, orig_pos_y >= 0);

    ass_set_selective_style_override_enabled(renderer,
        ASS_OVERRIDE_BIT_COLORS | ASS_OVERRIDE_BIT_ALIGNMENT | ASS_OVERRIDE_BIT_MARGINS);

    /* 1.5s Sign Small (TYPESETTING): keeps script color */
    bool found = false;
    for (const ASS_Image *img = ass_render_frame(renderer, t, 1500, NULL); img; img = img->next) {
        if (img->type == IMAGE_TYPE_CHARACTER) {
            found = true;
            CHECK(v, img->color == 0x30201000);
        }
    }
    CHECK(v, found);

    /* 2.5s TopDlg + \pos (DIALOGUE): gets user color AND keeps y position */
    found = false;
    for (const ASS_Image *img = ass_render_frame(renderer, t, 2500, NULL); img; img = img->next) {
        if (img->type == IMAGE_TYPE_CHARACTER) {
            found = true;
            CHECK(v, img->color == 0x00FF0000);
            CHECK(v, img->dst_y == orig_pos_y);
            break;
        }
    }
    CHECK(v, found);

    /* 3.5s {dialogue}{\clip(5,5,120,45)}: gets user color AND stays inside clip */
    found = false;
    for (const ASS_Image *img = ass_render_frame(renderer, t, 3500, NULL); img; img = img->next) {
        CHECK(v, img->dst_x >= 5 && img->dst_x + img->w <= 120);
        CHECK(v, img->dst_y >= 5 && img->dst_y + img->h <= 45);
        if (img->type == IMAGE_TYPE_CHARACTER) {
            found = true;
            CHECK(v, img->color == 0x00FF0000);
        }
    }
    CHECK(v, found);

    /* 4.5s {ts} on TopDlg (TYPESETTING): keeps script color */
    found = false;
    for (const ASS_Image *img = ass_render_frame(renderer, t, 4500, NULL); img; img = img->next) {
        if (img->type == IMAGE_TYPE_CHARACTER) {
            found = true;
            CHECK(v, img->color == 0x30201000);
        }
    }
    CHECK(v, found);

    ass_set_selective_style_override_enabled(renderer, ASS_OVERRIDE_DEFAULT);
    ass_free_track(t);
}

static void verify_11_groups(ASS_Library *lib, ASS_Renderer *renderer,
                             ASS_Compositor *comp, const char *dir)
{
    const char *v = "11_groups_and_filtering";
    ASS_Track *t = load_vector(lib, dir, "11_groups_and_filtering.ass");
    if (!t)
        return;

    const char *g0 = ass_track_get_group(t, 0);
    const char *g1 = ass_track_get_group(t, 1);
    const char *g2 = ass_track_get_group(t, 2);
    const char *g3 = ass_track_get_group(t, 3);
    CHECK(v, g0 && !strcmp(g0, "Dialogue"));
    CHECK(v, g1 && !strcmp(g1, "Signs"));
    CHECK(v, g2 && !strcmp(g2, "Songs"));
    CHECK(v, g3 && !strcmp(g3, "Logos"));
    CHECK(v, !ass_track_get_group(t, 4));
    CHECK(v, !ass_track_get_group(t, -1));
    CHECK(v, !ass_track_get_group(NULL, 0));

    /* Invalid track or group names must fail cleanly */
    CHECK(v, ass_track_set_group_hidden(NULL, "Dialogue", 1) < 0);
    CHECK(v, ass_track_set_group_hidden(t, NULL, 1) < 0);
    CHECK(v, ass_track_set_group_hidden(t, "", 1) < 0);
    CHECK(v, ass_track_set_group_hidden(t, "a=b", 1) < 0);
    CHECK(v, ass_track_set_group_hidden(t, "a\\b", 1) < 0);
    CHECK(v, ass_track_set_group_hidden(t, "a}", 1) < 0);
    CHECK(v, ass_track_is_event_hidden(NULL, 0) == 0);

    /* Render t=500ms with all 4 lines visible: Song at bottom, Hello pushed above it */
    int change = -1;
    const ASS_Frame *f = ass_compositor_render(comp, t, 500, &change);
    CHECK(v, f && f->regions && change == 2);
    ass_frame_unref(f);

    int song_y = -1, hello_y_before = -1;
    for (const ASS_Image *img = ass_render_frame(renderer, t, 500, NULL); img; img = img->next) {
        if (img->type != IMAGE_TYPE_CHARACTER)
            continue;
        if (img->color == 0xFFFF0000)
            song_y = img->dst_y;
        else if (img->dst_y > 80)
            hello_y_before = img->dst_y;
    }
    CHECK(v, song_y > 100 && hello_y_before > 80 && hello_y_before < song_y);

    /* Hide Songs -> detect_change=2 and Hello drops into Song's bottom slot */
    CHECK(v, ass_track_set_group_hidden(t, "songs", 1) == 0);
    f = ass_compositor_render(comp, t, 500, &change);
    CHECK(v, f && f->regions && change == 2);
    ass_frame_unref(f);

    int hello_y_after = -1;
    bool song_seen = false;
    for (const ASS_Image *img = ass_render_frame(renderer, t, 500, NULL); img; img = img->next) {
        if (img->type != IMAGE_TYPE_CHARACTER)
            continue;
        if (img->color == 0xFFFF0000)
            song_seen = true;
        else if (img->dst_y > 80)
            hello_y_after = img->dst_y;
    }
    CHECK(v, !song_seen && hello_y_after == song_y);

    /* Hiding Dialogue must NOT hide Songs once Songs is shown again */
    CHECK(v, ass_track_set_group_hidden(t, "Dialogue", 1) == 0);
    CHECK(v, ass_track_set_group_hidden(t, "Songs", 0) == 0);
    f = ass_compositor_render(comp, t, 500, &change);
    CHECK(v, f && f->regions && change == 2);
    ass_frame_unref(f);
    song_seen = false;
    for (const ASS_Image *img = ass_render_frame(renderer, t, 500, NULL); img; img = img->next) {
        if (img->type == IMAGE_TYPE_CHARACTER && img->color == 0xFFFF0000)
            song_seen = true;
    }
    CHECK(v, song_seen);

    /* Combined {group:Songs}{dialogue}{\pos} at t=5500ms: DIALOGUE role, hidden with Songs */
    f = ass_compositor_render(comp, t, 5500, NULL);
    CHECK(v, f && f->regions && f->regions->role == ASS_ROLE_DIALOGUE);
    ass_frame_unref(f);
    CHECK(v, ass_track_set_group_hidden(t, "Songs", 1) == 0);
    f = ass_compositor_render(comp, t, 5500, &change);
    CHECK(v, f && !f->regions && change == 2);
    ass_frame_unref(f);

    /* Verify group pointers remained stable */
    CHECK(v, ass_track_get_group(t, 2) == g2 && ass_track_get_group(t, 3) == g3);

    /* Section 3.3 item 5: ass_track_is_event_hidden() & hidden-aware ass_step_sub() (0x01705003) */
    CHECK(v, ass_library_version() >= 0x01705003);
    /* Currently Dialogue and Songs are hidden; Signs and Logos are visible */
    CHECK(v, t->n_events == 5);
    CHECK(v, ass_track_is_event_hidden(t, 0) == 1); /* Songs */
    CHECK(v, ass_track_is_event_hidden(t, 1) == 1); /* Dialogue */
    CHECK(v, ass_track_is_event_hidden(t, 2) == 0); /* Signs */
    CHECK(v, ass_track_is_event_hidden(t, 3) == 0); /* Logos */
    CHECK(v, ass_track_is_event_hidden(t, 4) == 1); /* Songs (t=5000ms) */
    /* Invalid indices MUST return 0 */
    CHECK(v, ass_track_is_event_hidden(t, -1) == 0);
    CHECK(v, ass_track_is_event_hidden(t, t->n_events) == 0);
    /* Text == NULL MUST still resolve style/default group */
    char *saved_text = t->events[0].Text;
    t->events[0].Text = NULL;
    CHECK(v, ass_track_is_event_hidden(t, 0) == 1);
    t->events[0].Text = saved_text;
    /* ass_step_sub() MUST skip hidden event 4 (5000ms) and clamp past end */
    CHECK(v, ass_step_sub(t, 0, 1) == 0);
    CHECK(v, ass_track_set_group_hidden(t, "Songs", 0) == 0);
    CHECK(v, ass_track_is_event_hidden(t, 4) == 0);
    CHECK(v, ass_step_sub(t, 0, 1) == 5000);
    CHECK(v, ass_step_sub(t, 0, 5) == 5000);
    ass_free_track(t);
}

static void pq_convert_cb(float rgb[3], ASS_ColorSource source, ASS_RegionRole role, void *data)
{
    (void) source;
    (void) role;
    (void) data;
    for (int i = 0; i < 3; i++) {
        double v = rgb[i] <= 0.04045 ? rgb[i] / 12.92 : pow((rgb[i] + 0.055) / 1.055, 2.4);
        double y = v * (203.0 / 10000.0);
        double ym = pow(y > 0 ? y : 0, 0.1593017578125);
        rgb[i] = (float) pow((0.8359375 + 18.8515625 * ym) / (1.0 + 18.6875 * ym), 78.84375);
    }
}

static void render_to_canvas(ASS_Compositor *comp, ASS_Track *t, long long ts, float *out)
{
    memset(out, 0, 320 * 180 * 4 * sizeof(float));
    const ASS_Frame *f = ass_compositor_render(comp, t, ts, NULL);
    if (!f)
        return;
    for (const ASS_Region *r = f->regions; r; r = r->next) {
        for (int y = 0; y < r->h; y++) {
            const uint16_t *src = (const uint16_t *)
                ((const uint8_t *) r->bitmap + (ptrdiff_t) y * r->stride);
            int dy = r->dst_y + y;
            if (dy < 0 || dy >= 180)
                continue;
            for (int x = 0; x < r->w; x++) {
                int dx = r->dst_x + x;
                if (dx < 0 || dx >= 320)
                    continue;
                float *dst = out + (dy * 320 + dx) * 4;
                float sa = src[4 * x + 3] / 65535.f;
                for (int c = 0; c < 4; c++)
                    dst[c] = src[4 * x + c] / 65535.f + (1.f - sa) * dst[c];
            }
        }
    }
    ass_frame_unref(f);
}

/* Add a font from a folder next to the font given by the user */
static bool add_test_font(ASS_Library *lib, const char *font_path, const char *name)
{
    char path[4096];
    int folder = 0;
    for (int i = 0; font_path[i]; i++) {
        if (font_path[i] == '/')
            folder = i + 1;
#ifdef _WIN32
        if (font_path[i] == '\\')
            folder = i + 1;
#endif
    }
    snprintf(path, sizeof(path), "%.*s%s", folder, font_path, name);
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return false;
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *buf = size > 0 ? malloc((size_t) size) : NULL;
    bool ok = buf && fread(buf, 1, (size_t) size, fp) == (size_t) size;
    if (ok)
        ass_add_font(lib, name, buf, (int) size);
    free(buf);
    fclose(fp);
    return ok;
}

static void verify_12_mul_tint(ASS_Library *lib, ASS_Compositor *comp,
                               const char *dir, const char *font_path)
{
    const char *v = "12_color_glyph_mul_tint";
    if (!add_test_font(lib, font_path, "color/cbdt.ttf") &&
        !add_test_font(lib, font_path, "cbdt.ttf")) {
        printf("NOTE [%s]: 'color/cbdt.ttf' or 'cbdt.ttf' not found, skipping CBDT \\mul checks\n", v);
        return;
    }

    ASS_Track *t = load_vector(lib, dir, "12_color_glyph_mul_tint.ass");
    if (!t)
        return;
    CHECK(v, ass_track_set_feature(t, ASS_FEATURE_COLOR_GLYPHS, 1) == 0);

    size_t n = 320 * 180 * 4;
    float *base = malloc(n * sizeof(float));
    float *cur = malloc(n * sizeof(float));
    if (!base || !cur) {
        free(base);
        free(cur);
        ass_free_track(t);
        return;
    }

    render_to_canvas(comp, t, 500, base);
    double max_val = 0;
    for (size_t i = 0; i < n; i++)
        if (base[i] > max_val)
            max_val = base[i];
    if (max_val < 0.1) {
        printf("NOTE [%s]: FreeType PNG strike support unavailable, skipping CBDT \\mul checks\n", v);
        free(base);
        free(cur);
        ass_free_track(t);
        return;
    }

    /* t=1.5s: static \mul&H336699& (BGR -> R=0x99, G=0x66, B=0x33) */
    const double mul[3] = { 0x99 / 255.0, 0x66 / 255.0, 0x33 / 255.0 };
    render_to_canvas(comp, t, 1500, cur);
    double err = 0;
    for (size_t i = 0; i < n; i++) {
        double exp = base[i] * (i % 4 < 3 ? mul[i % 4] : 1.0);
        double d = fabs(cur[i] - exp);
        if (d > err)
            err = d;
    }
    CHECK(v, err < 0.02 / 255.0);

    /* t=2.5s: animated \t(0,1000,\mul&H000000&) midpoint -> 0.5x RGB */
    render_to_canvas(comp, t, 2500, cur);
    err = 0;
    for (size_t i = 0; i < n; i++) {
        double exp = base[i] * (i % 4 < 3 ? 0.5 : 1.0);
        double d = fabs(cur[i] - exp);
        if (d > err)
            err = d;
    }
    CHECK(v, err < 0.02 / 255.0);

    /* t=3.5s: empty \mul resets to white */
    render_to_canvas(comp, t, 3500, cur);
    err = 0;
    for (size_t i = 0; i < n; i++) {
        double d = fabs(cur[i] - base[i]);
        if (d > err)
            err = d;
    }
    CHECK(v, err == 0.0);

    /* t=4.5s: invalid \mul50 ignored with warning, keeps preceding \mul&H336699& */
    g_invalid_warnings = 0;
    render_to_canvas(comp, t, 4500, cur);
    CHECK(v, g_invalid_warnings >= 1);
    err = 0;
    for (size_t i = 0; i < n; i++) {
        double exp = base[i] * (i % 4 < 3 ? mul[i % 4] : 1.0);
        double d = fabs(cur[i] - exp);
        if (d > err)
            err = d;
    }
    CHECK(v, err < 0.02 / 255.0);

    /* Non-linear PQ conversion: \mul MUST happen in sRGB before the color LUT */
    ass_compositor_set_color_func(comp, pq_convert_cb, NULL);
    render_to_canvas(comp, t, 1500, cur);
    ass_compositor_set_color_func(comp, NULL, NULL);
    err = 0;
    double wrong_order = 0;
    for (size_t i = 0; i < n; i += 4) {
        double a = base[i + 3];
        if (a <= 0.0)
            continue;
        float before[3], after[3];
        for (int c = 0; c < 3; c++) {
            after[c] = (float) (base[i + c] / a);
            before[c] = (float) (after[c] * mul[c]);
        }
        pq_convert_cb(before, ASS_COLOR_FONT, ASS_ROLE_DIALOGUE, NULL);
        pq_convert_cb(after, ASS_COLOR_FONT, ASS_ROLE_DIALOGUE, NULL);
        for (int c = 0; c < 3; c++) {
            double d = fabs(cur[i + c] - a * before[c]);
            double w = fabs(a * (after[c] * mul[c] - before[c]));
            if (d > err)
                err = d;
            if (w > wrong_order)
                wrong_order = w;
        }
    }
    CHECK(v, wrong_order > 20.0 / 255.0);
    CHECK(v, err < 0.30 / 255.0);

    free(base);
    free(cur);
    ass_free_track(t);
}

static void verify_13_role_resolution(ASS_Library *lib, ASS_Renderer *renderer,
                                      ASS_Compositor *comp, const char *dir)
{
    const char *v = "13_role_resolution";
    CHECK(v, ass_library_version() >= 0x01705004);
    ASS_Track *t = load_vector(lib, dir, "13_role_resolution.ass");
    if (!t)
        return;

    /* Invalid arguments MUST return -1 without changing state */
    CHECK(v, ass_compositor_set_role_size(comp, (ASS_RegionRole) -1, 320, 180) == -1);
    CHECK(v, ass_compositor_set_role_size(comp, (ASS_RegionRole) 2, 320, 180) == -1);
    CHECK(v, ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, -1, 180) == -1);
    CHECK(v, ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, 320, 0) == -1);
    CHECK(v, ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, 0, 180) == -1);
    CHECK(v, ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, INT_MAX, 2) == -1);

    /* Render at 480x270 display (1.5x of 320x180 video) with a second compositor sharing renderer */
    ass_set_frame_size(renderer, 480, 270);
    ASS_Compositor *other = ass_compositor_new(renderer, ASS_PIXFMT_RGBA16);
    CHECK(v, other != NULL);

    /* Display resolution (default): seam at x=151.5 leaks alpha (< 58000) */
    const ASS_Frame *f = ass_compositor_render(comp, t, 500, NULL);
    CHECK(v, f && f->regions);
    const ASS_Region *ts_disp = NULL;
    for (const ASS_Region *r = f ? f->regions : NULL; r; r = r->next) {
        if (r->role == ASS_ROLE_TYPESETTING)
            ts_disp = r;
    }
    CHECK(v, ts_disp != NULL);
    int min_disp = 65535;
    if (ts_disp) {
        const uint16_t *row = (const uint16_t *)
            ((const uint8_t *) ts_disp->bitmap + (ptrdiff_t) (ts_disp->h / 2) * ts_disp->stride);
        for (int x = ts_disp->w / 4; x < ts_disp->w * 3 / 4; x++) {
            if (row[4 * x + 3] < min_disp)
                min_disp = row[4 * x + 3];
        }
    }
    CHECK(v, min_disp < 58000);
    int other_ts_w = ts_disp ? ts_disp->w : 0;
    ass_frame_unref(f);

    /* Video resolution 320x180 for typesetting: seam disappears (> 64000), detect_change=2 */
    CHECK(v, ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, 320, 180) == 0);
    int change = -1;
    f = ass_compositor_render(comp, t, 500, &change);
    CHECK(v, f && f->regions && change == 2);
    const ASS_Region *ts_vid = NULL;
    const ASS_Region *dlg_vid = NULL;
    for (const ASS_Region *r = f ? f->regions : NULL; r; r = r->next) {
        if (r->role == ASS_ROLE_TYPESETTING)
            ts_vid = r;
        else if (r->role == ASS_ROLE_DIALOGUE)
            dlg_vid = r;
    }
    CHECK(v, ts_vid != NULL && dlg_vid != NULL);
    int min_vid = 65535;
    if (ts_vid) {
        CHECK(v, ts_vid->dst_x <= 20 && ts_vid->dst_x + ts_vid->w >= 181);
        const uint16_t *row = (const uint16_t *)
            ((const uint8_t *) ts_vid->bitmap + (ptrdiff_t) (ts_vid->h / 2) * ts_vid->stride);
        for (int x = ts_vid->w / 4; x < ts_vid->w * 3 / 4; x++) {
            if (row[4 * x + 3] < min_vid)
                min_vid = row[4 * x + 3];
        }
    }
    CHECK(v, min_vid > 64000);
    ass_frame_unref(f);

    /* Setting identical size MUST report change=0 */
    CHECK(v, ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, 320, 180) == 0);
    f = ass_compositor_render(comp, t, 500, &change);
    CHECK(v, f && change == 0);
    ass_frame_unref(f);

    /* Role size MUST NOT leak into another compositor on the same renderer */
    if (other) {
        const ASS_Frame *fo = ass_compositor_render(other, t, 500, NULL);
        const ASS_Region *o_ts = NULL;
        for (const ASS_Region *r = fo ? fo->regions : NULL; r; r = r->next) {
            if (r->role == ASS_ROLE_TYPESETTING)
                o_ts = r;
        }
        CHECK(v, o_ts && o_ts->w == other_ts_w);
        ass_frame_unref(fo);
        ass_compositor_free(other);
    }

    /* Reset via (0, 0) restores display resolution and reports change=2 */
    CHECK(v, ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, 0, 0) == 0);
    f = ass_compositor_render(comp, t, 500, &change);
    CHECK(v, f && change == 2);
    ass_frame_unref(f);

    ass_set_frame_size(renderer, 320, 180);
    ass_free_track(t);
}

#if LIBASS_VERSION >= 0x01705007
/* Whether a region is the same as the one with its role in another frame */
static bool has_same_region(const ASS_Frame *frame, const ASS_Region *region)
{
    const ASS_Region *other = frame ? frame->regions : NULL;
    while (other && other->role != region->role)
        other = other->next;
    if (!other || other->format != region->format || other->w != region->w ||
        other->h != region->h || other->dst_x != region->dst_x || other->dst_y != region->dst_y)
        return false;
    size_t size = (region->format == ASS_PIXFMT_RGBA16 ? 8 : 4) * (size_t) region->w;
    for (int y = 0; y < region->h; y++)
        if (memcmp((const uint8_t *) region->bitmap + (ptrdiff_t) y * region->stride,
                   (const uint8_t *) other->bitmap + (ptrdiff_t) y * other->stride, size))
            return false;
    return true;
}
#endif

/* Pixel formats per role, with the script of vector 13 */
static void verify_13_role_format(ASS_Library *lib, ASS_Renderer *renderer, const char *dir)
{
    const char *v = "13_role_resolution";
#if LIBASS_VERSION >= 0x01705007
    CHECK(v, ass_library_version() >= 0x01705007);
    ASS_Track *t = load_vector(lib, dir, "13_role_resolution.ass");
    ASS_Compositor *deep = ass_compositor_new(renderer, ASS_PIXFMT_RGBA16);
    ASS_Compositor *shallow = ass_compositor_new(renderer, ASS_PIXFMT_RGBA8);
    ASS_Compositor *mixed = ass_compositor_new(renderer, ASS_PIXFMT_RGBA16);
    CHECK(v, t && deep && shallow && mixed);
    if (!t || !deep || !shallow || !mixed)
        goto end;

    CHECK(v, ass_compositor_set_role_format(mixed, (ASS_RegionRole) 2, ASS_PIXFMT_RGBA8) == -1);
    CHECK(v, ass_compositor_set_role_format(mixed, (ASS_RegionRole) -1, ASS_PIXFMT_RGBA8) == -1);
    CHECK(v, ass_compositor_set_role_format(mixed, ASS_ROLE_DIALOGUE, (ASS_PixelFormat) 3) == -1);
    CHECK(v, ass_compositor_set_role_format(mixed, ASS_ROLE_DIALOGUE, (ASS_PixelFormat) -1) == -1);

    static const struct {
        ASS_PixelFormat dialogue;
        int change;
    } steps[] = {
        { ASS_PIXFMT_RGBA16, 2 },   /* default, but the first frame */
        { ASS_PIXFMT_RGBA8,  2 },
        { ASS_PIXFMT_RGBA8,  0 },   /* identical format */
        { ASS_PIXFMT_RGBA16, 2 },   /* back to the default */
        { ASS_PIXFMT_RGBA16, 0 },
    };
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        CHECK(v, ass_compositor_set_role_format(mixed, ASS_ROLE_DIALOGUE, steps[i].dialogue) == 0);
        int change = -1;
        const ASS_Frame *f = ass_compositor_render(mixed, t, 500, &change);
        const ASS_Frame *f_deep = ass_compositor_render(deep, t, 500, NULL);
        const ASS_Frame *f_shallow = ass_compositor_render(shallow, t, 500, NULL);
        CHECK(v, f && change == steps[i].change);
        CHECK(v, f && f->format == ASS_PIXFMT_RGBA16);
        int n[2] = { 0, 0 };
        for (const ASS_Region *r = f ? f->regions : NULL; r; r = r->next) {
            bool dialogue = r->role == ASS_ROLE_DIALOGUE;
            n[dialogue]++;
            CHECK(v, r->format == (dialogue ? steps[i].dialogue : ASS_PIXFMT_RGBA16));
            CHECK(v, has_same_region(r->format == ASS_PIXFMT_RGBA8 ? f_shallow : f_deep, r));
        }
        CHECK(v, n[0] == 1 && n[1] == 1);
        ass_frame_unref(f);
        ass_frame_unref(f_deep);
        ass_frame_unref(f_shallow);
    }

end:
    ass_compositor_free(deep);
    ass_compositor_free(shallow);
    ass_compositor_free(mixed);
    if (t)
        ass_free_track(t);
#else
    (void) lib;
    (void) renderer;
    (void) dir;
    printf("NOTE [%s]: formats skipped, needs LIBASS_VERSION 0x01705007 or newer\n", v);
#endif
}

static double luminance_to_pq(double val)
{
    double x = pow(val / 10000, 2610 / 16384.);
    return pow((3424 / 4096. + 2413 / 128. * x) / (1 + 2392 / 128. * x), 2523 / 32.);
}

/* Colors MUST get strictly brighter up to the peak, and only the peak MUST be white */
static bool is_monotonic(const ASS_Track *track)
{
    float last_grey = -1, last[3] = { -1, -1, -1 };
    /* With smaller steps, float isn't precise enough right below the peak */
    const int steps = 50;
    for (int k = 0; k <= steps; k++) {
        double val = track->PeakLuminance * pow((double) k / steps, 3);
        float grey[3], color[3];
        for (int i = 0; i < 3; i++) {
            static const double ratios[3] = { 1, 0.5, 0.1 };
            grey[i] = (float) luminance_to_pq(val);
            color[i] = (float) luminance_to_pq(val * ratios[i]);
        }
        ass_track_color_to_sdr(track, grey);
        ass_track_color_to_sdr(track, color);
        if (grey[0] <= last_grey || (k < steps ? grey[0] >= 1 : grey[0] < 0.9999f))
            return false;
        last_grey = grey[0];
        /* Weaker components of a color must not get darker either */
        for (int i = 0; i < 3; i++) {
            if (color[i] <= last[i])
                return false;
            last[i] = color[i];
        }
    }
    return true;
}

static void verify_14_hdr_to_sdr(ASS_Library *lib, ASS_Renderer *renderer,
                                 ASS_Compositor *comp, const char *dir)
{
    const char *v = "14_hdr_to_sdr";
    CHECK(v, ass_library_version() >= 0x01705005);

    /* Direct API checks: NULL guards & non-HDR no-op */
    float rgb[3] = { 1.5f, -0.5f, 0.25f };
    ass_track_color_to_sdr(NULL, rgb);
    CHECK(v, rgb[0] == 1.5f && rgb[1] == -0.5f && rgb[2] == 0.25f);
    ASS_Track sdr_track = { .TransferFunction = ASS_TRANSFER_SDR };
    ass_track_color_to_sdr(&sdr_track, rgb);
    CHECK(v, rgb[0] == 1.5f && rgb[1] == -0.5f && rgb[2] == 0.25f);
    ass_track_color_to_sdr(&sdr_track, NULL);

    /* PQ BT.2020 203 nits (0.5807) -> 212/255 under BT.2390 knee_offset=1.0 (not 229) */
    ASS_Track pq_track = {
        .TransferFunction = ASS_TRANSFER_PQ,
        .ColorPrimaries = ASS_PRIMARIES_BT2020,
        .ReferenceWhite = 203,
        .PeakLuminance = 1000,
    };
    float c203[3] = { 0.5807f, 0.5807f, 0.5807f };
    ass_track_color_to_sdr(&pq_track, c203);
    CHECK(v, lrintf(c203[0] * 255.f) == 212 && lrintf(c203[1] * 255.f) == 212 &&
             lrintf(c203[2] * 255.f) == 212);

    /* PQ 1000-nit peak (0.7518) -> 255/255 */
    float c1000[3] = { 0.7518f, 0.7518f, 0.7518f };
    ass_track_color_to_sdr(&pq_track, c1000);
    CHECK(v, lrintf(c1000[0] * 255.f) == 255);

    /* Defaults (0 -> BT.2020, 203 nits, 1000 peak) MUST match explicit values */
    ASS_Track def_track = { .TransferFunction = ASS_TRANSFER_PQ };
    float cdef[3] = { 0.5807f, 0.5807f, 0.5807f };
    ass_track_color_to_sdr(&def_track, cdef);
    CHECK(v, memcmp(cdef, c203, sizeof(cdef)) == 0);

    /* HLG BT.2020 75% white -> 212/255; saturated blue checks BT.2100 luminance OOTF */
    ASS_Track hlg_track = {
        .TransferFunction = ASS_TRANSFER_HLG,
        .ColorPrimaries = ASS_PRIMARIES_BT2020,
        .ReferenceWhite = 203,
        .PeakLuminance = 1000,
    };
    float hw[3] = { 0.75f, 0.75f, 0.75f };
    ass_track_color_to_sdr(&hlg_track, hw);
    CHECK(v, lrintf(hw[0] * 255.f) == 212);
    float hb[3] = { 0.20f, 0.10f, 0.75f };
    ass_track_color_to_sdr(&hlg_track, hb);
    CHECK(v, lrintf(hb[0] * 255.f) == 5 && lrintf(hb[1] * 255.f) == 0 &&
             lrintf(hb[2] * 255.f) == 196);

    /* PeakLuminance <= ReferenceWhite -> no compression (100 of 200 nits -> sRGB 188) */
    ASS_Track nocomp = {
        .TransferFunction = ASS_TRANSFER_PQ,
        .ColorPrimaries = ASS_PRIMARIES_BT709,
        .ReferenceWhite = 200,
        .PeakLuminance = 150,
    };
    float c100[3] = { 0.50808f, 0.50808f, 0.50808f };
    ass_track_color_to_sdr(&nocomp, c100);
    CHECK(v, lrintf(c100[0] * 255.f) == 188);

    /* Extreme ReferenceWhite=1 vs PeakLuminance=10000: ks clamped >= 0 keeps dark > 0 */
    ASS_Track extreme = {
        .TransferFunction = ASS_TRANSFER_PQ,
        .ColorPrimaries = ASS_PRIMARIES_BT2020,
        .ReferenceWhite = 1,
        .PeakLuminance = 10000,
    };
    float dark[3] = { 0.15f, 0.15f, 0.15f };
    ass_track_color_to_sdr(&extreme, dark);
    CHECK(v, dark[0] > 0.f && dark[0] <= 1.f);

    /* Strictly increasing for any ReferenceWhite and PeakLuminance (Section 6.5) */
    static const double ratios[][2] = {
        { 1, 10000 }, { 1, 1000 }, { 1, 100 }, { 5, 10000 }, { 14, 10000 },
        { 16, 10000 }, { 48, 10000 }, { 203, 1000 }, { 203, 10000 },
    };
    for (size_t i = 0; i < sizeof(ratios) / sizeof(ratios[0]); i++) {
        ASS_Track track = {
            .TransferFunction = ASS_TRANSFER_PQ,
            .ColorPrimaries = ASS_PRIMARIES_BT709,  /* components stay independent */
            .ReferenceWhite = ratios[i][0],
            .PeakLuminance = ratios[i][1],
        };
        CHECK(v, is_monotonic(&track));
    }

    /* The slope is limited with a very dark white only */
    float limited[3] = { 0.10f, 0.09f, 0.05f };
    ass_track_color_to_sdr(&extreme, limited);
    CHECK(v, lrintf(limited[0] * 255.f) == 60 && lrintf(limited[1] * 255.f) == 46 &&
             lrintf(limited[2] * 255.f) == 14);
    ASS_Track bright_peak = pq_track;
    bright_peak.PeakLuminance = 10000;
    float regular[3] = { 0.45f, 0.40f, 0.38f };
    ass_track_color_to_sdr(&bright_peak, regular);
    CHECK(v, lrintf(regular[0] * 255.f) == 125 && lrintf(regular[1] * 255.f) == 83 &&
             lrintf(regular[2] * 255.f) == 76);

    /* NaN / out-of-range inputs MUST clamp safely without NaN output */
    float bad[3] = { 2.0f, -1.0f, (float) NAN };
    ass_track_color_to_sdr(&pq_track, bad);
    CHECK(v, bad[0] >= 0.f && bad[0] <= 1.f && bad[1] >= 0.f && bad[1] <= 1.f &&
             bad[2] >= 0.f && bad[2] <= 1.f);

    /* ass_set_hdr_to_sdr() on 14_hdr_to_sdr.ass */
    ASS_Track *t = load_vector(lib, dir, "14_hdr_to_sdr.ass");
    if (!t)
        return;

    /* Off by default: raw PQ 8-bit fallback (0x94 = 148) */
    const ASS_Image *img = ass_render_frame(renderer, t, 500, NULL);
    CHECK(v, img != NULL);
    bool seen_raw_text = false, seen_raw_box = false;
    for (; img; img = img->next) {
        if ((img->color & 0xFFFFFF00U) == 0x94949400U) {
            if (img->type == IMAGE_TYPE_CHARACTER)
                seen_raw_text = true;
            else if (img->type == IMAGE_TYPE_SHADOW)
                seen_raw_box = true;
        }
    }
    CHECK(v, seen_raw_text && seen_raw_box);

    /* Enabled: typesetting text & BorderStyle=4 box converted to 212 (0xD4) */
    int change = -1;
    ass_set_hdr_to_sdr(renderer, 1);
    img = ass_render_frame(renderer, t, 500, &change);
    CHECK(v, img != NULL && change == 2);
    bool seen_sdr_text = false, seen_sdr_box = false;
    for (; img; img = img->next) {
        CHECK(v, (img->color & 0xFFFFFF00U) == 0xD4D4D400U);
        if (img->type == IMAGE_TYPE_CHARACTER)
            seen_sdr_text = true;
        else if (img->type == IMAGE_TYPE_SHADOW)
            seen_sdr_box = true;
    }
    CHECK(v, seen_sdr_text && seen_sdr_box);

    /* Dialogue at t=3000ms MUST remain untouched SDR white (0xFFFFFF00) */
    img = ass_render_frame(renderer, t, 3000, NULL);
    CHECK(v, img != NULL);
    bool seen_dlg_white = false;
    for (; img; img = img->next) {
        if (img->type == IMAGE_TYPE_CHARACTER && (img->color & 0xFFFFFF00U) == 0xFFFFFF00U)
            seen_dlg_white = true;
    }
    CHECK(v, seen_dlg_white);

    /* ASS_Compositor on the SAME shared renderer MUST suppress hdr_to_sdr (raw 0x94A7) */
    const ASS_Frame *f = ass_compositor_render(comp, t, 500, NULL);
    CHECK(v, f && f->regions);
    bool ok_px = false;
    RGB16 px = sample_opaque_pixel(f, v, 160, 90, &ok_px);
    CHECK(v, ok_px && px.r == 0x94A7 && px.g == 0x94A7 && px.b == 0x94A7);
    ass_frame_unref(f);

    /* Restore default */
    ass_set_hdr_to_sdr(renderer, 0);
    ass_free_track(t);
}

static void verify_15_extradata(ASS_Library *lib, ASS_Compositor *comp, const char *dir)
{
    const char *v = "15_extradata_markers";
#if LIBASS_VERSION >= 0x01705006
    ASS_Track *t = load_vector(lib, dir, "15_extradata_markers.ass");
    if (!t)
        return;
    static const struct {
        ASS_RegionRole role;
        const char *group;
    } expected[] = {
        { ASS_ROLE_TYPESETTING, "Signs" },      /* 0s: {=1}{ts} */
        { ASS_ROLE_DIALOGUE,    "Dialogue" },   /* 1s: {=1=23}{dialogue}\pos */
        { ASS_ROLE_TYPESETTING, "Songs" },      /* 2s: {=4}{group:Songs}{ts} */
        { ASS_ROLE_DIALOGUE,    "Dialogue" },   /* 3s: {=1} */
        { ASS_ROLE_TYPESETTING, "Signs" },      /* 4s: {=1}\pos */
        { ASS_ROLE_DIALOGUE,    "Dialogue" },   /* 5s: {=1}{=2}{ts} */
        { ASS_ROLE_TYPESETTING, "Signs" },      /* 6s: {ts}{=1}{group:Songs} */
        { ASS_ROLE_DIALOGUE,    "Dialogue" },   /* 7s: {=}{ts} */
        { ASS_ROLE_DIALOGUE,    "Dialogue" },   /* 8s: {=1 }{ts} */
        { ASS_ROLE_DIALOGUE,    "Dialogue" },   /* 9s: {=a}{ts} */
        { ASS_ROLE_DIALOGUE,    "Dialogue" },   /* 10s: Te{=1}{ts}xt */
    };
    static const char *const groups[] = { "Dialogue", "Signs", "Songs" };
    const int n = sizeof(expected) / sizeof(expected[0]);
    CHECK(v, t->n_events == n);
    for (int i = 0; i < n && i < t->n_events; i++) {
        CHECK(v, ass_track_get_event_role(t, i) == expected[i].role);
        const ASS_Frame *f = ass_compositor_render(comp, t, 1000 * i + 500, NULL);
        CHECK(v, f && f->regions);
        for (const ASS_Region *r = f ? f->regions : NULL; r; r = r->next)
            CHECK(v, r->role == expected[i].role);
        ass_frame_unref(f);
    }
    for (size_t g = 0; g < sizeof(groups) / sizeof(groups[0]); g++) {
        CHECK(v, ass_track_set_group_hidden(t, groups[g], 1) == 0);
        for (int i = 0; i < n && i < t->n_events; i++) {
            CHECK(v, ass_track_is_event_hidden(t, i) == !strcmp(groups[g], expected[i].group));
            /* Hidden events still have a role */
            CHECK(v, ass_track_get_event_role(t, i) == expected[i].role);
        }
        CHECK(v, ass_track_set_group_hidden(t, groups[g], 0) == 0);
    }
    /* The first event is typesetting, so using it by mistake would be noticed */
    CHECK(v, ass_track_get_event_role(NULL, 0) == ASS_ROLE_DIALOGUE);
    CHECK(v, ass_track_get_event_role(t, -1) == ASS_ROLE_DIALOGUE);
    CHECK(v, ass_track_get_event_role(t, t->n_events) == ASS_ROLE_DIALOGUE);
    ass_free_track(t);
#else
    (void) lib;
    (void) comp;
    (void) dir;
    printf("NOTE [%s]: skipped, needs LIBASS_VERSION 0x01705006 or newer\n", v);
#endif
}

/* All text is white, so the color of the text is as opaque as it is bright */
static void find_colors(const float *canvas, bool *visible, bool *white, bool *colored)
{
    *visible = *white = *colored = false;
    for (size_t i = 0; i < 320 * 180 * 4; i += 4) {
        const float *p = canvas + i;
        if (p[3] < 0.5f)
            continue;
        *visible = true;
        if (p[0] < p[3] - 0.15f || p[1] < p[3] - 0.15f || p[2] < p[3] - 0.15f)
            *colored = true;
        else
            *white = true;
    }
}

static void verify_16_emoji(const char *dir, const char *font_path)
{
    const char *v = "16_emoji_presentation";
    enum { IDENTICAL, COLORED, TEXT_COLOR, MIXED };
    static const int expected[] = {
        COLORED,    /* 0s: U+1F601 */
        IDENTICAL,  /* 1s: U+2764 */
        COLORED,    /* 2s: U+2764 U+FE0F */
        TEXT_COLOR, /* 3s: U+1F601 U+FE0E */
        IDENTICAL,  /* 4s: U+1F600 of the requested font */
        COLORED,    /* 5s: U+1F600 U+FE0F */
        COLORED,    /* 6s: U+2764 of the requested color font */
        TEXT_COLOR, /* 7s: U+2764 U+FE0E */
        COLORED,    /* 8s: U+1F44D U+1F3FD */
        MIXED,      /* 9s: U+1F601 U+2764 */
        COLORED,    /* 10s: U+1F600 U+1F3FD, the requested font only has the first */
        COLORED,    /* 11s: U+1F600 of a substitute for a missing font */
        COLORED,    /* 12s: U+1F600 of a substitute sharing a prefix with a missing font */
    };
    const int n = sizeof(expected) / sizeof(expected[0]);
    const size_t size = 320 * 180 * 4 * sizeof(float);

    /* Fonts of other vectors must not matter */
    ASS_Library *lib = ass_library_init();
    if (!lib)
        return;
    ass_set_message_cb(lib, msg_cb, NULL);
    bool ready = add_test_font(lib, font_path, "colr/colr.ttf") &&
                 add_test_font(lib, font_path, "color/text.ttf");
    ASS_Renderer *renderer = ready ? ass_renderer_init(lib) : NULL;
    ASS_Compositor *comp = NULL;
    if (renderer) {
        ass_set_fonts(renderer, font_path, "Test Text", ASS_FONTPROVIDER_NONE, NULL, 0);
        ass_set_storage_size(renderer, 320, 180);
        ass_set_frame_size(renderer, 320, 180);
        comp = ass_compositor_new(renderer, ASS_PIXFMT_RGBA16);
    }
    ASS_Track *t = comp ? load_vector(lib, dir, "16_emoji_presentation.ass") : NULL;
    float *off = malloc(size), *on = malloc(size), *again = malloc(size);
    if (!t || !off || !on || !again) {
        if (!ready)
            printf("NOTE [%s]: 'colr/colr.ttf' or 'color/text.ttf' not found, skipping emoji checks\n", v);
        goto end;
    }

    bool visible, white, colored;
    CHECK(v, ass_track_set_feature(t, ASS_FEATURE_COLOR_GLYPHS, 1) == 0);
    render_to_canvas(comp, t, 6500, on);
    find_colors(on, &visible, &white, &colored);
    if (!colored) {
        printf("NOTE [%s]: no support for COLR, skipping emoji checks\n", v);
        goto end;
    }

    CHECK(v, t->n_events == n);
    for (int i = 0; i < n; i++) {
        long long now = 1000 * i + 500;
        ass_track_set_feature(t, ASS_FEATURE_COLOR_GLYPHS, 0);
        render_to_canvas(comp, t, now, off);
        find_colors(off, &visible, &white, &colored);
        CHECK(v, !colored);

        ass_track_set_feature(t, ASS_FEATURE_COLOR_GLYPHS, 1);
        int change = 0;
        const ASS_Frame *f = ass_compositor_render(comp, t, now, &change);
        ass_frame_unref(f);
        render_to_canvas(comp, t, now, on);
        find_colors(on, &visible, &white, &colored);
        CHECK(v, visible);
        CHECK(v, colored == (expected[i] == COLORED || expected[i] == MIXED));
        if (expected[i] == IDENTICAL)
            CHECK(v, !memcmp(on, off, size));
        if (expected[i] == MIXED)
            CHECK(v, white);
        if (memcmp(on, off, size))
            CHECK(v, change == 2);

        /* Switching has no effect on later frames */
        ass_track_set_feature(t, ASS_FEATURE_COLOR_GLYPHS, 0);
        render_to_canvas(comp, t, now, again);
        CHECK(v, !memcmp(again, off, size));
        ass_track_set_feature(t, ASS_FEATURE_COLOR_GLYPHS, 1);
        render_to_canvas(comp, t, now, again);
        CHECK(v, !memcmp(again, on, size));
    }

#if LIBASS_VERSION >= 0x01705008
    /* Section 5.2 item 5: ass_track_event_has_emoji() (0x01705008) */
    CHECK(v, ass_library_version() >= 0x01705008);
    CHECK(v, ass_track_event_has_emoji(NULL, 0) == 0);
    CHECK(v, ass_track_event_has_emoji(t, -1) == 0);
    CHECK(v, ass_track_event_has_emoji(t, t->n_events) == 0);
    static const int expected_has_emoji[] = {
        1, 0, 1, 0, 1, 1, 0, 0, 1, 1, 1, 1, 1,
    };
    for (int i = 0; i < n; i++)
        CHECK(v, ass_track_event_has_emoji(t, i) == expected_has_emoji[i]);
    /* Comments/tags are ignored and NULL text returns 0 */
    char *saved_text = t->events[0].Text;
    t->events[0].Text = NULL;
    CHECK(v, ass_track_event_has_emoji(t, 0) == 0);
    t->events[0].Text = "{\xF0\x9F\x98\x81}Plain text";
    CHECK(v, ass_track_event_has_emoji(t, 0) == 0);
    t->events[0].Text = "{\\b1}\xE2\x9D\xA4{comment}\xEF\xB8\x8F";
    CHECK(v, ass_track_event_has_emoji(t, 0) == 1);
    t->events[0].Text = saved_text;
#else
    printf("NOTE [%s]: LIBASS_VERSION < 0x01705008, skipping ass_track_event_has_emoji() checks\n", v);
#endif

end:
    free(off);
    free(on);
    free(again);
    if (t)
        ass_free_track(t);
    if (comp)
        ass_compositor_free(comp);
    if (renderer)
        ass_renderer_done(renderer);
    ass_library_done(lib);
}

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <vectors-dir> <font-path>\n", argv[0]);
        return 2;
    }
    const char *vectors_dir = argv[1];
    const char *font_path = argv[2];

    ASS_Library *lib = ass_library_init();
    if (!lib) {
        fprintf(stderr, "Failed to initialize ASS_Library\n");
        return 1;
    }
    ass_set_message_cb(lib, msg_cb, NULL);

    ASS_Renderer *renderer = ass_renderer_init(lib);
    if (!renderer) {
        ass_library_done(lib);
        return 1;
    }
    ass_set_fonts(renderer, font_path, NULL, ASS_FONTPROVIDER_NONE, NULL, 0);
    ass_set_storage_size(renderer, 320, 180);
    ass_set_frame_size(renderer, 320, 180);

    ASS_Compositor *comp = ass_compositor_new(renderer, ASS_PIXFMT_RGBA16);
    if (!comp) {
        ass_renderer_done(renderer);
        ass_library_done(lib);
        return 1;
    }

    verify_01_headers_valid(lib, vectors_dir);
    verify_02_headers_edge_cases(lib, vectors_dir);
    verify_03_roles(lib, comp, vectors_dir);
    verify_04_zorder(lib, comp, vectors_dir);
    verify_05_color16_tags(lib, renderer, comp, vectors_dir);
    verify_06_color16_styles(lib, renderer, comp, vectors_dir);
    verify_07_animations(lib, comp, vectors_dir);
    verify_08_bt2100_pq(lib, comp, vectors_dir);
    verify_10_style_headers_overrides(lib, renderer, comp, vectors_dir);
    verify_11_groups(lib, renderer, comp, vectors_dir);
    verify_12_mul_tint(lib, comp, vectors_dir, font_path);
    verify_13_role_resolution(lib, renderer, comp, vectors_dir);
    verify_13_role_format(lib, renderer, vectors_dir);
    verify_14_hdr_to_sdr(lib, renderer, comp, vectors_dir);
    verify_15_extradata(lib, comp, vectors_dir);
    verify_16_emoji(vectors_dir, font_path);
    verify_09_player_ref(lib, renderer, comp, vectors_dir);

    ass_compositor_free(comp);
    ass_renderer_done(renderer);
    ass_library_done(lib);

    printf("ASS HDR, Role Separation, Groups & Color Glyph Conformance v1.4: "
           "%d checks, %d failed\n",
           g_checks, g_failures);
    return g_failures ? 1 : 0;
}
