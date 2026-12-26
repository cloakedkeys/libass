Rendering with ASS_Compositor
=============================

`ass_render_frame()` returns a list of masks, each with a single color. The
application has to blend them, often hundreds per frame. `ASS_Compositor` does
this instead and returns a few regions with premultiplied RGBA pixels. It's also
needed for emoji and other glyphs with colors of their own.

This is an overview; see `ass.h` for all details.


Example
-------

This draws one frame onto an 8-bit RGB image:

```c
#include <ass/ass.h>
#include <stdint.h>
#include <stddef.h>

static void draw_region(uint8_t *image, ptrdiff_t image_stride,
                        const ASS_Region *region)
{
    for (int y = 0; y < region->h; y++) {
        const uint8_t *src = (const uint8_t *) region->bitmap +
            (ptrdiff_t) y * region->stride;
        uint8_t *dst = image + (region->dst_y + y) * image_stride +
            3 * region->dst_x;
        for (int x = 0; x < region->w; x++, src += 4, dst += 3)
            for (int i = 0; i < 3; i++)
                dst[i] = src[i] + (dst[i] * (255 - src[3]) + 127) / 255;
    }
}

int draw_subtitles(const char *path, long long time_ms,
                   uint8_t *image, ptrdiff_t image_stride, int width, int height)
{
    int result = -1;
    ASS_Renderer *renderer = NULL;
    ASS_Track *track = NULL;
    ASS_Compositor *comp = NULL;
    const ASS_Frame *frame = NULL;

    ASS_Library *library = ass_library_init();
    if (!library)
        return -1;
    renderer = ass_renderer_init(library);
    track = ass_read_file(library, path, NULL);
    if (!renderer || !track)
        goto end;
    ass_set_storage_size(renderer, width, height);
    ass_set_frame_size(renderer, width, height);
    ass_set_fonts(renderer, NULL, "sans-serif",
                  ASS_FONTPROVIDER_AUTODETECT, NULL, 1);

    // Optional, returns an error if the library is too old
    ass_track_set_feature(track, ASS_FEATURE_COLOR_GLYPHS, 1);

    comp = ass_compositor_new(renderer, ASS_PIXFMT_RGBA8);
    if (!comp)
        goto end;
    frame = ass_compositor_render(comp, track, time_ms, NULL);
    if (!frame)
        goto end;
    for (const ASS_Region *r = frame->regions; r; r = r->next)
        draw_region(image, image_stride, r);
    result = 0;

end:
    ass_frame_unref(frame);
    ass_compositor_free(comp);
    if (track)
        ass_free_track(track);
    if (renderer)
        ass_renderer_done(renderer);
    ass_library_done(library);
    return result;
}
```

A player creates everything once, and only calls `ass_compositor_render()` for
each frame.


Frames
------

- Colors are **premultiplied**: `result = region + background * (1 - alpha)`.
  On a GPU, this is the blend function `(ONE, ONE_MINUS_SRC_ALPHA)`.
- Regions have to be drawn in the order of the list, as they can overlap. Currently,
  there are at most 128, and usually fewer than 10, but don't rely on this.
- Frames never change and are independent of everything else. They can be
  passed to another thread, and released after the library has been freed.
  Each frame returned has to be released by `ass_frame_unref()`.
- There can be several compositors for the same renderer, e.g. for two tracks.
  They must not be used at the same time by different threads.


Avoiding work
-------------

- If `detect_change` is set to 0, the frame is the same as the previous one, and
  nothing has to be uploaded or drawn again. For 1, only positions have changed.
- For 2, compare the `id` of regions. If it is the same as before, so are the
  pixels, and a texture can be kept.


Formats and color spaces
------------------------

| Format | Use |
|---|---|
| `ASS_PIXFMT_RGBA8` | Usual choice |
| `ASS_PIXFMT_BGRA8` | Same, for APIs that prefer this order |
| `ASS_PIXFMT_RGBA16` | Output with more than 8 bits (e.g. PQ/HLG or pre-color-management blending) |

Blending always uses 16 bits per component, and only the result is rounded.

Each role can have its own format; see "Dialogue in 8 bits for HDR video" below. Then use
`ASS_Region.format` instead of `ASS_Frame.format`.

By default, colors are the ones in the file. Use `ass_compositor_set_color_func()`
to convert them, e.g. to the color space of the video. The function is told where
each color comes from: those in ASS files depend on `YCbCr Matrix`, while those in
fonts are always sRGB. It also receives the role of the region; see below.


Dialogue and typesetting
------------------------

