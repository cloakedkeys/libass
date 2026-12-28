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

#include "config.h"
#include "ass_compat.h"

#include "checkasm.h"

#include <stdbool.h>
#include <string.h>

#define MAX_WIDTH 70
#define HEIGHT 3
#define ROUNDS 200

static void fill_random(void *buf, size_t size)
{
    for (size_t i = 0; i < size; i++)
        ((uint8_t *) buf)[i] = rnd();
}

// Extreme values are more likely to reveal overflows
static void fill_random_16bit(uint16_t *buf, size_t n)
{
    for (size_t i = 0; i < n; i++)
        switch (rnd() & 7) {
            case 0:  buf[i] = 0; break;
            case 1:  buf[i] = 65535; break;
            default: buf[i] = rnd(); break;
        }
}

static void check_sample_color(SampleColorFunc func)
{
    enum { W = 13, H = 9, STRIDE = (W + 2) * SRC_SIZE + 5 };
    uint8_t src[STRIDE * (H + 2)];
    uint8_t dst_ref[N_SAMPLED_PLANES][COLOR_BLOCK_SIZE + 4];
    uint8_t dst_new[N_SAMPLED_PLANES][COLOR_BLOCK_SIZE + 4];
    uint8_t *ref[N_SAMPLED_PLANES], *new[N_SAMPLED_PLANES];
    for (int i = 0; i < N_SAMPLED_PLANES; i++) {
        ref[i] = dst_ref[i] + 1;
        new[i] = dst_new[i] + 1;
    }
    SamplePattern samples;
    ColorSampler sampler = { .pixels = src, .stride = STRIDE, .max_x = W, .max_y = H };
    int32_t pos_x[COLOR_BLOCK_SIZE + 1], pos_y[COLOR_BLOCK_SIZE + 1];
    declare_func(void,
                 uint8_t *const *dst,
                 const ColorSampler *sampler, const SamplePattern *samples,
                 const int32_t *pos_x, const int32_t *pos_y, size_t n);

    for (int order = 0; order <= 8; order++) {
        if (check_func(func, "sample_color_%d", 1 << order)) {
            for (int round = 0; round < ROUNDS; round++) {
                if (round & 1)
                    fill_random(src, sizeof(src));
                else
                    memset(src, 255, sizeof(src));
                samples = (SamplePattern) { .order = order };
                bool all_inside = round % 4 == 0;
                int spread = all_inside ? 256 : round % 5 ? 512 : 1 << 28;
                for (int i = 0; i < 1 << order; i++) {
                    samples.x[i] = (int) (rnd() & (2 * spread - 1)) - spread;
                    samples.y[i] = (int) (rnd() & (2 * spread - 1)) - spread;
                }
                // Include rounds where all 8 pixels stay inside (unmasked fast path)
                // as well as positions outside of the source
                for (int i = 0; i < COLOR_BLOCK_SIZE; i++) {
                    if (all_inside) {
                        pos_x[i + 1] = 256 + (int) ((unsigned) rnd() % (256 * (W - 2)));
                        pos_y[i + 1] = 256 + (int) ((unsigned) rnd() % (256 * (H - 2)));
                    } else {
                        pos_x[i + 1] = (int) ((unsigned) rnd() % (256 * (W + 8))) - 256 * 4;
                        pos_y[i + 1] = (int) ((unsigned) rnd() % (256 * (H + 8))) - 256 * 4;
                    }
                }
                size_t n = round % 3 ? COLOR_BLOCK_SIZE : (unsigned) rnd() % COLOR_BLOCK_SIZE;
                fill_random(dst_ref, sizeof(dst_ref));
                memcpy(dst_new, dst_ref, sizeof(dst_ref));
                call_ref(ref, &sampler, &samples, pos_x + 1, pos_y + 1, n);
                call_new(new, &sampler, &samples, pos_x + 1, pos_y + 1, n);
                if (memcmp(dst_ref, dst_new, sizeof(dst_ref))) {
                    fail();
                    break;
                }
            }
            // Usually, everything is within the source
            for (int i = 0; i < COLOR_BLOCK_SIZE; i++)
                pos_x[i] = pos_y[i] = 256 * 3 + 200 * i / 2;
            for (int i = 0; i < 1 << order; i++) {
                samples.x[i] &= 255;
                samples.y[i] &= 255;
            }
            bench_new(new, &sampler, &samples, pos_x, pos_y, COLOR_BLOCK_SIZE);
        }
    }
    report("sample_color");
}

