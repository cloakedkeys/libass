/*
 * Copyright (C) 2006 Evgeniy Stepanov <eugeni.stepanov@gmail.com>
 * Copyright (C) 2011 Grigori Goronzy <greg@chown.ath.cx>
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

#ifndef LIBASS_ASS_H
#define LIBASS_ASS_H

#include <stdio.h>
#include <stdarg.h>
#include "ass_types.h"

#define LIBASS_VERSION 0x01705008

#ifdef __cplusplus
extern "C" {
#endif

#if (defined(__GNUC__) && ((__GNUC__ > 3) || (__GNUC__ == 3 && __GNUC_MINOR__ >= 1))) || defined(__clang__)
    #if __GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 5) || defined(__clang__)
        #define ASS_DEPRECATED(msg) __attribute__((deprecated(msg)))
    #else
        #define ASS_DEPRECATED(msg) __attribute__((deprecated))
    #endif
    #if __GNUC__ > 5 || defined(__clang__)
        #define ASS_DEPRECATED_ENUM(msg) __attribute__((deprecated(msg)))
    #else
        #define ASS_DEPRECATED_ENUM(msg)
    #endif
#elif defined(_MSC_VER)
    #define ASS_DEPRECATED(msg) __declspec(deprecated(msg))
    #define ASS_DEPRECATED_ENUM(msg)
#else
    #define ASS_DEPRECATED(msg)
    #define ASS_DEPRECATED_ENUM(msg)
#endif


/*
 * A linked list of images produced by an ass renderer.
 *
 * These images have to be rendered in-order for the correct screen
 * composition.  The libass renderer clips these bitmaps to the frame size.
 * w/h can be zero, in this case the bitmap should not be rendered at all.
 * The last bitmap row is not guaranteed to be padded up to stride size,
 * e.g. in the worst case a bitmap has the size stride * (h - 1) + w.
 */
typedef struct ass_image {
    int w, h;                   // Bitmap width/height
    int stride;                 // Bitmap stride
    unsigned char *bitmap;      // 1-byte-per-pixel alpha buffer
                                // Note: the last row may not be padded to
                                // bitmap stride!
                                // The guaranteed allocated size is
                                // `(stride * (h - 1)) + w`, and bytes past
                                // the width in each line may be uninitialized.
    uint32_t color;             // Bitmap color and alpha, RGBA
                                // For full VSFilter compatibility, the value
                                // must be transformed as described in
                                // ass_types.h for ASS_YCbCrMatrix
    int dst_x, dst_y;           // Bitmap placement inside the video frame

    struct ass_image *next;   // Next image, or NULL

    enum {
        IMAGE_TYPE_CHARACTER,
        IMAGE_TYPE_OUTLINE,
        IMAGE_TYPE_SHADOW
    } type;

    // New fields can be added here in new ABI-compatible library releases.
} ASS_Image;

/*
 * Pixel formats for ASS_Compositor. Components are listed in memory order.
 */
typedef enum {
    ASS_PIXFMT_RGBA8,   // 8 bits per component: R, G, B, A
    ASS_PIXFMT_BGRA8,   // 8 bits per component: B, G, R, A
    ASS_PIXFMT_RGBA16,  // native-endian uint16_t per component: R, G, B, A
    // New enum values can be added here in new ABI-compatible library releases.
} ASS_PixelFormat;

/*
 * Where a color passed to the function set with
 * ass_compositor_set_color_func() comes from.
 */
typedef enum {
    /**
     * Color from the ASS file. Needs to be transformed as described in
     * ass_types.h for ASS_YCbCrMatrix for full VSFilter compatibility.
     */
    ASS_COLOR_SCRIPT,

    /**
     * Inherent color of a font, always sRGB. Not affected by ASS_YCbCrMatrix.
     * See ASS_FEATURE_COLOR_GLYPHS. As the function isn't called for each
     * pixel, results are interpolated between a limited number of colors.
     */
    ASS_COLOR_FONT,

    // New enum values can be added here in new ABI-compatible library releases.
} ASS_ColorSource;

/*
 * What a part of a frame is used for. The first of these which applies is used:
 *  - The text of the event starts with exactly "{dialogue}" or "{ts}", which
 *    are comments for all other renderers. Only a group can be in front of it,
 *    see ass_track_get_group(). If the text starts with a reference to extra
 *    data as written by Aegisub, e.g. "{=1}" or "{=1=23}", then whatever comes
 *    after it counts as the start. This is only possible once, and not after a
 *    group or role.
 *  - The style of the event has a role, because it's listed in a header of
 *    [Script Info] like "Style Role: Typesetting=Sign,Sign Small".
 *  - Events with explicit positions, clips, drawings or scrolling effects are
 *    typesetting, and all others are dialogue.
 * Selective style overrides also depend on the role, but the layout doesn't.
 */
typedef enum {
    /**
     * Text which isn't part of the picture. For HDR video, it should be treated
     * like a user interface, i.e. as SDR with constant brightness.
     */
    ASS_ROLE_DIALOGUE = 0,

    /**
     * Signs and the like, which should look as if they were part of the video.
     */
    ASS_ROLE_TYPESETTING,

    // New enum values can be added here in new ABI-compatible library releases.
} ASS_RegionRole;

/*
 * Part of a frame produced by ASS_Compositor.
 *
 * Colors are premultiplied, i.e. never larger than alpha. Alpha is 0 for
 * transparent and the maximum value for opaque pixels, unlike in ASS_Image.
 * Regions have to be drawn in-order like this, with alpha from 0 to 1:
 *     result = region + background * (1 - region_alpha)
 * Regions can overlap. They are clipped to the frame size, and w/h are never zero.
 *
 * All sizes and positions are in pixels of the frame. The only exception are roles
 * with their own size, see ass_compositor_set_role_size().
 */
