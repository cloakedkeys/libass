# ASS HDR, Wide Color Gamut, Role Separation & Color Glyph Extension Specification

**Version:** 1.0 (Draft)  
**Status:** Experimental Reference Specification (`cloakedkeys/libass` & `cloakedkeys/mpv`)  
**Date:** 2026-12-24  

---

## 1. Scope & Conformance Notation

This specification defines a backward-compatible extension suite for SubStation Alpha v4+ (ASS) subtitle scripts, renderers, and video players to support:

1. **Color space & HDR metadata headers** in `[Script Info]` (`Color Primaries`, `Transfer Function`, `Reference White`, `Color Match`).
2. **Dialogue vs. typesetting role separation** (`{dialogue}`, `{ts}`, and automatic classification) with preserved stacking order.
3. **16-bit per-channel script colors** (`\1hc`..`\4hc` override tags and `PrimaryColour16`..`BackColour16` style columns), lossless for 8-, 10-, and 12-bit ITU-R BT.2100 signals.
4. **Color glyphs** (OpenType `CBDT`/`CBLC`, `sbix`, `COLR`v0, and `COLR`v1) with separate sRGB font color management.
5. **Reference compositor & player rendering model**, including 16-bit premultiplied compositing, pre-tone-mapping HDR typesetting blending, exact multi-layer dialogue overlap, and HDR↔SDR adaptation.

The key words **MUST**, **MUST NOT**, **REQUIRED**, **SHALL**, **SHALL NOT**, **SHOULD**, **SHOULD NOT**, **RECOMMENDED**, **MAY**, and **OPTIONAL** in this document are to be interpreted as described in RFC 2119.

### 1.1 Normative References

