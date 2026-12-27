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
#include <stdbool.h>

#include "ass.h"
#include "ass_render.h"
#include "ass_utils.h"

// SMPTE ST 2084
#define PQ_PEAK 10000.
#define PQ_M1 (2610. / 16384)
#define PQ_M2 (2523. / 32)
#define PQ_C1 (3424. / 4096)
#define PQ_C2 (2413. / 128)
#define PQ_C3 (2392. / 128)

// ITU-R BT.2100, for a display with 1000 cd/m^2
#define HLG_PEAK 1000.
#define HLG_GAMMA 1.2
#define HLG_A 0.17883277
#define HLG_B 0.28466892
#define HLG_C 0.55991073

typedef struct {
    double luma[3];
    double to_bt709[3][3];
} Primaries;

// All of them have the same white point
static const Primaries bt709 = {
    { 0.212639, 0.715169, 0.072192 },
    { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } },
};
static const Primaries bt2020 = {
    { 0.262700, 0.677998, 0.059302 },
    { {  1.660491, -0.587641, -0.072850 },
      { -0.124550,  1.132900, -0.008349 },
      { -0.018151, -0.100579,  1.118730 } },
};
static const Primaries display_p3 = {
    { 0.228975, 0.691739, 0.079287 },
    { {  1.224940, -0.224940,  0.000000 },
      { -0.042057,  1.042057,  0.000000 },
      { -0.019638, -0.078636,  1.098274 } },
};
static const Primaries bt601_525 = {
    { 0.212376, 0.701060, 0.086564 },
    { {  0.939542,  0.050181,  0.010277 },
      {  0.017772,  0.965793,  0.016435 },
      { -0.001622, -0.004370,  1.005991 } },
};
static const Primaries bt601_625 = {
    { 0.222004, 0.706655, 0.071341 },
    { {  1.044043, -0.044043,  0.000000 },
      {  0.000000,  1.000000,  0.000000 },
      {  0.000000,  0.011793,  0.988207 } },
};

static const Primaries *get_primaries(ASS_ColorPrimaries primaries)
{
    switch (primaries) {
    case ASS_PRIMARIES_BT709:       return &bt709;
    case ASS_PRIMARIES_DISPLAY_P3:  return &display_p3;
    case ASS_PRIMARIES_BT601_525:   return &bt601_525;
    case ASS_PRIMARIES_BT601_625:   return &bt601_625;
    default:                        return &bt2020;
    }
}

// Also works for NaN, like the next one
static double clamp_color(double val)
{
    return val > 0 ? FFMIN(val, 1) : 0;
}

static double get_luminance(double val, double fallback)
{
    return val > 0 ? FFMINMAX(val, 1, PQ_PEAK) : fallback;
}

static double pq_to_linear(double val)
{
    double x = pow(val, 1 / PQ_M2);
    return PQ_PEAK * pow(FFMAX(x - PQ_C1, 0) / (PQ_C2 - PQ_C3 * x), 1 / PQ_M1);
}

static double linear_to_pq(double val)
{
    double x = pow(val / PQ_PEAK, PQ_M1);
    return pow((PQ_C1 + PQ_C2 * x) / (1 + PQ_C3 * x), PQ_M2);
}

static void hlg_to_linear(double rgb[3], const Primaries *primaries)
{
    double luma = 0;
    for (int i = 0; i < 3; i++) {
        rgb[i] = rgb[i] > 0.5 ? (exp((rgb[i] - HLG_C) / HLG_A) + HLG_B) / 12
                              : rgb[i] * rgb[i] / 3;
        luma += primaries->luma[i] * rgb[i];
    }
    // The curve of the display depends on the luminance, not on each component
    double scale = luma > 0 ? HLG_PEAK * pow(luma, HLG_GAMMA - 1) : 0;
    for (int i = 0; i < 3; i++)
        rgb[i] *= scale;
}

static double linear_to_srgb(double val)
{
    return val > 0.0031308 ? 1.055 * pow(val, 1 / 2.4) - 0.055 : 12.92 * val;
}

/**
 * \brief Tone mapping according to ITU-R BT.2390, but with a larger part being
 * compressed. This is what libplacebo does by default, except if white is very
 * dark compared to the peak (see below).
 * \param val luminance up to peak
 * \param white result for peak
 */
static double tone_map(double val, double white, double peak)
{
    if (peak <= white)
        return val;

    double pq_peak = linear_to_pq(peak);
    double max = linear_to_pq(white) / pq_peak;
    double x = linear_to_pq(val) / pq_peak;
    // Below 0, dark colors would become black
    double knee = FFMAX(2 * max - 1, 0);
    if (x > knee) {
        // Hermite spline from the knee to the maximum. It starts with a slope of 1,
        // unless it would exceed the maximum and fall again (below 1/3).
        double slope = FFMIN(3 * (max - knee) / (1 - knee), 1);
        double t = (x - knee) / (1 - knee), t2 = t * t, t3 = t2 * t;
        x = (2 * t3 - 3 * t2 + 1) * knee + (t3 - 2 * t2 + t) * slope * (1 - knee) +
            (3 * t2 - 2 * t3) * max;
    }
    return pq_to_linear(x * pq_peak);
}

void ass_track_color_to_sdr(const ASS_Track *track, float rgb[3])
{
    if (!track || !rgb || !is_hdr_track(track))
        return;

    const Primaries *primaries = get_primaries(track->ColorPrimaries);
    double white = get_luminance(track->ReferenceWhite, 203);
    double peak = get_luminance(track->PeakLuminance, 1000);
    peak = FFMAX(peak, white);

    double color[3];
    for (int i = 0; i < 3; i++)
        color[i] = clamp_color(rgb[i]);
    if (track->TransferFunction == ASS_TRANSFER_HLG)
        hlg_to_linear(color, primaries);
    else
        for (int i = 0; i < 3; i++)
            color[i] = pq_to_linear(color[i]);

    // Doing this for each component would change the hue
    double max = FFMAX(FFMAX(color[0], color[1]), color[2]);
    double scale = max > 0 ? tone_map(FFMIN(max, peak), white, peak) / max / white : 0;
    for (int i = 0; i < 3; i++) {
        double val = 0;
        for (int j = 0; j < 3; j++)
            val += primaries->to_bt709[i][j] * color[j] * scale;
        rgb[i] = linear_to_srgb(clamp_color(val));
    }
}
