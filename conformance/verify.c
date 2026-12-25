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
 * Standalone C99 conformance runner for the ASS HDR, Wide Color Gamut,
 * Role Separation & 16-Bit Script Color Extension Specification (v1.0).
 *
 * Usage: conformance_verify <vectors-dir> <font-path>
 */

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
    const char *v = "06_color16_styles_and_empty_cells";
    ASS_Track *t = load_vector(lib, dir, "06_color16_styles_and_empty_cells.ass");
    if (!t)
        return;

    /* Empty *Colour16 cells MUST produce 0 warnings */
    CHECK(v, g_invalid_warnings == 0);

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

    /* Invalid group names must fail cleanly */
    CHECK(v, ass_track_set_group_hidden(t, NULL, 1) < 0);
    CHECK(v, ass_track_set_group_hidden(t, "", 1) < 0);
    CHECK(v, ass_track_set_group_hidden(t, "a=b", 1) < 0);
    CHECK(v, ass_track_set_group_hidden(t, "a\\b", 1) < 0);
    CHECK(v, ass_track_set_group_hidden(t, "a}", 1) < 0);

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

static void verify_12_mul_tint(ASS_Library *lib, ASS_Compositor *comp,
                               const char *dir, const char *font_path)
{
    const char *v = "12_color_glyph_mul_tint";
    char cbdt_path[4096];
    const char *slash = strrchr(font_path, '/');
    FILE *fp = NULL;
    static const char *const rels[] = { "color/cbdt.ttf", "cbdt.ttf" };
    for (size_t i = 0; i < 2 && !fp; i++) {
        if (slash)
            snprintf(cbdt_path, sizeof(cbdt_path), "%.*s/%s",
                     (int) (slash - font_path), font_path, rels[i]);
        else
            snprintf(cbdt_path, sizeof(cbdt_path), "%s", rels[i]);
        fp = fopen(cbdt_path, "rb");
    }
    if (!fp) {
        printf("NOTE [%s]: '%s' not found, skipping CBDT \\mul checks\n", v, cbdt_path);
        return;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *buf = sz > 0 ? malloc((size_t) sz) : NULL;
    if (!buf || fread(buf, 1, (size_t) sz, fp) != (size_t) sz) {
        free(buf);
        fclose(fp);
        return;
    }
    fclose(fp);
    ass_add_font(lib, "cbdt.ttf", buf, (int) sz);
    free(buf);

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
    verify_09_player_ref(lib, renderer, comp, vectors_dir);

    ass_compositor_free(comp);
    ass_renderer_done(renderer);
    ass_library_done(lib);

    printf("ASS HDR & 16-bit Color Conformance v1.1: %d checks, %d failed\n",
           g_checks, g_failures);
    return g_failures ? 1 : 0;
}
