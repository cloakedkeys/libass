/*
 * Copyright (C) 2006 Evgeniy Stepanov <eugeni.stepanov@gmail.com>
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

#ifndef LIBASS_PRIV_H
#define LIBASS_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#include "ass_shaper.h"

typedef enum {
    PST_UNKNOWN = 0,
    PST_INFO,
    PST_STYLES,
    PST_EVENTS,
    PST_FONTS
} ParserState;

typedef enum {
    SINFO_LANGUAGE     = 1 << 0,
    SINFO_PLAYRESX     = 1 << 1,
    SINFO_PLAYRESY     = 1 << 2,
    SINFO_TIMER        = 1 << 3,
    SINFO_WRAPSTYLE    = 1 << 4,
    SINFO_SCALEDBORDER = 1 << 5,
    SINFO_COLOURMATRIX = 1 << 6,
    SINFO_KERNING      = 1 << 7,
    SINFO_SCRIPTTYPE   = 1 << 8,
    SINFO_LAYOUTRESX   = 1 << 9,
    SINFO_LAYOUTRESY   = 1 << 10,
    SINFO_PRIMARIES    = 1 << 11,
    SINFO_TRANSFER     = 1 << 12,
    SINFO_COLORMATCH   = 1 << 13,
    // for legacy detection
    GENBY_FFMPEG       = 1 << 14,
    SINFO_REFWHITE     = 1 << 15,
    SINFO_PEAK         = 1 << 16
    // max 32 enumerators
} ScriptInfo;

// Colors of a style with 16 bits per component, in the order used for colors:
// primary, secondary, outline, back
typedef struct {
    bool set[4];
    uint16_t rgb[4][3];
    uint32_t color[4];  // fallback of the style, to detect if it was changed
} StyleColors16;

// Everything about a style which isn't in ASS_Style, as that can't be extended
typedef struct {
    StyleColors16 colors;
    bool has_role;
    ASS_RegionRole role;    // only valid if has_role is set
    const char *group;      // one of the groups of the track, or NULL
} StyleExtra;

// Names of headers like "Style Role". The first ones are colors, in the same
// order as in StyleColors16.
typedef enum {
    STYLE_HEADER_ROLE = 4,
    STYLE_HEADER_GROUP,
    N_STYLE_HEADERS
} StyleHeaderType;

// A style listed in such a header, which usually is defined later
typedef struct {
    char *style;
    StyleHeaderType type;
    bool found;             // whether there is any style with this name
    union {
        uint16_t rgb[3];
        ASS_RegionRole role;
        const char *group;  // same as in StyleExtra
    } value;
} StyleHeader;

struct parser_priv {
    ParserState state;
    char *fontname;
    char *fontdata;
    size_t fontdata_size;
    size_t fontdata_used;

    // contains bitmap of ReadOrder IDs of all read events
    uint32_t *read_order_bitmap;
    int read_order_elems; // size in uint32_t units of read_order_bitmap
    int check_readorder;

    // tracks [Script Info] headers set by the script
    uint32_t header_flags;

    uint32_t feature_flags;

    // for the first n_style_extras styles, only allocated if any of them uses it
    StyleExtra *style_extras;
    int n_style_extras;

    // in the order of the script, later ones replace earlier ones
    StyleHeader *style_headers;
    size_t n_style_headers;     // amount used
    size_t max_style_headers;   // amount allocated
    size_t n_checked_style_headers; // how many have been checked for typos
    bool warned_style_headers;  // report only once that there are too many

    // Names of groups in the script, except for the default ones. They aren't
    // freed before the track, as applications can keep them.
    char **groups;
    int n_groups;

    // Names of groups which aren't displayed, not necessarily in the script
    char **hidden_groups;
    size_t n_hidden_groups;

    bool warned_color_tag;  // report invalid tags only once, not for each frame

    long long prune_delay;
    long long prune_next_ts;
};

#endif /* LIBASS_PRIV_H */
