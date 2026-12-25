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

/*
 * Tests parsing the headers which describe colors, and the layout of structs.
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "ass.h"

static int failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            printf("%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

// Existing fields must not move, so new ones have to be after all of them
typedef char check_track[offsetof(ASS_Track, ColorPrimaries) >
                         offsetof(ASS_Track, LayoutResY) ? 1 : -1];
typedef char check_peak[offsetof(ASS_Track, PeakLuminance) >
                        offsetof(ASS_Track, ReferenceWhite) ? 1 : -1];
typedef char check_region[offsetof(ASS_Region, role) >
                          offsetof(ASS_Region, next) ? 1 : -1];

static int n_warnings;

static void msg_callback(int level, const char *fmt, va_list va, void *data)
{
    (void) va;
    (void) data;
    if (level <= 2 && strstr(fmt, "Duplicate"))
        n_warnings++;
}

static ASS_Track *read_track(ASS_Library *lib, const char *headers)
{
    char buf[1024];
    int len = snprintf(buf, sizeof(buf), "[Script Info]\nScriptType: v4.00+\n%s\n"
                       "[Events]\nFormat: Layer, Start, End, Style, Text\n", headers);
    n_warnings = 0;
    ASS_Track *track = ass_read_memory(lib, buf, len, NULL);
    CHECK(track);
    return track;
}

static void check(ASS_Library *lib, const char *headers, int primaries,
                  int transfer, int match, double white, double peak)
{
    ASS_Track *track = read_track(lib, headers);
    if (!track)
        return;
    if ((int) track->ColorPrimaries != primaries || (int) track->TransferFunction != transfer ||
            (int) track->ColorMatch != match || track->ReferenceWhite != white ||
            track->PeakLuminance != peak) {
        printf("'%s': got %d, %d, %d, %g, %g\n", headers, (int) track->ColorPrimaries,
               (int) track->TransferFunction, (int) track->ColorMatch, track->ReferenceWhite,
               track->PeakLuminance);
        failures++;
    }
    CHECK(track->YCbCrMatrix == YCBCR_DEFAULT);
    CHECK(!n_warnings);
    ass_free_track(track);
}

int main(void)
{
    ASS_Library *lib = ass_library_init();
    if (!lib)
        return 1;
    ass_set_message_cb(lib, msg_callback, NULL);

    ASS_Track *track = ass_new_track(lib);
    CHECK(track && !track->ColorPrimaries && !track->TransferFunction &&
          !track->ColorMatch && !track->ReferenceWhite && !track->PeakLuminance);
    if (track)
        ass_free_track(track);
    check(lib, "", 0, 0, 0, 0, 0);
    check(lib, "Color Primaries:\nTransfer Function:  \nColor Match:\t\nReference White:\n"
          "Peak Luminance: ", 0, 0, 0, 0, 0);
    check(lib, "Color Primaries: BT.2020\nTransfer Function: PQ\nColor Match: Video\nReference White: 203\n"
          "Peak Luminance: 4000",
          ASS_PRIMARIES_BT2020, ASS_TRANSFER_PQ, ASS_COLOR_MATCH_VIDEO, 203, 4000);
    check(lib, "Color Primaries:display p3 \nTransfer Function:\t hlg\t\nColor Match:GENERIC\nReference White:100.5 ",
          ASS_PRIMARIES_DISPLAY_P3, ASS_TRANSFER_HLG, ASS_COLOR_MATCH_GENERIC, 100.5, 0);

    static const struct {
        const char *name;
        int value;
    } primaries[] = {
        { "BT.709", ASS_PRIMARIES_BT709 }, { "BT.2020", ASS_PRIMARIES_BT2020 },
        { "Display P3", ASS_PRIMARIES_DISPLAY_P3 }, { "BT.601-525", ASS_PRIMARIES_BT601_525 },
        { "BT.601-625", ASS_PRIMARIES_BT601_625 },
        { "BT.601", ASS_PRIMARIES_UNKNOWN }, { "BT.70", ASS_PRIMARIES_UNKNOWN },
        { "BT.7099", ASS_PRIMARIES_UNKNOWN }, { "709", ASS_PRIMARIES_UNKNOWN },
        { "BT.709 BT.2020", ASS_PRIMARIES_UNKNOWN },
    }, transfers[] = {
        { "SDR", ASS_TRANSFER_SDR }, { "BT.1886", ASS_TRANSFER_BT1886 },
        { "sRGB", ASS_TRANSFER_SRGB }, { "PQ", ASS_TRANSFER_PQ },
        { "HLG", ASS_TRANSFER_HLG }, { "Linear", ASS_TRANSFER_LINEAR },
        { "HDR", ASS_TRANSFER_UNKNOWN }, { "P", ASS_TRANSFER_UNKNOWN },
        { "PQ10", ASS_TRANSFER_UNKNOWN },
    }, matches[] = {
        { "Video", ASS_COLOR_MATCH_VIDEO }, { "Generic", ASS_COLOR_MATCH_GENERIC },
        { "None", ASS_COLOR_MATCH_UNKNOWN },
    };
    static const struct {
        const char *text;
        double value;
    } luminances[] = {
        { "1", 1 }, { "0.5", 0.5 }, { "10000", 10000 }, { "1e3", 1000 }, { "+80", 80 },
        { "0", 0 }, { "-0", 0 }, { "-203", 0 }, { "10000.1", 0 }, { "1e999", 0 },
        { "1e-999", 0 }, { "nan", 0 }, { "NaN", 0 }, { "inf", 0 }, { "-inf", 0 },
        { "infinity", 0 }, { "203 nits", 0 }, { "203,5", 0 }, { "abc", 0 }, { "-", 0 }, { ".", 0 },
    };
    char buf[128];
    for (size_t i = 0; i < sizeof(primaries) / sizeof(primaries[0]); i++) {
        snprintf(buf, sizeof(buf), "Color Primaries: %s", primaries[i].name);
        check(lib, buf, primaries[i].value, 0, 0, 0, 0);
    }
    for (size_t i = 0; i < sizeof(transfers) / sizeof(transfers[0]); i++) {
        snprintf(buf, sizeof(buf), "Transfer Function: %s", transfers[i].name);
        check(lib, buf, 0, transfers[i].value, 0, 0, 0);
    }
    for (size_t i = 0; i < sizeof(matches) / sizeof(matches[0]); i++) {
        snprintf(buf, sizeof(buf), "Color Match: %s", matches[i].name);
        check(lib, buf, 0, 0, matches[i].value, 0, 0);
    }
    for (size_t i = 0; i < sizeof(luminances) / sizeof(luminances[0]); i++) {
        snprintf(buf, sizeof(buf), "Reference White: %s", luminances[i].text);
        check(lib, buf, 0, 0, 0, luminances[i].value, 0);
        snprintf(buf, sizeof(buf), "Peak Luminance: %s", luminances[i].text);
        check(lib, buf, 0, 0, 0, 0, luminances[i].value);
    }

    // The last one wins, even if it's invalid. Doesn't affect the matrix.
    track = read_track(lib, "YCbCr Matrix: TV.709\nTransfer Function: PQ\nTransfer Function: HLG\n"
                       "Reference White: 203\nReference White: x\n"
                       "Peak Luminance: -1\nPeak Luminance: 600");
    if (track) {
        CHECK(track->YCbCrMatrix == YCBCR_BT709_TV);
        CHECK(track->TransferFunction == ASS_TRANSFER_HLG);
        CHECK(!track->ReferenceWhite);
        CHECK(track->PeakLuminance == 600);
        CHECK(n_warnings == 3);
        ass_free_track(track);
    }

    // Overrides set by the application
    char overrides[5][32] = {
        "Color Primaries=BT.2020", "Transfer Function=PQ", "Color Match=Video", "Reference White=100",
        "peak luminance=2000",
    };
    char *list[] = { overrides[0], overrides[1], overrides[2], overrides[3], overrides[4], NULL };
    ass_set_style_overrides(lib, list);
    track = read_track(lib, "Transfer Function: HLG");
    if (track) {
        ass_process_force_style(track);
        CHECK(track->ColorPrimaries == ASS_PRIMARIES_BT2020);
        CHECK(track->TransferFunction == ASS_TRANSFER_PQ);
        CHECK(track->ColorMatch == ASS_COLOR_MATCH_VIDEO);
        CHECK(track->ReferenceWhite == 100);
        CHECK(track->PeakLuminance == 2000);
        ass_free_track(track);
    }

    ass_library_done(lib);
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("All checks passed\n");
    return 0;
}