- **ITU-R BT.2100-3** — *Image parameter values for high dynamic range television for use in production and international programme exchange* (PQ / HLG, BT.2020 primaries, 10- and 12-bit integer coding).
- **SMPTE ST 2084** — *High Dynamic Range Electro-Optical Transfer Function of Mastering Reference Displays* (PQ, 0–10,000 cd/m²).
- **ITU-R BT.2408** — *Guidance for operational practices in HDR television production* (203 cd/m² SDR diffuse white; 75% HLG reference white).
- **ITU-R BT.2124-0** — *Objective metric for the assessment of the potential visibility of colour differences in television* ($\Delta E_{ITP}$).
- **ITU-R BT.2390** — *High dynamic range television for production and international programme exchange* (EETF tone mapping).
- **ITU-R BT.1886** — *Reference electro-optical transfer function for flat panel displays used in HDTV studio production*.
- **ITU-R BT.709-6**, **ITU-R BT.601-7**, **SMPTE RP 431-2 / EG 432-1 (Display P3)**, **IEC 61966-2-1 (sRGB)**.
- **OpenType 1.9+** — `CBDT`/`CBLC`, `sbix`, `COLR` (versions 0 and 1), `CPAL`.
- **Unicode Standard (UTS #51)** — `Emoji_Presentation`, Variation Selectors `U+FE0E`/`U+FE0F`, ZWJ sequences, Fitzpatrick modifiers, regional indicators, keycap sequences.

---

## 2. `[Script Info]` Color Metadata Headers

Four optional headers MAY appear in `[Script Info]`. All four are independent of each other and of `YCbCr Matrix`. A compliant renderer MUST parse and expose them without altering legacy `ass_render_frame()` pixel output.

### 2.1 Syntax & Parsing Rules

```abnf
header-line   = field-name ":" *WSP field-value *WSP
field-name    = "Color Primaries" / "Transfer Function"
              / "Reference White" / "Color Match"
```

1. **Field-name matching** in `[Script Info]` is exact-case up to `:` (matching existing ASS `[Script Info]` headers such as `YCbCr Matrix:`). Application overrides (`ass_process_force_style()`) match field names case-insensitively.
2. **Leading and trailing whitespace** around `field-value` MUST be stripped (`skip_spaces` / `rskip_spaces`).
3. **Enum values** (`Color Primaries`, `Transfer Function`, `Color Match`) MUST be matched case-insensitively across the full trimmed string length (partial prefixes MUST NOT match):
   - An empty trimmed value (or missing header) MUST yield `0` (`*_DEFAULT`).
   - Any non-empty unrecognized value MUST yield `1` (`*_UNKNOWN`).
4. **Duplicate headers:** If a header appears more than once in `[Script Info]`, the parser MUST emit a duplicate-header warning and the **last** occurrence MUST win (even if the last occurrence is invalid).
5. **Unknown values:** Consumers (players) MUST treat `*_UNKNOWN` identically to `*_DEFAULT` (unspecified).

### 2.2 `Color Primaries`

| Header Value (case-insensitive) | C Enum (`ASS_ColorPrimaries`) | Standard Chromaticity |
|---|---|---|
| *(missing or empty)* | `ASS_PRIMARIES_DEFAULT` (`0`) | Unspecified |
| *(unrecognized)* | `ASS_PRIMARIES_UNKNOWN` (`1`) | Unspecified |
| `BT.709` | `ASS_PRIMARIES_BT709` (`2`) | ITU-R BT.709 / sRGB |
| `BT.2020` | `ASS_PRIMARIES_BT2020` (`3`) | ITU-R BT.2020 / BT.2100 |
| `Display P3` | `ASS_PRIMARIES_DISPLAY_P3` (`4`) | SMPTE EG 432-1 (D65) |
| `BT.601-525` | `ASS_PRIMARIES_BT601_525` (`5`) | SMPTE 170M (525-line) |
| `BT.601-625` | `ASS_PRIMARIES_BT601_625` (`6`) | ITU-R BT.470BG (625-line) |

### 2.3 `Transfer Function`

| Header Value (case-insensitive) | C Enum (`ASS_TransferFunction`) | Semantics |
|---|---|---|
| *(missing or empty)* | `ASS_TRANSFER_DEFAULT` (`0`) | Unspecified (SDR) |
| *(unrecognized)* | `ASS_TRANSFER_UNKNOWN` (`1`) | Unspecified (SDR) |
| `SDR` | `ASS_TRANSFER_SDR` (`2`) | Matches whichever SDR transfer curve the SDR video uses |
| `BT.1886` | `ASS_TRANSFER_BT1886` (`3`) | ITU-R BT.1886 |
| `sRGB` | `ASS_TRANSFER_SRGB` (`4`) | IEC 61966-2-1 |
| `PQ` | `ASS_TRANSFER_PQ` (`5`) | ITU-R BT.2100 PQ / SMPTE ST 2084 (`1.0` = 10,000 cd/m²) |
| `HLG` | `ASS_TRANSFER_HLG` (`6`) | ITU-R BT.2100 HLG (`0.75` = reference white per BT.2408) |
| `Linear` | `ASS_TRANSFER_LINEAR` (`7`) | Scene/display linear `[0.0, 1.0]` |

A script is classified as an **HDR script** if and only if its `TransferFunction` is an HDR transfer function (`ASS_TRANSFER_PQ` or `ASS_TRANSFER_HLG`).

### 2.4 `Reference White`

- **Type:** `double` in `ASS_Track.ReferenceWhite`, expressing the luminance of SDR diffuse white in cd/m² (nits).
- **Parsing:** Parsed as a C-locale floating-point number (`ass_strtod`). After trimming leading and trailing whitespace, the entire trimmed string MUST be consumed (e.g., `203 nits` and `203,5` are invalid).
- **Valid range:** Strictly greater than `0` and less than or equal to `10000` (`0 < val <= 10000`, finite; `NaN`, `±Inf`, `0`, `-0`, negative values, and values `> 10000` MUST yield `0`).
- **Default:** `0` (missing or invalid). Players SHOULD default unspecified `Reference White` to `203` cd/m² per ITU-R BT.2408 and clamp tiny positive values (e.g., `<= 0.005` cd/m² / `PL_COLOR_HDR_BLACK`) to a safe displayable floor (RECOMMENDED: `>= 1.0` cd/m²) before feeding tone/gamut mappers.

### 2.5 `Color Match`

| Header Value (case-insensitive) | C Enum (`ASS_ColorMatch`) | Semantics |
|---|---|---|
| *(missing or empty)* | `ASS_COLOR_MATCH_DEFAULT` (`0`) | Unspecified (treated as `Video` for SDR-on-SDR safety) |
| *(unrecognized)* | `ASS_COLOR_MATCH_UNKNOWN` (`1`) | Unspecified |
| `Video` | `ASS_COLOR_MATCH_VIDEO` (`2`) | Authored to match a specific video stream |
| `Generic` | `ASS_COLOR_MATCH_GENERIC` (`3`) | Independent of any specific video stream |

### 2.6 Interaction with `YCbCr Matrix` & SDR-on-SDR Invariance

1. **SDR-on-SDR invariance:** When both script and video are SDR, players MUST NOT convert script colors due to `Color Primaries`, `Transfer Function`, or `Reference White` unless `ColorMatch == ASS_COLOR_MATCH_GENERIC`. Otherwise, color-matched SDR typesetting could break due to imprecise container or script tags.
2. **HDR scripts without `YCbCr Matrix`:** When `TransferFunction` is `ASS_TRANSFER_PQ` or `ASS_TRANSFER_HLG` and `YCbCrMatrix == YCBCR_DEFAULT`, players MUST treat `YCbCr Matrix` as `None` (no legacy VSFilter BT.601 color mangling).

---

## 3. Dialogue vs. Typesetting Role Separation

Every composited region carries an `ASS_RegionRole`:

- `ASS_ROLE_DIALOGUE` (`0`): Subtitle text intended as a UI-like overlay (constant SDR brightness on HDR video).
- `ASS_ROLE_TYPESETTING` (`1`): Signs, captions, and graphic elements intended to integrate seamlessly with the video picture (matched to HDR video color space and tone mapping).

### 3.1 Event Classification Rules

For each `ASS_Event`, role classification MUST proceed in this exact order:

1. If `event->Text` begins at byte offset 0 with the exact 10-byte ASCII prefix `{dialogue}`, the role MUST be `ASS_ROLE_DIALOGUE`.
2. Else if `event->Text` begins at byte offset 0 with the exact 4-byte ASCII prefix `{ts}`, the role MUST be `ASS_ROLE_TYPESETTING`.
3. Otherwise, the role MUST be `ASS_ROLE_TYPESETTING` if the event uses explicit positioning, clipping, vector drawings, or scrolling effects (matching `libass`'s existing `state->explicit` rule for selective style overrides), and `ASS_ROLE_DIALOGUE` otherwise.

**Strictness & zero side-effects:**
- Case variants (`{TS}`, `{Dialogue}`), interior whitespace (`{ts }`, `{ ts}`), prefixes (`{tsk}`, `{dialogues}`), mixed tag blocks (`{ts\b1}`, `{\b1}{ts}`), and non-initial occurrences (`Te{ts}xt`) are ordinary ASS comments and MUST NOT trigger explicit role selection.
- `{dialogue}` and `{ts}` are plain ASS comments for all other renderers. They MUST NOT alter `state->explicit`, layout, margins, collision detection, selective style overrides, or `ass_render_frame()` output.

### 3.2 Compositing, Z-Order & Resource Bounds

1. **Role isolation:** A compositor MUST NOT mix `ASS_ROLE_DIALOGUE` and `ASS_ROLE_TYPESETTING` images into the same `ASS_Region`, except under the pathological overflow cap below.
2. **Exact draw order:** Regions MUST be emitted in painter's order (back to front). An image MAY join an earlier batch of the same role if and only if its bounding rectangle has zero area overlap (`common_area == 0`) with every intervening batch.
3. **Cache & change detection:** A region's role is part of its identity. If a region changes role while keeping identical pixels and position, the compositor MUST NOT reuse its `id` and MUST report `detect_change = 2`.
4. **Per-role color conversion:** The color callback `convert(rgb, source, role, data)` receives the region's `role`. Font color LUTs MUST be maintained independently per role so `ASS_COLOR_FONT` glyphs (e.g., sRGB emoji) can convert to PQ in typesetting regions and remain sRGB in dialogue regions within the same frame.
5. **Pathological overflow cap:** To bound memory on adversarial scripts with hundreds of alternating overlapping layers, a compositor MAY cap the number of batches (reference: `32`), frame regions (reference: `128`), and total batch area (reference: `4` full frames + at most `1` frame in the final catch-all batch). When the cap triggers, draw order MUST remain exact and all pixels in the catch-all region MUST be converted using that region's declared `role` so the region retains a single consistent color space.

---

## 4. 16-Bit Per-Channel Script Colors

Standard 8-bit ASS colors (`&HBBGGRR&`) have a `2.82 ΔE_ITP` step size in PQ (~7.0–7.6 bits over 0–1000 nits), causing visible banding in `\1c`-stepped gradients and `1.0–4.3 ΔE_ITP` flat color-matching rounding error on 10-bit PQ video. 16-bit UNORM per-channel script colors eliminate both errors while remaining 100% lossless for 8-, 10-, and 12-bit ITU-R BT.2100 signals (`0.011 ΔE_ITP` step).

### 4.1 Syntax

```abnf
color16-value = [ "&" ("H" / "h") ] 12HEXDIG [ "&" ]
; Layout: BBBB GGGG RRRR (16-bit big-endian hex per channel, BGR order)
```

- **Byte/channel order:** Blue (`B`), Green (`G`), Red (`R`), matching ASS's native `&HBBGGRR&` order (`\1c&H80A0C0&` ↔ `\1hc&H8012A034C056&`).
- **Exact digit count:** After removing optional leading `&H`/`&h` and optional trailing `&`, there MUST be **exactly 12 hexadecimal digits** (`[0-9A-Fa-f]`). Shorter/longer values, internal whitespace, signs, `0x` prefixes, or extra `&` characters are invalid.
- **Bit-depth mapping (ITU-R BT.2100 full range):**
  - From $b$-bit integer ($b \in \{8, 10, 12\}$), $v \in [0, 2^b - 1]$:
    $$c_{16} = \operatorname{round}\!\left(\frac{v \cdot 65535}{2^b - 1}\right)$$
    Note that for $b = 8$, $c_{16} = 257 \cdot v$ exactly.
  - Normalized float passed to `ASS_Compositor`: $c_f = c_{16} / 65535.0$. For 8-bit colors, $(257 \cdot v) / 65535.0 = v / 255.0$ bit-identically.
  - Nearest 8-bit fallback color (for `ass_render_frame()` and legacy renderers):
    $$c_8 = \left\lfloor \frac{c_{16} \cdot 255 + 32767}{65535} \right\rfloor$$

### 4.2 Override Tags (`\1hc`..`\4hc`)

| 16-bit Tag | Channel | 8-bit Equivalent | Style Column (`[V4+ Styles]`) |
|---|---|---|---|
| `\1hc` | Primary (fill) | `\1c` / `\c` | `PrimaryColour16` |
| `\2hc` | Secondary (karaoke) | `\2c` | `SecondaryColour16` |
| `\3hc` | Outline (border) | `\3c` | `OutlineColour16` |
| `\4hc` | Back (shadow / box) | `\4c` | `BackColour16` |

**Normative parsing & animation rules:**

1. **Legacy prefix non-collision:** The tag names `1hc`..`4hc` share no prefix with any existing ASS v4+ or VSFilterMod tag and use no parentheses or commas, so legacy `libass`, VSFilter, xy-VSFilter, MPC-HC, and unmodified Aegisub silently ignore them both directly and inside `\t(...)`.
2. **Legacy fallback pattern:** Authors and editors SHOULD emit the nearest 8-bit tag immediately before the 16-bit tag:
   `{\1c&H80A0C0&\1hc&H8012A034C056&}`
3. **Last-tag-wins:** Any `\1c`..`\4c` (or `\c`) appearing *after* `\1hc`..`\4hc` MUST overwrite both the 8-bit and 16-bit color (`257 * v`).
4. **Empty argument reset:** `\1hc`..`\4hc` or `\1c`..`\4c` (or `\c`) with an empty argument MUST reset that channel to the active style's 16-bit color (or `257 *` its 8-bit color). `\r` MUST reset all 4 channels to the target style.
5. **Invalid tags:** Malformed `\1hc`..`\4hc` arguments MUST be ignored (leaving any preceding `\1c` or prior color intact) and SHOULD emit a warning (rate-limited to at least the first invalid tag per track).
6. **`\t(...)` animation:**
   - `\t(..., \1hc...)` MUST interpolate each 16-bit channel in floating point (`old * (1 - pwr) + new * pwr`, clamped to `[0, 65535]`, `NaN -> 0`) and update the 8-bit rounded color for `ass_render_frame()`.
   - **Single-animation fallback replacement:** Within the *same* `\t(...)` block, if a `\1hc`..`\4hc` tag follows a `\1c`..`\4c` (or `\c`) tag for the same channel (with no intervening reset), the 16-bit tag MUST replace that 8-bit tag's animation (interpolating once from the pre-`\1c` color rather than applying `pwr` twice). This replacement MUST NOT cross `\t(...)` boundaries.
   - Scripts that never use 16-bit colors MUST continue using exact legacy 8-bit `change_color()` so `ass_render_frame()` remains bit-identical.
7. **Selective style overrides:** `ASS_OVERRIDE_BIT_COLORS` and `ASS_OVERRIDE_FULL_STYLE` replace style colors (clearing 16-bit style colors for overridden events) and do not suppress inline `\1hc`..`\4hc` tags, matching `\1c`..`\4c`.
8. **Alpha independence:** Alpha remains 8-bit (`\1a`..`\4a`, `\alpha`, `\fad`, `\fade`, and the alpha byte of `PrimaryColour`..`BackColour`). Changing RGB via `\1hc`..`\4hc` MUST preserve alpha; changing alpha MUST preserve 16-bit RGB.
9. **Run splitting, karaoke & borders:** Adjacent glyphs whose 16-bit colors differ (even when their rounded 8-bit colors match) MUST NOT merge into one run. `\k`, `\kf`, `\ko`, `\bord`, `\shad`, and `BorderStyle=4` background boxes MUST all preserve 16-bit RGB.

### 4.3 Optional `[V4+ Styles]` Columns

Four optional columns MAY be included in `[V4+ Styles]`'s `Format:` line: `PrimaryColour16`, `SecondaryColour16`, `OutlineColour16`, and `BackColour16`.

1. **Empty cells:** Leading/trailing whitespace is trimmed. An empty trimmed cell MUST be silently ignored (meaning "not set; use the 8-bit column") with **no warning**, so normal 8-bit styles can coexist with 16-bit styles in the same `Format:` table.
2. **Invalid non-empty cells:** MUST be ignored with `MSGL_WARN`, leaving the 8-bit color intact.
3. **Column order & `ScaledBorderAndShadow`:** Columns MAY appear in any order in `Format:`, though placing them after standard columns and setting `ScaledBorderAndShadow` explicitly in `[Script Info]` is RECOMMENDED for maximum compatibility with existing parsers.
4. **Application style overrides:** `ass_process_force_style()` MUST support `*Colour16` overrides, and overriding `*Colour` MUST clear any previously set `*Colour16` on that channel.
5. **C API mutation invariance & ABI:** `sizeof(ASS_Style)` MUST NOT change. If an application mutates `ASS_Style.PrimaryColour` (etc.)'s RGB bits directly via the C API after parsing, the renderer MUST detect that the 8-bit RGB no longer matches the parsed fallback and use the application's mutated color (`257 * v`) instead of the stale 16-bit color. Mutating only the alpha byte MUST preserve the 16-bit RGB.

---

## 5. Color Glyphs (`ASS_FEATURE_COLOR_GLYPHS`)

When `ASS_FEATURE_COLOR_GLYPHS` is enabled on an `ASS_Track` (off by default to preserve legacy compatibility):

1. **Supported OpenType tables:** `CBDT`/`CBLC` (PNG bitmap strikes), `sbix` (PNG bitmap strikes), `COLR`v0 (layered palette glyphs), and `COLR`v1 (paint graph with linear/radial/sweep gradients, transforms, clips, all 28 Porter-Duff/separable/non-separable blend modes, and `0xFFFF` foreground text color).
2. **Color source tagging:** Inherent font colors are always sRGB (`ASS_COLOR_FONT`) and MUST NOT be subject to `YCbCr Matrix` color mangling. Script-colored text, borders, shadows, and COLR `0xFFFF` layers remain `ASS_COLOR_SCRIPT` (except inside non-linear COLRv1 blend modes, where `0xFFFF` blends in sRGB prior to player color conversion).
3. **Unicode emoji handling:** Variation selectors `U+FE0E` (monochrome text preference) and `U+FE0F` (emoji color preference), ZWJ sequences, Fitzpatrick skin-tone modifiers, regional indicator flags, and keycap sequences MUST be kept intact across shaping runs (including emoji-only lines).
4. **Legacy API:** `ass_render_frame()` continues to return monochrome masks only; color glyphs require `ASS_Compositor`.

---

## 6. Reference Player & Compositor Rendering Model

### 6.1 Compositor Pixel Format & Blending (`ASS_Compositor`)

- Premultiplied alpha (`R, G, B <= A`; `A = 0` transparent, max = opaque), drawn in list order with standard `OVER`: `dst = src + (1 - src_a) * dst`.
- Internal accumulation MUST use at least 16 bits per component (`uint16_t`) before optional rounding to 8-bit output (`ASS_PIXFMT_RGBA8` / `ASS_PIXFMT_BGRA8`).
- For HDR typesetting (`PQ` or `HLG`), players MUST use `ASS_PIXFMT_RGBA16` and blend in the video's transfer encoding (PQ or HLG), **not** linear light. *(Rationale: with 8-bit glyph/blur masks, linear-light blending of a 1,000-nit glow jumps from 0 to 3.92 nits = `166.3 ΔE_ITP` at `alpha = 1/255`, whereas 16-bit PQ blending gives a smooth `2.12 ΔE_ITP` transition and `≤ 0.3` of a 10-bit step precision.)*

### 6.2 Player Color-Space Mapping Matrix

| Script | Video | `ASS_ROLE_TYPESETTING` | `ASS_ROLE_DIALOGUE` |
|---|---|---|---|
| **HDR (`PQ`/`HLG`)** | **HDR (`PQ`/`HLG`)** | Convert to video's primaries & transfer (16-bit `RGBA16`); blend **before tone mapping** and **after peak detection** & scaling. | Keep SDR (`sRGB`), anchored to script `Reference White` (or player `--sub-hdr-peak`, default 203 cd/m²); draw **after tone mapping**. |
| **HDR (`PQ`/`HLG`)** | **SDR** | Tone-map to video SDR space using ITU-R BT.2390 (assumed 1,000 cd/m² source peak, `Reference White` output max, floored `>= 1.0` cd/m²) + perceptual gamut mapping (IPT/ICtCp). | Treated as standard SDR dialogue. |
| **SDR (declared headers)** | **HDR** | Render in declared SDR primaries/transfer anchored to `Reference White` (or player override). | Same as typesetting (SDR). |
| **SDR (untagged / `Video`)** | **SDR** | **MUST NOT convert** due to color headers (legacy VSFilter / `YCbCr Matrix` behavior unchanged). | Same. |
| **SDR (`Color Match: Generic`)** | **SDR** | Convert from declared script color space to video SDR color space. | Same. |

### 6.3 Exact Multi-Layer Z-Order When HDR Typesetting Covers Dialogue

When an HDR typesetting region $S$ (premultiplied PQ, alpha $\alpha_S$) appears *above* one or more post-tone-mapping regions $D$ (combined opacity $\alpha_D$) over video $V$ with tone-mapping operator $T(\cdot)$:

1. Blend $S$ onto $V$ pre-tone-mapping: $V_1 = S + (1 - \alpha_S) V$, then tone-map to $T(V_1)$.
2. For each pixel where $\alpha_D > 0$ and $\alpha_S > 0$, composite the overlapping stack post-tone-mapping so the final pixel satisfies the exact `SRC_ATOP` decomposition:
   $$P = \alpha_D\, S_{\text{disp}} + (1 - \alpha_S)\, D + (1 - \alpha_D)\, T\big(S + (1 - \alpha_S)\, V\big)$$
   Equivalently, using plain hardware `OVER` (allowing the display pipeline's private tone mapper to process $S$ identically to the video):
   - Scale each underlying `after` layer's effective weight by $\frac{1 - \alpha_S}{1 - \alpha_D \alpha_S}$ (or `0` when $1 - \alpha_D \alpha_S \le 10^{-6}$), and
   - Emit a covering sign patch scaled by $\alpha_D$ (premultiplied color $\alpha_D S$, alpha $\alpha_D \alpha_S$) on top.
3. Any typesetting pixels extending outside the video rectangle (e.g., letterbox/pillarbox black bars) MAY be drawn post-tone-mapping directly (zero drift over 0-nit black).

---

## 7. Public C API & ABI Contract

- **ABI-extensible structs** (new fields appended at end only): `ASS_Track`, `ASS_Region`, `ASS_Frame`, `ASS_Image`.
- **ABI-frozen array element structs** (`sizeof` MUST NOT change): `ASS_Style`, `ASS_Event`.
- **Thread safety & lifetimes:**
  - `ASS_Frame` is immutable and atomically reference-counted (`ass_frame_ref` / `ass_frame_unref` are safe on any thread and may outlive `ASS_Compositor`, `ASS_Renderer`, and `ASS_Library`).
  - `ASS_Compositor` MUST be freed before its `ASS_Renderer`. Multiple compositors MAY share one `ASS_Renderer` sequentially (not concurrently).
  - `ass_compositor_render()` sets `detect_change` to `0` (identical), `1` (positions only, identical region `id`s and stacking order), or `2` (content, role, z-order, or 16-bit color changed).

---

## 8. Conformance Profiles & Test Suite

Three conformance profiles are defined and verified by `conformance/`:

1. **Profile A — Parser Conformance:** `[Script Info]` headers (`01`, `02`), role tags (`03`), `\1hc`..`\4hc` and `*Colour16` syntax & error handling (`05`, `06`), C API mutation & ABI checks.
2. **Profile B — Compositor Conformance:** Role isolation & z-order (`04`), 16-bit animations/karaoke/borders/boxes (`07`), 10-bit & 12-bit ITU-R BT.2100 PQ exact round-trip (`ΔE_ITP < 0.02`, `08`), `detect_change` semantics, and legacy `ass_render_frame()` 8-bit fallback accuracy.
3. **Profile C — Player Conformance (Informative / Reference):** End-to-end HDR playback script (`09_hdr_player_reference.ass`) validating pre-tone-mapping translucent HDR signs (`avg ΔE_ITP ≤ 2.0`), 10-bit patch matching (`0` 10-bit step error), HDR-over-fading-dialogue z-order, and SDR-on-SDR invariance.

See [`conformance/README.md`](../conformance/README.md) and [`conformance/manifest.json`](../conformance/manifest.json) for build and execution instructions.
