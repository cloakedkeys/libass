# ASS HDR, Role Separation & 16-Bit Color Conformance Package

This directory contains the standalone conformance test vectors, machine-readable manifest, and C99 verification harness for the [ASS HDR, Wide Color Gamut, Role Separation & Color Glyph Extension Specification](../doc/ass-hdr-color-spec.md) (v1.0).

## Contents

- [`manifest.json`](manifest.json) — Machine-readable list of all conformance vectors, mapped to normative specification sections and conformance profiles.
- [`vectors/`](vectors/) — Standalone `.ass` scripts usable both with the automated C harness (`verify.c`) and directly in video players (such as `mpv`) or legacy renderers to verify graceful fallback.
- [`verify.c`](verify.c) — Zero-dependency C99 conformance runner testing **Profile A (Parser)** and **Profile B (Compositor)** against any `libass` build implementing the specification.

## Conformance Profiles

| Profile | Target | Vectors Covered |
|---|---|---|
| **Profile A — Parser** | Any ASS parser / `libass` library | `01`, `02`, `03`, `05`, `06` |
| **Profile B — Compositor** | `ASS_Compositor` (`RGBA16`) + `ass_render_frame()` fallback | `04`, `07`, `08`, `09` |
| **Profile C — Player** | End-to-end HDR players (`mpv`, etc.) | `09_hdr_player_reference.ass` (visual / pixel check against HDR video) |

## Building & Running the Conformance Runner

### Against a local Meson build of `libass`

```sh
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
    $(pkg-config --cflags --libs libass) -lm \
    -o conformance_verify
./conformance_verify conformance/vectors /path/to/any-font.ttf
```

Exit code is `0` when all conformance checks pass, and `1` if any check fails.

## Legacy Fallback Verification

Every vector in `vectors/` that uses `\1hc`..`\4hc`, `*Colour16`, `{dialogue}`/`{ts}`, or `[Script Info]` color headers is designed to degrade gracefully on legacy `libass` and VSFilter:

- `[Script Info]` headers are ignored without errors.
- `{dialogue}` and `{ts}` are treated as ordinary ASS comments with no layout change.
- `\1hc`..`\4hc` tags are ignored without matching `\1c`..`\4c`, preserving the preceding 8-bit fallback color.
- `*Colour16` style columns are skipped by legacy `Format:` parsers, preserving `PrimaryColour`..`BackColour`.
