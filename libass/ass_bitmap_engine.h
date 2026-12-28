/*
 * Copyright (C) 2021-2022 libass contributors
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

#ifndef LIBASS_BITMAP_ENGINE_H
#define LIBASS_BITMAP_ENGINE_H

#include <stddef.h>
#include <stdint.h>

/*
 * All of these routines require some basic preconditions about their args:
 * - Widths and heights must be > 0
 * - For be_blur, width and height must be > 1
 * - All strides must be multiples of the engine alignment
 * - All buffers, except for BitmapBlendFunc and sources of BitmapMulFunc,
 *   must be aligned to the engine alignment
 */

struct segment;
typedef void FillSolidTileFunc(uint8_t *buf, ptrdiff_t stride, int set);
typedef void FillHalfplaneTileFunc(uint8_t *buf, ptrdiff_t stride,
                                   int32_t a, int32_t b, int64_t c, int32_t scale);
typedef void FillGenericTileFunc(uint8_t *restrict buf, ptrdiff_t stride,
                                 const struct segment *restrict line, size_t n_lines,
                                 int winding);
typedef void MergeTileFunc(uint8_t *restrict buf, ptrdiff_t stride, const uint8_t *restrict tile);

typedef void BitmapBlendFunc(uint8_t *restrict dst, ptrdiff_t dst_stride,
                             const uint8_t *restrict src, ptrdiff_t src_stride,
                             size_t width, size_t height);
typedef void BitmapMulFunc(uint8_t *restrict dst, ptrdiff_t dst_stride,
                           const uint8_t *restrict src1, ptrdiff_t src1_stride,
                           const uint8_t *restrict src2, ptrdiff_t src2_stride,
                           size_t width, size_t height);

typedef void BeBlurFunc(uint8_t *restrict buf, ptrdiff_t stride,
                        size_t width, size_t height, uint16_t *restrict tmp);

// intermediate bitmaps represented as sets of vertical stripes of int16_t[alignment / 2]
typedef void Convert8to16Func(int16_t *restrict dst, const uint8_t *restrict src,
                              ptrdiff_t src_stride, size_t width, size_t height);
typedef void Convert16to8Func(uint8_t *restrict dst, ptrdiff_t dst_stride,
                              const int16_t *restrict src, size_t width, size_t height);
typedef void FilterFunc(int16_t *restrict dst, const int16_t *restrict src,
                        size_t src_width, size_t src_height);
typedef void ParamFilterFunc(int16_t *restrict dst, const int16_t *restrict src,
                             size_t src_width, size_t src_height,
                             const int16_t *restrict param);

/*
 * Functions for color glyphs and ASS_Compositor. None of these require any
 * alignment, and widths can be 0. All versions have to return exactly the same,
 * so floating point is only used where rounding can't make a difference.
 */

// Order of the interleaved components of glyph sources
enum { SRC_ALPHA, SRC_RED, SRC_GREEN, SRC_BLUE, SRC_SHAPE, SRC_TEXT };
// Unused components allow handling whole pixels as uint64_t
#define SRC_SIZE 8

// Number of pixels for which functions that work on blocks get positions
#define COLOR_BLOCK_SIZE 8
// Largest number of samples per pixel along each axis
#define MAX_COLOR_SAMPLES 16
// Shape, text, alpha, red, green, blue
#define N_SAMPLED_PLANES 6

typedef struct {
    // Including one empty pixel on each side. Positions are 24.8 fixed point
    // and relative to the center of the first one. Offsets within pixels must fit
    // in int32_t (< 2 GiB).
    const uint8_t *pixels;
    ptrdiff_t stride;
    int32_t max_x, max_y;       // largest valid integer part of positions (>= 0)
} ColorSampler;

// Offsets of all samples within a pixel, their number is a power of two
typedef struct {
    int order;
    int32_t x[MAX_COLOR_SAMPLES * MAX_COLOR_SAMPLES];
    int32_t y[MAX_COLOR_SAMPLES * MAX_COLOR_SAMPLES];
} SamplePattern;

/**
 * \brief Resample pixels. Positions outside of the source are transparent.
 * \param pos_x, pos_y COLOR_BLOCK_SIZE positions
 * \param n number of pixels to be written, at most COLOR_BLOCK_SIZE
 */
