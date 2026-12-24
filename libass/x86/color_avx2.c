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

#ifdef HAVE_COLOR_AVX2

#include <immintrin.h>
#include <string.h>

/*
 * AVX2 is enabled for each function instead of the whole file, so it can't be
 * used by anything else, e.g. inline functions from headers.
 *
 * Some compilers don't add vzeroupper to such functions, so this is explicit.
 * It has to be at the end, as they can also use AVX2 for what looks scalar.
 */
#if defined(__GNUC__) || defined(__clang__)
#define AVX2 __attribute__((target("avx2")))
#else
#define AVX2
#endif

SampleColorFunc    ass_sample_color_avx2;
SampleBorderFunc   ass_sample_border_avx2;
AddColorPlanesFunc ass_add_color_planes_avx2, ass_add_color_planes_c;
BlendMaskFunc      ass_blend_mask_avx2,       ass_blend_mask_c;
MixColorsFunc      ass_mix_colors_avx2,       ass_mix_colors_c;
BlendPixelsFunc    ass_blend_pixels_avx2,     ass_blend_pixels_c;
RoundTo8BitFunc    ass_round_to_8bit_avx2,    ass_round_to_8bit_c;

// Loads 8 bytes, which don't have to be aligned
AVX2 static inline __m128i load8(const uint8_t *ptr)
{
    return _mm_loadl_epi64((const __m128i *) ptr);
}

AVX2 static inline __m128i load16(const void *ptr)
{
    return _mm_loadu_si128((const __m128i *) ptr);
}

AVX2 static inline __m256i load32(const void *ptr)
{
    return _mm256_loadu_si256((const __m256i *) ptr);
}

AVX2 static inline __m256i combine(__m128i low, __m128i high)
{
    return _mm256_inserti128_si256(_mm256_castsi128_si256(low), high, 1);
}


// Sampling

// (a * (256 - frac) + b * frac + 128) >> 8. The product can be negative and
// overflow, but the sum always fits.
AVX2 static inline __m256i mix(__m256i a, __m256i b, __m256i frac)
{
    __m256i prod = _mm256_mullo_epi16(_mm256_sub_epi16(b, a), frac);
    __m256i sum = _mm256_add_epi16(_mm256_slli_epi16(a, 8), prod);
    return _mm256_srli_epi16(_mm256_add_epi16(sum, _mm256_set1_epi16(128)), 8);
}

/**
 * \brief Add one sample for each pixel.
 * \param sums 16-bit components, two pixels each
 * \param valid mask of pixels for which the sample is within the source
 */
AVX2 static inline void add_samples(__m256i *sums, const ColorSampler *sampler,
                                    const int32_t *offsets, int valid,
                                    __m256i frac_x, __m256i frac_y, int n_pairs)
{
    static const uint8_t empty_row[2 * SRC_SIZE] = {0};
    // Each half belongs to one pixel
    static const int32_t pairs[COLOR_BLOCK_SIZE / 2][8] = {
        { 0, 0, 0, 0, 1, 1, 1, 1 }, { 2, 2, 2, 2, 3, 3, 3, 3 },
        { 4, 4, 4, 4, 5, 5, 5, 5 }, { 6, 6, 6, 6, 7, 7, 7, 7 },
    };
    __m256i zero = _mm256_setzero_si256();
    for (int i = 0; i < n_pairs; i++) {
        // Each row consists of two pixels
        const uint8_t *rows[2][2];
        for (int j = 0; j < 2; j++) {
            bool is_valid = valid >> (2 * i + j) & 1;
            rows[j][0] = is_valid ? sampler->pixels + offsets[2 * i + j] : empty_row;
            rows[j][1] = is_valid ? rows[j][0] + sampler->stride : empty_row;
        }
        __m256i index = load32(pairs[i]);
        __m256i fx = _mm256_permutevar8x32_epi32(frac_x, index);
        __m256i fy = _mm256_permutevar8x32_epi32(frac_y, index);
        __m256i top    = combine(load16(rows[0][0]), load16(rows[1][0]));
        __m256i bottom = combine(load16(rows[0][1]), load16(rows[1][1]));
        top    = mix(_mm256_unpacklo_epi8(top,    zero), _mm256_unpackhi_epi8(top,    zero), fx);
        bottom = mix(_mm256_unpacklo_epi8(bottom, zero), _mm256_unpackhi_epi8(bottom, zero), fx);
        // Up to 256 values of at most 255, so 16 bits are enough
        sums[i] = _mm256_add_epi16(sums[i], mix(top, bottom, fy));
    }
}