static void check_sample_border(SampleBorderFunc func)
{
    enum { MAX_W = 40, MAX_H = 20 };
    int16_t dist[MAX_W * MAX_H];
    uint8_t dst_ref[COLOR_BLOCK_SIZE + 4], dst_new[COLOR_BLOCK_SIZE + 4];
    int32_t pos_x[COLOR_BLOCK_SIZE + 1], pos_y[COLOR_BLOCK_SIZE + 1];
    DistanceSampler sampler = { .dist = dist, .w = MAX_W, .h = MAX_H };
    BorderParams params;
    declare_func(void,
                 uint8_t *dst, const DistanceSampler *sampler, const BorderParams *params,
                 const int32_t *pos_x, const int32_t *pos_y, size_t n);

    if (check_func(func, "sample_border")) {
        for (int round = 0; round < 20 * ROUNDS; round++) {
            // The rest of the buffer is unused, so reading too much is detected
            sampler.w = 2 + (unsigned) rnd() % (MAX_W - 1);
            sampler.h = 2 + (unsigned) rnd() % (MAX_H - 1);
            sampler.dist = dist + MAX_W * MAX_H - sampler.w * sampler.h;
            int frac_bits = (unsigned) rnd() % 11;
            if (round & 1) {
                // Distances to a line with some noise
                int a = (rnd() & 1023) - 512, b = (rnd() & 1023) - 512;
                for (int y = 0; y < sampler.h; y++)
                    for (int x = 0; x < sampler.w; x++) {
                        int val = ((x - 10) * a + (y - 5) * b) * (1 << frac_bits) / 512 + (rnd() & 3);
                        val = val < -32767 ? -32767 : val > 32767 ? 32767 : val;
                        dist[sampler.dist - dist + y * sampler.w + x] = val;
                    }
            } else {
                for (int i = 0; i < MAX_W * MAX_H; i++)
                    dist[i] = rnd() & 7 ? rnd() : rnd() & 1 ? 32767 : 0;
            }
            // No gradient at all
            if (round % 11 == 0)
                for (int i = 0; i < MAX_W * MAX_H; i++)
                    dist[i] = round & 2 ? 0 : 100;
            // Same as for actual borders, all of this can't overflow
            for (int i = 0; i < MAX_W * MAX_H; i++)
                if (dist[i] < -(2 << frac_bits))
                    dist[i] = -(2 << frac_bits);
            params.size = ((unsigned) rnd() % (32768 - (2 << frac_bits))) << 16;
            if (round & 2)
                params.size >>= rnd() & 7;
            if (round % 11 == 0)
                params.size = ((round & 2 ? 0 : 100) << 16) + (rnd() & 0xFF);
            params.shift = (unsigned) rnd() % 32;
            params.depth_shift = params.shift - (unsigned) rnd() % (params.shift < 9 ? params.shift + 1 : 9);
            for (int i = 0; i < 2; i++) {
                int spread = round % 7 ? 512 : 1 << 28;
                params.dx[i] = (int) (rnd() & (2 * spread - 1)) - spread;
                params.dy[i] = (int) (rnd() & (2 * spread - 1)) - spread;
            }
            for (int i = 0; i < COLOR_BLOCK_SIZE; i++) {
                pos_x[i + 1] = (int) ((unsigned) rnd() % (256 * (MAX_W + 8))) - 256 * 4;
                pos_y[i + 1] = (int) ((unsigned) rnd() % (256 * (MAX_H + 8))) - 256 * 4;
            }
            size_t n = round % 3 ? COLOR_BLOCK_SIZE : (unsigned) rnd() % COLOR_BLOCK_SIZE;
            fill_random(dst_ref, sizeof(dst_ref));
            memcpy(dst_new, dst_ref, sizeof(dst_ref));
            call_ref(dst_ref + 1, &sampler, &params, pos_x + 1, pos_y + 1, n);
            call_new(dst_new + 1, &sampler, &params, pos_x + 1, pos_y + 1, n);
            if (memcmp(dst_ref, dst_new, sizeof(dst_ref))) {
                fail();
                break;
            }
        }
        // Use a gradient for all of the pixels
        memset(dist, 0, sizeof(dist));
        params = (BorderParams) { .dx = { 128 }, .dy = { 0, 128 }, .shift = 16, .depth_shift = 16 };
        bench_new(dst_new, &sampler, &params, pos_x, pos_y, COLOR_BLOCK_SIZE);
    }
    report("sample_border");
}