Each region has a `role` and never mixes the two roles:

- `ASS_ROLE_TYPESETTING`: signs, etc., that should look like part of the video
- `ASS_ROLE_DIALOGUE`: everything else, to be displayed like a user interface

By default, events with explicit positions, clips, drawings or scrolling effects are
typesetting. If this is wrong for a whole style, its role can be set in `[Script Info]`:

```
Style Role: Typesetting=Sign,Sign Small
Style Role: Dialogue=Top
```

- The header can be repeated. If a style is listed several times, the last one wins. Spaces
  around names are ignored, and there is a warning about styles that don't exist.
- `\r` doesn't matter, only the style of the event itself.
- Positioned signs using a style for dialogue become dialogue too, unless they are marked
  as described below.

A single event can start with exactly `{ts}` or `{dialogue}`, which overrides
the style:

```
Dialogue: 0,0:00:01.00,0:00:03.00,Default,,0,0,0,,{ts}Aligned with the sign below
Dialogue: 0,0:00:01.00,0:00:03.00,Sign,,0,0,0,,{dialogue}{\pos(960,900)}Hello!
```

If an automation script stores data for a line, Aegisub adds something like `{=1}` at the very
start of its text when saving. This is skipped automatically, so `{=1}{ts}Sign` works as well.
The same applies to groups; see below.

Other programs ignore all of this. In particular, Aegisub keeps the header, but can't open
files with additional columns for styles.

`ass_track_get_event_role()` returns the role of a single event without rendering it. This is
useful for editors, for example.

The role also controls selective style overrides: with
`ass_set_selective_style_override_enabled()`, dialogue gets the user's style, and
typesetting doesn't. It never affects the layout: dialogue with an explicit position or clip
gets the user's font and colors, but not the alignment and margins. Without overrides,
`ass_render_frame()` returns the same result for all roles.

- Renderers don't start without any overrides: `ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE` is set.
  With it, `ass_set_font_scale()` only affects dialogue.
- The order of drawing is the same as without roles, so typesetting can be above
  dialogue. Drawing one role completely before the other can look wrong.
- Regions for HDR video can use a different color space for each role: the color
  conversion function can, for example, return PQ for typesetting and sRGB for dialogue.
- To limit memory use, files that repeatedly alternate between roles in the same
  area may merge the remaining layers into one final region. Everything in it uses
  that region's role, while draw order stays intact.


### Signs at video resolution

Signs often consist of several shapes next to each other. If the video is scaled, their
edges usually fall between two screen pixels, and the background bleeds through.
To avoid this, let the compositor render typesetting at the video's resolution, and scale
the result like the video:

```c
ass_compositor_set_role_size(comp, ASS_ROLE_TYPESETTING, video_w, video_h);
```

Dialogue still uses all pixels of the screen. If the video is smaller than the screen, this is
also faster. Regions for typesetting then use video pixels, so `(0, 0)` is the video's top-left
corner, and positions in black bars can be negative. See `ass.h` for how to draw them.


### Dialogue in 8 bits for HDR video

Typesetting for HDR video needs `ASS_PIXFMT_RGBA16`, but 8 bits are enough for dialogue in
sRGB. Its regions then have half the size, and are faster to upload to a GPU:

```c
ASS_Compositor *comp = ass_compositor_new(renderer, ASS_PIXFMT_RGBA16);
ass_compositor_set_role_format(comp, ASS_ROLE_DIALOGUE, ASS_PIXFMT_RGBA8);
```

`ASS_Region.format` is the format of each region. This is available since `LIBASS_VERSION`
0x01705007, and the function can be called again at any time.


Groups
------

Applications can let users hide parts of a file, e.g. translated signs or songs. This
doesn't need `ASS_Compositor`.

- By default, dialogue belongs to the group `Dialogue`, and typesetting to `Signs`. This
  also works for existing files, as accurately as roles can be guessed.
- Other groups can be set for a style, or at the start of an event, together with a role if
  needed. Event markers take precedence:

```
[Script Info]
Style Group: Songs=Opening,Ending

[Events]
Dialogue: 0,0:00:01.00,0:00:03.00,Default,,0,0,0,,{ts}{group:Logos}Some Studio
```

- Each event belongs to a single group. If `Dialogue` is hidden, lines with `{group:Songs}`
  are still displayed.