typedef struct ass_region {
    int w, h;                       // Region width/height in pixels
    int stride;                     // Distance between rows in bytes,
                                    // always a multiple of the pixel size
    const void *bitmap;             // Pixels in the format given below,
                                    // aligned to at least the pixel size
    int dst_x, dst_y;               // Placement inside the video frame
    uint64_t id;                    // Regions of the same compositor with
                                    // equal ids have equal size and pixels,
                                    // even if they are from different frames.
                                    // Never 0.

    const struct ass_region *next;  // Next region, or NULL

    ASS_RegionRole role;            // Same for everything in this region. Only
                                    // frames with an absurd number of layers
                                    // alternating between roles are an exception:
                                    // the last region then contains the rest.

    ASS_PixelFormat format;         // Same as the one of the frame, except for
                                    // roles with their own format, see
                                    // ass_compositor_set_role_format().
                                    // Available since LIBASS_VERSION 0x01705007.

    // New fields can be added here in new ABI-compatible library releases.
} ASS_Region;

/*
 * Reference-counted frame produced by ASS_Compositor.
 */
typedef struct ass_frame {
    ASS_PixelFormat format;         // The one passed to ass_compositor_new()
    const ASS_Region *regions;      // NULL if there is nothing to draw

    // New fields can be added here in new ABI-compatible library releases.
} ASS_Frame;

/*
 * Hinting type. (see ass_set_hinting below)
 *
 * Setting hinting to anything but ASS_HINTING_NONE will put libass in a mode
 * that reduces compatibility with vsfilter and many ASS scripts. The main
 * problem is that hinting conflicts with smooth scaling, which precludes
 * animations and precise positioning.
 *
 * In other words, enabling hinting might break some scripts severely.
 *
 * FreeType's native hinter is still buggy sometimes and it is recommended
 * to use the light autohinter, ASS_HINTING_LIGHT, instead.  For best
 * compatibility with problematic fonts, disable hinting.
 */
typedef enum {
    ASS_HINTING_NONE = 0,
    ASS_HINTING_LIGHT,
    ASS_HINTING_NORMAL,
    ASS_HINTING_NATIVE
} ASS_Hinting;

/**
 * \brief Text shaping levels.
 *
 * SIMPLE is a fast, font-agnostic shaper that can do only substitutions.
 * COMPLEX is a slower shaper using OpenType for substitutions and positioning.
 *
 * libass uses the best shaper available by default.
 */
typedef enum {
    ASS_SHAPING_SIMPLE = 0,
    ASS_SHAPING_COMPLEX
} ASS_ShapingLevel;

/**
 * \brief Style override options. See
 * ass_set_selective_style_override_enabled() for details.
 * What dialogue events are is described above ASS_RegionRole.
 */
typedef enum {
    /**
     * Default mode (with no other bits set). All selective override features
     * as well as the style set with ass_set_selective_style_override() are
     * disabled, but traditional overrides like ass_set_font_scale() are
     * applied unconditionally.
     */
    ASS_OVERRIDE_DEFAULT = 0,
    /**
     * Apply the style as set with ass_set_selective_style_override() on events
     * which look like dialogue. Other style overrides are also applied this
     * way, except ass_set_font_scale(). How ass_set_font_scale() is applied
     * depends on the ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE flag.
     *
     * This is equivalent to setting all of the following bits:
     *
     * ASS_OVERRIDE_BIT_FONT_NAME
     * ASS_OVERRIDE_BIT_FONT_SIZE_FIELDS
     * ASS_OVERRIDE_BIT_COLORS
     * ASS_OVERRIDE_BIT_BORDER
     * ASS_OVERRIDE_BIT_ATTRIBUTES
     */
    ASS_OVERRIDE_BIT_STYLE = 1 << 0,
    /**
     * Apply ass_set_font_scale() only on events which look like dialogue.
     * If not set, the font scale is applied to all events. (The behavior and
     * name of this flag are unintuitive, but exist for compatibility)
     */
    ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE = 1 << 1,
    /**
     * Old alias for ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE. Deprecated. Do not use.
     */
    ASS_OVERRIDE_BIT_FONT_SIZE ASS_DEPRECATED_ENUM("replaced by ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE") = 1 << 1,
    /**
     * On dialogue events override: FontSize, Spacing, ScaleX, ScaleY
     */
    ASS_OVERRIDE_BIT_FONT_SIZE_FIELDS = 1 << 2,
    /**
     * On dialogue events override: FontName, treat_fontname_as_pattern
     */
    ASS_OVERRIDE_BIT_FONT_NAME = 1 << 3,
    /**
     * On dialogue events override: PrimaryColour, SecondaryColour, OutlineColour, BackColour
     */
    ASS_OVERRIDE_BIT_COLORS = 1 << 4,
    /**
     * On dialogue events override: Bold, Italic, Underline, StrikeOut
     */
    ASS_OVERRIDE_BIT_ATTRIBUTES = 1 << 5,
    /**
     * On dialogue events override: BorderStyle, Outline, Shadow
     */
    ASS_OVERRIDE_BIT_BORDER = 1 << 6,
    /**
     * On dialogue events override: Alignment
     * Not applied to events with explicit positions, clips, drawings or scrolling
     * effects, even if they are marked as dialogue.
     */
    ASS_OVERRIDE_BIT_ALIGNMENT = 1 << 7,
    /**
     * On dialogue events override: MarginL, MarginR, MarginV
     * Has the same exceptions as ASS_OVERRIDE_BIT_ALIGNMENT.
     */
    ASS_OVERRIDE_BIT_MARGINS = 1 << 8,
    /**
     * Replace all fields of all styles with the one provided
     * with ass_set_selective_style_override(). This doesn't affect typesetting,
     * and has the same exceptions as ASS_OVERRIDE_BIT_ALIGNMENT and
     * ASS_OVERRIDE_BIT_MARGINS for these fields.
     * Does not apply ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE.
     * Add ASS_OVERRIDE_BIT_FONT_SIZE_FIELDS and ASS_OVERRIDE_BIT_BORDER if
     * you want FontSize, Spacing, Outline, Shadow to be scaled to the script
     * resolution given by the ASS_Track.
     */
    ASS_OVERRIDE_FULL_STYLE = 1 << 9,
    /**
     * On dialogue events override: Justify
     */
    ASS_OVERRIDE_BIT_JUSTIFY = 1 << 10,
    /**
     * On dialogue events override: Blur
     */
    ASS_OVERRIDE_BIT_BLUR = 1 << 11,
    // New enum values can be added here in new ABI-compatible library releases.
} ASS_OverrideBits;

/**
 * \brief Return the version of library. This returns the value LIBASS_VERSION
 * was set to when the library was compiled.
 * \return library version
 */
