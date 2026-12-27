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

#include "asm.S"

#ifndef __AARCH64EB__   // only works with little-endian, see ass_bitmap_engine.c

/*
 * Store 8 bytes, or only the first n
 * n: register with a number less than 8, only used if partial
 */
.macro store_block ptr, reg, n, partial
.if \partial
    tbz \n, 2, 101f
    str s\reg, [\ptr], 4
    ext v\reg\().8b, v\reg\().8b, v\reg\().8b, 4
101:
    tbz \n, 1, 102f
    str h\reg, [\ptr], 2
    ext v\reg\().8b, v\reg\().8b, v\reg\().8b, 2
102:
    tbz \n, 0, 103f
    str b\reg, [\ptr]
103:
.else
    str d\reg, [\ptr]
.endif
.endm

/*
 * void sample_color(uint8_t *const dst[6],
 *                   const ColorSampler *sampler, const SamplePattern *samples,
 *                   const int32_t *pos_x, const int32_t *pos_y, size_t n);
 */

function sample_color_neon, export=1
    cbz x5, 5f
    ldp x6, x7, [x1]            // pixels, stride
    ldp w8, w9, [x1, 16]        // max_x, max_y
    ldr w1, [x2], 4             // order
    mov w10, 1
    lsl w10, w10, w1            // number of samples
    neg w1, w1
    dup v7.8h, w1
    sub sp, sp, 64
    mov x11, sp
    mov x12, x5

0:  // for each pixel
    ldr w13, [x3], 4
    ldr w14, [x4], 4
    mov x15, x2
    mov w1, w10
    // Up to 256 values of at most 255, so 16 bits are enough
    movi v6.8h, 0
1:  // for each sample
    ldr w17, [x15, 1024]
    ldr w16, [x15], 4
    add w17, w17, w14
    add w16, w16, w13
    fmov s4, w16
    fmov s5, w17
    asr w16, w16, 8
    asr w17, w17, 8
    // Negative values are larger than any others if they are unsigned
    cmp w16, w8
    ccmp w17, w9, 2, ls
    b.hi 2f
    bic v4.4h, 0xFF, lsl 8
    bic v5.4h, 0xFF, lsl 8
    madd x17, x17, x7, x6
    add x17, x17, x16, lsl 3
    ldr q0, [x17]
    ldr q1, [x17, x7]
    // a * 256 + (b - a) * frac, the product can overflow but the sum can't
    ext v2.16b, v0.16b, v0.16b, 8
    ext v3.16b, v1.16b, v1.16b, 8
    usubl v2.8h, v2.8b, v0.8b
    usubl v3.8h, v3.8b, v1.8b
    shll v0.8h, v0.8b, 8
    shll v1.8h, v1.8b, 8
    mla v0.8h, v2.8h, v4.h[0]
    mla v1.8h, v3.8h, v4.h[0]
    urshr v0.8h, v0.8h, 8
    urshr v1.8h, v1.8h, 8
    sub v1.8h, v1.8h, v0.8h
    shl v0.8h, v0.8h, 8
    mla v0.8h, v1.8h, v5.h[0]
    ursra v6.8h, v0.8h, 8
2:
    subs w1, w1, 1
    b.ne 1b
    urshl v6.8h, v6.8h, v7.8h
    xtn v6.8b, v6.8h
    str d6, [x11], 8
    subs x12, x12, 1
    b.ne 0b

    // Transpose into planes
    ld4 {v0.16b, v1.16b, v2.16b, v3.16b}, [sp], 64
    uzp2 v4.16b, v0.16b, v0.16b // shape
    uzp2 v5.16b, v1.16b, v1.16b // text
    uzp1 v0.16b, v0.16b, v0.16b // alpha
    uzp1 v1.16b, v1.16b, v1.16b // red
    uzp1 v2.16b, v2.16b, v2.16b // green
    uzp1 v3.16b, v3.16b, v3.16b // blue
    // Both parts of alpha were rounded separately
    mvn v6.8b, v5.8b
    umin v0.8b, v0.8b, v6.8b
    umin v1.8b, v1.8b, v0.8b
    umin v2.8b, v2.8b, v0.8b
    umin v3.8b, v3.8b, v0.8b

    ldp x1, x2, [x0]
    ldp x3, x4, [x0, 16]
    ldp x6, x7, [x0, 32]
    cmp x5, 8
    b.lo 4f
