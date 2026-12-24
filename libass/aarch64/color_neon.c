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

#include "ass_bitmap_engine.h"
#include "ass_utils.h"

#ifdef HAVE_COLOR_NEON

#include <arm_neon.h>
#include <string.h>

SampleColorFunc    ass_sample_color_neon;
SampleBorderFunc   ass_sample_border_neon;
AddColorPlanesFunc ass_add_color_planes_neon, ass_add_color_planes_c;
BlendMaskFunc      ass_blend_mask_neon,       ass_blend_mask_c;
MixColorsFunc      ass_mix_colors_neon,       ass_mix_colors_c;
BlendPixelsFunc    ass_blend_pixels_neon,     ass_blend_pixels_c;
RoundTo8BitFunc    ass_round_to_8bit_neon,    ass_round_to_8bit_c;


// Sampling

// (a * (256 - frac) + b * frac + 128) >> 8. The product can be negative and
// overflow, but the sum always fits.
static inline uint16x8_t mix(uint16x8_t a, uint16x8_t b, uint16_t frac)
{
    uint16x8_t sum = vmlaq_n_u16(vshlq_n_u16(a, 8), vsubq_u16(b, a), frac);
    return vrshrq_n_u16(sum, 8);
}

// Interpolates between two horizontally adjacent pixels
static inline uint16x8_t mix_row(const uint8_t *row, uint16_t frac)
{
    return mix(vmovl_u8(vld1_u8(row)), vmovl_u8(vld1_u8(row + SRC_SIZE)), frac);
}

static inline void store_block(uint8_t *dst, uint8x8_t val, size_t n)
{
    if (n == COLOR_BLOCK_SIZE) {
        vst1_u8(dst, val);
    } else {
        uint8_t buf[COLOR_BLOCK_SIZE];
        vst1_u8(buf, val);
        memcpy(dst, buf, n);
    }
}

void ass_sample_color_neon(uint8_t *const dst[N_SAMPLED_PLANES],
                           const ColorSampler *sampler, const SamplePattern *samples,
                           const int32_t *pos_x, const int32_t *pos_y, size_t n)
{
    int count = 1 << samples->order;
    int16x8_t shift = vdupq_n_s16(-samples->order);
    uint8_t pixels[COLOR_BLOCK_SIZE * SRC_SIZE] = {0};
    for (size_t i = 0; i < n; i++) {
        // Up to 256 values of at most 255, so 16 bits are enough
        uint16x8_t sum = vdupq_n_u16(0);
        for (int j = 0; j < count; j++) {
            int32_t x = pos_x[i] + samples->x[j], y = pos_y[i] + samples->y[j];
            int32_t x0 = x >> 8, y0 = y >> 8;
            if (x0 < 0 || y0 < 0 || x0 > sampler->max_x || y0 > sampler->max_y)
                continue;
            const uint8_t *row = sampler->pixels + y0 * sampler->stride + SRC_SIZE * x0;
            uint16x8_t top    = mix_row(row, x & 255);
            uint16x8_t bottom = mix_row(row + sampler->stride, x & 255);
            sum = vaddq_u16(sum, mix(top, bottom, y & 255));
        }
        vst1_u8(pixels + SRC_SIZE * i, vmovn_u16(vrshlq_u16(sum, shift)));
    }

    // Transpose into planes, there is no instruction for 8 of them
    uint8x16x4_t half = vld4q_u8(pixels);
    uint8x16_t even[4], odd[4];
    for (int i = 0; i < 4; i++) {
        even[i] = vuzp1q_u8(half.val[i], half.val[i]);
        odd[i]  = vuzp2q_u8(half.val[i], half.val[i]);
    }
    uint8x8_t text = vget_low_u8(odd[SRC_TEXT - 4]);
    // Both parts of alpha were rounded separately
    uint8x8_t alpha = vmin_u8(vget_low_u8(even[SRC_ALPHA]), vmvn_u8(text));
    store_block(dst[0], vget_low_u8(odd[SRC_SHAPE - 4]), n);
    store_block(dst[1], text, n);
    store_block(dst[2], alpha, n);
    store_block(dst[3], vmin_u8(vget_low_u8(even[SRC_RED]),   alpha), n);
    store_block(dst[4], vmin_u8(vget_low_u8(even[SRC_GREEN]), alpha), n);
    store_block(dst[5], vmin_u8(vget_low_u8(even[SRC_BLUE]),  alpha), n);
}