int ass_library_version(void);

/**
 * \brief Default Font provider to load fonts in libass' database
 *
 * NONE don't use any default font provider for font lookup
 * AUTODETECT use the first available font provider
 * CORETEXT force a CoreText based font provider (OS X only)
 * DIRECTWRITE force a DirectWrite based font provider (Microsoft Win32 only)
 * FONTCONFIG force a Fontconfig based font provider
 *
 * libass uses the best shaper available by default.
 */
typedef enum {
    ASS_FONTPROVIDER_NONE       = 0,
    ASS_FONTPROVIDER_AUTODETECT = 1,
    ASS_FONTPROVIDER_CORETEXT,
    ASS_FONTPROVIDER_FONTCONFIG,
    ASS_FONTPROVIDER_DIRECTWRITE,
} ASS_DefaultFontProvider;

typedef enum {
    /**
     * Enable libass extensions that would display ASS subtitles incorrectly.
     * These may be useful for applications, which use libass as renderer for
     * subtitles converted from another format, or which use libass for other
     * purposes that do not involve actual ASS subtitles authored for
     * distribution.
     */
    ASS_FEATURE_INCOMPATIBLE_EXTENSIONS,

    /**
     * Match bracket pairs in bidirectional text according to the revised
     * Unicode Bidirectional Algorithm introduced in Unicode 6.3.
     * This is incompatible with VSFilter and disabled by default.
     *
     * (Directional isolates, also introduced in Unicode 6.3,
     * are unconditionally processed when FriBidi is new enough.)
     *
     * This feature may be unavailable at runtime (ass_track_set_feature
     * may return -1) if libass was compiled against old FriBidi.
     */
    ASS_FEATURE_BIDI_BRACKETS,

    /**
     * When this feature is disabled, text is split into VSFilter-compatible
     * segments and text in each segment is processed in isolation.
     * Notably, this includes running the Unicode Bidirectional
     * Algorithm and shaping the text within each run separately.
     * The individual runs are then laid out left-to-right,
     * even if they contain right-to-left text.
     *
     * When this feature is enabled, each event's text is processed as a whole
     * (as far as possible). In particular, the Unicode Bidirectional
     * Algorithm is run on the whole text, and text is shaped across
     * override tags.
     *
     * This is incompatible with VSFilter and disabled by default.
     *
     * libass extensions to ASS such as Encoding -1 can cause individual
     * events to be always processed as if this feature is enabled.
     */
    ASS_FEATURE_WHOLE_TEXT_LAYOUT,

    /**
     * Break lines according to the Unicode Line Breaking Algorithm.
     * If the track language is set, some additional language-specific tweaks
     * may be applied. Setting this enables more breaking opportunities
     * compared to classic ASS. However, it is still possible for long words
     * without breaking opportunities to cause overfull lines.
     * This is incompatible with VSFilter and disabled by default.
     *
     * This feature may be unavailable at runtime if
     * libass was compiled without libunibreak support.
     */
    ASS_FEATURE_WRAP_UNICODE,

    /**
     * Use inherent colors of glyphs, most notably of emoji. Supported are
     * fonts with color bitmaps (CBDT or sbix) and with COLR tables.
     *
     * Colors are only rendered by ASS_Compositor. The images returned by
     * ass_render_frame() contain the shapes of these glyphs instead, using
     * the color of the text. The layout is the same in both cases.
     *
     * Inherent colors of a glyph replace the RGB part of PrimaryColour and
     * SecondaryColour, including any changes to those, e.g. by \1c.
     * Everything else applies as usual: in particular alpha and fades affect
     * the glyph as a whole, and outlines and shadows follow the glyph's shape
     * and use OutlineColour and BackColour.
     *
     * Emoji are taken from such fonts by default, unless a font requested
     * by name contains them. Symbols which Unicode doesn't treat as emoji by
     * default, e.g. U+2764, look the same as without this feature unless the
     * requested font has colors for them, or no other font contains them.
     * If a character is followed by U+FE0F (or U+FE0E), a glyph with (or
     * without) colors is preferred in any case.
     *
     * This is incompatible with VSFilter and disabled by default. It can be
     * changed between any two frames, e.g. once a line with emoji arrives.
     *
     * COLR requires HarfBuzz 7.0 or newer. If FreeType was compiled without
     * support for PNG, glyphs consisting of bitmaps are missing.
     */
    ASS_FEATURE_COLOR_GLYPHS,

    // New enum values can be added here in new ABI-compatible library releases.
} ASS_Feature;

/**
 * \brief Initialize the library.
 * \return library handle or NULL if failed
 */
ASS_Library *ass_library_init(void);

/**
 * \brief Finalize the library
 * \param priv library handle
 */
void ass_library_done(ASS_Library *priv);

/**
 * \brief Set additional fonts directory.
 * Optional directory that will be scanned for fonts.  The fonts
 * found are used for font lookup.
 * NOTE: A valid font directory is not needed to support embedded fonts.
 * On Microsoft Windows, when using WIN32-APIs, fonts_dir must be in either
 * UTF-8 mixed with lone or paired UTF-16 surrogates encoded like in CESU-8
 * or the encoding accepted by fopen with the former taking precedence
 * if both versions are valid and exist.
 * On all other systems there is no need for special considerations like that.
 *
 * \param priv library handle
 * \param fonts_dir directory with additional fonts
 */
void ass_set_fonts_dir(ASS_Library *priv, const char *fonts_dir);

/**
 * \brief Whether fonts should be extracted from track data.
 * \param priv library handle
 * \param extract whether to extract fonts
 */
void ass_set_extract_fonts(ASS_Library *priv, int extract);

/**
 * \brief Register style overrides with a library instance.
 * The overrides should have the form [Style.]Param=Value, e.g.
 *   SomeStyle.Font=Arial
 *   ScaledBorderAndShadow=yes
 *
 * \param priv library handle
 * \param list NULL-terminated list of strings,
 *             copied and never modified by libass
 */
#ifdef __cplusplus
void ass_set_style_overrides(ASS_Library *priv, const char *const *list);
#else
void ass_set_style_overrides(ASS_Library *priv, char **list);
#endif

/**
 * \brief Explicitly process style overrides for a track.
 * \param track track handle
 */