AVX2 void ass_sample_color_avx2(uint8_t *const dst[N_SAMPLED_PLANES],
                                const ColorSampler *sampler, const SamplePattern *samples,
                                const int32_t *pos_x, const int32_t *pos_y, size_t n)
{
    __m256i zero = _mm256_setzero_si256(), minus_one = _mm256_set1_epi32(-1);
    __m256i end_x = _mm256_set1_epi32(sampler->max_x + 1);
    __m256i end_y = _mm256_set1_epi32(sampler->max_y + 1);
    __m256i stride = _mm256_set1_epi32((int) sampler->stride);
    __m256i mask = _mm256_set1_epi32(255);
    __m256i x = load32(pos_x), y = load32(pos_y);
    __m256i sums[COLOR_BLOCK_SIZE / 2] = { zero, zero, zero, zero };
    int n_pairs = (int) (n + 1) / 2, count = 1 << samples->order;

    for (int i = 0; i < count; i++) {
        __m256i sx = _mm256_add_epi32(x, _mm256_set1_epi32(samples->x[i]));
        __m256i sy = _mm256_add_epi32(y, _mm256_set1_epi32(samples->y[i]));
        __m256i x0 = _mm256_srai_epi32(sx, 8), y0 = _mm256_srai_epi32(sy, 8);
        __m256i valid_x = _mm256_and_si256(_mm256_cmpgt_epi32(x0, minus_one), _mm256_cmpgt_epi32(end_x, x0));
        __m256i valid_y = _mm256_and_si256(_mm256_cmpgt_epi32(y0, minus_one), _mm256_cmpgt_epi32(end_y, y0));
        int valid = _mm256_movemask_ps(_mm256_castsi256_ps(_mm256_and_si256(valid_x, valid_y)));
        if (!valid)
            continue;
        int32_t offsets[COLOR_BLOCK_SIZE];
        _mm256_storeu_si256((__m256i *) offsets,
                            _mm256_add_epi32(_mm256_mullo_epi32(y0, stride), _mm256_slli_epi32(x0, 3)));
        // Two copies as 16-bit values
        __m256i frac_x = _mm256_and_si256(sx, mask), frac_y = _mm256_and_si256(sy, mask);
        frac_x = _mm256_or_si256(frac_x, _mm256_slli_epi32(frac_x, 16));
        frac_y = _mm256_or_si256(frac_y, _mm256_slli_epi32(frac_y, 16));

        // Nearly always, all of them are valid
        if (valid == 255)
            add_samples(sums, sampler, offsets, 255, frac_x, frac_y, n_pairs);
        else
            add_samples(sums, sampler, offsets, valid, frac_x, frac_y, n_pairs);
    }

    __m256i half = _mm256_set1_epi16(count / 2);
    __m128i shift = _mm_cvtsi32_si128(samples->order);
    __m128i pixels[COLOR_BLOCK_SIZE / 2];
    for (int i = 0; i < COLOR_BLOCK_SIZE / 2; i++) {
        __m256i res = _mm256_srl_epi16(_mm256_add_epi16(sums[i], half), shift);
        pixels[i] = _mm_packus_epi16(_mm256_castsi256_si128(res), _mm256_extracti128_si256(res, 1));
    }

    // Transpose into planes
    __m128i a0 = _mm_unpacklo_epi8(pixels[0], pixels[1]);   // 0, 2
    __m128i a1 = _mm_unpackhi_epi8(pixels[0], pixels[1]);   // 1, 3
    __m128i a2 = _mm_unpacklo_epi8(pixels[2], pixels[3]);   // 4, 6
    __m128i a3 = _mm_unpackhi_epi8(pixels[2], pixels[3]);   // 5, 7
    __m128i b0 = _mm_unpacklo_epi8(a0, a1), b1 = _mm_unpackhi_epi8(a0, a1);
    __m128i b2 = _mm_unpacklo_epi8(a2, a3), b3 = _mm_unpackhi_epi8(a2, a3);
    __m128i c0 = _mm_unpacklo_epi32(b0, b2), c1 = _mm_unpackhi_epi32(b0, b2);
    __m128i c2 = _mm_unpacklo_epi32(b1, b3);
    __m128i alpha = c0, red = _mm_unpackhi_epi64(c0, c0);
    __m128i green = c1, blue = _mm_unpackhi_epi64(c1, c1);
    __m128i shape = c2, text = _mm_unpackhi_epi64(c2, c2);

    // Both parts of alpha were rounded separately
    alpha = _mm_min_epu8(alpha, _mm_xor_si128(text, _mm_set1_epi8(-1)));
    const __m128i res[N_SAMPLED_PLANES] = {
        shape, text, alpha,
        _mm_min_epu8(red, alpha), _mm_min_epu8(green, alpha), _mm_min_epu8(blue, alpha),
    };
    for (int i = 0; i < N_SAMPLED_PLANES; i++) {
        if (n == COLOR_BLOCK_SIZE) {
            _mm_storel_epi64((__m128i *) dst[i], res[i]);
        } else {
            uint8_t buf[COLOR_BLOCK_SIZE];
            _mm_storel_epi64((__m128i *) buf, res[i]);
            memcpy(dst[i], buf, n);
        }
    }
    _mm256_zeroupper();
}

