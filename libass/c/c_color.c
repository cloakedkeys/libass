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

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ass_bitmap_engine.h"
#include "ass_utils.h"

/*
 * Sampling works on all components of a pixel at once by splitting an uint64_t
 * into two groups of four 16-bit values. This is independent of endianness.
 */
#define COMPONENT_MASK 0x00FF00FF00FF00FFULL

static inline uint64_t read_pixel(const uint8_t *pix)
{
    uint64_t res;
    memcpy(&res, pix, sizeof(res));
    return res;
}

static inline uint64_t mix(uint64_t a, uint64_t b, unsigned frac)
{
    const uint64_t round = 0x0080008000800080ULL;
    return ((a * (256 - frac) + b * frac + round) >> 8) & COMPONENT_MASK;
}

static inline void add_sample(uint64_t sum[2], const ColorSampler *s, int32_t x, int32_t y)
{
    if (x < 0 || y < 0)
        return;
    int32_t x0 = x >> 8, y0 = y >> 8;
    if (x0 > s->max_x || y0 > s->max_y)
        return;
    const uint8_t *pix = s->pixels + y0 * s->stride + (ptrdiff_t) SRC_SIZE * x0;
    uint64_t tl = read_pixel(pix), tr = read_pixel(pix + SRC_SIZE);
    pix += s->stride;
    uint64_t bl = read_pixel(pix), br = read_pixel(pix + SRC_SIZE);
    if (!(tl | tr | bl | br))
        return;
    x &= 255;
    y &= 255;
    for (int i = 0; i < 2; i++) {
        uint64_t top    = mix(tl >> 8 * i & COMPONENT_MASK, tr >> 8 * i & COMPONENT_MASK, x);
        uint64_t bottom = mix(bl >> 8 * i & COMPONENT_MASK, br >> 8 * i & COMPONENT_MASK, x);
        sum[i] += mix(top, bottom, y);
    }
}

void ass_sample_color_c(uint8_t *const dst[N_SAMPLED_PLANES],
                        const ColorSampler *sampler, const SamplePattern *samples,
                        const int32_t *pos_x, const int32_t *pos_y, size_t n)
{
    int count = 1 << samples->order;
    for (size_t i = 0; i < n; i++) {
        uint64_t sum[2] = {0};
        for (int j = 0; j < count; j++)
            add_sample(sum, sampler, pos_x[i] + samples->x[j], pos_y[i] + samples->y[j]);

        uint8_t res[N_SAMPLED_PLANES];
        uint16_t parts[2][4];
        memcpy(parts, sum, sizeof(parts));
        const uint16_t one = 1;
        bool little_endian = *(const uint8_t *) &one;
        for (int j = 0; j < N_SAMPLED_PLANES; j++)
            res[j] = (parts[little_endian ? j & 1 : ~j & 1][j >> 1] + count / 2) >> samples->order;

        // Both parts of alpha were rounded separately
        uint8_t alpha = FFMIN(res[SRC_ALPHA], 255 - res[SRC_TEXT]);
        dst[0][i] = res[SRC_SHAPE];
        dst[1][i] = res[SRC_TEXT];
        dst[2][i] = alpha;
        dst[3][i] = FFMIN(res[SRC_RED],   alpha);
        dst[4][i] = FFMIN(res[SRC_GREEN], alpha);
        dst[5][i] = FFMIN(res[SRC_BLUE],  alpha);
    }
}

/**
 * \brief Interpolate a distance.
 * \return distance with 16 more fractional bits, always fits as this is
 * a weighted average of 16-bit values
 */
static inline int32_t sample_distance(const DistanceSampler *s, int32_t x, int32_t y)
{
    x = FFMINMAX(x, 0, 256 * (s->w - 1) - 1);
    y = FFMINMAX(y, 0, 256 * (s->h - 1) - 1);
    const int16_t *row = s->dist + (ptrdiff_t) (y >> 8) * s->w + (x >> 8);
    x &= 255;
    y &= 255;
    int32_t top = row[0] * (256 - x) + row[1] * x;
    row += s->w;
    int32_t bottom = row[0] * (256 - x) + row[1] * x;
    return top * (256 - y) + bottom * y;
}

void ass_sample_border_c(uint8_t *dst, const DistanceSampler *sampler,
                         const BorderParams *params,
                         const int32_t *pos_x, const int32_t *pos_y, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int32_t x = pos_x[i], y = pos_y[i], grad[2];
        int32_t depth = (params->size - sample_distance(sampler, x, y)) >> params->depth_shift;
        if (depth <= -MAX_BORDER_DEPTH || depth >= MAX_BORDER_DEPTH) {
            dst[i] = depth > 0 ? 255 : 0;
            continue;
        }
        for (int j = 0; j < 2; j++) {
            int32_t dx = params->dx[j], dy = params->dy[j];
            grad[j] = (sample_distance(sampler, x + dx, y + dy) >> params->shift) -
                      (sample_distance(sampler, x - dx, y - dy) >> params->shift);
            grad[j] = FFMINMAX(grad[j], -MAX_BORDER_GRADIENT, MAX_BORDER_GRADIENT);
        }
        int32_t len = sqrtf(grad[0] * grad[0] + grad[1] * grad[1]);
        len = FFMAX(len, 1);
        int32_t val = 255 * depth + 128 * len;
        dst[i] = val > 0 ? FFMIN(val / len, 255) : 0;
    }
}

