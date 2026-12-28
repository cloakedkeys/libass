;******************************************************************************
;* color.asm: functions for color glyphs and blending
;******************************************************************************
;* Copyright (C) 2026 libass contributors
;*
;* This file is part of libass.
;*
;* Permission to use, copy, modify, and distribute this software for any
;* purpose with or without fee is hereby granted, provided that the above
;* copyright notice and this permission notice appear in all copies.
;*
;* THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
;* WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
;* MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
;* ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
;* WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
;* ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
;* OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
;******************************************************************************

%include "x86/utils.asm"

SECTION_RODATA 32

; Select the lowest byte of a dword in each lane, and repeat it as words
select_dword:
%assign i 0
%rep 4
    times 8 db 4 * i, 0x80
    times 8 db 4 * i, 0x80
    %assign i i + 1
%endrep

; All of them are accessed relative to the first one
border_consts:
dd_255:   times 8 dd 255
dd_256:   times 8 dd 256
dd_one:   times 8 dd 1
; MAX_BORDER_DEPTH and MAX_BORDER_GRADIENT
depth_limit:  times 8 dd 1023
max_depth:    times 8 dd 1024
min_depth:    times 8 dd -1024
max_gradient: times 8 dd 1447
min_gradient: times 8 dd -1447

%if ARCH_X86_64
; Red, green and blue, see get_color_position()
position_steps:  dd 33 * 33, 33, 1, 0
position_factor: times 4 dd 52430
position_offset: times 4 dd 104855
dd_2048:         times 4 dd 1 << 11
dd_8192:         times 4 dd 1 << 13
dd_32767:        times 4 dd 32767
dd_32768:        times 4 dd 32768
%endif

SECTION .text

;------------------------------------------------------------------------------
; STORE_PLANE 1:r_dst, 2:n, 3:r_tmp, 4:r_byte, 5:src
; Store less than 8 bytes, which already are in memory
;------------------------------------------------------------------------------

%macro STORE_PLANE 5
    mov %3, %2
    jmp %%check
%%loop:
    movzx %4d, byte [%5 + %3]
    mov [%1 + %3], %4b
%%check:
    dec %3
    jge %%loop
%endmacro

;------------------------------------------------------------------------------
; ADD_SAMPLES 1:index, 2:masked
; Interpolate one sample for the pixels index and index + 4
; m5: 0x80 in each byte, m6/m7: positions, fractions are their lowest bytes
;------------------------------------------------------------------------------

%macro ADD_SAMPLES 2
    %define sum sums(%1)
    movsxd t0, dword [rsp + offsets + 4 * %1]
    movsxd t1, dword [rsp + offsets + 4 * %1 + 16]
    add t0, r1
    add t1, r1
    movu xm0, [t0]
    vinserti128 m0, m0, [t1], 1
    movu xm1, [t0 + stride]
    vinserti128 m1, m1, [t1 + stride], 1

    ; a * 256 + 128 + (b - a) * frac, the product can overflow but the sum can't
    pshufb m4, m6, [selectors + 32 * %1]
    punpckhbw m2, m0, zero
    punpcklbw m3, m0, zero
    punpcklbw m0, m5, m0
    psubw m2, m3
    pmullw m2, m4
    paddw m0, m2
    punpckhbw m2, m1, zero
    punpcklbw m3, m1, zero
    punpcklbw m1, m5, m1
    psubw m2, m3
    pmullw m2, m4
    paddw m1, m2
    psrlw m0, 8
    psrlw m1, 8

    pshufb m4, m7, [selectors + 32 * %1]
    psubw m1, m0
    pmullw m1, m4
    psllw m0, 8
    paddw m0, words_128
    paddw m0, m1
    psrlw m0, 8
%if %2
    pshufd m1, [rsp + valid], 0x55 * %1
    pand m0, m1
%endif
    ; Up to 256 values of at most 255, so 16 bits are enough
%if ARCH_X86_64
    paddw sum, m0
%else
    paddw m0, sum
    mova sum, m0
%endif
%endmacro

;------------------------------------------------------------------------------
; SAMPLE_COLOR
; void sample_color(uint8_t *const dst[6],
;                   const ColorSampler *sampler, const SamplePattern *samples,
;                   const int32_t *pos_x, const int32_t *pos_y, size_t n);
;------------------------------------------------------------------------------

INIT_YMM avx2
%assign offsets  0 * 32
%assign valid    1 * 32
%assign stride_d 2 * 32
%if ARCH_X86_64
    %define sums(i)   m %+ i %+ _sum
    %define m0_sum    m8
    %define m1_sum    m9
    %define m2_sum    m10
    %define m3_sum    m11
    %define zero      m12
    %define words_128 m13
    %define pos_x     r3
    %define pos_y     r4
    %define stride    r8
    %define count     r9
    %define max_x     m14
    %define max_y     m15
    %define selectors select_dword
cglobal sample_color, 6,10,16, 3 * 32
    DECLARE_REG_TMP 6,7
    test r5, r5
    jz .ret