.irp partial, 0, 1
.if \partial
4:
.endif
    store_block x1, 4, w5, \partial
    store_block x2, 5, w5, \partial
    store_block x3, 0, w5, \partial
    store_block x4, 1, w5, \partial
    store_block x6, 2, w5, \partial
    store_block x7, 3, w5, \partial
.if !\partial
    ret
.endif
.endr
5:
    ret
endfunc

/*
 * Interpolate distances at v0, v1 and return them in v0
 * x1: distances, x6: size of a row in bytes, v20/v21: limits for positions,
 * v22: 0, v23: width, v24: 255
 */

.macro sample_distances
    smax v0.4s, v0.4s, v22.4s
    smax v1.4s, v1.4s, v22.4s
    smin v0.4s, v0.4s, v20.4s
    smin v1.4s, v1.4s, v21.4s
    ushr v2.4s, v1.4s, 8
    mul v2.4s, v2.4s, v23.4s
    usra v2.4s, v0.4s, 8
    and v0.16b, v0.16b, v24.16b
    and v1.16b, v1.16b, v24.16b

    // Pairs of horizontally adjacent values
    mov w10, v2.s[0]
    mov w11, v2.s[1]
    mov w12, v2.s[2]
    mov w13, v2.s[3]
    add x10, x1, x10, lsl 1
    add x11, x1, x11, lsl 1
    add x12, x1, x12, lsl 1
    add x13, x1, x13, lsl 1
    ldr s2, [x10]
    ldr s3, [x10, x6]
    ld1 {v2.s}[1], [x11], x6
    ld1 {v2.s}[2], [x12], x6
    ld1 {v2.s}[3], [x13], x6
    ld1 {v3.s}[1], [x11]
    ld1 {v3.s}[2], [x12]
    ld1 {v3.s}[3], [x13]
    uzp1 v4.8h, v2.8h, v3.8h
    uzp2 v5.8h, v2.8h, v3.8h
    ssubl v2.4s, v5.4h, v4.4h
    ssubl2 v3.4s, v5.8h, v4.8h
    sshll v5.4s, v4.4h, 8
    sshll2 v4.4s, v4.8h, 8
    mla v5.4s, v2.4s, v0.4s
    mla v4.4s, v3.4s, v0.4s
    // Products can overflow, but the result always fits
    sub v4.4s, v4.4s, v5.4s
    shl v0.4s, v5.4s, 8
    mla v0.4s, v4.4s, v1.4s
.endm

/*
 * void sample_border(uint8_t *dst, const DistanceSampler *sampler,
 *                    const BorderParams *params,
 *                    const int32_t *pos_x, const int32_t *pos_y, size_t n);
 */

function sample_border_neon, export=1
    cbz x5, 4f
    ldp w6, w7, [x1, 8]         // width, height
    ldr x1, [x1]
    dup v23.4s, w6
    lsl w8, w6, 8
    lsl w7, w7, 8
    sub w8, w8, 257
    sub w7, w7, 257
    dup v20.4s, w8
    dup v21.4s, w7
    lsl x6, x6, 1
    movi v22.4s, 0
    movi v24.4s, 255
    ld1r {v25.4s}, [x2], 4      // size
    ldr q26, [x2], 16           // two values for dx, then dy
    ldp w8, w9, [x2]            // shift, depth_shift
    neg w8, w8
    neg w9, w9
    dup v27.4s, w8
    dup v28.4s, w9
    mov w8, 1447                // MAX_BORDER_GRADIENT
    dup v29.4s, w8
    movi v31.4s, 4, lsl 8       // MAX_BORDER_DEPTH
    mov w7, 2