void ass_process_force_style(ASS_Track *track);

/**
 * \brief Register a callback for debug/info messages.
 * If a callback is registered, it is called for every message emitted by
 * libass.  The callback receives a format string and a list of arguments,
 * to be used for the printf family of functions. Additionally, a log level
 * from 0 (FATAL errors) to 7 (verbose DEBUG) is passed.  Usually, level 5
 * should be used by applications.
 * If no callback is set, all messages level < 5 are printed to stderr,
 * prefixed with [ass].
 *
 * \param priv library handle
 * \param msg_cb pointer to callback function
 * \param data additional data, will be passed to callback
 */
void ass_set_message_cb(ASS_Library *priv, void (*msg_cb)
                        (int level, const char *fmt, va_list args, void *data),
                        void *data);

/**
 * \brief Initialize the renderer.
 * \param priv library handle
 * \return renderer handle or NULL if failed
 *
 * NOTE: before rendering starts the renderer should also be
 *       configured with at least ass_set_storage_size(),
 *       ass_set_frame_size() and ass_set_fonts();
 *       see respective docs.
 */
ASS_Renderer *ass_renderer_init(ASS_Library *);

/**
 * \brief Finalize the renderer.
 * \param priv renderer handle
 */
void ass_renderer_done(ASS_Renderer *priv);

/**
 * \brief Set the frame size in pixels, including margins.
 * The renderer will never return images that are outside of the frame area.
 * The value set with this function can influence the pixel aspect ratio used
 * for rendering.
 * If after compensating for configured margins the frame size
 * is not an isotropically scaled version of the video display size,
 * you may have to use ass_set_pixel_aspect().
 * @see ass_set_pixel_aspect()
 * @see ass_set_margins()
 * \param priv renderer handle
 * \param w width
 * \param h height
 *
 * NOTE: frame size must be configured before an ASS_Renderer can be used.
 */
void ass_set_frame_size(ASS_Renderer *priv, int w, int h);

/**
 * \brief Set the source image size in pixels.
 * This affects some ASS tags like e.g. 3D transforms and
 * is used to calculate the source aspect ratio and blur scale.
 * If subtitles specify valid LayoutRes* headers, those will take precedence.
 * The source image size can be reset to default by setting w and h to 0.
 * The value set with this function can influence the pixel aspect ratio used
 * for rendering.
 * The values must be the actual storage size of the video stream,
 * without any anamorphic de-squeeze applied.
 * @see ass_set_pixel_aspect()
 * \param priv renderer handle
 * \param w width
 * \param h height
 *
 * NOTE: storage size must be configured to get correct results,
 *       otherwise libass is forced to make a fallible guess.
 */
void ass_set_storage_size(ASS_Renderer *priv, int w, int h);

/**
 * \brief Set shaping level. This is merely a hint, the renderer will use
 * whatever is available if the request cannot be fulfilled.
 * \param level shaping level
 */
void ass_set_shaper(ASS_Renderer *priv, ASS_ShapingLevel level);

/**
 * \brief Set frame margins.  These values may be negative if pan-and-scan
 * is used. The margins are in pixels. Each value specifies the distance from
 * the video rectangle to the renderer frame. If a given margin value is
 * positive, there will be free space between renderer frame and video area.
 * If a given margin value is negative, the frame is inside the video, i.e.
 * the video has been cropped.
 *
 * The renderer will try to keep subtitles inside the frame area. If possible,
 * text is layout so that it is inside the cropped area. Subtitle events
 * that can't be moved are cropped against the frame area.
 *
 * ass_set_use_margins() can be used to allow libass to render subtitles into
 * the empty areas if margins are positive, i.e. the video area is smaller than
 * the frame. (Traditionally, this has been used to show subtitles in
 * the bottom "black bar" between video bottom screen border when playing 16:9
 * video on a 4:3 screen.)
 *
 * \param priv renderer handle
 * \param t top margin
 * \param b bottom margin
 * \param l left margin
 * \param r right margin
 */
void ass_set_margins(ASS_Renderer *priv, int t, int b, int l, int r);

/**
 * \brief Whether margins should be used for placing regular events.
 * \param priv renderer handle
 * \param use whether to use the margins
 */
void ass_set_use_margins(ASS_Renderer *priv, int use);

/**
 * \brief Set pixel aspect ratio correction.
 * This is the ratio of pixel width to pixel height.
 *
 * Generally, this is (d_w / d_h) / (s_w / s_h), where s_w and s_h is the
 * video storage size, and d_w and d_h is the video display size. (Display
 * and storage size can be different for anamorphic video, such as DVDs.)
 *
 * If the pixel aspect ratio is 0, or if the aspect ratio has never been set
 * by calling this function, libass will calculate a default pixel aspect ratio
 * out of values set with ass_set_frame_size() and ass_set_storage_size(). Note
 * that this default assumes the frame size after compensating for margins
 * corresponds to an isotropically scaled version of the video display size.
 * If the storage size has not been set, a pixel aspect ratio of 1 is assumed.
 *
 * If subtitles specify valid LayoutRes* headers, the API-configured
 * pixel aspect value is discarded in favour of one calculated out of the
 * headers and values set with ass_set_frame_size().
 *
 * \param priv renderer handle
 * \param par pixel aspect ratio (1.0 means square pixels, 0 means default)
 */
void ass_set_pixel_aspect(ASS_Renderer *priv, double par);

/**
 * \brief Set aspect ratio parameters.
 * This calls ass_set_pixel_aspect(priv, dar / sar).
 * @deprecated New code should use ass_set_pixel_aspect().
 * \param priv renderer handle
 * \param dar display aspect ratio (DAR), prescaled for output PAR
 * \param sar storage aspect ratio (SAR)
 */
ASS_DEPRECATED("use 'ass_set_pixel_aspect' instead")
void ass_set_aspect_ratio(ASS_Renderer *priv, double dar, double sar);

/**
 * \brief Set a fixed font scaling factor.
 * \param priv renderer handle
 * \param font_scale scaling factor, default is 1.0
 */
void ass_set_font_scale(ASS_Renderer *priv, double font_scale);

/**
 * \brief Set font hinting method.
 * \param priv renderer handle
 * \param ht hinting method
 */
void ass_set_hinting(ASS_Renderer *priv, ASS_Hinting ht);