%else
    %define sums(i)   [rsp + (3 + i) * 32]
    %define zero      [rsp +  7 * 32]
    %define words_128 [rsp +  8 * 32]
    %define max_x     [rsp +  9 * 32]
    %define max_y     [rsp + 10 * 32]
    %define pos_x     rsp + 11 * 32
    %define pos_y     rsp + 12 * 32
    %define selectors rsp + 13 * 32
    %define stride    r3
    %define count     r4
cglobal sample_color, 5,6,8, 17 * 32
    DECLARE_REG_TMP 0,5
    cmp dword r5m, 0
    jz .ret
    movu m0, [r3]
    movu m1, [r4]
    mova [pos_x], m0
    mova [pos_y], m1
    LEA t0, select_dword
%assign i 0
%rep 4
    mova m0, [t0 + 32 * i]
    mova [selectors + 32 * i], m0
    %assign i i + 1
%endrep
%endif
    vpbroadcastd m2, [r1 + 2 * gprsize]
    vpbroadcastd m3, [r1 + 2 * gprsize + 4]
    vpbroadcastd m4, [r1 + gprsize]
    mova max_x, m2
    mova max_y, m3
    mova [rsp + stride_d], m4
    mov stride, [r1 + gprsize]
    mov r1, [r1]

    pxor m0, m0
    mova zero, m0
    mova sums(0), m0
    mova sums(1), m0
    mova sums(2), m0
    mova sums(3), m0
    ; 0x80 in each byte
    pcmpeqw m5, m5
    psllw m5, 7
    packsswb m5, m5
    psrlw m0, m5, 8
    mova words_128, m0

    ; Number of samples
    movd xm0, [r2]
    pcmpeqd xm1, xm1
    psrld xm1, 31
    pslld xm1, xm0
    movd count %+ d, xm1

.loop:
    ; x starts at offset 4, so these are x[count - 1] and y[count - 1]
    vpbroadcastd m0, [r2 + 4 * count]
    vpbroadcastd m1, [r2 + 4 * count + 1024]
    paddd m6, m0, [pos_x]
    paddd m7, m1, [pos_y]
    psrad m2, m6, 8
    psrad m3, m7, 8
    ; Negative values are larger than any others if they are unsigned
    pminud m4, m2, max_x
    pminud m0, m3, max_y
    pcmpeqd m4, m2
    pcmpeqd m0, m3
    pand m4, m0
    movmskps t0d, m4
    test t0d, t0d
    jz .next

    ; Use the first pixel instead of invalid ones
    pmulld m3, [rsp + stride_d]
    pslld m2, 3
    paddd m3, m2
    pand m3, m4
    mova [rsp + offsets], m3
    cmp t0d, 0xFF
    jne .masked
    ADD_SAMPLES 0, 0
    ADD_SAMPLES 1, 0
    ADD_SAMPLES 2, 0
    ADD_SAMPLES 3, 0
.next:
    dec count
    jg .loop
    jmp .end

.masked:
    mova [rsp + valid], m4
    ADD_SAMPLES 0, 1
    ADD_SAMPLES 1, 1
    ADD_SAMPLES 2, 1
    ADD_SAMPLES 3, 1
    dec count
    jg .loop

.end:
    ; Average, rounded to nearest
    movd xm5, [r2]
    pcmpeqw m4, m4
    psrlw m4, 15
    psllw m4, xm5
    psrlw m4, 1
    paddw m0, m4, sums(0)
    paddw m1, m4, sums(1)
    paddw m2, m4, sums(2)
    paddw m3, m4, sums(3)
    psrlw m0, xm5
    psrlw m1, xm5
    psrlw m2, xm5
    psrlw m3, xm5

    ; Transpose into planes, lanes contain pixels 0 to 3 and 4 to 7
    packuswb m0, m1
    packuswb m2, m3
    punpcklbw m1, m0, m2
    punpckhbw m0, m2
    punpcklbw m2, m1, m0
    punpckhbw m1, m0
    vextracti128 xm3, m2, 1
    vextracti128 xm4, m1, 1
    punpckldq xm0, xm2, xm3  ; alpha, red
    punpckhdq xm2, xm3       ; green, blue
    punpckldq xm1, xm4       ; shape, text

    ; Both parts of alpha were rounded separately
    pcmpeqb xm3, xm3
    pxor xm3, xm1
    punpckhqdq xm3, xm3
    pminub xm3, xm0
    punpcklqdq xm3, xm3
    pminub xm0, xm3
    pminub xm2, xm3

%if !ARCH_X86_64
    mov r0, r0m
    mov r5, r5m
%endif
    cmp r5, 8
    jb .partial
    mov r1, [r0 + 0 * gprsize]
    mov r2, [r0 + 1 * gprsize]
    mov r3, [r0 + 2 * gprsize]
    mov r4, [r0 + 3 * gprsize]
    movq   [r1], xm1
    movhps [r2], xm1
    movq   [r3], xm0
    movhps [r4], xm0
    mov r1, [r0 + 4 * gprsize]
    mov r2, [r0 + 5 * gprsize]
    movq   [r1], xm2
    movhps [r2], xm2