void ass_add_color_planes_c(uint8_t *const dst[5], const uint8_t *const src[5], size_t width)
{
    for (size_t x = 0; x < width; x++) {
        int sum = src[0][x] + (src[1] ? src[1][x] : 0);
        if (!sum)
            continue;
        int left = 255 - dst[0][x] - dst[1][x];
        for (int i = 0; i < 5; i++)
            if (src[i])
                dst[i][x] += sum <= left ? src[i][x] : src[i][x] * left / sum;
    }
}

void ass_blend_mask_c(uint16_t *restrict dst, ptrdiff_t dst_stride,
                      const uint8_t *restrict src, ptrdiff_t src_stride,
                      size_t width, size_t height,
                      const uint16_t color[4], unsigned opacity)
{
    // Scale such that src = opacity = 255 results in 65535 << 8
    const uint32_t mul = (opacity * (257 << 8) + 127) / 255;

    for (size_t y = 0; y < height; y++) {
        for (size_t x = 0; x < width; x++) {
            uint32_t k = src[x] * mul >> 8;
            for (int i = 0; i < 4; i++) {
                uint32_t val = dst[4 * x + i] * (65535 - k) + color[i] * k + 32767;
                // equivalent to val / 65535
                dst[4 * x + i] = (val + (val >> 16) + 1) >> 16;
            }
        }
        dst += dst_stride;
        src += src_stride;
    }
}

void ass_mix_colors_c(uint16_t *restrict dst, const uint8_t *const src[5],
                      const uint16_t color[4], size_t width)
{
    for (size_t x = 0; x < width; x++) {
        uint32_t text = 257 * src[0][x];
        for (int i = 0; i < 3; i++)
            dst[4 * x + i] = 257 * src[2 + i][x] + mul_16bit(text, color[i]);
        dst[4 * x + 3] = text + 257 * src[1][x];
    }
}

void ass_add_converted_colors_c(uint16_t *restrict dst, const uint8_t *const src[4],
                                const uint16_t *restrict table,
                                const ColorPositions *restrict positions, size_t width)
{
    static const int steps[3] = { COLOR_TABLE_SIZE * COLOR_TABLE_SIZE, COLOR_TABLE_SIZE, 1 };
    for (size_t x = 0; x < width; x++) {
        uint32_t alpha = src[0][x];
        if (!alpha)
            continue;

        uint32_t index = 0, axes[3];
        for (int i = 0; i < 3; i++) {
            ColorPosition pos = positions->opaque[i][src[1 + i][x]];
            if (alpha < 255) {
                uint32_t root = (uint32_t) positions->root[i][src[1 + i][x]] *
                    positions->inverse_root[alpha];
                pos = get_color_position(FFMIN((root + (1 << 11)) >> 12, 65535), steps[i]);
            }
            index += pos.index;
            axes[i] = pos.frac_step;
        }

        // Go along the axes in the order of decreasing distance
        uint32_t min = FFMIN(axes[0], axes[1]), max = FFMAX(axes[0], axes[1]);
        uint32_t first = FFMAX(max, axes[2]), last = FFMIN(min, axes[2]);
        uint32_t second = FFMAX(min, FFMIN(max, axes[2]));
        const uint16_t *a = table + 4 * index;
        const uint16_t *b = a + 4 * (first & 0xFFFF);
        const uint16_t *c = b + 4 * (second & 0xFFFF);
        const uint16_t *d = a + 4 * (steps[0] + steps[1] + steps[2]);
        first >>= 16;
        second >>= 16;
        last >>= 16;
        for (int i = 0; i < 3; i++) {
            uint32_t val = ((1 << 14) - first) * a[i] + (first - second) * b[i] +
                           (second - last) * c[i] + last * d[i];
            dst[4 * x + i] += mul_16bit((val + (1 << 13)) >> 14, 257 * alpha);
        }
    }
}

void ass_blend_pixels_c(uint16_t *restrict dst, const uint16_t *restrict src,
                        const uint16_t *restrict opacity, size_t width)
{
    for (size_t x = 0; x < width; x++) {
        uint32_t k = opacity[x];
        uint32_t rest = 65535 - mul_16bit(src[4 * x + 3], k);
        for (int i = 0; i < 4; i++)
            dst[4 * x + i] = mul_16bit(dst[4 * x + i], rest) + mul_16bit(src[4 * x + i], k);
    }
}

void ass_round_to_8bit_c(uint8_t *restrict dst, const uint16_t *restrict src, size_t n)
{
    for (size_t i = 0; i < n; i++)
        dst[i] = (src[i] * 255u + 32895) >> 16;     // round(src / 257)
}
