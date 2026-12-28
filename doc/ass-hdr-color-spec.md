# ASS HDR, Wide Color Gamut, Role Separation, Groups & Color Glyph Extension Specification

**Version:** 1.4 (Draft)  
**Status:** Experimental Reference Specification — currently implemented only in the `cloakedkeys` reference forks (`cloakedkeys/libass`, `cloakedkeys/mpv`, `cloakedkeys/FFmpeg`, `cloakedkeys/vlc`, `cloakedkeys/Aegisub`), not yet upstream  
**Date:** 2026-12-28  

---

## 1. Scope & Conformance Notation

This specification defines a backward-compatible extension suite for SubStation Alpha v4+ (ASS) subtitle scripts, renderers, and video players to support:

1. **Color space & HDR metadata headers** in `[Script Info]` (`Color Primaries`, `Transfer Function`, `Reference White`, `Peak Luminance`, `Color Match`).
2. **Dialogue vs. typesetting role separation** (`{dialogue}`, `{ts}`, `[Script Info]` `Style Role:`, and automatic classification) integrated with selective style overrides while preserving layout and stacking order.
3. **Toggleable event content groups** (`{group:...}`, `[Script Info]` `Style Group:`, `ass_track_get_group()`, `ass_track_set_group_hidden()`, `ass_track_is_event_hidden()`, and hidden-aware `ass_step_sub()`).
4. **16-bit per-channel script colors** (`\1hc`..`\4hc` override tags, and Aegisub-safe `[Script Info]` `Style *Colour16:` headers), lossless for 8-, 10-, and 12-bit ITU-R BT.2100 signals.
5. **Color glyphs & RGB tinting** (OpenType `CBDT`/`CBLC`, `sbix`, `COLR`v0, `COLR`v1, and `\mul&HBBGGRR&`) with separate sRGB font color management, rules for which characters are drawn in color, and event-level emoji detection (`ass_track_event_has_emoji()`).
6. **Reference compositor & player rendering model**, including 16-bit premultiplied compositing, split-resolution typesetting (`ass_compositor_set_role_size()`), pre-color-management blending for both HDR and color-managed SDR typesetting (ICC profiles, LUTs, gamut/transfer conversion), exact multi-layer dialogue overlap, and normative HDR→SDR adaptation (`ass_track_color_to_sdr()` / `ass_set_hdr_to_sdr()`).
7. **Guidance for editors**, so that markers, headers, and 16-bit colors survive editing (Section 9).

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

## 2. `[Script Info]` Color & Style Metadata Headers

Five optional color metadata headers MAY appear in `[Script Info]`: `Color Primaries`, `Transfer Function`, `Reference White`, `Peak Luminance`, and `Color Match`. All five are independent of each other and of `YCbCr Matrix`. A compliant renderer MUST parse and expose them without altering legacy `ass_render_frame()` pixel output.

In addition, six repeatable `[Script Info]` style-metadata headers (`Style Role`, `Style Group`, `Style PrimaryColour16`, `Style SecondaryColour16`, `Style OutlineColour16`, `Style BackColour16`) MAY attach extended attributes to named styles without adding columns to `[V4+ Styles]` (Section 2.7).

### 2.1 Syntax & Parsing Rules

```abnf
header-line   = field-name ":" *WSP field-value *WSP
field-name    = "Color Primaries" / "Transfer Function"
              / "Reference White" / "Peak Luminance" / "Color Match"
```

1. **Field-name matching** in `[Script Info]` is exact-case up to `:` (matching existing ASS `[Script Info]` headers such as `YCbCr Matrix:`). Application overrides (`ass_process_force_style()`) match field names case-insensitively.
2. **Leading and trailing whitespace** around `field-value` MUST be stripped (`skip_spaces` / `rskip_spaces`).
3. **Enum values** (`Color Primaries`, `Transfer Function`, `Color Match`) MUST be matched case-insensitively across the full trimmed string length (partial prefixes MUST NOT match):
   - An empty trimmed value (or missing header) MUST yield `0` (`*_DEFAULT`).
   - Any non-empty unrecognized value MUST yield `1` (`*_UNKNOWN`).
4. **Duplicate headers:** If a scalar color header appears more than once in `[Script Info]`, the parser MUST emit a duplicate-header warning and the **last** occurrence MUST win (even if the last occurrence is invalid).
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

### 2.4 `Reference White` & `Peak Luminance`

- **`Reference White`** (`double ASS_Track.ReferenceWhite`): Luminance of SDR diffuse white in cd/m² (nits).
- **`Peak Luminance`** (`double ASS_Track.PeakLuminance`, available when `ass_library_version() >= 0x01705002`): Luminance of the brightest typesetting color in cd/m² (nits), used only when HDR typesetting is tone-mapped to SDR without an HDR video stream. Authors SHOULD declare the brightest color actually used in signs rather than the mastering display's nominal peak.
- **Parsing (shared luminance parser):** Parsed as a C-locale floating-point number (`ass_strtod`). After trimming leading and trailing whitespace, the entire trimmed string MUST be consumed (e.g., `203 nits` and `203,5` are invalid).
- **Valid range:** Strictly greater than `0` and less than or equal to `10000` (`0 < val <= 10000`, finite; `NaN`, `±Inf`, `0`, `-0`, negative values, and values `> 10000` MUST yield `0`).
- **Defaults & floors:** `0` denotes missing or invalid. Players SHOULD default unspecified `Reference White` to `203` cd/m² (ITU-R BT.2408), default unspecified `Peak Luminance` to `1000` cd/m², floor tiny positive `Reference White` values to a safe displayable floor (RECOMMENDED: `>= 1.0` cd/m²), and clamp effective tone-mapping peak to `max(peak, reference_white)`.

### 2.5 `Color Match`

| Header Value (case-insensitive) | C Enum (`ASS_ColorMatch`) | Semantics |
|---|---|---|
| *(missing or empty)* | `ASS_COLOR_MATCH_DEFAULT` (`0`) | Unspecified (treated as `Video` for SDR-on-SDR safety) |
| *(unrecognized)* | `ASS_COLOR_MATCH_UNKNOWN` (`1`) | Unspecified |
| `Video` | `ASS_COLOR_MATCH_VIDEO` (`2`) | Authored to match a specific video stream |
| `Generic` | `ASS_COLOR_MATCH_GENERIC` (`3`) | Independent of any specific video stream |

### 2.6 Interaction with `YCbCr Matrix` & SDR-on-SDR Invariance

1. **SDR-on-SDR invariance:** When both script and video are SDR, players MUST NOT convert script colors due to `Color Primaries`, `Transfer Function`, `Reference White`, or `Peak Luminance` unless `ColorMatch == ASS_COLOR_MATCH_GENERIC`. Otherwise, color-matched SDR typesetting could break due to imprecise container or script tags.
2. **HDR and `Generic` scripts without `YCbCr Matrix`:** When `TransferFunction` is `ASS_TRANSFER_PQ` or `ASS_TRANSFER_HLG`, or `ColorMatch == ASS_COLOR_MATCH_GENERIC`, and `YCbCrMatrix == YCBCR_DEFAULT`, players MUST treat `YCbCr Matrix` as `None` (no legacy VSFilter BT.601 color mangling).

### 2.7 Repeatable `[Script Info]` Style Headers (`Style <Property>:`)

