# ASS HDR, Wide Color Gamut, Role Separation, Groups & Color Glyph Conformance Package

This directory contains the standalone conformance test vectors, machine-readable manifest, and C99 verification harness for the [ASS HDR, Wide Color Gamut, Role Separation, Groups & Color Glyph Extension Specification](../doc/ass-hdr-color-spec.md) (v1.3).

## Contents

- [`manifest.json`](manifest.json) — Machine-readable list of all 16 conformance vectors, mapped to normative specification sections and conformance profiles.
- [`vectors/`](vectors/) — Standalone `.ass` scripts usable both with the automated C harness (`verify.c`) and directly in video players (such as the `cloakedkeys/mpv` fork, or upstream/legacy renderers to verify graceful fallback).
- [`verify.c`](verify.c) — Zero-dependency C99 conformance runner testing **Profile A (Parser)** and **Profile B (Compositor & Renderer)** against any `libass` build implementing the specification (currently only the `cloakedkeys/libass` fork, not upstream).

## Conformance Profiles

| Profile | Target | Vectors Covered |
|---|---|---|
| **Profile A — Parser** | Any ASS parser / `libass` library (`cloakedkeys/libass` fork; not upstream) | `01`, `02`, `03`, `05`, `06`, `10`, `15` |
| **Profile B — Compositor & Renderer** | `ASS_Compositor` (`RGBA16`), groups, `\mul`, emoji, split-res, formats per role, HDR→SDR & `ass_render_frame()` fallback (`cloakedkeys/libass` fork; not upstream) | `04`, `07`, `08`, `09`, `11`, `12`, `13`, `14`, `16` |
| **Profile C — Player** | End-to-end HDR/SDR color-managed players (currently only in the `cloakedkeys/mpv` and `cloakedkeys/FFmpeg` forks, not upstream; the `cloakedkeys/vlc` fork uses SDR-adapted HDR typesetting) | `09_hdr_player_reference.ass` (visual / pixel check against HDR video) |

## Building & Running the Conformance Runner

*(The `conformance/` directory and specification live on the `spec/ass-hdr-color-conformance` branch; check out that branch before running the commands below.)*

### Against a local Meson build of `libass`

```sh
git checkout spec/ass-hdr-color-conformance
meson setup build -Ddefault_library=static
ninja -C build libass/libass.a
cc -std=c99 -O2 -Wall -Wextra -Werror \
    conformance/verify.c \
    -Ilibass build/libass/libass.a \
    $(pkg-config --libs freetype2 fribidi harfbuzz fontconfig libpng) -lm \
    -o build/conformance_verify
./build/conformance_verify conformance/vectors compare/test/font1.ttf
```

### Against an installed `libass` (via `pkg-config`)

```sh
cc -std=c99 -O2 -Wall -Wextra -Werror \
    conformance/verify.c \
    -I"$(pkg-config --variable=includedir libass)/ass" \
    $(pkg-config --cflags --libs libass) -lm \
    -o conformance_verify
./conformance_verify conformance/vectors /path/to/any-font.ttf
```

Vector `12_color_glyph_mul_tint.ass` automatically loads `color/cbdt.ttf` (or `cbdt.ttf`) from the same directory as `<font-path>` (e.g., `compare/test/color/cbdt.ttf`) and skips cleanly if no CBDT font or FreeType PNG support is available.

Vector `16_emoji_presentation.ass` does the same with `colr/colr.ttf` and `color/text.ttf`, and needs HarfBuzz 7.0 or newer. Vector `15_extradata_markers.ass` requires `LIBASS_VERSION >= 0x01705006`, and the checks of pixel formats per role in vector `13` require `0x01705007`; they are skipped with older headers. A note is printed for everything that is skipped. On a full build (FreeType with PNG support, HarfBuzz >= 7.0, and `LIBASS_VERSION >= 0x01705007`), the runner executes all 562 checks with 0 skips.

The exit code is `0` when all conformance checks pass, and `1` if any check fails.

## Legacy Fallback Verification

Every vector in `vectors/` that uses `\1hc`..`\4hc`, `\mul`, `Style *:` headers, `{dialogue}`/`{ts}`/`{group:...}`, or `[Script Info]` color headers is designed to degrade gracefully on legacy `libass`, Aegisub, and VSFilter:

- `[Script Info]` color and `Style *:` headers are preserved by Aegisub on save and ignored without errors by legacy renderers.
- `{dialogue}`, `{ts}`, and `{group:...}` are treated as ordinary ASS comments with no layout change. The same applies to `{=1}`, which Aegisub writes automatically.
- `\1hc`..`\4hc` and `\mul` tags are ignored without colliding with `\1c`..`\4c` or `\c`, preserving 8-bit fallback colors.
- Optional `*Colour16` style columns (`06`) are skipped by legacy `Format:` parsers (note: unmodified Aegisub only accepts standard 23-column `[V4+ Styles]` lines, so `[Script Info]` `Style *Colour16:` headers are recommended).