static void check_add_color_planes(AddColorPlanesFunc func)
{
    uint8_t src[5][MAX_WIDTH + 4], dst_ref[5][MAX_WIDTH + 4], dst_new[5][MAX_WIDTH + 4];
    const uint8_t *in[5];
    uint8_t *ref[5], *new[5];
    for (int i = 0; i < 5; i++) {
        ref[i] = dst_ref[i] + 1;
        new[i] = dst_new[i] + 1;
    }
    declare_func(void, uint8_t *const *dst, const uint8_t *const *src, size_t width);

    static const char *const names[] = { "add_color_planes", "add_color_planes_text" };
    for (int text = 0; text < 2; text++) {
        if (check_func(func, "%s", names[text])) {
            for (int round = 0; round < 10 * ROUNDS; round++) {
                // Sums of the first two are always limited to 255
                fill_random(src, sizeof(src));
                fill_random(dst_ref, sizeof(dst_ref));
                int mask = round & 1 ? 255 : 63;
                for (int x = 0; x < MAX_WIDTH + 4; x++) {
                    src[0][x] &= mask;
                    src[1][x] = src[1][x] * ((255 & mask) - src[0][x]) / 255;
                    dst_ref[0][x] &= mask;
                    dst_ref[1][x] = dst_ref[1][x] * ((255 & mask) - dst_ref[0][x]) / 255;
                    for (int i = 2; i < 5; i++) {
                        src[i][x] = src[i][x] * src[1][x] / 255;
                        dst_ref[i][x] = dst_ref[i][x] * dst_ref[1][x] / 255;
                    }
                }
                // Overlap at a single pixel, and only because of alpha
                if (round % 3 == 0) {
                    int pos = (unsigned) rnd() % MAX_WIDTH;
                    memset(dst_ref, 0, sizeof(dst_ref));
                    memset(src[0], 0, sizeof(src[0]));
                    dst_ref[1][pos + 1] = 200;
                    src[1][pos + 3] = 100;
                    src[0][pos + 3] = text ? 100 : 0;
                } else if (round % 7 == 0) {
                    // Exercise all-zero SIMD fast-skip for both text and color modes
                    memset(src, 0, sizeof(src));
                }
                memcpy(dst_new, dst_ref, sizeof(dst_ref));
                in[0] = src[0] + 3;
                in[1] = text ? NULL : src[1] + 3;
                for (int i = 2; i < 5; i++)
                    in[i] = !in[1] || (round % 11 == 0 && (rnd() & 1)) ? NULL : src[i] + 3;
                size_t width = (unsigned) rnd() % (MAX_WIDTH + 1);
                call_ref(ref, in, width);
                call_new(new, in, width);
                if (memcmp(dst_ref, dst_new, sizeof(dst_ref))) {
                    fail();
                    break;
                }
            }
            for (int i = 0; i < 5; i++)
                in[i] = i && text ? NULL : src[i] + 3;
            memset(src, 1, sizeof(src));
            if (!text)
                memset(src[0], 0, sizeof(src[0]));
            bench_new_prepare(memset(dst_new, 0, sizeof(dst_new)), new, in, 64);
        }
    }
    report("add_color_planes");
}

static void check_blend_mask(BlendMaskFunc func)
{
    uint8_t src[HEIGHT * (MAX_WIDTH + 5)];
    uint16_t dst_ref[HEIGHT * 4 * (MAX_WIDTH + 3)], dst_new[HEIGHT * 4 * (MAX_WIDTH + 3)];
    uint16_t color[4];
    declare_func(void,
                 uint16_t *dst, ptrdiff_t dst_stride,
                 const uint8_t *src, ptrdiff_t src_stride,
                 size_t width, size_t height, const uint16_t *color, unsigned opacity);

    if (check_func(func, "blend_mask")) {
        for (int round = 0; round < 10 * ROUNDS; round++) {
            fill_random(src, sizeof(src));
            if (round & 1)
                for (size_t i = 0; i < sizeof(src); i++)
                    src[i] = src[i] & 64 ? 255 : i & 32 ? 0 : src[i];
            fill_random_16bit(dst_ref, sizeof(dst_ref) / 2);
            memcpy(dst_new, dst_ref, sizeof(dst_ref));
            fill_random_16bit(color, 4);
            unsigned opacity = round & 2 ? 255 : rnd() & 255;
            size_t width = (unsigned) rnd() % (MAX_WIDTH + 1);
            size_t height = (unsigned) rnd() % (HEIGHT + 1);
            int offset = 1 + (rnd() & 3);
            ptrdiff_t dst_stride = 4 * (MAX_WIDTH + 3);
            ptrdiff_t src_stride = MAX_WIDTH + 5;
            size_t dst_start = offset, src_start = 1;
            if (round % 5 == 0) {
                dst_start += (HEIGHT - 1) * (size_t) dst_stride;
                src_start += (HEIGHT - 1) * (size_t) src_stride;
                dst_stride = -dst_stride;
                src_stride = -src_stride;
            }
            call_ref(dst_ref + dst_start, dst_stride, src + src_start, src_stride,
                     width, height, color, opacity);
            call_new(dst_new + dst_start, dst_stride, src + src_start, src_stride,
                     width, height, color, opacity);
            if (memcmp(dst_ref, dst_new, sizeof(dst_ref))) {
                fail();
                break;
            }
        }
        memset(src, 100, sizeof(src));
        bench_new(dst_new, 4 * (MAX_WIDTH + 3), src, MAX_WIDTH + 5, 64, 1, color, 200);
    }
    report("blend_mask");
}