/**
 * \brief Set line spacing. Will not be scaled with frame size.
 * \param priv renderer handle
 * \param line_spacing line spacing in pixels
 */
void ass_set_line_spacing(ASS_Renderer *priv, double line_spacing);

/**
 * \brief Set vertical line position.
 * \param priv renderer handle
 * \param line_position vertical line position of subtitles in percent
 * (0-100: 0 = on the bottom (default), 100 = on top)
 */
void ass_set_line_position(ASS_Renderer *priv, double line_position);

/**
 * \brief Get the list of available font providers. The output array
 * is allocated with malloc and can be released with free(). If an
 * allocation error occurs, size is set to (size_t)-1.
 * \param priv library handle
 * \param providers output, list of default providers (malloc'ed array)
 * \param size output, number of providers
 * \return list of available font providers (user owns the returned array)
 */
void ass_get_available_font_providers(ASS_Library *priv,
                                      ASS_DefaultFontProvider **providers,
                                      size_t *size);

/**
 * \brief Set font lookup defaults.
 * \param default_font path to default font to use. Must be supplied if
 * all system fontproviders are disabled or unavailable.
 * \param default_family fallback font family, or NULL
 * \param dfp which font provider to use (one of ASS_DefaultFontProvider). In
 * older libass version, this could be 0 or 1, where 1 enabled fontconfig.
 * Newer releases also accept 0 (ASS_FONTPROVIDER_NONE) and 1
 * (ASS_FONTPROVIDER_AUTODETECT), which is almost backward-compatible.
 * If the requested fontprovider does not exist or fails to initialize, the
 * behavior is the same as when ASS_FONTPROVIDER_NONE was passed.
 * \param config path to fontconfig configuration file, or NULL.  Only relevant
 * if fontconfig is used. The encoding must match the one accepted by fontconfig.
 * \param update whether fontconfig cache should be built/updated now.  Only
 * relevant if fontconfig is used.
 *
 * NOTE: font lookup must be configured before an ASS_Renderer can be used.
 */
void ass_set_fonts(ASS_Renderer *priv, const char *default_font,
                   const char *default_family, int dfp,
                   const char *config, int update);

/**
 * \brief Set selective style override mode.
 * If enabled, the renderer attempts to override the ASS script's styling of
 * normal subtitles, without affecting typesetting. If an event is dialogue
 * (see ASS_RegionRole), parts of the font style are copied from the user style
 * set with ass_set_selective_style_override().
 * Warning: unless the script declares the role of events or styles, the
 *          heuristic used for deciding when to override the style is rather
 *          rough, and enabling this option can lead to incorrectly rendered
 *          subtitles. Since the ASS format doesn't have any support for
 *          allowing end-users to customize subtitle styling, this feature can
 *          only be implemented on "best effort" basis, and has to rely on
 *          heuristics that can easily break.
 * \param priv renderer handle
 * \param bits bit mask comprised of ASS_OverrideBits values.
 */
void ass_set_selective_style_override_enabled(ASS_Renderer *priv, int bits);

/**
 * \brief Set style for selective style override.
 * See ass_set_selective_style_override_enabled().
 * \param style style settings to use if override is enabled. Applications
 * should initialize it with {0} before setting fields. Strings will be copied
 * by the function.
 */
void ass_set_selective_style_override(ASS_Renderer *priv, ASS_Style *style);

/**
 * \brief Convert typesetting for HDR to SDR.
 * The colors of such scripts are meant for PQ or HLG. Applications which don't
 * know that would display them much too dark and pale. If enabled,
 * ass_render_frame() converts them to sRGB, see ass_track_color_to_sdr().
 *
 * Nothing changes for dialogue, which is always SDR, and for scripts which don't
 * have "Transfer Function: PQ" or "HLG". "YCbCr Matrix" must not be applied to
 * scripts which have it.
 *
 * On video for HDR, this doesn't match the colors of the video. Use
 * ASS_Compositor for this, which always gets the original colors.
 * Available since LIBASS_VERSION 0x01705005.
 * \param priv renderer handle
 * \param enable 0 (default) or 1
 */
void ass_set_hdr_to_sdr(ASS_Renderer *priv, int enable);

/**
 * \brief Convert a color of typesetting for HDR to sRGB.
 * This is what ass_set_hdr_to_sdr() does. It can also be used in a function
 * for ass_compositor_set_color_func(), but only for colors with
 * ASS_ROLE_TYPESETTING and ASS_COLOR_SCRIPT. All others already are sRGB.
 *
 * Tone mapping is done according to ITU-R BT.2390, from "Peak Luminance"
 * (default: 1000 cd/m^2) to "Reference White" (default: 203 cd/m^2), which becomes
 * white. The default for "Color Primaries" is BT.2020. Colors outside of BT.709
 * are clipped.
 * Available since LIBASS_VERSION 0x01705005.
 * \param track track the color is from. Nothing changes if it's not for HDR
 * \param rgb R, G, B from 0 to 1, will be replaced
 */
void ass_track_color_to_sdr(const ASS_Track *track, float rgb[3]);

/**
 * \brief This is a stub and does nothing. Old documentation: Update/build font
 * cache.  This needs to be called if it was disabled when ass_set_fonts was set.
 *
 * \param priv renderer handle
 * \return success
 */
ASS_DEPRECATED("it does nothing")
int ass_fonts_update(ASS_Renderer *priv);

/**
 * \brief Set hard cache limits.  Do not set, or set to zero, for reasonable
 * defaults.
 *
 * \param priv renderer handle
 * \param glyph_max maximum number of cached glyphs
 * \param bitmap_max_size maximum bitmap cache size (in MB)
 */
void ass_set_cache_limits(ASS_Renderer *priv, int glyph_max,
                          int bitmap_max_size);

/**
 * \brief Render a frame, producing a list of ASS_Image.
 * \param priv renderer handle
 * \param track subtitle track
 * \param now video timestamp in milliseconds
 * \param detect_change compare to the previous call and set to 1
 * if positions may have changed, or set to 2 if content may have changed.
 */
ASS_Image *ass_render_frame(ASS_Renderer *priv, ASS_Track *track,
                            long long now, int *detect_change);

typedef struct ass_compositor ASS_Compositor;