0:  // for each half
    ld1 {v16.4s}, [x3], 16
    ld1 {v17.4s}, [x4], 16
    mov v0.16b, v16.16b
    mov v1.16b, v17.16b
    sample_distances
    sub v7.4s, v25.4s, v0.4s
    sshl v7.4s, v7.4s, v28.4s

    // Without a gradient, the result is correct for everything beyond the limit
    abs v0.4s, v7.4s
    uminv s0, v0.4s
    fmov w10, s0
    cmp w10, 1024
    b.hs 1f

.irp i, 0, 1
    dup v18.4s, v26.s[\i]
    dup v19.4s, v26.s[\i + 2]
    add v0.4s, v16.4s, v18.4s
    add v1.4s, v17.4s, v19.4s
    sample_distances
    sshl v6.4s, v0.4s, v27.4s
    sub v0.4s, v16.4s, v18.4s
    sub v1.4s, v17.4s, v19.4s
    sample_distances
    sshl v0.4s, v0.4s, v27.4s
    sub v0.4s, v6.4s, v0.4s
    neg v1.4s, v29.4s
    smin v0.4s, v0.4s, v29.4s
    smax v0.4s, v0.4s, v1.4s
.if \i == 0
    mul v30.4s, v0.4s, v0.4s
.else
    mla v30.4s, v0.4s, v0.4s
.endif
.endr
    scvtf v6.4s, v30.4s
    movi v1.4s, 1
    fsqrt v6.4s, v6.4s
    fcvtzs v6.4s, v6.4s
    smax v6.4s, v6.4s, v1.4s

    // (255 * depth + 128 * length) / length. Pixels beyond the limit result in
    // 0 or 255 here as well. Values are small enough for the division to be
    // exact when rounded down.
    neg v1.4s, v31.4s
    smin v7.4s, v7.4s, v31.4s
    smax v7.4s, v7.4s, v1.4s
    shl v0.4s, v6.4s, 7
    mla v0.4s, v7.4s, v24.4s
    smax v0.4s, v0.4s, v22.4s
    scvtf v0.4s, v0.4s
    scvtf v6.4s, v6.4s
    fdiv v0.4s, v0.4s, v6.4s
    fcvtzs v7.4s, v0.4s

1:
    subs w7, w7, 1
    b.eq 2f
    mov x16, v7.d[0]
    mov x17, v7.d[1]
    b 0b

2:  // Limits to [0, 255]
    fmov d0, x16
    mov v0.d[1], x17
    sqxtn v0.4h, v0.4s
    sqxtn2 v0.8h, v7.4s
    sqxtun v0.8b, v0.8h
    cmp x5, 8
    b.lo 3f
    store_block x0, 0, w5, 0
    ret
3:
    store_block x0, 0, w5, 1
4:
    ret
endfunc

/*
 * void add_color_planes(uint8_t *const dst[5], const uint8_t *const src[5],
 *                       size_t width);
 */

.macro add_plane dst, src, optional=1
.if \optional
    cbz \src, 101f
.endif
    ldr q0, [\src, x13]
    ldr q1, [\dst, x13]
    add v0.16b, v0.16b, v1.16b
    str q0, [\dst, x13]
101:
.endm

.macro add_plane_pixel dst, src, overlap, optional=1
.if \optional
    cbz \src, 101f
.endif
    ldrb w17, [\src, x13]
    ldrb w1, [\dst, x13]
.if \overlap
    mul w17, w17, w16
    udiv w17, w17, w15
.endif
    add w17, w17, w1
    strb w17, [\dst, x13]
101:
.endm

function add_color_planes_neon, export=1
    ldp x3, x4, [x0]
    ldp x5, x6, [x0, 16]
    ldr x7, [x0, 32]
    ldp x8, x9, [x1]
    ldp x10, x11, [x1, 16]
    ldr x12, [x1, 32]
    mov x13, 0

0:
    sub x14, x2, x13
    cmp x14, 16
    b.lo 3f
    ldr q0, [x8, x13]
    cbz x9, 1f
    ldr q1, [x9, x13]
    add v0.16b, v0.16b, v1.16b