Unmodified Aegisub rejects `[V4+ Styles]` lines containing more than the 23 standard columns, and legacy `libass` flips `ScaledBorderAndShadow`'s default from `0` to `1` whenever `Format:` is non-standard. Therefore, extended style properties (`Role`, `Group`, and 16-bit colors) use repeatable `[Script Info]` headers that Aegisub preserves on save, Matroska preserves in `CodecPrivate`, and legacy renderers ignore:

```abnf
style-header  = "Style " style-prop ":" *WSP prop-value *WSP "=" style-list
style-prop    = "Role" / "Group"
              / "PrimaryColour16" / "SecondaryColour16"
              / "OutlineColour16" / "BackColour16"
style-list    = [ style-name *( "," style-name ) ]
```

**Normative rules:**
1. **Unambiguous split:** The parser MUST split on the **first** `=` after `:`. Because `prop-value` cannot contain `=` and ASS style names cannot contain `,`, style names containing `=` (e.g., `A=B`) are unambiguous.
2. **Whitespace & style normalization:** ASCII spaces and tabs around `prop-value` and around each comma-separated `style-name` MUST be trimmed. Empty list entries (e.g., `Sign,,Top` or empty list `Typesetting=`) MUST be silently ignored. Style names MUST be normalized identically to event style lookup (stripping leading `*`, matching `Default` case-insensitively, matching all other names exact-case).
3. **Order & duplicates:** Headers MAY be repeated and MAY appear before or after `[V4+ Styles]`. If the same style is listed multiple times for the same property, the **last** occurrence MUST win. Headers apply to styles as soon as each style is defined (including the implicit `Default` style) and work identically across external files and Matroska (`ass_process_codec_private()` + `ass_process_chunk()`).
4. **Diagnostics:** An invalid `prop-value` or missing `=` MUST be ignored with one `MSGL_WARN` per line. Unknown `Style <Other>:` headers MUST be ignored silently. Any listed style name that does not match any defined style MUST emit one `MSGL_WARN` once event processing begins (`process_events_line()` or `ass_process_chunk()`).
5. **Event-level binding:** Extended style properties belong to the event's declared `Style`; inline `\r` tags MUST NOT alter an event's role or group.

---

## 3. Roles, Selective Style Overrides & Content Groups

Every composited region carries an `ASS_RegionRole`:

- `ASS_ROLE_DIALOGUE` (`0`): Subtitle text intended as a UI-like overlay (constant SDR brightness on HDR video; eligible for selective style overrides).
- `ASS_ROLE_TYPESETTING` (`1`): Signs, captions, and graphic elements intended to integrate seamlessly with the video picture (matched to video color space and color management; exempt from selective style overrides).

### 3.1 Event Markers & Role Classification Rules

An event's `Text` MAY begin at byte offset 0 with zero or more consecutive marker blocks in any order, optionally preceded by a single reference to extra data:

```abnf
event-start     = [ extradata ] leading-markers
extradata       = "{" 1*( "=" 1*DIGIT ) "}"
leading-markers = *( "{dialogue}" / "{ts}" / "{group:" group-name "}" )
```

**Extra data:** If an automation script stores data for a line, Aegisub writes a comment such as `{=1}` or `{=1=23}` at the very start of `Text` when saving. Neither authors nor scripts can place a marker before it. Therefore, one such comment at byte offset 0 MUST be skipped before scanning for markers. It MUST NOT be skipped a second time or after a marker, and anything other than this exact syntax is an ordinary comment:

| Start of `Text` | Markers found |
|---|---|
| `{=1}{ts}`, `{=1=23}{group:Songs}{ts}` | all of them |
| `{=1}{=2}{ts}` | none |
| `{ts}{=1}{group:Songs}` | only `{ts}` |
| `{=}{ts}`, `{=1 }{ts}`, `{=a}{ts}` | none |

Marker scanning stops immediately at the first byte sequence that is not an exact valid marker. If the same marker kind (role or group) appears more than once among leading markers, the **first** valid marker of that kind MUST win.

For each `ASS_Event`, role classification MUST proceed in this exact order:

1. Leading `{dialogue}` marker → `ASS_ROLE_DIALOGUE`; leading `{ts}` marker → `ASS_ROLE_TYPESETTING`.
2. Style role set via `[Script Info]` `Style Role: <Dialogue|Typesetting>=<styles>` (or `ass_process_force_style()` `<Style>.Role=<Dialogue|Typesetting|empty>`).
3. Automatic heuristic: `ASS_ROLE_TYPESETTING` if `state->explicit` is true (explicit positioning `\pos`/`\move`/`\org`, `\clip`/`\iclip`, drawings `\p`/`\pbo`, or scrolling effects), and `ASS_ROLE_DIALOGUE` otherwise.

`ass_track_get_event_role(track, index)` (`LIBASS_VERSION >= 0x01705006`) returns this role without rendering, including for hidden events. It MUST return `ASS_ROLE_DIALOGUE` if `track == NULL` or `index` is invalid. An event with `Text == NULL` MUST be treated as empty text, so its style and effect still determine its role.

**Strictness & selective style overrides:**
- Case variants (`{TS}`, `{Dialogue}`), interior whitespace (`{ts }`, `{ ts}`), prefixes (`{tsk}`, `{dialogues}`), mixed blocks (`{ts\b1}`, `{\b1}{ts}`), and mid-line occurrences (`Te{ts}xt`) are ordinary ASS comments and MUST NOT trigger markers.
- **Role controls selective style overrides; `state->explicit` controls layout:**
  - `ass_set_selective_style_override_enabled()` MUST consult `state->role` (not `state->explicit`): dialogue events receive user style overrides and selective font scaling (`ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE`), while typesetting events do not.
  - `state->explicit` MUST NOT be altered by role markers or `Style Role:`. All layout behavior (margins/black bars, clipping, line position, scrolling) stays unchanged.
  - When `state->explicit` is set on a dialogue event (e.g., `{dialogue}{\pos(...)}` or `{dialogue}{\clip(...)}`), `ASS_OVERRIDE_BIT_ALIGNMENT` and `ASS_OVERRIDE_BIT_MARGINS` (including as part of `ASS_OVERRIDE_FULL_STYLE`) MUST be suppressed so user overrides change font/colors without moving the line out of its position or clip.
  - **Legacy invariance:** With selective override bits set to `0` (`ASS_OVERRIDE_DEFAULT`), `ass_render_frame()` MUST be bit-identical regardless of role markers or `Style Role:`. With a newly initialized renderer (`ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE` enabled) at default `font_scale == 1.0`, `ass_render_frame()` MUST likewise remain bit-identical.

### 3.2 Compositing, Z-Order & Resource Bounds

1. **Role isolation:** A compositor MUST NOT mix `ASS_ROLE_DIALOGUE` and `ASS_ROLE_TYPESETTING` images into the same `ASS_Region`, except under the pathological overflow cap below.
2. **Exact draw order:** Regions MUST be emitted in painter's order (back to front). An image MAY join an earlier batch of the same role if and only if its bounding rectangle has zero area overlap (`common_area == 0`) with every intervening batch.
3. **Cache & change detection:** A region's role is part of its identity. If a region changes role while keeping identical pixels and position, the compositor MUST NOT reuse its `id` and MUST report `detect_change = 2`.
4. **Per-role color conversion:** The color callback `convert(rgb, source, role, data)` receives the region's `role`. Font color LUTs MUST be maintained independently per role so `ASS_COLOR_FONT` glyphs (e.g., sRGB emoji) can convert to PQ in typesetting regions and remain sRGB in dialogue regions within the same frame.
5. **Pathological overflow cap:** To bound memory on adversarial scripts with hundreds of alternating overlapping layers, a compositor MAY cap the number of batches (reference: `32`), frame regions (reference: `128`), and total batch area (reference: `4` full frames + at most `1` frame in the final catch-all batch). When the cap triggers, draw order MUST remain exact and all pixels in the catch-all region MUST be converted using that region's declared `role` so the region retains a single consistent color space. Roles with different sizes (Section 6.4) or pixel formats (Section 6.1) MUST NOT be mixed; then, draw order MAY degrade instead.