AVX2 static inline __m256i clamp(__m256i val, __m256i min, __m256i max)
{
    return _mm256_min_epi32(_mm256_max_epi32(val, min), max);
}

AVX2 static inline __m256i sample_distances(const DistanceSampler *s, __m256i x, __m256i y)
{
    __m256i zero = _mm256_setzero_si256(), mask = _mm256_set1_epi32(255);
    x = clamp(x, zero, _mm256_set1_epi32(256 * (s->w - 1) - 1));
    y = clamp(y, zero, _mm256_set1_epi32(256 * (s->h - 1) - 1));
    __m256i pos = _mm256_mullo_epi32(_mm256_srli_epi32(y, 8), _mm256_set1_epi32(s->w));
    pos = _mm256_add_epi32(pos, _mm256_srli_epi32(x, 8));
    x = _mm256_and_si256(x, mask);
    y = _mm256_and_si256(y, mask);

    // Pairs of horizontally adjacent values, and their weights
    __m256i top    = _mm256_i32gather_epi32((const int *) s->dist, pos, 2);
    __m256i bottom = _mm256_i32gather_epi32((const int *) (s->dist + s->w), pos, 2);
    __m256i one = _mm256_set1_epi32(256);
    __m256i weights = _mm256_or_si256(_mm256_sub_epi32(one, x), _mm256_slli_epi32(x, 16));
    top    = _mm256_madd_epi16(top,    weights);
    bottom = _mm256_madd_epi16(bottom, weights);
    return _mm256_add_epi32(_mm256_mullo_epi32(top, _mm256_sub_epi32(one, y)),
                            _mm256_mullo_epi32(bottom, y));
}