/**
 * \brief Create a compositor, which renders frames like ass_render_frame(),
 * but blends the images into a small number of regions with multiple colors.
 * There can be several compositors using the same renderer, e.g. one for each
 * track. As they share its caches, they must not be used at the same time.
 * \param renderer renderer handle; must not be freed before the compositor
 * \param format format of the resulting frames
 * \return compositor, or NULL on failure, if the format is not supported,
 * or if renderer is NULL
 */
ASS_Compositor *ass_compositor_new(ASS_Renderer *renderer, ASS_PixelFormat format);

/**
 * \brief Free a compositor. This has to be done before calling
 * ass_renderer_done() for its renderer. Frames remain valid.
 * \param comp compositor or NULL
 */
void ass_compositor_free(ASS_Compositor *comp);

/**
 * \brief Set a function converting colors before they are blended.
 *
 * The function gets non-premultiplied R, G, B from 0 to 1 and replaces them.
 * Results are clamped to this range. It is called during
 * ass_compositor_render(), but not for each pixel, and must not call libass
 * functions using the same renderer.
 *
 * Blending is done with the converted values. For HDR typesetting (PQ or HLG)
 * and pre-color-management SDR blending, convert to the video's transfer
 * encoding and use ASS_PIXFMT_RGBA16 rather than linear light: because glyph
 * and blur masks are 8-bit, linear-light blending of bright HDR colors jumps
 * noticeably at alpha = 1/255 (e.g. 0 to 3.92 nits for a 1000-nit glow), and
 * 16-bit linear light at 10000 cd/m^2 loses precision in dark tones. If the
 * function returns linear values for SDR output, the frames contain linear
 * values too, must be drawn onto the video in linear light, and require
 * ASS_PIXFMT_RGBA16 (8 bits are not enough for linear values).
 * By default colors are left unchanged, which is what ASS files expect.
 *
 * The function also gets the role of the region the color is used in, and can
 * return values in a different color space for each role. For example, emoji in
 * typesetting for HDR video can be converted to PQ, but not those in dialogue.
 *
 * If the function starts to give different results, e.g. because the video
 * color space has changed, ass_compositor_set_color_func() must be called again.
 * \param comp compositor
 * \param convert conversion function, or NULL to leave colors unchanged
 * \param data pointer passed to the function
 */
void ass_compositor_set_color_func(ASS_Compositor *comp,
                                   void (*convert)(float rgb[3],
                                                   ASS_ColorSource source,
                                                   ASS_RegionRole role,
                                                   void *data),
                                   void *data);

/**
 * \brief Render everything with a role in another resolution.
 *
 * This is meant for typesetting, using the size of the video. Then, signs next
 * to each other don't have visible gaps because of edges between two pixels, and
 * rendering is faster if the video is smaller than the screen. The application
 * has to scale the regions together with the video.
 *
 * Regions with this role then use their own pixels for all sizes and positions:
 *  - (0, 0) is the top left corner of the video, i.e. of the frame without the
 *    margins set by ass_set_margins(). It always lies on a pixel boundary.
 *  - (w, h) is the bottom right corner of the video.
 *  - Positions in black bars are negative, or beyond w and h. As the frame can end
 *    within a pixel, regions can be larger than it by less than one pixel.
 * So with a video of video_w * video_h pixels on the screen, this is where to
 * draw a region:
 *     x = left_margin + dst_x * video_w / w, width = region_w * video_w / w
 *
 * The order of regions still includes all roles, and lines still avoid each
 * other. If there is an absurd number of layers alternating between roles, their
 * order can be wrong.
 *
 * Only this compositor is affected, but no others using the same renderer, and
 * not ass_render_frame(). The next frame reports changed content.
 * Available since LIBASS_VERSION 0x01705004.
 * \param comp compositor
 * \param role role to change
 * \param w, h size of the video in pixels, or both 0 for the same resolution as
 * everything else, which is the default
 * \return 0 if successful, or -1 without changing anything if the role is unknown,
 * or if the size is negative, too large, or only one of w and h is 0
 */
int ass_compositor_set_role_size(ASS_Compositor *comp, ASS_RegionRole role, int w, int h);

/**
 * \brief Use another format for everything with a role.
 *
 * For example, typesetting for HDR video needs ASS_PIXFMT_RGBA16, but 8 bits are
 * enough for dialogue in sRGB. Its regions then have half the size, which matters
 * if they are uploaded to a GPU in the resolution of a large screen.
 *
 * The format of each region is ASS_Region.format, while ASS_Frame.format stays the
 * same. To use the format of the frame again, pass the one the compositor was
 * created with.
 *
 * If there is an absurd number of layers alternating between roles with different
 * formats, their order can be wrong.
 *
 * Only this compositor is affected, but no others using the same renderer. The next
 * frame reports changed content.
 * Available since LIBASS_VERSION 0x01705007.
 * \param comp compositor
 * \param role role to change
 * \param format format of all regions with this role
 * \return 0 if successful, or -1 without changing anything if the role is unknown
 * or the format is not supported
 */
int ass_compositor_set_role_format(ASS_Compositor *comp, ASS_RegionRole role,
                                   ASS_PixelFormat format);

/**
 * \brief Render a frame.
 * \param comp compositor
 * \param track subtitle track
 * \param now video timestamp in milliseconds
 * \param detect_change compare to the last frame returned by this compositor
 * and set to 0 if they are identical, to 1 if only positions of regions have
 * changed, or to 2 if content may have changed. Can be NULL.
 * \return new reference to a frame, or NULL on failure.
 * It has to be released with ass_frame_unref().
 * If there is nothing to show, this is a frame without regions. This includes
 * margins which leave no space for the video. Failures are:
 *  - ass_set_frame_size() or ass_set_fonts() hasn't been called, or the size of
 *    the frame is invalid, e.g. 0
 *  - the track belongs to a different ASS_Library than the renderer
 *  - a size from ass_compositor_set_role_size() is too large with these margins
 *  - there isn't enough memory
 */
const ASS_Frame *ass_compositor_render(ASS_Compositor *comp, ASS_Track *track,
                                       long long now, int *detect_change);

/**
 * \brief Add a reference to a frame.
 * Frames never change and don't depend on any other object. References can be
 * added and released by any thread, even after the library has been freed.
 * \param frame frame or NULL
 * \return frame
 */