1:
    umaxp v1.16b, v0.16b, v0.16b
    fmov x14, d1
    cbz x14, 2f

    // Check whether the sum of everything is at most 255
    ldr q1, [x3, x13]
    ldr q2, [x4, x13]
    add v1.16b, v1.16b, v2.16b
    mvn v1.16b, v1.16b
    cmhi v0.16b, v0.16b, v1.16b
    umaxp v0.16b, v0.16b, v0.16b
    fmov x14, d0
    cbnz x14, 4f

    add_plane x3, x8, 0
    add_plane x4, x9
    add_plane x5, x10
    add_plane x6, x11
    add_plane x7, x12
2:
    add x13, x13, 16
    b 0b

3:  // the rest
    cbz x14, 9f
    mov x14, x2
    b 5f
4:  // overlapping glyphs, which is rare
    add x14, x13, 16
5:  // for each pixel until x14
    ldrb w15, [x8, x13]
    cbz x9, 6f
    ldrb w16, [x9, x13]
    add w15, w15, w16
6:
    cbz w15, 8f
    ldrb w16, [x3, x13]
    ldrb w17, [x4, x13]
    add w16, w16, w17
    eor w16, w16, 255
    cmp w15, w16
    b.hi 7f
    add_plane_pixel x3, x8, 0, 0
    add_plane_pixel x4, x9, 0
    add_plane_pixel x5, x10, 0
    add_plane_pixel x6, x11, 0
    add_plane_pixel x7, x12, 0
    b 8f
7:  // src * left / sum
    add_plane_pixel x3, x8, 1, 0
    add_plane_pixel x4, x9, 1
    add_plane_pixel x5, x10, 1
    add_plane_pixel x6, x11, 1
    add_plane_pixel x7, x12, 1
8:
    add x13, x13, 1
    cmp x13, x14
    b.lo 5b
    b 0b
9:
    ret
endfunc

/*
 * Exact division of 32-bit values by 65535, rounded to nearest
 * Handles 4 values if there is only one source. Sources are overwritten.
 */

.macro div_65535 dst, src0, src1
    ursra v\src0\().4s, v\src0\().4s, 16
.ifnb \src1
    ursra v\src1\().4s, v\src1\().4s, 16
.endif
    rshrn v\dst\().4h, v\src0\().4s, 16
.ifnb \src1
    rshrn2 v\dst\().8h, v\src1\().4s, 16
.endif
.endm

// a * b / 65535 for 8 values, uses v6 and v7
.macro mul_16bit dst, a, b
    umull v6.4s, v\a\().4h, v\b\().4h
    umull2 v7.4s, v\a\().8h, v\b\().8h
    div_65535 \dst, 6, 7
.endm

/*
 * void blend_mask(uint16_t *dst, ptrdiff_t dst_stride,
 *                 const uint8_t *src, ptrdiff_t src_stride,
 *                 size_t width, size_t height,
 *                 const uint16_t color[4], unsigned opacity);
 */

// v3: mask, v4: 65535 - mask
.macro blend_component dst, index
    umull v6.4s, v\dst\().4h, v4.4h
    umull2 v7.4s, v\dst\().8h, v4.8h
    umlal v6.4s, v3.4h, v1.h[\index]
    umlal2 v7.4s, v3.8h, v1.h[\index]
    div_65535 \dst, 6, 7
.endm

function blend_mask_neon, export=1
    cbz x4, 6f
    cbz x5, 6f
    ld1 {v1.4h}, [x6]
    // (opacity * (257 << 8) + 127) / 255
    mov w8, 258
    add w9, w7, 64
    mul w7, w7, w8
    add w7, w7, w9, lsr 7
    fmov s0, w7
    lsl x1, x1, 1

0:  // for each row
    mov x8, x0
    mov x9, x2
    subs x10, x4, 8
    b.lo 3f
