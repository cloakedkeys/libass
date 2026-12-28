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

#include "config.h"
#include "ass_compat.h"

#include <stdbool.h>
#include <stddef.h>

#include "ass_bitmap_engine.h"
#include "x86/cpuid.h"

// Compile-time checks for struct layouts hardcoded in x86/color.asm and aarch64/color.S
#if CONFIG_ASM && ((ARCH_X86 && !(ARCH_X86_64 && defined(__ILP32__))) || \
                   (ARCH_AARCH64 && !defined(__AARCH64EB__)))
#define CHECK_LAYOUT(name, cond) \
    typedef char ass_layout_check_ ## name[(cond) ? 1 : -1]

CHECK_LAYOUT(ptr_stride,       sizeof(void *) == sizeof(ptrdiff_t));
CHECK_LAYOUT(color_sampler_0,  offsetof(ColorSampler, pixels) == 0);
CHECK_LAYOUT(color_sampler_1,  offsetof(ColorSampler, stride) == sizeof(void *));
CHECK_LAYOUT(color_sampler_2,  offsetof(ColorSampler, max_x)  == 2 * sizeof(void *));
CHECK_LAYOUT(color_sampler_3,  offsetof(ColorSampler, max_y)  == 2 * sizeof(void *) + 4);
CHECK_LAYOUT(sample_pat_0,     offsetof(SamplePattern, order) == 0);
CHECK_LAYOUT(sample_pat_1,     offsetof(SamplePattern, x)     == 4);
CHECK_LAYOUT(sample_pat_2,     offsetof(SamplePattern, y)     == 4 + 1024);
CHECK_LAYOUT(dist_sampler_0,   offsetof(DistanceSampler, dist) == 0);
CHECK_LAYOUT(dist_sampler_1,   offsetof(DistanceSampler, w)    == sizeof(void *));
CHECK_LAYOUT(dist_sampler_2,   offsetof(DistanceSampler, h)    == sizeof(void *) + 4);
CHECK_LAYOUT(border_params_0,  offsetof(BorderParams, size)        == 0);
CHECK_LAYOUT(border_params_1,  offsetof(BorderParams, dx)          == 4);
CHECK_LAYOUT(border_params_2,  offsetof(BorderParams, dy)          == 12);
CHECK_LAYOUT(border_params_3,  offsetof(BorderParams, shift)       == 20);
CHECK_LAYOUT(border_params_4,  offsetof(BorderParams, depth_shift) == 24);
CHECK_LAYOUT(color_pos_0,      offsetof(ColorPosition, frac_step) == 0);
CHECK_LAYOUT(color_pos_1,      offsetof(ColorPosition, index)     == 4);
CHECK_LAYOUT(color_pos_size,   sizeof(ColorPosition)              == 8);
CHECK_LAYOUT(color_positions_0, offsetof(ColorPositions, opaque)       == 0);
CHECK_LAYOUT(color_positions_1, offsetof(ColorPositions, root)         == 3 * 256 * 8);
CHECK_LAYOUT(color_positions_2, offsetof(ColorPositions, inverse_root) == 3 * 256 * 8 + 3 * 256 * 2);
CHECK_LAYOUT(color_table_size, COLOR_TABLE_SIZE == 33);
#undef CHECK_LAYOUT
#endif


#define RASTERIZER_PROTOTYPES(tile_size, suffix) \
    FillSolidTileFunc     ass_fill_solid_tile     ## tile_size ## _ ## suffix; \
    FillHalfplaneTileFunc ass_fill_halfplane_tile ## tile_size ## _ ## suffix; \
    FillGenericTileFunc   ass_fill_generic_tile   ## tile_size ## _ ## suffix; \
    MergeTileFunc         ass_merge_tile          ## tile_size ## _ ## suffix;

#define RASTERIZER_FUNCTION(name, suffix) \
    engine.name = mask & ASS_FLAG_LARGE_TILES ? \
        ass_ ## name ## _tile32_ ## suffix : \
        ass_ ## name ## _tile16_ ## suffix;

#define RASTERIZER_FUNCTIONS(suffix) \
    RASTERIZER_FUNCTION(fill_solid,     suffix) \
    RASTERIZER_FUNCTION(fill_halfplane, suffix) \
    RASTERIZER_FUNCTION(fill_generic,   suffix) \
    RASTERIZER_FUNCTION(merge,          suffix)


#define GENERIC_PROTOTYPES(suffix) \
    BitmapBlendFunc ass_add_bitmaps_  ## suffix; \
    BitmapBlendFunc ass_imul_bitmaps_ ## suffix; \
    BitmapMulFunc   ass_mul_bitmaps_  ## suffix; \
    BeBlurFunc      ass_be_blur_      ## suffix;

#define GENERIC_FUNCTION(name, suffix) \
    engine.name = ass_ ## name ## _ ## suffix;