### 3.3 Event Content Groups & Filtering

Content groups allow players to independently hide or show categories of lines (e.g., `Dialogue`, `Signs`, `Songs`, `Logos`) without requiring separate subtitle tracks, for both `ass_render_frame()` and `ASS_Compositor`.

1. **Group name validity:** After trimming leading and trailing ASCII spaces and tabs, a group name MUST be non-empty and MUST NOT contain `=`, `\`, or `}`. Matching MUST be ASCII case-insensitive. Standard recommended names are `Dialogue`, `Signs`, `Songs`, and `Logos`.
2. **Group precedence (single group per event):**
   1. Leading event marker `{group:<Name>}` (combinable in any order with `{dialogue}`/`{ts}`).
   2. Style group via `[Script Info]` `Style Group: <Name>=<styles>` (or `ass_process_force_style()` `<Style>.Group=<Name|empty>`).
   3. Default group derived from the event's role: `"Dialogue"` for `ASS_ROLE_DIALOGUE`, `"Signs"` for `ASS_ROLE_TYPESETTING`.
   Because every event has exactly one group, hiding `Dialogue` MUST NOT hide an event whose explicit group is `Songs`.
3. **Enumeration API (`ass_track_get_group(track, index)`):**
   - Index `0` MUST always return `"Dialogue"` and index `1` MUST always return `"Signs"` (even on an empty track).
   - Custom groups follow at indices `2..` in discovery order (case of first occurrence preserved), up to a cap of `256` custom groups.
   - `track == NULL`, negative indices, or out-of-range indices MUST return `NULL`. Returned pointers MUST remain valid and indices stable until `ass_free_track(track)`.
4. **Hiding API (`ass_track_set_group_hidden(track, name, hidden)`):**
   - Returns `0` on success, negative if `track == NULL`, the name is invalid (`NULL`, empty, or containing `=`, `\`, `}`), or on allocation failure.
   - MAY be called before the group has been seen in the track (essential for streaming/Matroska) and after manual track edits.
   - Hidden events MUST be skipped prior to layout and collision placement so remaining lines render identically to a track omitting those events.
   - Changing the hidden set MUST reset stored event collision positions (`render_priv`) and report `detect_change = 2` on the next affected render (both `ass_render_frame()` and `ass_compositor_render()`).
5. **Event visibility query & stepping (`LIBASS_VERSION >= 0x01705003`):**
   - `ass_track_is_event_hidden(track, index)` MUST return `1` if `track->events[index]` belongs to a currently hidden group and `0` otherwise. `track == NULL` or invalid indices (`index < 0` or `index >= track->n_events`) MUST return `0`. An event with `Text == NULL` MUST be treated like empty text (still resolving its style's group or default `"Dialogue"`).
   - `ass_step_sub()` MUST skip hidden events when stepping forward or backward, and MUST stay at the last visible event rather than wrapping if fewer than `|movement|` visible events remain.
   - Players exposing plaintext/timing features (e.g., `sub-text`, `sub-start`/`sub-end`, `sub-lines`, `sub-seek`, `--sub-fix-timing`, `--sub-ass=no`, `--sub-ass-override=strip`) SHOULD consult `ass_track_is_event_hidden()` so hidden groups are omitted consistently.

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

| 16-bit Tag | Channel | 8-bit Equivalent | `[Script Info]` Header |
|---|---|---|---|
| `\1hc` | Primary (fill) | `\1c` / `\c` | `Style PrimaryColour16` |
| `\2hc` | Secondary (karaoke) | `\2c` | `Style SecondaryColour16` |
| `\3hc` | Outline (border) | `\3c` | `Style OutlineColour16` |
| `\4hc` | Back (shadow / box) | `\4c` | `Style BackColour16` |

**Normative parsing & animation rules:**

1. **Legacy prefix non-collision:** The tag names `1hc`..`4hc` share no prefix with any existing ASS v4+ or VSFilterMod tag and use no parentheses or commas, so legacy `libass`, VSFilter, xy-VSFilter, MPC-HC, and unmodified Aegisub silently ignore them both directly and inside `\t(...)`.
2. **Legacy 8-bit pairing:** Authors and editors SHOULD emit the nearest 8-bit tag immediately before the 16-bit tag:
   `{\1c&H80A0C0&\1hc&H8012A034C056&}`  
   Note that in an HDR (`PQ` or `HLG`) script, `\1c`..`\4c` represent 8-bit values in the script's declared HDR transfer space (not SDR sRGB).
3. **Last-tag-wins:** Any `\1c`..`\4c` (or `\c`) appearing *after* `\1hc`..`\4hc` MUST overwrite both the 8-bit and 16-bit color (`257 * v`).
4. **Empty argument reset:** `\1hc`..`\4hc` or `\1c`..`\4c` (or `\c`) with an empty argument MUST reset that channel to the active style's 16-bit color (or `257 *` its 8-bit color). `\r` MUST reset all 4 channels to the target style.
5. **Invalid tags:** Malformed `\1hc`..`\4hc` arguments MUST be ignored (leaving any preceding `\1c` or prior color intact) and SHOULD emit a warning (rate-limited to at least the first invalid tag per track).
6. **`\t(...)` animation:**
   - `\t(..., \1hc...)` MUST interpolate each 16-bit channel in floating point (`old * (1 - pwr) + new * pwr`, clamped to `[0, 65535]`, `NaN -> 0`) and update the 8-bit rounded color for `ass_render_frame()`.
   - **Single-animation fallback replacement:** Within the *same* `\t(...)` block, if a `\1hc`..`\4hc` tag follows a `\1c`..`\4c` (or `\c`) tag for the same channel (with no intervening reset), the 16-bit tag MUST replace that 8-bit tag's animation (interpolating once from the pre-`\1c` color rather than applying `pwr` twice). This replacement MUST NOT cross `\t(...)` boundaries.
   - Scripts that never use 16-bit colors MUST continue using exact legacy 8-bit `change_color()` so `ass_render_frame()` remains bit-identical.
7. **Selective style overrides:** `ASS_OVERRIDE_BIT_COLORS` and `ASS_OVERRIDE_FULL_STYLE` replace style colors (clearing 16-bit style colors for overridden dialogue events) and do not suppress inline `\1hc`..`\4hc` tags, matching `\1c`..`\4c`.
8. **Alpha independence:** Alpha remains 8-bit (`\1a`..`\4a`, `\alpha`, `\fad`, `\fade`, and the alpha byte of `PrimaryColour`..`BackColour`). Changing RGB via `\1hc`..`\4hc` MUST preserve alpha; changing alpha MUST preserve 16-bit RGB.
9. **Run splitting, karaoke & borders:** Adjacent glyphs whose 16-bit colors differ (even when their rounded 8-bit colors match) MUST NOT merge into one run. `\k`, `\kf`, `\ko`, `\bord`, `\shad`, and `BorderStyle=4` background boxes MUST all preserve 16-bit RGB.

### 4.3 Style 16-Bit Colors (`[Script Info]` Headers)

1. **Syntax:** 16-bit style colors are declared via `Style PrimaryColour16:`..`Style BackColour16:` (Section 2.7), e.g.:
   `Style PrimaryColour16: &H8012A034C056&=Sign,Sign Small`  
   This preserves full open/save compatibility with unmodified Aegisub and avoids altering `ScaledBorderAndShadow`'s default in older `libass`.
2. **No `[V4+ Styles]` columns:** `[V4+ Styles]` has no columns for 16-bit colors. Renderers MUST NOT assign a meaning to columns named `PrimaryColour16`..`BackColour16`, and MUST ignore them like any other unknown column.
3. **Fallback & invalid values:** `[V4+ Styles]` SHOULD contain the nearest 8-bit color for all other programs. Empty and invalid values MUST be ignored as described in Section 2.7, leaving the color of the style or of a previous valid header intact.
4. **Forced styles:** `ass_process_force_style()` overrides the headers, and accepts the same names (e.g., `Sign.PrimaryColour16=&H8012A034C056&`). Overriding `*Colour` clears any `*Colour16` on that channel.
5. **C API mutation invariance & ABI:** `sizeof(ASS_Style)` MUST NOT change. If an application mutates `ASS_Style.PrimaryColour` (etc.)'s RGB bits directly via the C API after parsing, the renderer MUST detect that the 8-bit RGB no longer matches the parsed fallback and use the application's mutated color (`257 * v`) instead of the stale 16-bit color. Mutating only the alpha byte MUST preserve the 16-bit RGB.

---

## 5. Color Glyphs (`ASS_FEATURE_COLOR_GLYPHS`) & RGB Tinting (`\mul`)

When `ASS_FEATURE_COLOR_GLYPHS` is enabled on an `ASS_Track` (off by default in the library to preserve legacy compatibility; players drawing with `ASS_Compositor` SHOULD enable it by default, see Section 6.2):

1. **Supported OpenType tables:** `CBDT`/`CBLC` (PNG bitmap strikes), `sbix` (PNG bitmap strikes), `COLR`v0 (layered palette glyphs), and `COLR`v1 (paint graph with linear/radial/sweep gradients, transforms, clips, all 28 Porter-Duff/separable/non-separable blend modes, and `0xFFFF` foreground text color). In `COLR`v1, `PaintComposite` groups suspend enclosing clip masks while painting children and composite using `(1 - m) * dst + m * composite(mode, dst, src)` on pop; inverted or empty `ClipBox` rectangles clip out all content, and non-integer axis-aligned `ClipBox` edges are antialiased.
2. **Color source tagging:** Inherent font colors are always sRGB (`ASS_COLOR_FONT`) and MUST NOT be subject to `YCbCr Matrix` color mangling. Script-colored text, borders, shadows, and COLR `0xFFFF` layers remain `ASS_COLOR_SCRIPT` (except inside non-linear COLRv1 blend modes, where `0xFFFF` blends in sRGB prior to player color conversion).
3. **Unicode emoji handling:** Variation selectors `U+FE0E` (monochrome text preference) and `U+FE0F` (emoji color preference), ZWJ sequences, Fitzpatrick skin-tone modifiers, regional indicator flags, and keycap sequences MUST be kept intact across shaping runs (including emoji-only lines).
4. **Legacy API:** `ass_render_frame()` continues to return monochrome masks only; color glyphs require `ASS_Compositor`.
5. **Switching:** Unlike other features, `ASS_FEATURE_COLOR_GLYPHS` MAY be enabled or disabled between any two frames (e.g., once a line containing emoji arrives during playback). Each frame MUST render identically to one in which the feature had never changed, and any frame whose output changes as a result MUST report `detect_change = 2`.

### 5.1 Inherent Color Multiplication Tag (`\mul`)

```abnf
mul-tag   = "\mul" [ color8-exact ]
color8-exact = [ "&" ("H" / "h") ] 6HEXDIG [ "&" ]
; Layout: BB GG RR (exact 6 hex digits, BGR order)
```

1. **Opt-in & legacy safety:** `\mul` MUST ONLY be parsed when `ASS_FEATURE_COLOR_GLYPHS` is enabled; otherwise it is treated as an unknown tag with zero warnings. The tag name `mul` does not share a prefix with any existing ASS tag (`\c`, `\move`, etc.), so legacy `libass`, MPC-HC, and xy-VSFilter safely ignore it (unlike `\cmul`, which prefix-matches `\c`).
2. **Semantics:** Multiplies inherent glyph RGB channels (`PLANE_RED`, `PLANE_GREEN`, `PLANE_BLUE`) by the tag's BGR factor (white `&HFFFFFF&` = identity default). It MUST NOT affect alpha, `\1c` text, borders, shadows, or pure `0xFFFF` text-colored COLR parts (for non-linear COLRv1 blend modes where text color is baked into inherent planes, `\mul` affects the blended result).
3. **Pre-conversion sRGB order:** Multiplication MUST occur in **sRGB before** applying the player's `ass_compositor_set_color_func()` / `33³` color LUT, so emoji fade to black at the same visual rate as text even on PQ or linear-light output.
4. **Reset, animation & errors:** Empty `\mul` and `\r` MUST reset the factor to white (`0xFFFF, 0xFFFF, 0xFFFF`). `\t(..., \mul...)` MUST interpolate in 16-bit precision. Malformed arguments MUST be ignored with a rate-limited warning. Region keys MUST include the tint factor only when inherent colors are present (`detect_change = 2` on animated tint of color glyphs, `0` on monochrome text).

### 5.2 Which Characters Are Drawn in Color

The first matching rule applies:

| Character | Result |
|---|---|
| Followed by `U+FE0F` | A color glyph is preferred, regardless of the character |
| Followed by `U+FE0E` | A monochrome glyph is preferred, regardless of the character |
| Part of a sequence with ZWJ, a skin-tone modifier, or a keycap (`U+FE0F U+20E3`) | A single color font for the entire sequence, because it cannot be combined otherwise |
| Present in the font requested by name | That font's glyph, rendered in color if it has color data |
| `Emoji_Presentation=Yes` (e.g., 😀 `U+1F600`, ⭐ `U+2B50`, and flags) | A color emoji font |
| Everything else (e.g., ❤ `U+2764`, ★ `U+2605`, ♪ `U+266A`) | **Identical** to having the feature disabled: same font, text color |

1. **Symbols remain unchanged:** Many existing scripts use symbols such as `★`, `♥`, or `♪` in complex signs. For the final row, fonts MUST be searched in the same order as when the feature is disabled, even if an emoji font is already active for another character.
2. **No invisible glyphs:** If the glyph selected by these rules has no visible outline without its inherent colors, or if no monochrome glyph exists, the color glyph MUST be used, even with `U+FE0E`. This applies to bitmap fonts and to `COLR` fonts with empty monochrome outlines (such as newer versions of Noto Color Emoji).
3. **Requested font:** This rule applies only if font selection actually matched the requested font (not a prefix heuristic against a substitute's family name); a fallback substitute for a missing font MUST NOT be considered requested by name, even when the missing font shares a name prefix with the substitute (or when the substitute is a hybrid monochrome/`COLR` font). Consequently, `Fontname: DejaVu Sans` retains DejaVu Sans's monochrome 😀, whereas a missing font or a font lacking that character falls back to a color glyph.
4. **Extended emoji range:** Renderers MAY treat all code points in `U+1F1E6`..`U+1FAFF` as `Emoji_Presentation=Yes`. The reference implementation does so because the remaining code points in that range are either commonly shown as emoji or rarely present in emoji fonts.
5. **Selective compositor activation (`ass_track_event_has_emoji()`):** Players that use the compositor only for certain scripts (Section 6.2) SHOULD use `ass_track_event_has_emoji(track, index)` (`LIBASS_VERSION >= 0x01705008`) instead of reimplementing Unicode scanning. It requires no renderer, ignores override blocks and comments (`{...}`), applies the exact same rules as above (including `U+FE0E`, `U+FE0F`, ZWJ, skin-tone, and keycap sequences), and returns `1` if color glyphs are preferred for any rendered character in the event or `0` otherwise (including when `track == NULL`, `index` is out of range, or `Text == NULL`). Because installed fonts are not consulted, symbols that only render in color due to an explicitly requested color font are not reported. A broader ad-hoc search (e.g., for all symbols) would trigger unnecessary overhead on complex signs without benefit.

---

## 6. Reference Player & Compositor Rendering Model

### 6.1 Compositor Pixel Format & Blending (`ASS_Compositor`)

- Premultiplied alpha (`R, G, B <= A`; `A = 0` transparent, max = opaque), drawn in list order with standard `OVER`: `dst = src + (1 - src_a) * dst`.
- Internal accumulation MUST use at least 16 bits per component (`uint16_t`) before optional rounding to 8-bit output (`ASS_PIXFMT_RGBA8` / `ASS_PIXFMT_BGRA8`).
- **Pixel format per role:** `ass_compositor_set_role_format(comp, role, format)` (`LIBASS_VERSION >= 0x01705007`) sets the format of all regions with a role, which is available as `ASS_Region.format`. `ASS_Frame.format` MUST remain the format passed to `ass_compositor_new()`, which is also the default for each role.
  - Players that need `ASS_PIXFMT_RGBA16` for typesetting SHOULD use an 8-bit format for `sRGB` dialogue. This halves the size of its regions, which usually have the resolution of the display.
  - Pixels MUST be identical to those of a compositor that uses the same format for all roles.
  - Returns `0` on success, or `-1` without modifying state if `role` or `format` is invalid. There is no special value for the default (`ASS_PIXFMT_RGBA8` is `0`): pass the format of the compositor instead.
  - Changing the format MUST trigger `detect_change = 2` on the next `ass_compositor_render()` (setting the identical format MUST NOT). It MUST NOT affect other compositors sharing the same `ASS_Renderer`.
- For HDR typesetting (`PQ` or `HLG`) and pre-color-management SDR blending, players MUST use `ASS_PIXFMT_RGBA16` and blend in the video's transfer encoding (not linear light under 8-bit glyph/blur masks). *(Rationale: with 8-bit masks, linear-light blending of a 1,000-nit glow jumps from 0 to 3.92 nits = `166.3 ΔE_ITP` at `alpha = 1/255`, whereas 16-bit PQ blending gives a smooth `2.12 ΔE_ITP` transition and `≤ 0.3` of a 10-bit step precision.)*
- **Player SPU alpha-mode sanitization, fallback & buffer immutability (`cloakedkeys/vlc` reference model):**
  - Subpicture region formats derived from the destination video format (`RegionFormat()`) MUST explicitly reset `alpha_mode = ALPHA_MODE_STRAIGHT` for non-compositor (`ass_render_frame()`) regions rather than inheriting `p_fmt_dst->alpha_mode`, while `ASS_Compositor` regions override `alpha_mode = ALPHA_MODE_PREMULTIPLIED`.
  - When a display backend does not advertise premultiplied subpicture support (`can_premultiplied_subpictures`) or requires software scaling/chroma conversion, the fallback unpremultiplication pass (`SpuUnpremultiply()`) is defined strictly over packed 8-bit `RGBA`/`BGRA` premultiplied regions and MUST fail safely (log an error, release the source picture, and return `NULL` without passing an unconverted premultiplied region downstream) on unsupported chromas.
  - Once queued, pixel buffers (`p_pixels`) of `ALPHA_MODE_PREMULTIPLIED` subpicture `picture_t` instances (backed by immutable reference-counted `ASS_Frame` bitmaps) MUST remain immutable for the lifetime of the picture, enabling display backends (such as Direct3D 11's `IsUploaded()` cache) to skip redundant GPU texture re-uploads by buffer pointer identity.

### 6.2 Player Color-Space Mapping Matrix

| Script | Video | `ASS_ROLE_TYPESETTING` | `ASS_ROLE_DIALOGUE` |
|---|---|---|---|
| **HDR (`PQ`/`HLG`)** | **HDR (`PQ`/`HLG`)** | Convert to video's primaries & transfer (16-bit `RGBA16`); blend **before tone/gamut mapping** and **after peak detection** & scaling. | Keep SDR (`sRGB`), anchored to script `Reference White` (or player `--sub-hdr-peak`, default 203 cd/m²); draw **after tone mapping**. |
| **HDR (`PQ`/`HLG`)** | **SDR** | Tone-map to video SDR space using ITU-R BT.2390 with **knee offset `1.0`** ($k_s = \max(2m - 1, 0)$, Section 6.5), source peak `max(PeakLuminance or 1000, ReferenceWhite)`, and output white `ReferenceWhite` (default `203`, floored `>= 1.0` cd/m²). Players MAY apply perceptual gamut mapping (e.g., `libplacebo` IPT/ICtCp) or direct BT.709 clipping (`ass_track_color_to_sdr()`). | Always `sRGB`: MUST be converted from BT.709 to the video's primaries. MUST NOT be converted between SDR transfer curves, so that dialogue has the same brightness as in SDR scripts. This is a no-op for BT.709 video. |
| **SDR (declared headers)** | **HDR** | Render in declared SDR primaries/transfer anchored to `Reference White` (or player override). | Same as typesetting (SDR). |
| **SDR (untagged / `Video`)** | **SDR** | **MUST NOT convert** due to color headers (legacy VSFilter / `YCbCr Matrix` behavior unchanged). Match video's effective transfer (including `srgb_input_trc` for sRGB-tagged video). Blend **before color management** whenever a display ICC profile, `--lut`/`--target-lut`, or differing video/output primaries or transfer functions are active. | Same color space; drawn as normal overlays. |
| **SDR (`Color Match: Generic`)** | **SDR** | Convert from declared script color space to video SDR color space (or to sRGB for outputs that expect sRGB subtitles). *(Supported in the `cloakedkeys/mpv`, `cloakedkeys/FFmpeg`, and `cloakedkeys/vlc` forks — not upstream; `cloakedkeys/vlc` converts to sRGB.)* | Same. |

Outputs that only accept SDR subtitles MAY convert HDR typesetting with `ass_track_color_to_sdr()` instead, as in the `cloakedkeys/vlc` fork (not upstream): all subtitles are output as `sRGB`, so bright or saturated signs remain legible on their own, although they do not match HDR video peaks.

**Font colors (`ASS_COLOR_FONT`):** Emoji colors are always `sRGB`, across all rows of this table and for both roles. On HDR video, they are converted to the video's color space in typesetting regions (with white matching dialogue brightness) and remain `sRGB` in dialogue regions. On SDR video, they MUST be converted from BT.709 to the video's primaries, even when script colors MUST NOT be converted: a script can be authored for a specific video, whereas a font cannot. Without this conversion, emoji appear oversaturated on BT.2020 or Display P3 video.

**SDR transfer curves:** Between two SDR color spaces, primaries matter significantly more than transfer curves. Players SHOULD treat `sRGB`, `BT.1886`, and the SDR video's transfer curve as equivalent (`Linear` MUST always be converted). For font colors and `Color Match: Generic`, players MAY also convert between SDR transfer curves. *(The `cloakedkeys/FFmpeg` fork does not; the `cloakedkeys/mpv` fork does. On BT.709 video, the results differ by at most 2 out of 255, and only for values below 32.)*

**Chromatic adaptation:** When converting between color spaces whose reference white points differ (for example, D65 script primaries onto DCI-P3 / SMPTE 431, BT.470M / Illuminant C, or SMPTE 428 / Illuminant E video), players SHOULD apply chromatic adaptation (RECOMMENDED: Bradford) so that neutral white `(1, 1, 1)` stays neutral in the destination color space.

**When to use `ASS_Compositor`:** Players SHOULD enable `ASS_Compositor` by default wherever it affects output: for scripts that declare HDR (`Transfer Function: PQ` or `HLG`), `Color Match: Generic`, or `Reference White`; for text containing emoji (Section 5.2); and — in burn-in pipelines without a separate SDR overlay path — for all HDR video. Whether to use it for all other scripts depends on where the player performs blending:

| Player blends | Recommended default | Reason | Reference forks (not upstream) |
|---|---|---|---|
| On the CPU | Always | More accurate, and usually faster than blending individual masks | `cloakedkeys/FFmpeg`, `cloakedkeys/vlc`, `cloakedkeys/Aegisub` |
| On the GPU (one mask per image) | Only where needed (see above) | Uploading large regions can take longer than blending masks on the GPU | `cloakedkeys/mpv` |

- Events can arrive during playback (e.g., from Matroska). GPU-blending players SHOULD inspect each incoming event for emoji using `ass_track_event_has_emoji()` (Section 5.2) and MAY continue using the compositor for the remainder of the track.
- **Row 3 (`SDR (declared headers)` on HDR video) & `"Automatic"` compositor activation:**
  - Under default `"Enable"` mode (e.g., `cloakedkeys/vlc` `--ssa-compositor=1`), `ASS_Compositor` is always active and dynamically attaches the declared-SDR-to-sRGB conversion callback (`ConvertGenericColor`) whenever the target video format is HDR (`IsHdrFormat(p_fmt_dst)` is true) and resets the callback to `NULL` whenever `p_fmt_dst` is SDR.
  - Under selective `"Automatic"` mode (e.g., `cloakedkeys/vlc` `--ssa-compositor=-1`), subtitle decoders MUST NOT eagerly instantiate `ASS_Compositor` or enable `ASS_FEATURE_COLOR_GLYPHS` at track/decoder initialization solely because a script matches Row 3 (declared SDR primaries or `Linear` transfer, neither HDR nor `Color Match: Generic`), because the target video's HDR/SDR state (`p_fmt_dst`) is unknown at SPU decoder open and eager creation would falsely activate the compositor on SDR-on-SDR playback where Row 3 requires untouched colors.
  - Instead, `"Automatic"` mode MUST defer compositor creation and lazily instantiate `ASS_Compositor` (and apply `ASS_FEATURE_COLOR_GLYPHS` when `ass_library_version() >= 0x01705006`) inside `SubpictureUpdate()` only when a Row 3 track actually encounters an HDR target (`IsHdrFormat(p_fmt_dst)`), leveraging `libass`'s guarantee that `ass_compositor_new()` on an active `ASS_Renderer` and toggling `ASS_FEATURE_COLOR_GLYPHS` after initial frame rendering are both valid (Section 5, Section 7).
- `ass_render_frame()` itself MUST remain bit-identical to legacy behavior for scripts that do not use these extensions. Rendering such scripts with the compositor is not bit-identical only because it is more accurate: blending individual 8-bit masks accumulates rounding errors of up to 5 out of 255 in the `cloakedkeys/FFmpeg` fork, whereas the compositor stays within 0.5 out of 255 of a 16-bit reference result.
- Players SHOULD provide options to disable the compositor and color glyphs independently.

### 6.3 Exact Multi-Layer Z-Order When Pre-Mapped Typesetting Covers Dialogue

When a pre-color-management typesetting region $S$ (premultiplied in video encoding, alpha $\alpha_S$) appears *above* one or more post-mapping regions $D$ (combined opacity $\alpha_D$) over video $V$ with color/tone/ICC/LUT operator $T(\cdot)$:

1. Blend $S$ onto $V$ pre-mapping: $V_1 = S + (1 - \alpha_S) V$, then map to $T(V_1)$.
2. For each pixel where $\alpha_D > 0$ and $\alpha_S > 0$, composite the overlapping stack post-mapping so the final pixel satisfies the exact `SRC_ATOP` decomposition:
   $$P = \alpha_D\, S_{\text{disp}} + (1 - \alpha_S)\, D + (1 - \alpha_D)\, T\big(S + (1 - \alpha_S)\, V\big)$$
   Equivalently, using plain hardware `OVER`:
   - Scale each underlying `after` layer's effective weight by $\frac{1 - \alpha_S}{1 - \alpha_D \alpha_S}$ (or `0` when $1 - \alpha_D \alpha_S \le 10^{-6}$), and
   - Emit a covering sign patch scaled by $\alpha_D$ (premultiplied color $\alpha_D S$, alpha $\alpha_D \alpha_S$) on top.
3. Any typesetting pixels extending outside the video rectangle (e.g., letterbox/pillarbox black bars) MAY be drawn post-mapping directly (zero drift over black).

### 6.4 Split-Resolution Typesetting (`ass_compositor_set_role_size()`)

When upscaling video (e.g., 720p/1080p video on a 4K display), rendering adjacent vector/drawing typesetting shapes at display resolution places shared edges at fractional pixel boundaries, producing visible sub-pixel seams (up to ~25% background bleed) and unnecessary rasterization cost. `ass_compositor_set_role_size(comp, role, w, h)` (`LIBASS_VERSION >= 0x01705004`) allows a compositor to render `ASS_ROLE_TYPESETTING` at video resolution while keeping `ASS_ROLE_DIALOGUE` at display resolution:

1. **Coordinate space:** For a role with non-zero `(w, h)`, all `ASS_Region` positions and sizes (`dst_x`, `dst_y`, `w`, `h`) are in that role's pixels:
   - `(0, 0)` is the top-left corner of the video rectangle (frame without `ass_set_margins()`) and always lies on a pixel boundary; `(w, h)` is the bottom-right corner.
   - Regions extending into black bars have negative coordinates or extend past `(w, h)`. Because outer frame edges may fall inside a role pixel, regions may exceed the display frame by less than one role pixel.
   - Players draw a resized region at screen coordinates:
     `x = left_margin + dst_x * video_w / w`, `width = region_w * video_w / w`
     (and analogously for `y`, `height`), scaling with bilinear filtering (pixel centers at $+0.5$, edge clamping). Any CPU-scaled covering sign patch (Section 6.3) MUST use the same bilinear filter and half-pixel centers.
2. **Validation & isolation:**
   - Returns `0` on success; returns `-1` without modifying state if `role` is invalid, `w < 0` or `h < 0`, only one of `w`/`h` is `0`, or `w * h` overflows `min(INT_MAX, SIZE_MAX)`. Passing `(0, 0)` restores display resolution.
   - Role sizes belong strictly to `comp` and MUST NOT leak to other compositors sharing the same `ASS_Renderer` or to `ass_render_frame()`.
   - Changing a role size MUST trigger `detect_change = 2` on the next `ass_compositor_render()` (setting the identical size MUST NOT).
3. **Collisions, z-order & overflow:** Cross-role collision avoidance (`fix_collisions`) and painter's-order overlap checks (`is_covered`) MUST compare rectangles in display pixel space. Under the pathological overflow cap (Section 3.2), batches MUST NOT mix roles whose pixel grids differ (z-order may degrade, pixel coordinates MUST remain valid).

### 6.5 Normative HDR-to-SDR Conversion (`ass_track_color_to_sdr()` & `ass_set_hdr_to_sdr()`)

To support players and burn-in filters that do not use `libplacebo` (e.g., the `cloakedkeys/FFmpeg` and `cloakedkeys/vlc` forks — not yet upstream — and legacy `ass_render_frame()` consumers), `LIBASS_VERSION >= 0x01705005` provides a built-in normative HDR→SDR conversion for typesetting colors:

```c
void ass_track_color_to_sdr(const ASS_Track *track, float rgb[3]);
void ass_set_hdr_to_sdr(ASS_Renderer *priv, int enable);
```

1. **`ass_track_color_to_sdr(track, rgb)` pipeline:**
   - **No-op conditions:** If `track == NULL`, `rgb == NULL`, or `track->TransferFunction` is neither `ASS_TRANSFER_PQ` nor `ASS_TRANSFER_HLG`, `rgb` MUST NOT be modified.
   - **Parameter defaults & clamps:** Each input component `rgb[i]` MUST be clamped to `[0, 1]` (`NaN -> 0`). Unspecified or unknown `ColorPrimaries` MUST default to `ASS_PRIMARIES_BT2020`. `ReferenceWhite` defaults to `203.0` cd/m² (clamped to `[1.0, 10000.0]` when `> 0`). `PeakLuminance` defaults to `1000.0` cd/m² (clamped to `[1.0, 10000.0]` when `> 0`), with effective peak $P = \max(\text{PeakLuminance}, W)$ where $W = \text{ReferenceWhite}$.
   - **EOTF to display linear cd/m²:**
     - `PQ`: SMPTE ST 2084 EOTF ($10000 \cdot E_{\text{lin}}$).
     - `HLG`: ITU-R BT.2100 inverse OETF per component followed by the luminance-based display OOTF at $L_w = 1000$ cd/m², $\gamma = 1.2$: $L_i = L_w \cdot Y_s^{\gamma - 1} \cdot E_i$, where $Y_s = \sum_j w_j E_j$ uses the script primaries' D65 luminance weights.
   - **BT.2390 max-RGB EETF with knee offset `1.0`:**
     - If `P <= W`, no compression is applied (`L_out = M`, where `M = max(L_R, L_G, L_B)`).
     - Otherwise, let $m = \text{PQ}(W) / \text{PQ}(P)$ and $x = \text{PQ}(\min(M, P)) / \text{PQ}(P)$. Define the knee point using **knee offset `1.0`** (matching `libplacebo`'s default, rather than ITU-R BT.2390's `0.5` knee `1.5m - 0.5`), clamped below at `0` so dark colors never crush to black under extreme $W/P$ ratios, and the slope at the knee, limited so that the curve never exceeds $m$:
       $$k_s = \max(2m - 1,\; 0), \qquad s = \min\left(1,\; \frac{3(m - k_s)}{1 - k_s}\right)$$
     - For $x > k_s$, let $t = \frac{x - k_s}{1 - k_s}$ and evaluate the Hermite roll-off:
       $$x' = (2t^3 - 3t^2 + 1)\,k_s + (t^3 - 2t^2 + t)\,s\,(1 - k_s) + (3t^2 - 2t^3)\,m$$
       then $L_{\text{out}} = \text{PQ}^{-1}(x' \cdot \text{PQ}(P))$.
     - The slope $s$ is exactly `1` for $m \ge 1/3$ (e.g., $W \ge 15.2$ cd/m² for $P = 10000$ cd/m²). Below that, $k_s = 0$ and $s = 3m$, so the curve becomes $x' = m\,(1 - (1 - t)^3)$. Before rounding, results MUST increase strictly up to $P$, and only $P$ itself MUST map to white.
     - Scale linear RGB uniformly by $L_{\text{out}} / (M \cdot W)$ (or `0` if $M = 0$) to preserve hue.
   - **Gamut & sRGB encoding:** Multiply by the $3 \times 3$ D65 matrix from the script's declared primaries to BT.709, clamp each component to `[0, 1]`, and apply the IEC 61966-2-1 (sRGB) OETF.
   - **Role restriction:** Callers using `ass_compositor_set_color_func()` MUST invoke `ass_track_color_to_sdr()` only when `source == ASS_COLOR_SCRIPT && role == ASS_ROLE_TYPESETTING`; dialogue and inherent font colors (`ASS_COLOR_FONT`) are already sRGB.
2. **`ass_set_hdr_to_sdr(renderer, enable)` (`ass_render_frame()` opt-in):**
   - Defaults to `0` (off), keeping legacy `ass_render_frame()` bit-identical.
   - When enabled (`enable != 0`), converts `ASS_ROLE_TYPESETTING` images on PQ/HLG tracks from their full 16-bit `rgb[3]` values (including text, borders, shadows, karaoke, and `BorderStyle=4` boxes), updating both `ASS_Image.color` (rounded to 8 bits) and internal 16-bit RGB while preserving alpha. Dialogue and non-HDR scripts MUST NOT be altered.
   - MUST be suppressed inside `ass_compositor_render()` so a shared `ASS_Renderer` never double-converts compositor colors.
   - Toggling the boolean state MUST increment `renderer->render_id` so subsequent renders report `detect_change = 2`.

---

## 7. Public C API & ABI Contract

- **Version progression (`LIBASS_VERSION` / `ass_library_version()`):**
  *(Note: the incremental micro-version constants `0x01705002`–`0x01705008` reflect the `cloakedkeys/libass` reference fork progression and will map to upstream `libass` release version numbers upon merge.)*
  - `0x01705002`: `ASS_Track.PeakLuminance`, `ass_track_get_group()`, `ass_track_set_group_hidden()`. Applications compiled against newer headers MUST check `ass_library_version() >= 0x01705002` before reading `track->PeakLuminance` at runtime.
  - `0x01705003`: `ass_track_is_event_hidden()` and hidden-event skipping in `ass_step_sub()`.
  - `0x01705004`: `ass_compositor_set_role_size()`.
  - `0x01705005`: `ass_track_color_to_sdr()` and `ass_set_hdr_to_sdr()`.
  - `0x01705006`: `ass_track_get_event_role()`.
  - `0x01705007`: `ass_compositor_set_role_format()` and `ASS_Region.format`. Applications compiled against newer headers MUST check `ass_library_version() >= 0x01705007` before reading `region->format` at runtime.
  - `0x01705008`: `ass_track_event_has_emoji()`.
- **ABI-extensible structs** (new fields appended at end only): `ASS_Track` (`ColorPrimaries`, `TransferFunction`, `ColorMatch`, `ReferenceWhite`, `PeakLuminance`), `ASS_Region` (`role`, `format`), `ASS_Frame`, `ASS_Image`.
- **ABI-frozen array element structs** (`sizeof` MUST NOT change): `ASS_Style`, `ASS_Event`.
- **Multi-renderer track reuse:** Each `ASS_Renderer` MUST carry an atomically allocated `renderer_id` unique within its `ASS_Library` so reusing an `ASS_Track` across sequential or concurrent renderers never reuses stale cached collision positions (`event->render_priv`).
- **Thread safety & lifetimes:**
  - `ASS_Frame` is immutable and atomically reference-counted (`ass_frame_ref` / `ass_frame_unref` are safe on any thread and may outlive `ASS_Compositor`, `ASS_Renderer`, and `ASS_Library`).
  - `ASS_Compositor` MUST be freed before its `ASS_Renderer`. `ass_compositor_new()` MAY be called on an active `ASS_Renderer` after frames have already been rendered with `ass_render_frame()`, and multiple compositors MAY share one `ASS_Renderer` sequentially (not concurrently).
  - `ass_compositor_render()` sets `detect_change` to `0` (identical), `1` (positions only, identical region `id`s and stacking order), or `2` (content, role, role size, role format, z-order, hidden groups, `\mul` on color glyphs, or 16-bit color changed).

---

## 8. Conformance Profiles & Test Suite

Three conformance profiles are defined and verified by `conformance/`:

1. **Profile A — Parser Conformance:** `[Script Info]` color headers (`01`, `02`), role tags (`03`), leading extra data and `ass_track_get_event_role()` (`15`), `\1hc`..`\4hc` and `*Colour16` syntax & error handling (`05`, `06`), and `[Script Info]` `Style Role:` / `Style *Colour16:` / `Peak Luminance` and selective style overrides (`10`).
2. **Profile B — Compositor & Renderer Conformance:** Role isolation & z-order (`04`), 16-bit animations/karaoke/borders/boxes (`07`), 10-bit & 12-bit ITU-R BT.2100 PQ exact round-trip (`ΔE_ITP < 0.02`, `08`), group syntax/API, hiding collision reset, `ass_track_is_event_hidden()`, `ass_step_sub()` skipping, and `detect_change = 2` (`11`), `\mul` pre-LUT sRGB color-glyph tinting (`12`), which characters are drawn in color and `ass_track_event_has_emoji()` (`16`), split-resolution typesetting via `ass_compositor_set_role_size()` and pixel formats per role via `ass_compositor_set_role_format()` (`13`), and HDR→SDR conversion via `ass_track_color_to_sdr()` / `ass_set_hdr_to_sdr()` (`14`).
3. **Profile C — Player Conformance (Informative / Reference):** End-to-end HDR playback script (`09_hdr_player_reference.ass`) validating pre-mapping translucent HDR/SDR signs, 10-bit patch matching (`0` 10-bit step error), HDR-over-fading-dialogue z-order, and SDR-on-SDR invariance.

See [`conformance/README.md`](../conformance/README.md) and [`conformance/manifest.json`](../conformance/manifest.json) for build and execution instructions.

---

## 9. Guidance for Editors

Unmodified editors preserve most of these extensions automatically, because they appear as ordinary comments, unknown override tags, and unknown `[Script Info]` headers. The following rules ensure that they remain intact and accurate after editing. The `cloakedkeys/Aegisub` fork (not upstream) implements all of these rules, except where noted.

### 9.1 Text of Events

1. **Insert override tags after markers:** New override tags MUST be inserted after any leading extra data and all leading markers (Section 3.1); otherwise, `{\pos(1,2)}{ts}Sign` is no longer a marked sign. This also applies to visual tools, karaoke timing, and any operation that replaces the text of a line.
2. **Insert markers first:** New markers MUST be inserted immediately after the extra data, if present, or at byte offset 0. If a marker of the same kind already exists, editors MUST replace it rather than prepend a duplicate.
3. **Write colors in pairs:** When writing a 16-bit color, editors SHOULD emit the nearest 8-bit color immediately before it: `\1c&H80A0C0&\1hc&H8012A034C056&` (Section 4.2).
4. **Replace colors in pairs:** When an 8-bit color is selected, any existing `\1hc`..`\4hc` tag following the replaced 8-bit color tag MUST be removed; otherwise, the 16-bit tag would override the new color. `\c` and `\1c` are equivalent. Tags before an `\r` in the same block have no effect and SHOULD NOT be modified. When only alpha changes, all 16 RGB bits MUST be preserved.

### 9.2 Styles

1. **No additional columns:** Editors SHOULD use the `[Script Info]` headers defined in Section 2.7 for role, group, and 16-bit colors. Unmodified editors cannot open files with additional columns in `[V4+ Styles]`.
2. **Keep headers and styles synchronized:** If a style is renamed, copied, imported, or deleted, its name MUST be updated in, added to, or removed from all `Style <Property>:` headers. Both changes SHOULD be grouped into a single undo step.
3. **Outdated colors:** If the RGB value of an 8-bit style color changes without updating its corresponding 16-bit header, the header entry for that style MUST be removed. It MAY be kept if it still matches — that is, if the new 8-bit color equals the 16-bit color either rounded or truncated to its upper 8 bits. This also applies to changes made by automation scripts.
4. **Leave unrelated headers intact:** Editors SHOULD rewrite only lines that need to change and SHOULD preserve unknown headers, invalid headers, and their original order.

*(Known gap: if an automation script renames a style in the reference fork, its headers retain the old name.)*

### 9.3 Roles

1. Editors SHOULD obtain the event role from `ass_track_get_event_role()` instead of inferring it from the event text.
2. In HDR scripts, only typesetting uses the declared color space. Color pickers and eyedroppers for dialogue MUST use `sRGB`, even in HDR scripts.
3. If the role of a line or style changes in an HDR script, its color values are interpreted in a different color space. Editors SHOULD offer to convert them and MUST NOT do so silently.

### 9.4 Script Properties

1. **Matching a video:** To match a video stream, editors SHOULD set `Color Primaries` and `Transfer Function` to match the video and set `Color Match: Video`. For HDR scripts, editors SHOULD set `YCbCr Matrix: None` regardless of the video's matrix.
2. **`Peak Luminance` comes from typesetting:** Editors SHOULD compute `Peak Luminance` from the brightest color that is actually visible in typesetting, rounded up, rather than from the peak luminance of the video or mastering display. Unused colors do not count (such as a secondary color without karaoke, or a border with zero width). If a script contains no typesetting signs, the header SHOULD be left unchanged.
3. **Changing the transfer function** to or from HDR does not convert existing colors by itself. Editors SHOULD prompt the user before converting if the script already contains signs.

### 9.5 Preview

1. Typesetting in HDR scripts SHOULD be blended into HDR video before tone mapping (Section 6.2), so that a sign matched to a video color blends seamlessly into the video.
2. An eyedropper for typesetting SHOULD sample the original video pixels at full bit depth, before tone mapping and without subtitles.