static inline int32x4_t clamp(int32x4_t val, int32_t min, int32_t max)
{
    return vminq_s32(vmaxq_s32(val, vdupq_n_s32(min)), vdupq_n_s32(max));
}

static inline int32x4_t sample_distances(const DistanceSampler *s, int32x4_t x, int32x4_t y)
{
    x = clamp(x, 0, 256 * (s->w - 1) - 1);
    y = clamp(y, 0, 256 * (s->h - 1) - 1);
    int32_t pos[4];
    vst1q_s32(pos, vmlaq_n_s32(vshrq_n_s32(x, 8), vshrq_n_s32(y, 8), s->w));
    int32x4_t mask = vdupq_n_s32(255), one = vdupq_n_s32(256);
    x = vandq_s32(x, mask);
    y = vandq_s32(y, mask);

    // Pairs of horizontally adjacent values
    int16_t rows[2][8];
    for (int i = 0; i < 4; i++) {
        memcpy(rows[0] + 2 * i, s->dist + pos[i], 2 * sizeof(int16_t));
        memcpy(rows[1] + 2 * i, s->dist + pos[i] + s->w, 2 * sizeof(int16_t));
    }
    int32x4_t res[2];
    for (int i = 0; i < 2; i++) {
        int16x4x2_t val = vld2_s16(rows[i]);
        res[i] = vmull_s16(val.val[0], vmovn_s32(vsubq_s32(one, x)));
        res[i] = vmlal_s16(res[i], val.val[1], vmovn_s32(x));
    }
    return vmlaq_s32(vmulq_s32(res[0], vsubq_s32(one, y)), res[1], y);
}

static inline int32x4_t sample_border(const DistanceSampler *sampler, const BorderParams *params,
                                      int32x4_t x, int32x4_t y)
{
    int32x4_t depth = vsubq_s32(vdupq_n_s32(params->size), sample_distances(sampler, x, y));
    depth = vshlq_s32(depth, vdupq_n_s32(-params->depth_shift));

    // Without a gradient, the result is correct for everything beyond the limit
    if (vminvq_s32(vabsq_s32(depth)) >= MAX_BORDER_DEPTH)
        return depth;

    int32x4_t len2 = vdupq_n_s32(0), shift = vdupq_n_s32(-params->shift);
    for (int i = 0; i < 2; i++) {
        int32x4_t dx = vdupq_n_s32(params->dx[i]), dy = vdupq_n_s32(params->dy[i]);
        int32x4_t a = sample_distances(sampler, vaddq_s32(x, dx), vaddq_s32(y, dy));
        int32x4_t b = sample_distances(sampler, vsubq_s32(x, dx), vsubq_s32(y, dy));
        int32x4_t grad = vsubq_s32(vshlq_s32(a, shift), vshlq_s32(b, shift));
        grad = clamp(grad, -MAX_BORDER_GRADIENT, MAX_BORDER_GRADIENT);
        len2 = vmlaq_s32(len2, grad, grad);
    }
    int32x4_t len = vcvtq_s32_f32(vsqrtq_f32(vcvtq_f32_s32(len2)));
    len = vmaxq_s32(len, vdupq_n_s32(1));

    // Pixels beyond the limit result in 0 or 255 here as well.
    // Values are small enough for the division to be exact when rounded down.
    depth = clamp(depth, -MAX_BORDER_DEPTH, MAX_BORDER_DEPTH);
    int32x4_t val = vmlaq_n_s32(vshlq_n_s32(len, 7), depth, 255);
    val = vmaxq_s32(val, vdupq_n_s32(0));
    return vcvtq_s32_f32(vdivq_f32(vcvtq_f32_s32(val), vcvtq_f32_s32(len)));
}