static void check_mix_colors(MixColorsFunc func)
{
    uint8_t src[5][MAX_WIDTH + 1];
    const uint8_t *in[5];
    for (int i = 0; i < 5; i++)
        in[i] = src[i] + 1;
    uint16_t dst_ref[4 * (MAX_WIDTH + 2)], dst_new[4 * (MAX_WIDTH + 2)], color[4];
    declare_func(void,
                 uint16_t *dst, const uint8_t *const *src, const uint16_t *color, size_t width);

    if (check_func(func, "mix_colors")) {
        for (int round = 0; round < 10 * ROUNDS; round++) {
            fill_random(src, sizeof(src));
            fill_random_16bit(dst_ref, 4 * (MAX_WIDTH + 2));
            memcpy(dst_new, dst_ref, sizeof(dst_ref));
            fill_random_16bit(color, 4);
            size_t width = (unsigned) rnd() % (MAX_WIDTH + 1);
            int offset = 1 + (rnd() & 3);
            call_ref(dst_ref + offset, in, color, width);
            call_new(dst_new + offset, in, color, width);
            if (memcmp(dst_ref, dst_new, sizeof(dst_ref))) {
                fail();
                break;
            }
        }
        bench_new(dst_new, in, color, 64);
    }
    report("mix_colors");
}

static void check_add_converted_colors(AddConvertedColorsFunc func)
{
    enum { TABLE_SIZE = COLOR_TABLE_SIZE * COLOR_TABLE_SIZE * COLOR_TABLE_SIZE };
    static uint16_t table[4 * TABLE_SIZE];
    static ColorPositions positions;
    uint8_t src[4][MAX_WIDTH + 1];
    uint16_t dst_ref[4 * (MAX_WIDTH + 2)], dst_new[4 * (MAX_WIDTH + 2)];
    const uint8_t *in[4];
    for (int i = 0; i < 4; i++)
        in[i] = src[i] + 1;
    declare_func(void,
                 uint16_t *dst, const uint8_t *const *src, const uint16_t *table,
                 const ColorPositions *positions, size_t width);

    // Usually, most pixels are either opaque or empty
    static const char *const names[] = {
        "add_converted_colors", "add_converted_colors_opaque", "add_converted_colors_empty",
    };
    static const int steps[3] = { COLOR_TABLE_SIZE * COLOR_TABLE_SIZE, COLOR_TABLE_SIZE, 1 };
    for (int type = 0; type < 3; type++) {
        if (check_func(func, "%s", names[type])) {
            for (int round = 0; round < 10 * ROUNDS; round++) {
                if (round % 20 == 0) {
                    fill_random_16bit(table, 4 * TABLE_SIZE);
                    for (int i = 0; i < TABLE_SIZE; i++)
                        table[4 * i + 3] = 0;
                    for (int c = 0; c < 3; c++)
                        fill_random_16bit(positions.root[c], 256);
                    fill_random_16bit(positions.inverse_root, 256);
                    // Explicitly exercise the 0x7FFF / 0x8000 piecewise threshold
                    positions.inverse_root[1] = 4096;
                    positions.root[0][1] = 0x7FFF;
                    positions.root[1][1] = 0x8000;
                    positions.root[2][1] = 0x8001;
                    for (int c = 0; c < 3; c++)
                        for (int v = 0; v < 256; v++)
                            positions.opaque[c][v] =
                                get_color_position(positions.root[c][v], steps[c]);
                }
                fill_random(src, sizeof(src));
                // Same fractions, and pixels which are handled differently
                if (round % 3 == 0)
                    memcpy(src[1 + round % 2], src[3], sizeof(src[3]));
                for (int x = 0; x < MAX_WIDTH + 1; x++)
                    if (type || (rnd() & 1))
                        src[0][x] = type ? type == 1 ? 255 : 0 : rnd() & 1 ? 255 : 0;
                if (!type && round % 13 == 0) {
                    for (int i = 0; i < 4; i++)
                        src[i][1] = 1;
                }
                fill_random_16bit(dst_ref, 4 * (MAX_WIDTH + 2));
                memcpy(dst_new, dst_ref, sizeof(dst_ref));
                size_t width = (unsigned) rnd() % (MAX_WIDTH + 1);
                int offset = 1 + (rnd() & 3);
                call_ref(dst_ref + offset, in, table, &positions, width);
                call_new(dst_new + offset, in, table, &positions, width);
                if (memcmp(dst_ref, dst_new, sizeof(dst_ref))) {
                    fail();
                    break;
                }
            }
            bench_new(dst_new, in, table, &positions, 64);
        }
    }
    report("add_converted_colors");
}