.ret:
    RET

.partial:
    mova [rsp +  0], xm1
    mova [rsp + 16], xm0
    mova [rsp + 32], xm2
%assign i 0
%rep 6
    mov r1, [r0 + i * gprsize]
    STORE_PLANE r1, r5, r2, r3, rsp + 8 * i
    %assign i i + 1
%endrep
    RET

;------------------------------------------------------------------------------
; SAMPLE_DISTANCES
; Interpolate distances at m0, m1 and return them in m0, using m2 to m5
; r1, t0: first and second row, t1: border_consts
;------------------------------------------------------------------------------

%macro SAMPLE_DISTANCES 0
    pxor m2, m2
    pmaxsd m0, m2
    pmaxsd m1, m2
    pminsd m0, [rsp + end_x]
    pminsd m1, [rsp + end_y]
    psrld m2, m1, 8
    psrld m3, m0, 8
    pmulld m2, [rsp + dist_w]
    paddd m2, m3
    pand m0, [t1 + dd_255 - border_consts]
    pand m1, [t1 + dd_255 - border_consts]

    ; Pairs of horizontally adjacent values
    pcmpeqd m4, m4
    vpgatherdd m3, [r1 + 2 * m2], m4
    pcmpeqd m4, m4
    vpgatherdd m5, [t0 + 2 * m2], m4
    ; Weights are 256 - x, x
    pslld m2, m0, 16
    psubd m2, m0
    paddd m2, [t1 + dd_256 - border_consts]
    pmaddwd m3, m2
    pmaddwd m5, m2
    ; Products can overflow, but the result always fits
    psubd m5, m3
    pmulld m5, m1
    pslld m0, m3, 8
    paddd m0, m5
%endmacro

;------------------------------------------------------------------------------
; SAMPLE_BORDER
; void sample_border(uint8_t *dst, const DistanceSampler *sampler,
;                    const BorderParams *params,
;                    const int32_t *pos_x, const int32_t *pos_y, size_t n);
;------------------------------------------------------------------------------

%assign end_x   0 * 32
%assign end_y   1 * 32
%assign dist_w  2 * 32
%assign length2 3 * 32
; Offsets within BorderParams
%define params_size        r2
%define params_dx          r2 + 4
%define params_dy          r2 + 12
%define params_shift       r2 + 20
%define params_depth_shift r2 + 24

%if ARCH_X86_64
cglobal sample_border, 6,8,8, 4 * 32
    DECLARE_REG_TMP 6,7
    test r5, r5
    jz .ret
%else
cglobal sample_border, 5,6,8, 4 * 32
    DECLARE_REG_TMP 0,5
    cmp dword r5m, 0
    jz .ret
%endif
    LEA t1, border_consts
    vpbroadcastd m0, [r1 + gprsize]
    vpbroadcastd m1, [r1 + gprsize + 4]
    mova [rsp + dist_w], m0
    ; 256 * (size - 1) - 1
    pcmpeqd m2, m2
    psubd m2, [t1 + dd_256 - border_consts]
    pslld m0, 8
    pslld m1, 8
    paddd m0, m2
    paddd m1, m2
    mova [rsp + end_x], m0
    mova [rsp + end_y], m1
    movsxd t0, dword [r1 + gprsize]
    mov r1, [r1]
    lea t0, [r1 + 2 * t0]

    movu m0, [r3]
    movu m1, [r4]
    SAMPLE_DISTANCES
    vpbroadcastd m7, [params_size]
    movd xm1, [params_depth_shift]
    psubd m7, m0
    psrad m7, xm1

    ; Without a gradient, the result is correct for everything beyond the limit
    pabsd m1, m7
    pcmpgtd m1, [t1 + depth_limit - border_consts]
    mova m0, m7
    pcmpeqd m2, m2
    ptest m1, m2
    jc .end

%assign i 0
%rep 2
    vpbroadcastd m0, [params_dx + 4 * i]
    vpbroadcastd m1, [params_dy + 4 * i]
    paddd m0, [r3]
    paddd m1, [r4]
    SAMPLE_DISTANCES
    movd xm1, [params_shift]
    psrad m6, m0, xm1

    movu m0, [r3]
    movu m1, [r4]
    vpbroadcastd m2, [params_dx + 4 * i]
    vpbroadcastd m3, [params_dy + 4 * i]
    psubd m0, m2
    psubd m1, m3
    SAMPLE_DISTANCES
    movd xm1, [params_shift]
    psrad m0, xm1

    psubd m6, m0
    pmaxsd m6, [t1 + min_gradient - border_consts]
    pminsd m6, [t1 + max_gradient - border_consts]
    pmulld m6, m6
%if i == 0
    mova [rsp + length2], m6
%else
    paddd m6, [rsp + length2]
%endif
    %assign i i + 1