typedef void SampleColorFunc(uint8_t *const dst[N_SAMPLED_PLANES],
                             const ColorSampler *sampler, const SamplePattern *samples,
                             const int32_t *pos_x, const int32_t *pos_y, size_t n);

typedef struct {
    // Positions are 24.8 fixed point and relative to the center of the first
    // pixel. Positions outside are moved to the edge. w * h must fit in int32_t.
    const int16_t *dist;        // rows without gaps
    int32_t w, h;               // at least 2
} DistanceSampler;

/*
 * Coverage of a pixel is its distance to the edge of the border in pixels on
 * the screen, plus 0.5. To convert the distance, find out how much it changes
 * from pixel to pixel. This is measured over a distance of at least about one
 * pixel of the field, as it isn't precise enough otherwise.
 */
typedef struct {
    int32_t size;               // border size, with 16 more fractional bits
    int32_t dx[2], dy[2];       // half of the distance used for measuring
    int shift, depth_shift;     // to get at most MAX_BORDER_GRADIENT
} BorderParams;

// Limited such that sums of two squares are less than 2^22. Up to that, square
// roots in single precision are exact when rounded down.
#define MAX_BORDER_GRADIENT 1447
// Pixels at least that far from the edge are either 0 or 255 for any gradient
#define MAX_BORDER_DEPTH 1024

/**
 * \brief Get the coverage of borders, parameters are like for SampleColorFunc.
 */
typedef void SampleBorderFunc(uint8_t *dst, const DistanceSampler *sampler,
                              const BorderParams *params,
                              const int32_t *pos_x, const int32_t *pos_y, size_t n);

/**
 * \brief Add coverage and colors of a glyph below what is there already.
 * \param dst, src text, alpha, red, green, blue. All except for the first
 * one of src can be NULL (if src[1] is NULL, src[2..4] must be NULL as well);
 * dst[0..1] must be non-NULL, and dst[2..4] must be non-NULL whenever the
 * corresponding src[i] is non-NULL. Text and alpha of a pixel must not exceed
 * 255 together, and premultiplied RGB components must not exceed alpha.
 */
typedef void AddColorPlanesFunc(uint8_t *const dst[5], const uint8_t *const src[5],
                                size_t width);

/**
 * \brief Blend a mask of a single color onto premultiplied 16-bit pixels.
 * Rounding is monotonic, so color components never exceed alpha.
 * \param dst_stride distance between rows in pixel components
 * \param opacity from 0 to 255
 */
typedef void BlendMaskFunc(uint16_t *restrict dst, ptrdiff_t dst_stride,
                           const uint8_t *restrict src, ptrdiff_t src_stride,
                           size_t width, size_t height,
                           const uint16_t color[4], unsigned opacity);

/**
 * \brief Convert planes to premultiplied 16-bit pixels.
 * \param src text, alpha, and color components in the order of dst
 * \param color color of the text (all 4 entries must be readable; color[3] is ignored)
 */
typedef void MixColorsFunc(uint16_t *restrict dst, const uint8_t *const src[5],
                           const uint16_t color[4], size_t width);

/*
 * Tables for converting colors. Transfer functions like PQ are extremely steep
 * for dark colors, so these need more entries. Bright ones shouldn't lose too
 * many though, as others like the one from sRGB to linear light are curved the
 * most there. Hence, positions from 0 to 1 within a table follow the square
 * root of a component until 1/4, and continue as a straight line with the same
 * slope: 0.8 * sqrt(val) if val < 1/4, otherwise 0.8 * val + 0.2.
 *
 * x86/color.asm and aarch64/color.S contain the size of the table and the offsets
 * within ColorPosition and ColorPositions as numbers, so always change them as
 * well. On AArch64, both parts of a ColorPosition are loaded as a single value,
 * so their order matters too. The same goes for offsets within ColorSampler,
 * SamplePattern, DistanceSampler and BorderParams. checkasm fails if anything
 * doesn't match.
 */
#define COLOR_TABLE_SIZE 33     // entries per component
#define COLOR_TABLE_STEPS { COLOR_TABLE_SIZE * COLOR_TABLE_SIZE, COLOR_TABLE_SIZE, 1 }

// Position of a component between two entries of a table
typedef struct {
    uint32_t frac_step;         // fraction of up to 2^14, and distance to the
                                // second entry in the lower 16 bits
    uint32_t index;             // of the first entry
} ColorPosition;

/**
 * \param root square root of the component, from 0 to 65535
 * \param step distance between two entries which only differ in this component
 */