1:  // 8 pixels
    ldr d2, [x9], 8
    fmov x11, d2
    cbz x11, 2f
    ushll v2.8h, v2.8b, 0
    ushll v3.4s, v2.4h, 0
    ushll2 v4.4s, v2.8h, 0
    mul v3.4s, v3.4s, v0.s[0]
    mul v4.4s, v4.4s, v0.s[0]
    shrn v3.4h, v3.4s, 8
    shrn2 v3.8h, v4.4s, 8
    mvn v4.16b, v3.16b
    ld4 {v16.8h, v17.8h, v18.8h, v19.8h}, [x8]
    blend_component 16, 0
    blend_component 17, 1
    blend_component 18, 2
    blend_component 19, 3
    st4 {v16.8h, v17.8h, v18.8h, v19.8h}, [x8]
2:
    add x8, x8, 64
    subs x10, x10, 8
    b.hs 1b
3:
    adds x10, x10, 8
    b.eq 5f
4:  // single pixels
    ldrb w11, [x9], 1
    mul w11, w11, w7
    lsr w11, w11, 8
    dup v3.4h, w11
    mvn v4.8b, v3.8b
    ldr d16, [x8]
    umull v6.4s, v16.4h, v4.4h
    umlal v6.4s, v3.4h, v1.4h
    div_65535 16, 6
    str d16, [x8], 8
    subs x10, x10, 1
    b.ne 4b
5:
    add x0, x0, x1
    add x2, x2, x3
    subs x5, x5, 1
    b.ne 0b
6:
    ret
endfunc

/*
 * void mix_colors(uint16_t *dst, const uint8_t *const src[5],
 *                 const uint16_t color[4], size_t width);
 */

// v0: text, multiplied by 257
.macro add_text_component dst, index
    umull v6.4s, v0.4h, v1.h[\index]
    umull2 v7.4s, v0.8h, v1.h[\index]
    div_65535 2, 6, 7
    add v\dst\().8h, v\dst\().8h, v2.8h
.endm

function mix_colors_neon, export=1
    ld1 {v1.4h}, [x2]
    mov w8, 65535               // factor for alpha
    ldp x4, x5, [x1]
    ldp x6, x7, [x1, 16]
    ldr x1, [x1, 32]
    mov v1.h[3], w8
    subs x3, x3, 8
    b.lo 1f

0:  // 8 pixels
    ldr d0, [x4], 8
    ldr d19, [x5], 8
    ldr d16, [x6], 8
    ldr d17, [x7], 8
    ldr d18, [x1], 8
    // Duplicating a value is a multiplication by 257
    zip1 v0.16b, v0.16b, v0.16b
    zip1 v19.16b, v19.16b, v19.16b
    zip1 v16.16b, v16.16b, v16.16b
    zip1 v17.16b, v17.16b, v17.16b
    zip1 v18.16b, v18.16b, v18.16b
    add_text_component 16, 0
    add_text_component 17, 1
    add_text_component 18, 2
    add v19.8h, v19.8h, v0.8h
    st4 {v16.8h, v17.8h, v18.8h, v19.8h}, [x0], 64
    subs x3, x3, 8
    b.hs 0b
1:
    adds x3, x3, 8
    b.eq 3f
2:  // single pixels
    ld1 {v2.b}[0], [x6], 1
    ld1 {v2.b}[1], [x7], 1
    ld1 {v2.b}[2], [x1], 1
    ld1 {v2.b}[3], [x5], 1
    ld1r {v0.8b}, [x4], 1
    zip1 v2.8b, v2.8b, v2.8b
    umull v6.4s, v0.4h, v1.4h
    div_65535 3, 6
    add v2.4h, v2.4h, v3.4h
    str d2, [x0], 8
    subs x3, x3, 1
    b.ne 2b
3:
    ret
endfunc

/*
 * void add_converted_colors(uint16_t *dst, const uint8_t *const src[4],
 *                           const uint16_t *table, const ColorPositions *positions,
 *                           size_t width);
 */

// Red, green and blue, see get_color_position()
const position_steps, align=4
    .word 33 * 33, 33, 1, 0
endconst