%endrep
    cvtdq2ps m6, m6
    sqrtps m6, m6
    cvttps2dq m6, m6
    pmaxsd m6, [t1 + dd_one - border_consts]

    ; (255 * depth + 128 * length) / length. Pixels beyond the limit result in
    ; 0 or 255 here as well. Values are small enough for the division to be
    ; exact when rounded down.
    pminsd m7, [t1 + max_depth - border_consts]
    pmaxsd m7, [t1 + min_depth - border_consts]
    pslld m0, m7, 8
    pslld m1, m6, 7
    psubd m0, m7
    pxor m2, m2
    paddd m0, m1
    pmaxsd m0, m2
    cvtdq2ps m0, m0
    cvtdq2ps m6, m6
    divps m0, m6
    cvttps2dq m0, m0

.end:
    ; Limits to [0, 255]
    vextracti128 xm1, m0, 1
    packssdw xm0, xm1
    packuswb xm0, xm0
%if !ARCH_X86_64
    mov r0, r0m
    mov r5, r5m
%endif
    cmp r5, 8
    jb .partial
    movq [r0], xm0
.ret:
    RET

.partial:
    movq [rsp], xm0
    STORE_PLANE r0, r5, r1, r3, rsp
    RET

;------------------------------------------------------------------------------
; ADD_COLOR_PLANES
; void add_color_planes(uint8_t *const dst[5], const uint8_t *const src[5],
;                       size_t width);
;------------------------------------------------------------------------------

%macro ADD_COLOR_PLANES 0
%if mmsize == 32
    %define ALL_BYTES -1
%else
    %define ALL_BYTES 0xFFFF
%endif
%if ARCH_X86_64
cglobal add_color_planes, 3,8,4
    %define dst_array r0
    %define src_array r1
    %define width     r2
    %define limit     r7
    DECLARE_REG_TMP 4,5,6
%else
cglobal add_color_planes, 3,7,4
    %define dst_array r5
    %define src_array r6
    %define width     r2m
    %define limit     r2
    DECLARE_REG_TMP 0,1,4
    mov r5, r0
    mov r6, r1
%endif
    xor r3, r3

.width_loop:
    lea t2, [r3 + mmsize]
    cmp t2, width
    ja .rest
    mov t0, [src_array]
    mov t1, [src_array + gprsize]
    movu m0, [t0 + r3]
    test t1, t1
    jz .no_alpha
    movu m1, [t1 + r3]
    paddb m0, m1
.no_alpha:
    pxor m1, m1
    pcmpeqb m1, m0
    pmovmskb t0d, m1
    cmp t0d, ALL_BYTES
    je .next

    ; Check whether the sum of everything is at most 255
    mov t0, [dst_array]
    mov t1, [dst_array + gprsize]
    movu m1, [t0 + r3]
    movu m2, [t1 + r3]
    pcmpeqb m3, m3
    paddb m1, m2
    pxor m1, m3
    pminub m1, m0
    pcmpeqb m1, m0
    pmovmskb t0d, m1
    cmp t0d, ALL_BYTES
    jne .overlap

%assign i 0
%rep 5
    mov t0, [src_array + i * gprsize]
%if i
    test t0, t0
    jz .skip %+ i
%endif
    mov t1, [dst_array + i * gprsize]
    movu m0, [t0 + r3]
    movu m1, [t1 + r3]
    paddb m0, m1
    movu [t1 + r3], m0
.skip %+ i:
    %assign i i + 1
%endrep
.next:
    add r3, mmsize
    jmp .width_loop

.rest:
    mov limit, width
    cmp r3, limit
    jb .pixel_loop
    RET

    ; Overlapping glyphs, which is rare
.overlap:
    lea limit, [r3 + mmsize]
.pixel_loop:
    mov t2, [src_array]
    movzx t0d, byte [t2 + r3]
    mov t2, [src_array + gprsize]
    test t2, t2
    jz .no_pixel_alpha
    movzx t1d, byte [t2 + r3]
    add t0d, t1d
.no_pixel_alpha:
    test t0d, t0d
    jz .next_pixel
    mov t2, [dst_array]
    movzx t1d, byte [t2 + r3]
    mov t2, [dst_array + gprsize]
    movzx t2d, byte [t2 + r3]
    add t1d, t2d
    xor t1d, 255
    ; src * min(sum, left) / sum. Values are small enough to be exact.
    cmp t0d, t1d
    cmovle t1d, t0d
    cvtsi2ss xm0, t0d
    cvtsi2ss xm1, t1d
%assign i 0
%rep 5
    mov t2, [src_array + i * gprsize]
%if i
    test t2, t2
    jz .skip_pixel %+ i
%endif
    movzx t0d, byte [t2 + r3]
    mov t2, [dst_array + i * gprsize]
    cvtsi2ss xm2, t0d
    mulss xm2, xm1
    divss xm2, xm0
    cvttss2si t0d, xm2
    add [t2 + r3], t0b
.skip_pixel %+ i:
    %assign i i + 1
%endrep
.next_pixel:
    inc r3
    cmp r3, limit
    jb .pixel_loop
    jmp .width_loop
%endmacro

INIT_XMM sse2
ADD_COLOR_PLANES
INIT_YMM avx2
ADD_COLOR_PLANES