AVX2 void ass_sample_border_avx2(uint8_t *dst, const DistanceSampler *sampler,
                                 const BorderParams *params,
                                 const int32_t *pos_x, const int32_t *pos_y, size_t n)
{
    __m256i x = load32(pos_x), y = load32(pos_y);
    __m256i depth = _mm256_sub_epi32(_mm256_set1_epi32(params->size),
                                     sample_distances(sampler, x, y));
    depth = _mm256_sra_epi32(depth, _mm_cvtsi32_si128(params->depth_shift));

    // Without a gradient, the result is correct for everything beyond the limit
    __m256i limit = _mm256_set1_epi32(MAX_BORDER_DEPTH - 1);
    __m256i val = depth;
    if (_mm256_movemask_epi8(_mm256_cmpgt_epi32(_mm256_abs_epi32(depth), limit)) != -1) {
        __m256i max = _mm256_set1_epi32(MAX_BORDER_GRADIENT);
        __m256i min = _mm256_set1_epi32(-MAX_BORDER_GRADIENT);
        __m128i shift = _mm_cvtsi32_si128(params->shift);
        __m256i len2 = _mm256_setzero_si256();
        for (int i = 0; i < 2; i++) {
            __m256i dx = _mm256_set1_epi32(params->dx[i]), dy = _mm256_set1_epi32(params->dy[i]);
            __m256i a = sample_distances(sampler, _mm256_add_epi32(x, dx), _mm256_add_epi32(y, dy));
            __m256i b = sample_distances(sampler, _mm256_sub_epi32(x, dx), _mm256_sub_epi32(y, dy));
            __m256i grad = _mm256_sub_epi32(_mm256_sra_epi32(a, shift), _mm256_sra_epi32(b, shift));
            grad = clamp(grad, min, max);
            len2 = _mm256_add_epi32(len2, _mm256_mullo_epi32(grad, grad));
        }
        __m256i len = _mm256_cvttps_epi32(_mm256_sqrt_ps(_mm256_cvtepi32_ps(len2)));
        len = _mm256_max_epi32(len, _mm256_set1_epi32(1));

        // Pixels beyond the limit result in 0 or 255 here as well.
        // Values are small enough for the division to be exact when rounded down.
        depth = clamp(depth, _mm256_set1_epi32(-MAX_BORDER_DEPTH), _mm256_set1_epi32(MAX_BORDER_DEPTH));
        val = _mm256_sub_epi32(_mm256_slli_epi32(depth, 8), depth);
        val = _mm256_add_epi32(val, _mm256_slli_epi32(len, 7));
        val = _mm256_max_epi32(val, _mm256_setzero_si256());
        val = _mm256_cvttps_epi32(_mm256_div_ps(_mm256_cvtepi32_ps(val), _mm256_cvtepi32_ps(len)));
    }

    // Limits to [0, 255]
    __m128i res = _mm_packs_epi32(_mm256_castsi256_si128(val), _mm256_extracti128_si256(val, 1));
    res = _mm_packus_epi16(res, res);
    if (n == COLOR_BLOCK_SIZE) {
        _mm_storel_epi64((__m128i *) dst, res);
    } else {
        uint8_t buf[COLOR_BLOCK_SIZE];
        _mm_storel_epi64((__m128i *) buf, res);
        memcpy(dst, buf, n);
    }
    _mm256_zeroupper();
}


// Blending

AVX2 void ass_add_color_planes_avx2(uint8_t *const dst[5], const uint8_t *const src[5],
                                    size_t width)
{
    size_t x = 0;
    for (; x + 32 <= width; x += 32) {
        __m256i sum = load32(src[0] + x);
        if (src[1])
            sum = _mm256_add_epi8(sum, load32(src[1] + x));
        if (_mm256_testz_si256(sum, sum))
            continue;
        __m256i used = _mm256_add_epi8(load32(dst[0] + x), load32(dst[1] + x));
        __m256i left = _mm256_xor_si256(used, _mm256_set1_epi8(-1));
        __m256i fits = _mm256_cmpeq_epi8(_mm256_min_epu8(sum, left), sum);
        if (_mm256_movemask_epi8(fits) != -1) {
            // Overlapping glyphs, which is rare
            uint8_t *const block_dst[5] = {
                dst[0] + x, dst[1] + x, dst[2] + x, dst[3] + x, dst[4] + x
            };
            const uint8_t *block_src[5];
            for (int i = 0; i < 5; i++)
                block_src[i] = src[i] ? src[i] + x : NULL;
            _mm256_zeroupper();
            ass_add_color_planes_c(block_dst, block_src, 32);
            continue;
        }
        for (int i = 0; i < 5; i++)
            if (src[i])
                _mm256_storeu_si256((__m256i *) (dst[i] + x),
                                    _mm256_add_epi8(load32(dst[i] + x), load32(src[i] + x)));
    }
    if (x < width) {
        uint8_t *const rest_dst[5] = {
            dst[0] + x, dst[1] + x, dst[2] + x, dst[3] + x, dst[4] + x
        };
        const uint8_t *rest_src[5];
        for (int i = 0; i < 5; i++)
            rest_src[i] = src[i] ? src[i] + x : NULL;
        _mm256_zeroupper();
        ass_add_color_planes_c(rest_dst, rest_src, width - x);
    }
    _mm256_zeroupper();
}