#define GENERIC_FUNCTIONS(suffix) \
    GENERIC_FUNCTION(add_bitmaps,  suffix) \
    GENERIC_FUNCTION(imul_bitmaps, suffix) \
    GENERIC_FUNCTION(mul_bitmaps,  suffix) \
    GENERIC_FUNCTION(be_blur,      suffix)


#define PARAM_BLUR_SET(suffix) \
    ass_blur4_ ## suffix, \
    ass_blur5_ ## suffix, \
    ass_blur6_ ## suffix, \
    ass_blur7_ ## suffix, \
    ass_blur8_ ## suffix

#define BLUR_PROTOTYPES(stripe_width, suffix) \
    Convert8to16Func ass_stripe_unpack  ## stripe_width ## _ ## suffix; \
    Convert16to8Func ass_stripe_pack    ## stripe_width ## _ ## suffix; \
    FilterFunc       ass_shrink_horz    ## stripe_width ## _ ## suffix; \
    FilterFunc       ass_shrink_vert    ## stripe_width ## _ ## suffix; \
    FilterFunc       ass_expand_horz    ## stripe_width ## _ ## suffix; \
    FilterFunc       ass_expand_vert    ## stripe_width ## _ ## suffix; \
    ParamFilterFunc PARAM_BLUR_SET(horz ## stripe_width ## _ ## suffix); \
    ParamFilterFunc PARAM_BLUR_SET(vert ## stripe_width ## _ ## suffix);

#define BLUR_FUNCTION(name, alignment, suffix) \
    engine.name = ass_ ## name ## alignment ## _ ## suffix;

#define PARAM_BLUR_FUNCTION(dir, alignment, suffix) \
    engine.blur_ ## dir[0] = ass_blur4_ ## dir ## alignment ## _ ## suffix; \
    engine.blur_ ## dir[1] = ass_blur5_ ## dir ## alignment ## _ ## suffix; \
    engine.blur_ ## dir[2] = ass_blur6_ ## dir ## alignment ## _ ## suffix; \
    engine.blur_ ## dir[3] = ass_blur7_ ## dir ## alignment ## _ ## suffix; \
    engine.blur_ ## dir[4] = ass_blur8_ ## dir ## alignment ## _ ## suffix;

#define BLUR_FUNCTIONS(align_order_, alignment, suffix) \
    BLUR_FUNCTION(stripe_unpack, alignment, suffix) \
    BLUR_FUNCTION(stripe_pack,   alignment, suffix) \
    BLUR_FUNCTION(shrink_horz,   alignment, suffix) \
    BLUR_FUNCTION(shrink_vert,   alignment, suffix) \
    BLUR_FUNCTION(expand_horz,   alignment, suffix) \
    BLUR_FUNCTION(expand_vert,   alignment, suffix) \
    PARAM_BLUR_FUNCTION(horz, alignment, suffix) \
    PARAM_BLUR_FUNCTION(vert, alignment, suffix) \
    engine.align_order = align_order_;


#define SAMPLE_PROTOTYPES(suffix) \
    SampleColorFunc  ass_sample_color_  ## suffix; \
    SampleBorderFunc ass_sample_border_ ## suffix;

#define SAMPLE_FUNCTIONS(suffix) \
    GENERIC_FUNCTION(sample_color,  suffix) \
    GENERIC_FUNCTION(sample_border, suffix)

#define COLOR_PROTOTYPES(suffix) \
    AddColorPlanesFunc ass_add_color_planes_ ## suffix; \
    BlendMaskFunc      ass_blend_mask_       ## suffix; \
    MixColorsFunc      ass_mix_colors_       ## suffix; \
    BlendPixelsFunc    ass_blend_pixels_     ## suffix; \
    RoundTo8BitFunc    ass_round_to_8bit_    ## suffix;

#define COLOR_FUNCTIONS(suffix) \
    GENERIC_FUNCTION(add_color_planes, suffix) \
    GENERIC_FUNCTION(blend_mask,       suffix) \
    GENERIC_FUNCTION(mix_colors,       suffix) \
    GENERIC_FUNCTION(blend_pixels,     suffix) \
    GENERIC_FUNCTION(round_to_8bit,    suffix)


#define CONVERSION_PROTOTYPE(suffix) \
    AddConvertedColorsFunc ass_add_converted_colors_ ## suffix;

#define CONVERSION_FUNCTION(suffix) \
    GENERIC_FUNCTION(add_converted_colors, suffix)


#define ALL_PROTOTYPES(alignment, suffix) \
    RASTERIZER_PROTOTYPES(16, suffix) \
    RASTERIZER_PROTOTYPES(32, suffix) \
    GENERIC_PROTOTYPES(suffix) \
    BLUR_PROTOTYPES(alignment, suffix)

#define ALL_FUNCTIONS(align_order_, alignment, suffix) \
    RASTERIZER_FUNCTIONS(suffix) \
    GENERIC_FUNCTIONS(suffix) \
    BLUR_FUNCTIONS(align_order_, alignment, suffix)


unsigned ass_get_cpu_flags(unsigned mask)
{
    unsigned flags = ASS_CPU_FLAG_NONE;

#if CONFIG_ASM && ARCH_X86

    if (!ass_has_cpuid())
        return flags & mask;

    uint32_t eax = 0, ebx, ecx, edx;
    ass_get_cpuid(&eax, &ebx, &ecx, &edx);
    uint32_t max_leaf = eax;

    bool avx = false;
    if (max_leaf >= 1) {
        eax = 1;
        ass_get_cpuid(&eax, &ebx, &ecx, &edx);
        if (edx & (1 << 26)) {  // SSE2
            flags |= ASS_CPU_FLAG_X86_SSE2;
            if (ecx & (1 << 0) &&  // SSE3
                ecx & (1 << 9))    // SSSE3
                    flags |= ASS_CPU_FLAG_X86_SSSE3;
        }

        if (ecx & (1 << 27) &&  // OSXSAVE
            ecx & (1 << 28)) {  // AVX
            uint32_t xcr0l, xcr0h;
            ass_get_xgetbv(0, &xcr0l, &xcr0h);
            if (xcr0l & (1 << 1) &&  // XSAVE for XMM
                xcr0l & (1 << 2))    // XSAVE for YMM
                    avx = true;
        }
    }

    if (max_leaf >= 7) {
        eax = 7;
        ass_get_cpuid(&eax, &ebx, &ecx, &edx);
        if (avx && ebx & (1 << 5))  // AVX2
            flags |= ASS_CPU_FLAG_X86_AVX2;
    }

#endif

#if ARCH_AARCH64
    flags = ASS_CPU_FLAG_ARM_NEON;
#endif

    return flags & mask;
}

BitmapEngine ass_bitmap_engine_init(unsigned mask)
{
    ALL_PROTOTYPES(16, c)
    BLUR_PROTOTYPES(32, c)
    SAMPLE_PROTOTYPES(c)
    COLOR_PROTOTYPES(c)
    CONVERSION_PROTOTYPE(c)
    BitmapEngine engine = {0};
    engine.tile_order = mask & ASS_FLAG_LARGE_TILES ? 5 : 4;
    SAMPLE_FUNCTIONS(c)
    COLOR_FUNCTIONS(c)
    CONVERSION_FUNCTION(c)

#if CONFIG_ASM
    unsigned flags = ass_get_cpu_flags(mask);
#if ARCH_X86
    if (flags & ASS_CPU_FLAG_X86_AVX2) {
        ALL_PROTOTYPES(32, avx2)
        ALL_FUNCTIONS(5, 32, avx2)
#if !(ARCH_X86_64 && defined(__ILP32__))   // color.asm assumes pointers have the same size as GPRs, unlike x32
        SAMPLE_PROTOTYPES(avx2)
        SAMPLE_FUNCTIONS(avx2)
        COLOR_PROTOTYPES(avx2)
        COLOR_FUNCTIONS(avx2)
#if ARCH_X86_64
        CONVERSION_PROTOTYPE(avx2)
        CONVERSION_FUNCTION(avx2)
#endif
#endif
        return engine;
    } else if (flags & ASS_CPU_FLAG_X86_SSE2) {
        ALL_PROTOTYPES(16, sse2)
        ALL_FUNCTIONS(4, 16, sse2)
#if !(ARCH_X86_64 && defined(__ILP32__))
        COLOR_PROTOTYPES(sse2)
        COLOR_FUNCTIONS(sse2)
#if ARCH_X86_64
        CONVERSION_PROTOTYPE(sse2)
        CONVERSION_FUNCTION(sse2)
#endif
#endif
        if (flags & ASS_CPU_FLAG_X86_SSSE3) {
            ALL_PROTOTYPES(16, ssse3)
            RASTERIZER_FUNCTION(fill_generic, ssse3)
            GENERIC_FUNCTION(be_blur, ssse3)
            BLUR_FUNCTION(shrink_horz, 16, ssse3)
            BLUR_FUNCTION(expand_horz, 16, ssse3)
            PARAM_BLUR_FUNCTION(horz, 16, ssse3)
        }
        return engine;
    }
#elif ARCH_AARCH64
    if (flags & ASS_CPU_FLAG_ARM_NEON) {
        ALL_PROTOTYPES(16, neon)
        ALL_FUNCTIONS(4, 16, neon)
#ifndef __AARCH64EB__   // color.S only supports little-endian
        SAMPLE_PROTOTYPES(neon)
        SAMPLE_FUNCTIONS(neon)
        COLOR_PROTOTYPES(neon)
        COLOR_FUNCTIONS(neon)
        CONVERSION_PROTOTYPE(neon)
        CONVERSION_FUNCTION(neon)
#endif
        return engine;
    }
#endif
#endif

    ALL_FUNCTIONS(4, 16, c)
    if (mask & ASS_FLAG_WIDE_STRIPE) {
        BLUR_FUNCTIONS(5, 32, c)
    }
    return engine;
}