;------------------------------------------------------------------------------
; BCASTQ 1:m_dst, 2:src
;------------------------------------------------------------------------------

%macro BCASTQ 2
%if mmsize == 32
    vpbroadcastq m%1, %2
%else
    movq m%1, %2
    punpcklqdq m%1, m%1
%endif
%endmacro

;------------------------------------------------------------------------------
; REPEAT_WORDS 1:m_reg
; Copy the first of four words to all others
;------------------------------------------------------------------------------

%macro REPEAT_WORDS 1
    pshuflw m%1, m%1, q0000
    pshufhw m%1, m%1, q0000
%endmacro

;------------------------------------------------------------------------------
; Exact divisions of unsigned 32-bit values by 65535, rounded to nearest,
; without leaving 16-bit lanes. For x = high << 16 | low, the result is
;     (x + 0x8000 + ((x + 0x8000) >> 16)) >> 16
; The inner part is q = high + (low >= 0x8000), and adding it to the lower part
; of x + 0x8000 carries if low, now as a signed value, is larger than q ^ 0x7FFF.
;------------------------------------------------------------------------------

;------------------------------------------------------------------------------
; LOAD_7FFF 1:m_dst
;------------------------------------------------------------------------------

%macro LOAD_7FFF 1
    pcmpeqw m%1, m%1
    psrlw m%1, 1
%endmacro

;------------------------------------------------------------------------------
; DIV_65535 1:m_high/m_dst, 2:m_low, 3:m_tmp, 4:m_7fff
; Second half of MUL_16BIT, for products which already are split into two parts
;------------------------------------------------------------------------------

%macro DIV_65535 4
    psraw m%3, m%2, 15
    psubw m%1, m%3
    pxor m%3, m%1, m%4
    pcmpgtw m%2, m%3
    psubw m%1, m%2
%endmacro

;------------------------------------------------------------------------------
; MUL_16BIT 1:m_dst/m_a, 2:m_b, 3:m_tmp, 4:m_tmp, 5:m_7fff
; a * b / 65535
;------------------------------------------------------------------------------

%macro MUL_16BIT 5
    pmullw m%3, m%1, m%2
    pmulhuw m%1, m%2
    DIV_65535 %1, %3, %4, %5
%endmacro

;------------------------------------------------------------------------------
; BLEND_MASK
; void blend_mask(uint16_t *dst, ptrdiff_t dst_stride,
;                 const uint8_t *src, ptrdiff_t src_stride,
;                 size_t width, size_t height,
;                 const uint16_t color[4], unsigned opacity);
;------------------------------------------------------------------------------

; (dst * (65535 - k) + color * k) / 65535 with dst in m1, and the mask in the
; lowest byte of each qword of m0. Returns m0.
%macro BLEND_COLOR 0
    pmuludq m0, m6
    psrld m0, 8
    REPEAT_WORDS 0
    pcmpeqw m2, m2
    pxor m2, m0
    pmullw m3, m1, m2
    pmulhuw m1, m2
    pmullw m2, m0, m5
    pmulhuw m0, m5
    ; Without a carry, saturation makes no difference and m4 is -1
    paddw m0, m1
    paddusw m4, m3, m2
    paddw m3, m2
    pcmpeqw m4, m3
    paddw m0, m4
    pcmpeqw m2, m2
    psubw m0, m2
    DIV_65535 0, 3, 1, 7
%endmacro

%macro BLEND_MASK 0
%if ARCH_X86_64
cglobal blend_mask, 6,8,8
    DECLARE_REG_TMP 7
%else
cglobal blend_mask, 6,7,8
    DECLARE_REG_TMP 5
%endif
    test r4, r4
    jz .end
    test r5, r5
    jz .end
    mov r6, r6mp
    BCASTQ 5, [r6]
    ; (opacity * (257 << 8) + 127) / 255
    imul r6d, dword r7m, 258
    movd xm6, r6d
    mov r6d, r7m
    add r6d, 64
    shr r6d, 7
    movd xm0, r6d
    paddd xm6, xm0
%if mmsize == 32
    vpbroadcastd m6, xm6
%else
    pshufd m6, m6, q0000
%endif
    LOAD_7FFF 7
    lea r0, [r0 + 8 * r4]
    add r2, r4
    add r1, r1
    neg r4

.height_loop:
    lea r6, [r4 + mmsize / 8]
    test r6, r6
    jg .rest
.width_loop:
%if mmsize == 32
    cmp dword [r2 + r6 - 4], 0
    je .next
    pmovzxbq m0, [r2 + r6 - 4]
%else
    movzx t0d, word [r2 + r6 - 2]
    test t0d, t0d
    jz .next
    movd m0, t0d
    pxor m1, m1
    punpcklbw m0, m1
    punpcklwd m0, m1
    punpckldq m0, m1
%endif
    movu m1, [r0 + 8 * r6 - mmsize]
    BLEND_COLOR
    movu [r0 + 8 * r6 - mmsize], m0
.next:
    add r6, mmsize / 8
    jle .width_loop