void ass_sample_border_neon(uint8_t *dst, const DistanceSampler *sampler,
                            const BorderParams *params,
                            const int32_t *pos_x, const int32_t *pos_y, size_t n)
{
    int32x4_t low  = sample_border(sampler, params, vld1q_s32(pos_x),     vld1q_s32(pos_y));
    int32x4_t high = sample_border(sampler, params, vld1q_s32(pos_x + 4), vld1q_s32(pos_y + 4));
    // Limits to [0, 255]
    store_block(dst, vqmovun_s16(vcombine_s16(vqmovn_s32(low), vqmovn_s32(high))), n);
}


// Blending

void ass_add_color_planes_neon(uint8_t *const dst[5], const uint8_t *const src[5], size_t width)
{
    for (size_t x = 0; x < width; x += 16) {
        uint8_t *const block_dst[5] = {
            dst[0] + x, dst[1] + x, dst[2] + x, dst[3] + x, dst[4] + x
        };
        const uint8_t *block_src[5];
        for (int i = 0; i < 5; i++)
            block_src[i] = src[i] ? src[i] + x : NULL;
        if (width - x < 16) {
            ass_add_color_planes_c(block_dst, block_src, width - x);
            break;
        }

        uint8x16_t sum = vld1q_u8(block_src[0]);
        if (src[1])
            sum = vaddq_u8(sum, vld1q_u8(block_src[1]));
        if (!vmaxvq_u8(sum))
            continue;
        uint8x16_t left = vmvnq_u8(vaddq_u8(vld1q_u8(block_dst[0]), vld1q_u8(block_dst[1])));
        if (!vminvq_u8(vcleq_u8(sum, left))) {
            // Overlapping glyphs, which is rare
            ass_add_color_planes_c(block_dst, block_src, 16);
            continue;
        }
        for (int i = 0; i < 5; i++)
            if (src[i])
                vst1q_u8(block_dst[i], vaddq_u8(vld1q_u8(block_dst[i]), vld1q_u8(block_src[i])));
    }
}

// (val + 32767) / 65535
static inline uint16x4_t div_65535(uint32x4_t val)
{
    val = vaddq_u32(val, vdupq_n_u32(32767));
    val = vsraq_n_u32(val, val, 16);
    return vshrn_n_u32(vaddq_u32(val, vdupq_n_u32(1)), 16);
}

static inline uint16x8_t mul_16bit_neon(uint16x8_t a, uint16x8_t b)
{
    return vcombine_u16(div_65535(vmull_u16(vget_low_u16(a), vget_low_u16(b))),
                        div_65535(vmull_high_u16(a, b)));
}

void ass_blend_mask_neon(uint16_t *restrict dst, ptrdiff_t dst_stride,
                         const uint8_t *restrict src, ptrdiff_t src_stride,
                         size_t width, size_t height,
                         const uint16_t color[4], unsigned opacity)
{
    const uint32_t mul = (opacity * (257 << 8) + 127) / 255;
    size_t aligned_width = width & ~(size_t) 7;
    for (size_t y = 0; y < height; y++) {
        uint16_t *out = dst + y * dst_stride;
        const uint8_t *in = src + y * src_stride;
        for (size_t x = 0; x < aligned_width; x += 8) {
            uint8x8_t val = vld1_u8(in + x);
            if (!vmaxv_u8(val))
                continue;
            uint16x8_t val16 = vmovl_u8(val);
            uint32x4_t low  = vmulq_n_u32(vmovl_u16(vget_low_u16(val16)), mul);
            uint32x4_t high = vmulq_n_u32(vmovl_high_u16(val16), mul);
            uint16x8_t k = vcombine_u16(vshrn_n_u32(low, 8), vshrn_n_u32(high, 8));
            uint16x8_t rest = vmvnq_u16(k);

            uint16x8x4_t pix = vld4q_u16(out + 4 * x);
            for (int i = 0; i < 4; i++) {
                uint32x4_t a = vmull_u16(vget_low_u16(pix.val[i]), vget_low_u16(rest));
                uint32x4_t b = vmull_high_u16(pix.val[i], rest);
                a = vmlal_n_u16(a, vget_low_u16(k),  color[i]);
                b = vmlal_n_u16(b, vget_high_u16(k), color[i]);
                pix.val[i] = vcombine_u16(div_65535(a), div_65535(b));
            }
            vst4q_u16(out + 4 * x, pix);
        }
    }
    if (aligned_width < width)
        ass_blend_mask_c(dst + 4 * aligned_width, dst_stride, src + aligned_width, src_stride,
                         width - aligned_width, height, color, opacity);
}