const ASS_Frame *ass_frame_ref(const ASS_Frame *frame);

/**
 * \brief Release a reference to a frame, and free it if it was the last one.
 * \param frame frame or NULL
 */
void ass_frame_unref(const ASS_Frame *frame);


/*
 * The following functions operate on track objects and do not need
 * an ass_renderer
 */

/**
 * \brief Allocate a new empty track object.
 * \param library handle
 * \return pointer to empty track or NULL on failure
 */
ASS_Track *ass_new_track(ASS_Library *);

/**
 * \brief Enable or disable certain features
 * This manages flags that control the behavior of the renderer and how certain
 * tags etc. within the track are interpreted. The defaults on a newly created
 * ASS_Track are such that rendering is compatible with traditional renderers
 * like VSFilter, and/or old versions of libass. Calling ass_process_data() or
 * ass_process_codec_private() may change some of these flags according to file
 * headers. (ass_process_chunk() will not change any of the flags.)
 * Additions to ASS_Feature are backward compatible to old libass releases (ABI
 * compatibility).
 * After rendering the first frame, changing features is no longer allowed. The
 * only exception is ASS_FEATURE_COLOR_GLYPHS.
 * \param track track
 * \param feature the specific feature to enable or disable
 * \param enable 0 for disable, any non-0 value for enable
 * \return 0 if feature set, -1 if feature is unknown
 */
int ass_track_set_feature(ASS_Track *track, ASS_Feature feature, int enable);

/**
 * \brief Get the groups of a track, to let users hide some of them.
 * Each event belongs to a single group. The first of these is used:
 *  - The one in the text of the event, if this starts with e.g. "{group:Songs}".
 *    Can be combined with "{dialogue}" or "{ts}" in any order. A reference to
 *    extra data is only possible in front of all of them, see ASS_RegionRole.
 *  - The one of its style, because of a header of [Script Info] like
 *    "Style Group: Songs=Opening,Ending".
 *  - "Dialogue" or "Signs", depending on the role (see ASS_RegionRole).
 * In names of groups, the case of ASCII letters doesn't matter.
 * Available since LIBASS_VERSION 0x01705002.
 * \param track track
 * \param index 0 is always "Dialogue" and 1 is always "Signs", even if the track
 * is empty. Those in the script follow in the order they were found in, up to a
 * limit of 256. New ones can be added by reading more events, but the index of
 * a group never changes.
 * \return name of the group, or NULL if track is NULL or index is negative or
 * too large. It's valid until the track is freed.
 */
const char *ass_track_get_group(const ASS_Track *track, int index);

/**
 * \brief Hide or show all events of a group.
 * The result is the same as if a track without these events was rendered. By
 * default, everything is shown.
 * This can be changed at any time, but not while the track is being rendered.
 * Positions of events avoiding each other are then determined again, like after
 * seeking. The next frame reports changes as usual.
 * Available since LIBASS_VERSION 0x01705002.
 * \param track track
 * \param name name of the group, doesn't have to be in the track (yet)
 * \param hidden whether to hide the group
 * \return 0 if successful, negative if track is NULL, the name is invalid (NULL,
 * empty, or containing '=', '\\' or '}') or if there isn't enough memory
 */
int ass_track_set_group_hidden(ASS_Track *track, const char *name, int hidden);

/**
 * \brief Check whether an event is hidden because of its group.
 * This is for applications which use the text or timing of events themselves.
 * Rendering and ass_step_sub() already skip hidden events. No renderer is needed.
 * Available since LIBASS_VERSION 0x01705003.
 * \param track track
 * \param eid index of the event in track->events
 * \return 1 if its group is hidden, otherwise 0. This is also returned if track
 * is NULL or there is no event with this index. An event without text is treated
 * like one with an empty text.
 */
int ass_track_is_event_hidden(const ASS_Track *track, int eid);

/**
 * \brief Get the role of an event, see ASS_RegionRole.
 * This is for applications which have to know it without rendering anything, e.g.
 * editors. It's the role the event is rendered with, or would be if it's hidden.
 * No renderer is needed.
 * Available since LIBASS_VERSION 0x01705006.
 * \param track track
 * \param eid index of the event in track->events
 * \return role of the event. This is ASS_ROLE_DIALOGUE if there is no event with
 * this index, or if track is NULL. An event without text is treated like one with
 * an empty text, so it still can have the role of its style.
 */
ASS_RegionRole ass_track_get_event_role(const ASS_Track *track, int eid);

/**
 * \brief Check whether an event contains emoji.
 * This is for applications which only want to use ASS_FEATURE_COLOR_GLYPHS or
 * ASS_Compositor for tracks which need them. No renderer is needed.
 * Only text which is rendered counts, not comments or tags. The rules are those of
 * ASS_FEATURE_COLOR_GLYPHS, including U+FE0E and U+FE0F. Whether there is a font
 * with colors is unknown at this point. This also means that symbols which only
 * have colors because of the requested font aren't detected.
 * Available since LIBASS_VERSION 0x01705008.
 * \param track track
 * \param eid index of the event in track->events
 * \return 1 if there are emoji, otherwise 0. This is also returned if there is no
 * event with this index, if it has no text, or if track is NULL.
 */
int ass_track_event_has_emoji(const ASS_Track *track, int eid);

/**
 * \brief Deallocate track and all its child objects (styles and events).
 * \param track track to deallocate or NULL
 */
void ass_free_track(ASS_Track *track);

/**
 * \brief Allocate new style.
 * \param track track
 * \return newly allocated style id >= 0, or a value < 0 on failure
 * See GENERAL NOTE in ass_types.h.
 */
int ass_alloc_style(ASS_Track *track);

/**
 * \brief Allocate new event.
 * \param track track
 * \return newly allocated event id >= 0, or a value < 0 on failure
 * See GENERAL NOTE in ass_types.h.
 */
int ass_alloc_event(ASS_Track *track);

/**
 * \brief Delete a style.
 * \param track track
 * \param sid style id
 * Deallocates style data. Does not modify track->n_styles.
 * Freeing a style without subsequently setting track->n_styles
 * to a value less than or equal to the freed style id before calling
 * any other libass API function on the track is undefined behaviour.
 * Additionally a freed style style still being referenced by an event
 * in track->events will also result in undefined behaviour.
 * See GENERAL NOTE in ass_types.h.
 */