.rest:
    sub r6, mmsize / 8
    jge .next_row
.pixel_loop:
    movzx t0d, byte [r2 + r6]
    test t0d, t0d
    jz .next_pixel
    movd xm0, t0d
    movq xm1, [r0 + 8 * r6]
    BLEND_COLOR
    movq [r0 + 8 * r6], xm0
.next_pixel:
    inc r6
    jl .pixel_loop

.next_row:
    add r0, r1
    add r2, r3
    dec r5mp
    jnz .height_loop
.end:
    RET
%endmacro

INIT_XMM sse2
BLEND_MASK
INIT_YMM avx2
BLEND_MASK

;------------------------------------------------------------------------------
; MIX_COLORS
; void mix_colors(uint16_t *dst, const uint8_t *const src[5],
;                 const uint16_t color[4], size_t width);
;------------------------------------------------------------------------------

%macro MIX_COLORS 0
%if ARCH_X86_64
cglobal mix_colors, 4,8,8
    DECLARE_REG_TMP 7
%else
cglobal mix_colors, 4,7,8
    DECLARE_REG_TMP 0
%endif
    ; The factor for alpha is always 1
    movq xm6, [r2]
    pcmpeqw xm0, xm0
    psllq xm0, 48
    por xm6, xm0
%if mmsize == 32
    vpbroadcastq m6, xm6
%else
    punpcklqdq m6, m6
%endif
    LOAD_7FFF 7

    lea r0, [r0 + 8 * r3]
%if !ARCH_X86_64
    mov r0m, r0
%endif
    mov r2, [r1 + 1 * gprsize]
    mov r4, [r1 + 2 * gprsize]
    mov r5, [r1 + 3 * gprsize]
    mov r6, [r1 + 4 * gprsize]
    mov r1, [r1]
    REPX {add x, r3}, r1, r2, r4, r5, r6
    neg r3
    add r3, mmsize / 4
    jg .rest

.width_loop:
    ; Unpacking a value with itself is a multiplication by 257
%if mmsize == 32
    movq xm0, [r4 + r3 - 8]
    movq xm1, [r5 + r3 - 8]
    movq xm2, [r6 + r3 - 8]
    movq xm3, [r2 + r3 - 8]
    punpcklbw xm0, xm1
    punpcklbw xm2, xm3
    punpckhwd xm1, xm0, xm2
    punpcklwd xm0, xm2
    vpermq m0, m0, q0100
    vpermq m1, m1, q0100
    punpcklbw m0, m0
    punpcklbw m1, m1
    movq xm3, [r1 + r3 - 8]
    punpcklbw xm3, xm3
    pmovzxwq m2, xm3
    punpckhqdq xm3, xm3
    pmovzxwq m3, xm3
    REPEAT_WORDS 2
    REPEAT_WORDS 3
%else
    movd m0, [r4 + r3 - 4]
    movd m1, [r5 + r3 - 4]
    movd m2, [r6 + r3 - 4]
    movd m3, [r2 + r3 - 4]
    punpcklbw m0, m1
    punpcklbw m2, m3
    punpcklwd m0, m2
    punpckhbw m1, m0, m0
    punpcklbw m0, m0
    movd m3, [r1 + r3 - 4]
    punpcklbw m3, m3
    punpcklwd m3, m3
    punpckldq m2, m3, m3
    punpckhdq m3, m3
%endif
    MUL_16BIT 2, 6, 4, 5, 7
    MUL_16BIT 3, 6, 4, 5, 7
    paddw m0, m2
    paddw m1, m3
    movu [r0 + 8 * r3 - 2 * mmsize], m0
    movu [r0 + 8 * r3 - 1 * mmsize], m1
    add r3, mmsize / 4
    jle .width_loop

.rest:
    sub r3, mmsize / 4
    jge .end
.pixel_loop:
    movzx t0d, byte [r4 + r3]
    movd xm0, t0d
    movzx t0d, byte [r5 + r3]
    pinsrw xm0, t0d, 1
    movzx t0d, byte [r6 + r3]
    pinsrw xm0, t0d, 2
    movzx t0d, byte [r2 + r3]
    pinsrw xm0, t0d, 3
    movzx t0d, byte [r1 + r3]
    movd xm2, t0d
    psllw xm1, xm0, 8
    psllw xm3, xm2, 8
    por xm0, xm1
    por xm2, xm3
    pshuflw xm2, xm2, q0000
    MUL_16BIT 2, 6, 4, 5, 7
    paddw xm0, xm2
%if !ARCH_X86_64
    mov r0, r0m
%endif
    movq [r0 + 8 * r3], xm0
    inc r3
    jl .pixel_loop
.end:
    RET
%endmacro

INIT_XMM sse2
MIX_COLORS
INIT_YMM avx2
MIX_COLORS

;------------------------------------------------------------------------------
; ADD_CONVERTED_COLORS
; void add_converted_colors(uint16_t *dst, const uint8_t *const src[4],
;                           const uint16_t *table, const ColorPositions *positions,
;                           size_t width);
; Handles single pixels, as loading from many addresses at once isn't faster
;------------------------------------------------------------------------------