// x1: first entry, w14-w16: positions, uses w17. Returns v0.
.macro interpolate_color
    // Go along the axes in the order of decreasing distance: w14, w17, w16
    cmp w14, w15
    csel w17, w14, w15, hi
    csel w15, w15, w14, hi
    cmp w17, w16
    csel w14, w17, w16, hi
    csel w16, w16, w17, hi
    cmp w15, w16
    csel w17, w15, w16, hi
    csel w16, w16, w15, hi
    add x1, x2, x1, lsl 3
    ldr d0, [x1]
    ldr d3, [x1, 8 * (33 * 33 + 33 + 1)]
    add x1, x1, w14, uxth 3
    ldr d1, [x1]
    add x1, x1, w17, uxth 3
    ldr d2, [x1]
    // Weights are the differences between 1, all of the fractions, and 0
    lsr w14, w14, 16
    lsr w17, w17, 16
    lsr w16, w16, 16
    mov w15, 1 << 14
    sub w15, w15, w14
    sub w14, w14, w17
    sub w17, w17, w16
    fmov s4, w15
    fmov s5, w14
    fmov s6, w17
    fmov s7, w16
    umull v0.4s, v0.4h, v4.h[0]
    umlal v0.4s, v1.4h, v5.h[0]
    umlal v0.4s, v2.4h, v6.h[0]
    umlal v0.4s, v3.4h, v7.h[0]
    rshrn v0.4h, v0.4s, 14
.endm

function add_converted_colors_neon, export=1
    cbz x4, 4f
    ldp x5, x6, [x1]            // alpha, red
    ldp x7, x8, [x1, 16]        // green, blue
    movrel x9, position_steps
    ldr q20, [x9]
    mov w9, 52430
    dup v21.4h, w9
    mov w9, 104855 & 0xFFFF
    movk w9, 104855 >> 16, lsl 16
    dup v22.4s, w9
    // Offsets within ColorPositions
    add x9, x3, 8 * 256         // opaque
    add x10, x9, 8 * 256
    add x11, x10, 8 * 256       // root
    add x12, x11, 2 * 256
    add x13, x12, 2 * 256

0:
    ldrb w1, [x5], 1
    ldrb w14, [x6], 1
    ldrb w15, [x7], 1
    ldrb w16, [x8], 1
    cbz w1, 3f
    cmp w1, 255
    b.ne 1f
    // Entries of the table are in the upper halves, nothing is carried into them
    ldr x14, [x3, x14, lsl 3]
    ldr x15, [x9, x15, lsl 3]
    ldr x16, [x10, x16, lsl 3]
    add x1, x14, x15
    add x1, x1, x16
    lsr x1, x1, 32
    interpolate_color
    b 2f

1:  // Divide by alpha: root * inverse_root, limited to 65535
    add x15, x12, x15, lsl 1
    add x16, x13, x16, lsl 1
    add x17, x13, 2 * 256       // inverse_root
    add x17, x17, x1, lsl 1
    orr w1, w1, w1, lsl 8       // equivalent to w1 * 257
    dup v19.4h, w1
    ldr h0, [x11, x14, lsl 1]
    ld1 {v0.h}[1], [x15]
    ld1 {v0.h}[2], [x16]
    ld1r {v1.4h}, [x17]
    umull v0.4s, v0.4h, v1.4h
    uqrshrn v0.4h, v0.4s, 12

    // root * (root + 1) >> 16 if root >= 32768, otherwise root
    umull v1.4s, v0.4h, v0.4h
    uaddw v1.4s, v1.4s, v0.4h
    shrn v1.4h, v1.4s, 16
    sshr v2.4h, v0.4h, 15
    bif v1.8b, v0.8b, v2.8b

    umull v1.4s, v1.4h, v21.4h
    ushr v1.4s, v1.4s, 13
    sxtl v2.4s, v2.4h
    and v2.16b, v2.16b, v22.16b
    add v1.4s, v1.4s, v2.4s

    // The largest position belongs to the last cell, although its fraction is 1
    ushr v2.4s, v1.4s, 19
    sub v2.4s, v1.4s, v2.4s
    ushr v2.4s, v2.4s, 14
    shl v1.4s, v1.4s, 16
    shl v3.4s, v2.4s, 30
    sub v1.4s, v1.4s, v3.4s
    orr v1.16b, v1.16b, v20.16b
    mul v2.4s, v2.4s, v20.4s
    addv s2, v2.4s
    fmov w1, s2
    mov w14, v1.s[0]
    mov w15, v1.s[1]
    mov w16, v1.s[2]
    interpolate_color
    umull v6.4s, v0.4h, v19.4h
    div_65535 0, 6