- Any name can be used, as long as it isn't empty and doesn't contain `=`, `\` or `}`.
  Matching is ASCII case-insensitive. For common categories, use `Dialogue`, `Signs`,
  `Songs` or `Logos`, so that a user's preference works across files.
- The header has the same rules as `Style Role`.

`ass_track_get_group()` returns all names, and `ass_track_set_group_hidden()` hides a group.
With Matroska, style groups are known from the beginning, whereas event-only groups
aren't. Groups can also be hidden before they are known.

`ass_step_sub()` skips hidden events as well. An application that uses the text or timing
of events itself, e.g. to print it, can check each one with `ass_track_is_event_hidden()`.


HDR
---

A script can describe its colors in `[Script Info]`. All of these are optional
experimental extensions of this fork:

| Header | Values | Field of `ASS_Track` |
|---|---|---|
| `Color Primaries` | `BT.709`, `BT.2020`, `Display P3`, `BT.601-525`, `BT.601-625` | `ColorPrimaries` |
| `Transfer Function` | `SDR`, `BT.1886`, `sRGB`, `PQ`, `HLG`, `Linear` | `TransferFunction` |
| `Reference White` | Luminance of SDR white in cd/m², up to 10000 | `ReferenceWhite` |
| `Peak Luminance` | Luminance of the brightest color in cd/m², up to 10000 | `PeakLuminance` |
| `Color Match` | `Video` or `Generic` | `ColorMatch` |

libass only parses them. The application has to convert colors; see `ass_types.h`
for how to do this without breaking scripts that match the colors of SDR video.

`Peak Luminance` is only needed if HDR signs are displayed on SDR video: brighter colors
all clip to the same white, and a higher value makes the rest darker. Hence, use the
brightest color of the signs, not the mastering display's peak luminance. Without
it, 1000 cd/m² should be assumed.

### 16-bit colors

With 8 bits per component, PQ steps are visible, and most colors of 10-bit video
can't be matched exactly. These optional tags and `[Script Info]` style headers use
16 bits per channel, which is enough for all values of 10- or 12-bit PQ and HLG:

| Tag | Header | Same color with 8 bits |
|---|---|---|
| `\1hc` | `Style PrimaryColour16` | `\1c`, `PrimaryColour` |
| `\2hc` | `Style SecondaryColour16` | `\2c`, `SecondaryColour` |
| `\3hc` | `Style OutlineColour16` | `\3c`, `OutlineColour` |
| `\4hc` | `Style BackColour16` | `\4c`, `BackColour` |

```
[Script Info]
Style PrimaryColour16: &H8012A034C056&=Sign,Sign Small
```

- The value is `&HBBBBGGGGRRRR&`: exactly 12 hexadecimal digits, in the order blue, green,
  red. The `&H` and the `&` at the end are optional. Anything else is ignored, with a warning
  for the first tag.
- To convert a 10-bit full-range value, use `round(value * 65535 / 1023)`.
- Other renderers ignore these tags, so put the closest 8-bit color before each one:
  `{\1c&H80A0C0&\1hc&H8012A034C056&}`. The last one wins, so the order matters.
- `\t` interpolates with 16 bits. Within the same `\t`, `\1hc` replaces a `\1c` before it, so
  `{\t(\1c&HFFFFFF&\1hc&HFFFFFFFFFFFF&)}` is only animated once.
- With no value, `\1hc` resets to the style's color, just like `\1c`.
- Alpha is still set by `\1a` etc. and the regular columns.
- The headers follow the same rules as `Style Role`. Styles still need the closest 8-bit
  color for other programs. If it's changed there, the header has to be changed as well.
- There are also `[V4+ Styles]` columns with the same names as the headers, minus `Style `.
  Headers are better: Aegisub can't open files with additional columns, and the default of
  `ScaledBorderAndShadow` changes in libass if the `Format:` line isn't the standard one.
  Optional columns must come after the standard ones and can be empty. If a style has both,
  the header is used.
- `ass_render_frame()` uses the closest 8-bit color. `ASS_Style` only has the regular colors:
  if the application changes one of them, it's used instead of the 16-bit color.

16-bit colors are independent of HDR and work with any headers.

For HDR typesetting (`PQ` or `HLG`) and pre-color-management SDR blending, use
`ASS_PIXFMT_RGBA16` and blend in the video's transfer encoding rather than linear light.
Because glyph and blur masks are 8-bit, linear-light blending of a 1000-nit glow jumps from
0 to 3.92 nits at `alpha = 1/255`, and 16-bit linear light at 10000 cd/m² loses precision
in dark colors compared to 8-bit PQ.


Color glyphs
------------

Color glyphs are disabled by default, as VSFilter doesn't support them. If
`ASS_FEATURE_COLOR_GLYPHS` is enabled:

- Fonts can use color bitmaps (`CBDT` or `sbix`) or vector graphics (`COLR`
  version 0 or 1). `SVG ` isn't supported.
- FreeType has to be built with support for PNG for bitmaps, and HarfBuzz 7.0
  or newer is needed for `COLR`.
- System emoji fonts are found with Fontconfig, DirectWrite and Core Text.
  Attached fonts are preferred.
- Symbols that Unicode doesn't show as emoji by default, like ❤ ☎ ✈, look exactly the same
  as without this feature: they use the same font, in the text color. They only have
  colors if a font containing them was requested by name, if they're part of an emoji
  sequence, or if nothing else can be drawn. The latter also applies if the plain
  glyph of an emoji font is empty, as in newer versions of Noto Color Emoji.
- `U+FE0F` after a character requests colors; `U+FE0E` requests the text color.
- Borders, shadows, blur, clips, fades, karaoke and transforms work as usual.
  `\1c` only affects parts of glyphs that use the text color.
- `\mul&HBBGGRR&` multiplies the inherent colors of glyphs, e.g. to match the lighting of a
  scene. It can be animated, so everything can fade to black with
  `{\t(0,500,\1c&H000000&\3c&H000000&\mul&H000000&)}`. The value needs exactly 6 hexadecimal
  digits; anything else is ignored with a warning. With no value, and after `\r`, it resets to
  white, which doesn't change anything. This is done in sRGB, before the function set by
  `ass_compositor_set_color_func()` is called. Other renderers ignore this tag.
- If `COLR` version 1 uses the color of the text in a blend mode like multiply, the
  glyph is rendered again for each color, and `\mul` affects all of it. This is done in
  sRGB, before the function set by `ass_compositor_set_color_func()` is called. While `\kf`
  changes the color of such a glyph, blending uses the one at its center. Emoji fonts don't
  do this.
- `ass_render_frame()` never returns inherent colors. It uses the shapes of these
  glyphs with the text color.


Performance
-----------

Functions processing pixels have versions for AVX2 and NEON, which are selected
when creating the renderer. Older x86 CPUs use SSE2 for blending, and C for sampling
color glyphs. All versions produce identical output.

Average and maximum time per frame in milliseconds, for 20 different Twemoji
(`COLR` version 0) emoji at size 72 unless noted, animated for 8 seconds. This
includes blending with `ASS_PIXFMT_RGBA8` on a single thread. "C" refers only to
color glyphs and blending; everything else uses SIMD in both cases.

AMD Ryzen 9 9900X, GCC 15:

| | 1080p, C | 1080p, AVX2 | 4K, C | 4K, AVX2 |
|---|---|---|---|---|
| Fade, border | 0.8 / 12 | 0.2 / 10 | 3.1 / 44 | 0.9 / 37 |
| Animated border | 2.4 / 9 | 1.4 / 8 | 9.4 / 34 | 6.1 / 30 |
| Rotation, border and shadow | 5.9 / 13 | 3.0 / 11 | 29 / 45 | 16 / 38 |
| 3D rotation through the camera | 20 / 70 | 12 / 53 | 67 / 264 | 42 / 186 |
| Size 300, animated color | 9.1 / 155 | 2.9 / 127 | 37 / 614 | 13 / 502 |

Apple M1, Apple Clang 21:

| | 1080p, C | 1080p, NEON | 4K, C | 4K, NEON |
|---|---|---|---|---|
| Fade, border | 1.4 / 36 | 0.6 / 28 | 4.9 / 81 | 1.9 / 67 |
| Animated border | 3.8 / 19 | 2.7 / 16 | 16 / 55 | 10 / 50 |
| Rotation, border and shadow | 8.8 / 26 | 4.6 / 23 | 34 / 74 | 17 / 63 |
| 3D rotation through the camera | 33 / 114 | 19 / 75 | 108 / 419 | 66 / 276 |
| Size 300, animated color | 14 / 243 | 6.4 / 196 | 57 / 933 | 25 / 755 |

- The maximum is usually the first frame, when glyphs have to be loaded and
  rendered. Without animation, following frames take about 0.01 ms.
- Glyphs are rendered once for a few sizes, so changing colors, alpha or
  position is much cheaper than transforms.
- Detailed fonts take longer to load: 20 Segoe UI Emoji glyphs take about twice
  as long as Twemoji on the first frame.
- Many unusually large glyphs remain expensive, in particular with
  animated transforms.

Use `checkasm --test=color --bench` to measure individual functions.