%if ARCH_X86_64

; Sort two values such that %1 >= %2, uses t0
%macro SORT_PAIR 2
    mov t0d, %1
    cmp %1, %2
    cmovb %1, %2
    cmovb %2, t0d
%endmacro

; Get the color between entries of the table, returns it in the lower half of m0.
; m6: 0x8000 in each word
%macro INTERPOLATE_COLOR 0
    ; Go along the axes in the order of decreasing distance
    SORT_PAIR rd, gd
    SORT_PAIR rd, bd
    SORT_PAIR gd, bd
    lea indexq, [tableq + 8 * indexq]
    movzx tmpd, rw
    movq m0, [indexq]
    movq m3, [indexq + 8 * (33 * 33 + 33 + 1)]
    lea indexq, [indexq + 8 * tmpq]
    movzx tmpd, gw
    movq m1, [indexq]
    movq m2, [indexq + 8 * tmpq]

    ; Weights are the differences between 1, all of the fractions, and 0
    shr rd, 16
    shr gd, 16
    shr bd, 16
    mov tmpd, 1 << 14
    sub tmpd, rd
    sub rd, gd
    sub gd, bd
    shl rd, 16
    shl bd, 16
    or tmpd, rd
    or gd, bd
    movd m4, tmpd
    movd m5, gd
    pshufd m4, m4, q0000
    pshufd m5, m5, q0000

    ; Subtracting 32768 from all of the colors does the same to the result
    punpcklwd m0, m1
    punpcklwd m2, m3
    pxor m0, m6
    pxor m2, m6
    pmaddwd m0, m4
    pmaddwd m2, m5
    paddd m0, m2
    paddd m0, [dd_8192]
    psrad m0, 14
    packssdw m0, m0
    pxor m0, m6
%endmacro

%macro ADD_CONVERTED_COLORS 0
cglobal add_converted_colors, 5,13,8, dst, red, table, pos, x, green, blue, alpha, r, g, b, index, tmp
    DECLARE_REG_TMP 12
    ; Offsets within ColorPositions
    %define opaque(i) posq + 8 * 256 * i
    %define root(i) posq + 3 * 8 * 256 + 2 * 256 * i
    %define inverse_root root(3)

    mov greenq, [redq + 2 * gprsize]
    mov blueq,  [redq + 3 * gprsize]
    mov alphaq, [redq]
    mov redq,   [redq + 1 * gprsize]
    lea dstq, [dstq + 8 * xq]
    REPX {add x, xq}, redq, greenq, blueq, alphaq
    neg xq
    jz .end
    pcmpeqw m6, m6
    psllw m6, 15
    LOAD_7FFF 7

.loop:
    movzx tmpd, byte [alphaq + xq]
    cmp tmpd, 255
    jne .not_opaque
    movzx rd, byte [redq + xq]
    movzx gd, byte [greenq + xq]
    movzx bd, byte [blueq + xq]
    mov indexd, [opaque(0) + 8 * rq + 4]
    add indexd, [opaque(1) + 8 * gq + 4]
    add indexd, [opaque(2) + 8 * bq + 4]
    mov rd, [opaque(0) + 8 * rq]
    mov gd, [opaque(1) + 8 * gq]
    mov bd, [opaque(2) + 8 * bq]
    INTERPOLATE_COLOR
.add:
    movq m1, [dstq + 8 * xq]
    paddw m0, m1
    movq [dstq + 8 * xq], m0
.next:
    inc xq
    jl .loop
    RET

.not_opaque:
    test tmpd, tmpd
    jz .empty
    ; Divide by alpha: root * inverse_root, limited to 65535
    movzx rd, byte [redq + xq]
    movzx gd, byte [greenq + xq]
    movzx bd, byte [blueq + xq]
    movzx rd, word [root(0) + 2 * rq]
    movd m0, rd
    pinsrw m0, [root(1) + 2 * gq], 1
    pinsrw m0, [root(2) + 2 * bq], 2
    movzx rd, word [inverse_root + 2 * tmpq]
    movd m1, rd
    pshuflw m1, m1, q0000
    pmulhuw m2, m0, m1
    pmullw m0, m1
    punpcklwd m0, m2
    paddd m0, [dd_2048]
    psrld m0, 12
    psubd m0, [dd_32768]
    packssdw m0, m0
    pxor m0, m6

    ; root * (root + 1) >> 16 if root >= 32768, otherwise root
    pmulhuw m2, m0, m0
    pmullw m1, m0, m0
    punpcklwd m1, m2
    pxor m3, m3
    punpcklwd m0, m3
    paddd m1, m0
    psrld m1, 16
    pcmpgtd m3, m0, [dd_32767]
    pand m1, m3
    pandn m2, m3, m0
    por m1, m2

    pmulhuw m2, m1, [position_factor]
    pmullw m1, [position_factor]
    pslld m2, 16
    por m1, m2
    psrld m1, 13
    pand m3, [position_offset]
    paddd m1, m3

    ; The largest position belongs to the last cell, although its fraction is 1
    psrld m3, m1, 19
    psubd m2, m1, m3
    psrld m2, 14
    pslld m1, 16
    pslld m3, m2, 30
    psubd m1, m3
    por m1, [position_steps]
    pmaddwd m2, [position_steps]
    pshufd m3, m2, q1032
    paddd m2, m3
    pshufd m3, m2, q0001
    paddd m2, m3
    movd indexd, m2
    movd rd, m1
    pshufd m2, m1, q0001
    pshufd m1, m1, q0002
    movd gd, m2
    movd bd, m1
    INTERPOLATE_COLOR

    movzx tmpd, byte [alphaq + xq]
    imul tmpd, 257
    movd m1, tmpd
    pshuflw m1, m1, q0000
    MUL_16BIT 0, 1, 2, 3, 7
    jmp .add