static void check_blend_pixels(BlendPixelsFunc func)
{
    uint16_t src[4 * (MAX_WIDTH + 2)], opacity[MAX_WIDTH + 1];
    uint16_t dst_ref[4 * (MAX_WIDTH + 2)], dst_new[4 * (MAX_WIDTH + 2)];
    declare_func(void,
                 uint16_t *dst, const uint16_t *src, const uint16_t *opacity, size_t width);

    if (check_func(func, "blend_pixels")) {
        for (int round = 0; round < 10 * ROUNDS; round++) {
            fill_random_16bit(src, 4 * (MAX_WIDTH + 2));
            if (round & 1)
                memset(src + 4 * (rnd() & 31), 0, 128);
            fill_random_16bit(opacity, MAX_WIDTH + 1);
            fill_random_16bit(dst_ref, 4 * (MAX_WIDTH + 2));
            memcpy(dst_new, dst_ref, sizeof(dst_ref));
            size_t width = (unsigned) rnd() % (MAX_WIDTH + 1);
            int offset = 1 + (rnd() & 3);
            call_ref(dst_ref + offset, src + offset, opacity + 1, width);
            call_new(dst_new + offset, src + offset, opacity + 1, width);
            if (memcmp(dst_ref, dst_new, sizeof(dst_ref))) {
                fail();
                break;
            }
        }
        fill_random_16bit(src, 4 * (MAX_WIDTH + 2));
        bench_new(dst_new, src, opacity, 64);
    }
    report("blend_pixels");
}

static void check_round_to_8bit(RoundTo8BitFunc func)
{
    enum { N = 1 << 16 };
    static uint16_t src[N];
    static uint8_t dst_ref[N + 2], dst_new[N + 2];
    declare_func(void, uint8_t *dst, const uint16_t *src, size_t n);

    if (check_func(func, "round_to_8bit")) {
        for (int i = 0; i < N; i++)
            src[i] = i;
        for (int i = 0; i < 140; i++) {
            // Short ones too, which don't fill a register
            size_t n = i < 70 ? i : N - 139 + i;
            memset(dst_ref, 1, sizeof(dst_ref));
            memset(dst_new, 1, sizeof(dst_new));
            call_ref(dst_ref + 1, src + N - n, n);
            call_new(dst_new + 1, src + N - n, n);
            if (memcmp(dst_ref, dst_new, sizeof(dst_ref))) {
                fail();
                break;
            }
        }
        bench_new(dst_new, src, 256);
    }
    report("round_to_8bit");
}

void checkasm_check_color(unsigned cpu_flag)
{
    BitmapEngine engine = ass_bitmap_engine_init(cpu_flag);
    check_sample_color(engine.sample_color);
    check_sample_border(engine.sample_border);
    check_add_color_planes(engine.add_color_planes);
    check_blend_mask(engine.blend_mask);
    check_mix_colors(engine.mix_colors);
    check_add_converted_colors(engine.add_converted_colors);
    check_blend_pixels(engine.blend_pixels);
    check_round_to_8bit(engine.round_to_8bit);
}