// val * 257
static inline uint16x8_t expand(const uint8_t *src)
{
    uint8x8_t val = vld1_u8(src);
    uint8x8x2_t res = vzip_u8(val, val);
    return vreinterpretq_u16_u8(vcombine_u8(res.val[0], res.val[1]));
}

void ass_mix_colors_neon(uint16_t *restrict dst, const uint8_t *const src[5],
                         const uint16_t color[4], size_t width)
{
    size_t x = 0;
    for (; x + 8 <= width; x += 8) {
        uint16x8_t text = expand(src[0] + x);
        uint16x8x4_t res;
        for (int i = 0; i < 3; i++)
            res.val[i] = vaddq_u16(expand(src[2 + i] + x),
                                   mul_16bit_neon(text, vdupq_n_u16(color[i])));
        res.val[3] = vaddq_u16(text, expand(src[1] + x));
        vst4q_u16(dst + 4 * x, res);
    }
    if (x < width) {
        const uint8_t *const rest[5] = {
            src[0] + x, src[1] + x, src[2] + x, src[3] + x, src[4] + x
        };
        ass_mix_colors_c(dst + 4 * x, rest, color, width - x);
    }
}

void ass_blend_pixels_neon(uint16_t *restrict dst, const uint16_t *restrict src,
                           const uint16_t *restrict opacity, size_t width)
{
    size_t x = 0;
    for (; x + 8 <= width; x += 8) {
        uint16x8x4_t pix = vld4q_u16(src + 4 * x);
        uint16x8_t any = vorrq_u16(vorrq_u16(pix.val[0], pix.val[1]),
                                   vorrq_u16(pix.val[2], pix.val[3]));
        if (!vmaxvq_u16(any))
            continue;
        uint16x8_t k = vld1q_u16(opacity + x);
        uint16x8_t rest = vmvnq_u16(mul_16bit_neon(pix.val[3], k));
        uint16x8x4_t res = vld4q_u16(dst + 4 * x);
        for (int i = 0; i < 4; i++)
            res.val[i] = vaddq_u16(mul_16bit_neon(res.val[i], rest),
                                   mul_16bit_neon(pix.val[i], k));
        vst4q_u16(dst + 4 * x, res);
    }
    ass_blend_pixels_c(dst + 4 * x, src + 4 * x, opacity + x, width - x);
}

static inline uint8x8_t round_to_8bit(uint16x8_t val)
{
    // Exact for all values, although the saturation affects some
    val = vqaddq_u16(val, vdupq_n_u16(128));
    return vshrn_n_u16(vsubq_u16(val, vshrq_n_u16(val, 8)), 8);
}

void ass_round_to_8bit_neon(uint8_t *restrict dst, const uint16_t *restrict src, size_t n)
{
    size_t i = 0;
    for (; i + 16 <= n; i += 16)
        vst1q_u8(dst + i, vcombine_u8(round_to_8bit(vld1q_u16(src + i)),
                                      round_to_8bit(vld1q_u16(src + i + 8))));
    ass_round_to_8bit_c(dst + i, src + i, n - i);
}

#endif