2:
    ldr d1, [x0]
    add v0.4h, v0.4h, v1.4h
    str d0, [x0]
3:
    add x0, x0, 8
    subs x4, x4, 1
    b.ne 0b
4:
    ret
endfunc

/*
 * void blend_pixels(uint16_t *dst, const uint16_t *src,
 *                   const uint16_t *opacity, size_t width);
 */

function blend_pixels_neon, export=1
    subs x3, x3, 8
    b.lo 2f

0:  // 8 pixels
    ld4 {v16.8h, v17.8h, v18.8h, v19.8h}, [x1], 64
    ldr q0, [x2], 16
    orr v1.16b, v16.16b, v17.16b
    orr v2.16b, v18.16b, v19.16b
    orr v1.16b, v1.16b, v2.16b
    umaxp v1.4s, v1.4s, v1.4s
    fmov x4, d1
    cbz x4, 1f
    ld4 {v20.8h, v21.8h, v22.8h, v23.8h}, [x0]
    mul_16bit 16, 16, 0
    mul_16bit 17, 17, 0
    mul_16bit 18, 18, 0
    mul_16bit 19, 19, 0
    mvn v1.16b, v19.16b
    mul_16bit 20, 20, 1
    mul_16bit 21, 21, 1
    mul_16bit 22, 22, 1
    mul_16bit 23, 23, 1
    add v20.8h, v20.8h, v16.8h
    add v21.8h, v21.8h, v17.8h
    add v22.8h, v22.8h, v18.8h
    add v23.8h, v23.8h, v19.8h
    st4 {v20.8h, v21.8h, v22.8h, v23.8h}, [x0]
1:
    add x0, x0, 64
    subs x3, x3, 8
    b.hs 0b
2:
    adds x3, x3, 8
    b.eq 4f
3:  // single pixels
    ldr d16, [x1], 8
    ld1r {v0.4h}, [x2], 2
    ldr d20, [x0]
    umull v6.4s, v16.4h, v0.4h
    div_65535 16, 6
    dup v1.4h, v16.h[3]
    mvn v1.8b, v1.8b
    umull v6.4s, v20.4h, v1.4h
    div_65535 20, 6
    add v20.4h, v20.4h, v16.4h
    str d20, [x0], 8
    subs x3, x3, 1
    b.ne 3b
4:
    ret
endfunc

/*
 * void round_to_8bit(uint8_t *dst, const uint16_t *src, size_t n);
 */

function round_to_8bit_neon, export=1
    movi v4.8h, 128
    subs x2, x2, 16
    b.lo 1f

0:
    ldp q0, q1, [x1], 32
    // Exact for all values, although the saturation affects some
    uqadd v0.8h, v0.8h, v4.8h
    uqadd v1.8h, v1.8h, v4.8h
    ushr v2.8h, v0.8h, 8
    ushr v3.8h, v1.8h, 8
    sub v0.8h, v0.8h, v2.8h
    sub v1.8h, v1.8h, v3.8h
    uzp2 v0.16b, v0.16b, v1.16b
    str q0, [x0], 16
    subs x2, x2, 16
    b.hs 0b
1:
    adds x2, x2, 16
    b.eq 3f
    mov w4, 32895
2:
    ldrh w3, [x1], 2
    lsl w5, w3, 8
    sub w3, w5, w3
    add w3, w3, w4
    lsr w3, w3, 16
    strb w3, [x0], 1
    subs x2, x2, 1
    b.ne 2b
3:
    ret
endfunc

#endif