.empty:
    cmp xq, -8
    jg .next
    cmp qword [alphaq + xq], 0
    jne .next
    add xq, 8
    jl .loop
.end:
    RET
%endmacro

INIT_XMM sse2
ADD_CONVERTED_COLORS
INIT_XMM avx2
ADD_CONVERTED_COLORS

%endif

;------------------------------------------------------------------------------
; BLEND_PIXELS
; void blend_pixels(uint16_t *dst, const uint16_t *src,
;                   const uint16_t *opacity, size_t width);
;------------------------------------------------------------------------------

; src in m0, opacity in the lowest word of each qword of m1, dst in m2.
; Returns m2.
%macro BLEND_OPACITY 0
    REPEAT_WORDS 1
    MUL_16BIT 0, 1, 3, 5, 4
    pshuflw m1, m0, q3333
    pshufhw m1, m1, q3333
    pcmpeqw m3, m3
    pxor m1, m3
    MUL_16BIT 2, 1, 3, 5, 4
    paddw m2, m0
%endmacro

%macro BLEND_PIXELS 0
cglobal blend_pixels, 4,5,6
    LOAD_7FFF 4
    lea r0, [r0 + 8 * r3]
    lea r1, [r1 + 8 * r3]
    lea r2, [r2 + 2 * r3]
    neg r3
    add r3, mmsize / 8
    jg .rest

.width_loop:
    movu m0, [r1 + 8 * r3 - mmsize]
%if mmsize == 32
    ptest m0, m0
    jz .next
    pmovzxwq m1, [r2 + 2 * r3 - 8]
%else
    pxor m2, m2
    pcmpeqb m1, m0, m2
    pmovmskb r4d, m1
    cmp r4d, 0xFFFF
    je .next
    movd m1, [r2 + 2 * r3 - 4]
    punpcklwd m1, m2
    punpckldq m1, m2
%endif
    movu m2, [r0 + 8 * r3 - mmsize]
    BLEND_OPACITY
    movu [r0 + 8 * r3 - mmsize], m2
.next:
    add r3, mmsize / 8
    jle .width_loop

.rest:
    sub r3, mmsize / 8
    jge .end
.pixel_loop:
    movq xm0, [r1 + 8 * r3]
    movzx r4d, word [r2 + 2 * r3]
    movd xm1, r4d
    movq xm2, [r0 + 8 * r3]
    BLEND_OPACITY
    movq [r0 + 8 * r3], xm2
    inc r3
    jl .pixel_loop
.end:
    RET
%endmacro

INIT_XMM sse2
BLEND_PIXELS
INIT_YMM avx2
BLEND_PIXELS

;------------------------------------------------------------------------------
; ROUND_TO_8BIT
; void round_to_8bit(uint8_t *dst, const uint16_t *src, size_t n);
;------------------------------------------------------------------------------

%macro ROUND_TO_8BIT 0
cglobal round_to_8bit, 3,4,5
    pcmpeqw m4, m4
    psrlw m4, 15
    psllw m4, 7
    add r0, r2
    lea r1, [r1 + 2 * r2]
    neg r2
    add r2, mmsize
    jg .rest

.loop:
    movu m0, [r1 + 2 * r2 - 2 * mmsize]
    movu m1, [r1 + 2 * r2 - 1 * mmsize]
    ; Exact for all values, although the saturation affects some
    paddusw m0, m4
    paddusw m1, m4
    psrlw m2, m0, 8
    psrlw m3, m1, 8
    psubw m0, m2
    psubw m1, m3
    psrlw m0, 8
    psrlw m1, 8
    packuswb m0, m1
%if mmsize == 32
    vpermq m0, m0, q3120
%endif
    movu [r0 + r2 - mmsize], m0
    add r2, mmsize
    jle .loop

.rest:
    sub r2, mmsize
    jge .end
.rest_loop:
    movzx r3d, word [r1 + 2 * r2]
    imul r3d, r3d, 255
    add r3d, 32895
    shr r3d, 16
    mov [r0 + r2], r3b
    inc r2
    jl .rest_loop
.end:
    RET
%endmacro

INIT_XMM sse2
ROUND_TO_8BIT
INIT_YMM avx2
ROUND_TO_8BIT