static inline ColorPosition get_color_position(uint32_t root, uint32_t step)
{
    // With 14 fractional bits, the last constant makes 65535 the last entry
    uint32_t pos = root < 0x8000 ? root * 52430 >> 13 :
        ((root * (root + 1) >> 16) * 52430 >> 13) + 104855;
    uint32_t cell = pos >> 14;
    if (cell > COLOR_TABLE_SIZE - 2)
        cell = COLOR_TABLE_SIZE - 2;
    return (ColorPosition) { (pos - (cell << 14)) << 16 | step, cell * step };
}

// Colors have to be divided by alpha before the conversion. As the square root
// of the result is needed, both can be looked up separately.
typedef struct {
    ColorPosition opaque[3][256];
    uint16_t root[3][256];      // from 0 to 65535, already includes any factors
    uint16_t inverse_root[256]; // sqrt(255 / alpha) with 12 fractional bits
} ColorPositions;

/**
 * \brief Convert premultiplied colors using a table, and add them to pixels.
 * Uses tetrahedral interpolation. The alpha component of dst isn't changed.
 * \param src alpha, red, green, blue
 * \param table entries consist of a color in the order of dst, followed by 0
 */
typedef void AddConvertedColorsFunc(uint16_t *restrict dst, const uint8_t *const src[4],
                                    const uint16_t *restrict table,
                                    const ColorPositions *restrict positions, size_t width);

/**
 * \brief Blend premultiplied 16-bit pixels.
 * \param opacity one value from 0 to 65535 for each pixel
 */
typedef void BlendPixelsFunc(uint16_t *restrict dst, const uint16_t *restrict src,
                             const uint16_t *restrict opacity, size_t width);

/**
 * \brief Round 16-bit components to 8 bits.
 */
typedef void RoundTo8BitFunc(uint8_t *restrict dst, const uint16_t *restrict src,
                             size_t n);

// Exact division by 65535, rounded to nearest, for val <= 65535 * 65535
static inline uint32_t div_65535(uint32_t val)
{
    val += 32767;
    return (val + (val >> 16) + 1) >> 16;
}

static inline uint32_t mul_16bit(uint32_t a, uint32_t b)
{
    return div_65535(a * b);
}

typedef struct {
    int align_order;  // log2(alignment)

    // rasterizer functions
    int tile_order;  // log2(tile_size)
    FillSolidTileFunc *fill_solid;
    FillHalfplaneTileFunc *fill_halfplane;
    FillGenericTileFunc *fill_generic;
    MergeTileFunc *merge;

    // blend functions
    BitmapBlendFunc *add_bitmaps, *imul_bitmaps;
    BitmapMulFunc *mul_bitmaps;

    // be blur function
    BeBlurFunc *be_blur;

    // gaussian blur functions
    Convert8to16Func *stripe_unpack;
    Convert16to8Func *stripe_pack;
    FilterFunc *shrink_horz, *shrink_vert;
    FilterFunc *expand_horz, *expand_vert;
    ParamFilterFunc *blur_horz[5], *blur_vert[5];

    // color functions
    SampleColorFunc *sample_color;
    SampleBorderFunc *sample_border;
    AddColorPlanesFunc *add_color_planes;
    BlendMaskFunc *blend_mask;
    MixColorsFunc *mix_colors;
    AddConvertedColorsFunc *add_converted_colors;
    BlendPixelsFunc *blend_pixels;
    RoundTo8BitFunc *round_to_8bit;
} BitmapEngine;

enum {
    ASS_CPU_FLAG_NONE          = 0x0000,
#if ARCH_X86
    ASS_CPU_FLAG_X86_SSE2      = 0x0001,
    ASS_CPU_FLAG_X86_SSSE3     = 0x0002,
    ASS_CPU_FLAG_X86_AVX2      = 0x0004,
#elif ARCH_AARCH64
    ASS_CPU_FLAG_ARM_NEON      = 0x0001,
#endif
    ASS_CPU_FLAG_ALL           = 0x0FFF,
    ASS_FLAG_LARGE_TILES       = 0x1000,
    ASS_FLAG_WIDE_STRIPE       = 0x2000,  // for C version only
};

unsigned ass_get_cpu_flags(unsigned mask);

BitmapEngine ass_bitmap_engine_init(unsigned mask);

#endif /* LIBASS_BITMAP_ENGINE_H */