// Same as (val + 32767) / 65535 for sums of products
AVX2 static inline __m256i div_65535(__m256i low, __m256i high)
{
    __m256i round = _mm256_set1_epi32(32767), one = _mm256_set1_epi32(1);
    low  = _mm256_add_epi32(low,  round);
    high = _mm256_add_epi32(high, round);
    low  = _mm256_add_epi32(_mm256_add_epi32(low,  _mm256_srli_epi32(low,  16)), one);
    high = _mm256_add_epi32(_mm256_add_epi32(high, _mm256_srli_epi32(high, 16)), one);
    return _mm256_packus_epi32(_mm256_srli_epi32(low, 16), _mm256_srli_epi32(high, 16));
}

AVX2 static inline __m256i mul_16bit_avx2(__m256i a, __m256i b)
{
    __m256i low = _mm256_mullo_epi16(a, b), high = _mm256_mulhi_epu16(a, b);
    return div_65535(_mm256_unpacklo_epi16(low, high), _mm256_unpackhi_epi16(low, high));
}

// a * b + c * d
AVX2 static inline __m256i mul_add_16bit(__m256i a, __m256i b, __m256i c, __m256i d)
{
    __m256i low1 = _mm256_mullo_epi16(a, b), high1 = _mm256_mulhi_epu16(a, b);
    __m256i low2 = _mm256_mullo_epi16(c, d), high2 = _mm256_mulhi_epu16(c, d);
    return div_65535(_mm256_add_epi32(_mm256_unpacklo_epi16(low1, high1),
                                      _mm256_unpacklo_epi16(low2, high2)),
                     _mm256_add_epi32(_mm256_unpackhi_epi16(low1, high1),
                                      _mm256_unpackhi_epi16(low2, high2)));
}

// Repeats each of the lower four 16-bit values four times
AVX2 static inline __m256i repeat_values(__m128i val)
{
    const __m256i mask = _mm256_setr_epi8(0, 1, 0, 1, 0, 1, 0, 1, 2, 3, 2, 3, 2, 3, 2, 3,
                                          4, 5, 4, 5, 4, 5, 4, 5, 6, 7, 6, 7, 6, 7, 6, 7);
    return _mm256_shuffle_epi8(_mm256_broadcastq_epi64(val), mask);
}

AVX2 void ass_blend_mask_avx2(uint16_t *restrict dst, ptrdiff_t dst_stride,
                              const uint8_t *restrict src, ptrdiff_t src_stride,
                              size_t width, size_t height,
                              const uint16_t color[4], unsigned opacity)
{
    const uint32_t mul = (opacity * (257 << 8) + 127) / 255;
    __m256i col = _mm256_broadcastq_epi64(load8((const uint8_t *) color));
    __m256i ones = _mm256_set1_epi16(-1);
    size_t aligned_width = width & ~(size_t) 7;
    for (size_t y = 0; y < height; y++) {
        uint16_t *out = dst + y * dst_stride;
        const uint8_t *in = src + y * src_stride;
        for (size_t x = 0; x < aligned_width; x += 8) {
            __m128i val = load8(in + x);
            if (_mm_testz_si128(val, val))
                continue;
            __m256i k = _mm256_mullo_epi32(_mm256_cvtepu8_epi32(val), _mm256_set1_epi32(mul));
            k = _mm256_srli_epi32(k, 8);
            __m128i k16 = _mm_packus_epi32(_mm256_castsi256_si128(k), _mm256_extracti128_si256(k, 1));
            for (int i = 0; i < 2; i++) {
                __m256i alpha = repeat_values(i ? _mm_unpackhi_epi64(k16, k16) : k16);
                __m256i *ptr = (__m256i *) (out + 4 * x + 16 * i);
                __m256i res = mul_add_16bit(_mm256_loadu_si256(ptr), _mm256_xor_si256(alpha, ones),
                                            col, alpha);
                _mm256_storeu_si256(ptr, res);
            }
        }
    }
    _mm256_zeroupper();
    if (aligned_width < width)
        ass_blend_mask_c(dst + 4 * aligned_width, dst_stride, src + aligned_width, src_stride,
                         width - aligned_width, height, color, opacity);
}