void ass_free_style(ASS_Track *track, int sid);

/**
 * \brief Delete an event.
 * \param track track
 * \param eid event id
 * Deallocates event data. Does not modify track->n_events.
 * Freeing an event without subsequently setting track->n_events
 * to a value less than or equal to the freed event id before calling
 * any other libass API function on the track is undefined behaviour.
 * See GENERAL NOTE in ass_types.h
 */
void ass_free_event(ASS_Track *track, int eid);

/**
 * \brief Parse full lines of subtitle stream data.
 * \param track track
 * \param data string to parse
 * \param size length of data
 */
void ass_process_data(ASS_Track *track, const char *data, int size);

/**
 * \brief Parse Codec Private section of the subtitle stream, in Matroska
 * format.  See the Matroska specification for details.
 * \param track target track
 * \param data string to parse
 * \param size length of data
 */
void ass_process_codec_private(ASS_Track *track, const char *data, int size);

/**
 * \brief Parse a chunk of subtitle stream data. A chunk contains exactly one
 * event in Matroska format.  See the Matroska specification for details.
 * In later libass versions (since LIBASS_VERSION==0x01300001), using this
 * function means you agree not to modify events manually, or using other
 * functions manipulating the event list like ass_process_data(). If you do
 * anyway, the internal duplicate checking might break. Calling
 * ass_flush_events() is still allowed.
 * \param track track
 * \param data string to parse
 * \param size length of data
 * \param timecode starting time of the event (milliseconds)
 * \param duration duration of the event (milliseconds)
 */
void ass_process_chunk(ASS_Track *track, const char *data, int size,
                       long long timecode, long long duration);

/**
 * \brief Set whether the ReadOrder field when processing a packet with
 * ass_process_chunk() should be used for eliminating duplicates.
 * \param check_readorder 0 means do not try to eliminate duplicates; 1 means
 * use the ReadOrder field embedded in the packet as unique identifier, and
 * discard the packet if there was already a packet with the same ReadOrder.
 * Other values are undefined.
 * If this function is not called, the default value is 1.
 */
void ass_set_check_readorder(ASS_Track *track, int check_readorder);

/**
 * \brief Prune events that preceed deadline.
 * \param track track
 * \param deadline cut-off timestamp in milliseconds.
*/
void ass_prune_events(ASS_Track *track, long long deadline);

/**
 * \brief Configure automatic pruning of events.
 * \param track track
 * \param delay delay from "now" (ass_render_frame) in milliseconds.
 * After every render, events whose undisplay timestamp predate
 * "now - delay" will be deleted. A delay of 0 prunes aggressively.
 * Negative delays disable automatic pruning.
 * Disabled by default (no removal of events from memory).
 */
void ass_configure_prune(ASS_Track *track, long long delay);

/**
 * \brief Flush buffered events.
 * \param track track
*/
void ass_flush_events(ASS_Track *track);

/**
 * \brief Read subtitles from file.
 * \param library library handle
 * \param fname file name
 * \param codepage encoding (iconv format)
 * \return newly allocated track or NULL on failure
 * NOTE: On Microsoft Windows, when using WIN32-APIs, fname must be in either
 * UTF-8 mixed with lone or paired UTF-16 surrogates encoded like in CESU-8
 * or the encoding accepted by fopen with the former taking precedence
 * if both versions are valid and exist.
 * On all other systems there is no need for special considerations like that.
*/
ASS_Track *ass_read_file(ASS_Library *library, const char *fname,
                         const char *codepage);

/**
 * \brief Read subtitles from memory.
 * \param library library handle
 * \param buf pointer to subtitles text
 * \param bufsize size of buffer
 * \param codepage encoding (iconv format)
 * \return newly allocated track or NULL on failure
*/
ASS_Track *ass_read_memory(ASS_Library *library, char *buf,
                           size_t bufsize, const char *codepage);
/**
 * \brief Read styles from file into already initialized track.
 * \param fname file name
 * \param codepage encoding (iconv format)
 * \return 0 on success
 * NOTE: On Microsoft Windows, when using WIN32-APIs, fname must be in either
 * UTF-8 mixed with lone or paired UTF-16 surrogates encoded like in CESU-8
 * or the encoding accepted by fopen with the former taking precedence
 * if both versions are valid and exist.
 * On all other systems there is no need for special considerations like that.
 */
int ass_read_styles(ASS_Track *track, const char *fname, const char *codepage);

/**
 * \brief Add a memory font.
 * \param library library handle
 * \param name attachment name
 * \param data binary font data
 * \param data_size data size
*/
void ass_add_font(ASS_Library *library, const char *name, const char *data,
                  int data_size);

/**
 * \brief Remove all fonts stored in an ass_library object.
 * This can only be called safely if all ASS_Track and ASS_Renderer instances
 * associated with the library handle have been released first.
 * \param library library handle
 */
void ass_clear_fonts(ASS_Library *library);

/**
 * \brief Calculates timeshift from now to the start of some other subtitle
 * event, depending on movement parameter. Hidden events are skipped, see
 * ass_track_set_group_hidden().
 * \param track subtitle track
 * \param now current time in milliseconds
 * \param movement how many events to skip from the one currently displayed
 * +2 means "the one after the next", -1 means "previous". If there aren't enough
 * events, the last one found in this direction is used.
 * \return timeshift in milliseconds
 */
long long ass_step_sub(ASS_Track *track, long long now, int movement);

/**
 * \brief Allocates memory that can be safely freed by libass later.
 * Use this to allocate buffers you'll use to manually modify ASS_Track events
 * or related structures.
 * \param size number of bytes to allocate
 * \return pointer to the allocated buffer, or NULL on failure
 */
void *ass_malloc(size_t size);

/**
 * \brief Releases memory previously allocated within libass.
 * Use this to free memory allocated using ass_malloc.
 * \param ptr pointer to the buffer to release; passing NULL is a no-op
 */
void ass_free(void *ptr);

#undef ASS_DEPRECATED
#undef ASS_DEPRECATED_ENUM

#ifdef __cplusplus
}
#endif

#endif /* LIBASS_ASS_H */