AVX2 void ass_mix_colors_avx2(uint16_t *restrict dst, const uint8_t *const src[5],
                              const uint16_t color[4], size_t width)
{
    size_t x = 0;
    for (; x + 16 <= width; x += 16) {
        // Unpacking a value with itself is a multiplication by 257
        __m256i planes[5];
        for (int i = 0; i < 5; i++) {
            __m256i val = _mm256_permute4x64_epi64(_mm256_castsi128_si256(load16(src[i] + x)), 0xD8);
            planes[i] = _mm256_unpacklo_epi8(val, val);
        }
        __m256i res[4];
        for (int i = 0; i < 3; i++)
            res[i] = _mm256_add_epi16(planes[2 + i],
                                      mul_16bit_avx2(planes[0], _mm256_set1_epi16(color[i])));
        res[3] = _mm256_add_epi16(planes[0], planes[1]);

        __m256i a0 = _mm256_unpacklo_epi16(res[0], res[1]), a1 = _mm256_unpackhi_epi16(res[0], res[1]);
        __m256i b0 = _mm256_unpacklo_epi16(res[2], res[3]), b1 = _mm256_unpackhi_epi16(res[2], res[3]);
        __m256i c0 = _mm256_unpacklo_epi32(a0, b0), c1 = _mm256_unpackhi_epi32(a0, b0);
        __m256i c2 = _mm256_unpacklo_epi32(a1, b1), c3 = _mm256_unpackhi_epi32(a1, b1);
        __m256i *ptr = (__m256i *) (dst + 4 * x);
        _mm256_storeu_si256(ptr + 0, _mm256_permute2x128_si256(c0, c1, 0x20));
        _mm256_storeu_si256(ptr + 1, _mm256_permute2x128_si256(c2, c3, 0x20));
        _mm256_storeu_si256(ptr + 2, _mm256_permute2x128_si256(c0, c1, 0x31));
        _mm256_storeu_si256(ptr + 3, _mm256_permute2x128_si256(c2, c3, 0x31));
    }
    if (x < width) {
        const uint8_t *const rest[5] = {
            src[0] + x, src[1] + x, src[2] + x, src[3] + x, src[4] + x
        };
        _mm256_zeroupper();
        ass_mix_colors_c(dst + 4 * x, rest, color, width - x);
    }
    _mm256_zeroupper();
}

AVX2 void ass_blend_pixels_avx2(uint16_t *restrict dst, const uint16_t *restrict src,
                                const uint16_t *restrict opacity, size_t width)
{
    const __m256i alpha_mask =
        _mm256_setr_epi8(6, 7, 6, 7, 6, 7, 6, 7, 14, 15, 14, 15, 14, 15, 14, 15,
                         6, 7, 6, 7, 6, 7, 6, 7, 14, 15, 14, 15, 14, 15, 14, 15);
    size_t x = 0;
    for (; x + 4 <= width; x += 4) {
        __m256i pix = load32(src + 4 * x);
        if (_mm256_testz_si256(pix, pix))
            continue;
        pix = mul_16bit_avx2(pix, repeat_values(load8((const uint8_t *) (opacity + x))));
        __m256i rest = _mm256_xor_si256(_mm256_shuffle_epi8(pix, alpha_mask), _mm256_set1_epi16(-1));
        __m256i *ptr = (__m256i *) (dst + 4 * x);
        __m256i res = _mm256_add_epi16(mul_16bit_avx2(_mm256_loadu_si256(ptr), rest), pix);
        _mm256_storeu_si256(ptr, res);
    }
    _mm256_zeroupper();
    ass_blend_pixels_c(dst + 4 * x, src + 4 * x, opacity + x, width - x);
}

AVX2 static inline __m256i round_to_8bit(__m256i val)
{
    // Exact for all values, although the saturation affects some
    val = _mm256_adds_epu16(val, _mm256_set1_epi16(128));
    return _mm256_srli_epi16(_mm256_sub_epi16(val, _mm256_srli_epi16(val, 8)), 8);
}

AVX2 void ass_round_to_8bit_avx2(uint8_t *restrict dst, const uint16_t *restrict src, size_t n)
{
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        __m256i a = round_to_8bit(load32(src + i)), b = round_to_8bit(load32(src + i + 16));
        __m256i res = _mm256_permute4x64_epi64(_mm256_packus_epi16(a, b), 0xD8);
        _mm256_storeu_si256((__m256i *) (dst + i), res);
    }
    _mm256_zeroupper();
    ass_round_to_8bit_c(dst + i, src + i, n - i);
}

#endif
