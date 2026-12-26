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

#include "config.h"
#include "ass_compat.h"

#include <inttypes.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYNTHESIS_H
#include FT_GLYPH_H
#include FT_TRUETYPE_TABLES_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_IDS_H
#include FT_TYPE1_TABLES_H
#include <limits.h>

#include "ass.h"
#include "ass_library.h"
#include "ass_font.h"
#include "ass_colr.h"
#include "ass_fontselect.h"
#include "ass_utils.h"
#include "ass_shaper.h"
#include "ass_string.h"

#if FREETYPE_MAJOR == 2 && FREETYPE_MINOR < 6
// The lowercase name is still included (as a macro) but deprecated as of 2.6, so avoid using it if we can
#define FT_SFNT_OS2 ft_sfnt_os2
#define FT_SFNT_HEAD ft_sfnt_head
#define FT_SFNT_HHEA ft_sfnt_hhea
#endif

/**
 *  Get the mbcs codepoint from the output bytes of iconv/WideCharToMultiByte,
 *  by treating the bytes as a prefix-zero-byte-omitted big-endian integer.
 */
static inline uint32_t pack_mbcs_bytes(const char *bytes, size_t length)
{
    uint32_t ret = 0;
    for (size_t i = 0; i < length; ++i) {
        ret <<= 8;
        ret |= (uint8_t) bytes[i];
    }
    return ret;
}

/**
 * Convert a UCS-4 code unit to a packed uint32_t in given multibyte encoding.
 *
 * We don't exclude Cygwin for Windows since we use WideCharToMultiByte only,
 * this shall not violate any Cygwin restrictions on Windows APIs.
 */
#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static uint32_t convert_unicode_to_mb(FT_Encoding encoding, uint32_t codepoint)
{
    // map freetype encoding to windows codepage
    UINT codepage;
    switch (encoding) {
    case FT_ENCODING_MS_SJIS:
        codepage = 932;
        break;
    case FT_ENCODING_MS_GB2312:
        codepage = 936;
        break;
    case FT_ENCODING_MS_BIG5:
        codepage = 950;
        break;
    case FT_ENCODING_MS_WANSUNG:
        codepage = 949;
        break;
    case FT_ENCODING_MS_JOHAB:
        codepage = 1361;
        break;
    default:
        return 0;
    }

    WCHAR input_buffer[2];
    size_t inbuf_size;

    // encode surrogate pair, assuming codepoint > 0 && codepoint <= 10FFFF
    if (codepoint >= 0x10000) {
        // surrogate pair required
        inbuf_size = 2;
        input_buffer[0] = 0xD7C0 + (codepoint >> 10);
        input_buffer[1] = 0xDC00 + (codepoint & 0x3FF);
    } else {
        inbuf_size = 1;
        input_buffer[0] = codepoint;
    }

    // do convert
    char output_buffer[2];
    BOOL conversion_fail;
    int output_length = WideCharToMultiByte(codepage, WC_NO_BEST_FIT_CHARS, input_buffer, inbuf_size,
                                          output_buffer, sizeof(output_buffer), NULL, &conversion_fail);
    if (output_length == 0 || conversion_fail)
        return 0;

    return pack_mbcs_bytes(output_buffer, output_length);
}
#elif defined(CONFIG_ICONV)

#include <iconv.h>

static uint32_t convert_unicode_to_mb(FT_Encoding encoding, uint32_t codepoint)
{
    typedef struct { const char *names[5]; } EncodingList;

    EncodingList encoding_list;

    // map freetype encoding to iconv encoding
    switch (encoding) {
    case FT_ENCODING_MS_SJIS:
        encoding_list = (EncodingList) {{"CP932", "SHIFT_JIS", NULL}};
        break;
    case FT_ENCODING_MS_GB2312:
        encoding_list = (EncodingList) {{"CP936", "GBK", "GB18030", "GB2312", NULL}};
        break;
    case FT_ENCODING_MS_BIG5:
        encoding_list = (EncodingList) {{"CP950", "BIG5", NULL}};
        break;
    case FT_ENCODING_MS_WANSUNG:
        encoding_list = (EncodingList) {{"CP949", "EUC-KR", NULL}};
        break;
    case FT_ENCODING_MS_JOHAB:
        encoding_list = (EncodingList) {{"CP1361", "JOHAB", NULL}};
        break;
    default:
        return 0;
    }

    // open iconv context
    const char **encoding_str = encoding_list.names;
    iconv_t cd = (iconv_t) -1;
    while (*encoding_str) {
        cd = iconv_open(*encoding_str, "UTF-32LE");
        if (cd != (iconv_t) -1) break;
        ++encoding_str;
    }
    if (cd == (iconv_t) -1)
        return 0;

    char input_buffer[4];
    char output_buffer[2]; // MS-flavour encodings only need 2 bytes
    uint32_t result = codepoint;

    // convert input codepoint to little endian uint32_t bytearray,
    // result becomes 0 after the loop finishes
    for (int i = 0; i < 4; ++i) {
        input_buffer[i] = result & 0xFF;
        result >>= 8;
    }

    // do actual convert, only reversible converts are valid, since we are converting unicode to something else
    size_t inbuf_size = sizeof(input_buffer);
    size_t outbuf_size = sizeof(output_buffer);
    char *inbuf = input_buffer;
    char *outbuf = output_buffer;
    if (iconv(cd, &inbuf, &inbuf_size, &outbuf, &outbuf_size))
        goto clean;

    // now we have multibyte string in output_buffer
    // assemble those bytes into uint32_t
    size_t output_length = sizeof(output_buffer) - outbuf_size;
    result = pack_mbcs_bytes(output_buffer, output_length);

clean:
    iconv_close(cd);
    return result;
}
#else
static uint32_t convert_unicode_to_mb(FT_Encoding encoding, uint32_t codepoint) {
    // just a stub
    // we can't handle this cmap, fallback
    return 0;
}
#endif

/**
 * Select a good charmap, prefer Microsoft Unicode charmaps.
 * Otherwise, let FreeType decide.
 */
void ass_charmap_magic(ASS_Library *library, FT_Face face)
{
    int i;
    int ms_cmap = -1, ms_unicode_cmap = -1;

    // Search for a Microsoft Unicode cmap
    for (i = 0; i < face->num_charmaps; ++i) {
        FT_CharMap cmap = face->charmaps[i];
        unsigned pid = cmap->platform_id;
        unsigned eid = cmap->encoding_id;
        if (pid == TT_PLATFORM_MICROSOFT) {
            switch (eid) {
            case TT_MS_ID_UCS_4:
                // Full Unicode cmap: select this immediately
                FT_Set_Charmap(face, cmap);
                return;
            case TT_MS_ID_UNICODE_CS:
                // BMP-only Unicode cmap: select this
                // if no fuller Unicode cmap exists
                if (ms_unicode_cmap < 0)
                    ms_unicode_cmap = ms_cmap = i;
                break;
            default:
                // Non-Unicode cmap: select this if no Unicode cmap exists
                if (ms_cmap < 0)
                    ms_cmap = i;
            }
        }
    }

    // Try the first Microsoft BMP cmap if no MS cmap had full Unicode,
    // or the first MS cmap of any kind if none of them had Unicode at all
    if (ms_cmap >= 0) {
        FT_CharMap cmap = face->charmaps[ms_cmap];
        FT_Set_Charmap(face, cmap);
        return;
    }

    if (!face->charmap) {
        if (face->num_charmaps == 0) {
            ass_msg(library, MSGL_WARN, "Font face with no charmaps");
            return;
        }
        ass_msg(library, MSGL_WARN,
                "No charmap autodetected, trying the first one");
        FT_Set_Charmap(face, face->charmaps[0]);
        return;
    }
}

static bool convert_unicode_to_legacy_symbol(FT_Face face, uint32_t symbol, uint32_t *legacy_symbol)
{
    TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);

    if (os2) {
        // See: https://learn.microsoft.com/en-us/typography/legacy/legacy_arabic_fonts
        int ARABIC_CHARSET_SIMPLIFIED  = 178;
        int ARABIC_CHARSET_TRADITIONAL = 179;
        uint8_t charset = (os2->fsSelection >> 8) & 0xFF;
        if (charset == ARABIC_CHARSET_SIMPLIFIED) {
            *legacy_symbol = ass_font_charmap_arabic_simplified(symbol);
            return true;
        }
        if (charset == ARABIC_CHARSET_TRADITIONAL) {
            *legacy_symbol = ass_font_charmap_arabic_traditional(symbol);
            return true;
        }
    }

    return false;
}

static uint32_t convert_unicode_to_ms_symbol(FT_Face face, uint32_t symbol)
{
    uint32_t legacy_symbol;
    if (convert_unicode_to_legacy_symbol(face, symbol, &legacy_symbol))
        return legacy_symbol;

    // GDI only supports cmap format 4 for symbol fonts
    // GDI reads the cmap's first segment startCount and
    // uses it to know what is the first character.
    // FT_Get_First_Char() is NOT exactly equivalent,
    // but for well-formatted cmap, it is.
    FT_UInt gindex;
    FT_ULong first_char = FT_Get_First_Char(face, &gindex);

    uint32_t offset;
    switch (first_char & 0xFF00) {
        case 0xF000:
            offset = 0xF000;
            break;

        case 0xE000: // EUDC fonts
        case 0x0000:
            offset = 0;
            break;

        default:
            offset = (uint32_t) first_char - 0x20;
            break;
    }

    TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
    bool is_symbol_glyph_set = (offset) || (os2 &&
                    os2->panose[0] == 5 && /* PAN_FAMILY_PICTORIAL */
                    (os2->fsSelection & 0xFF) == 0 /* ANSI_CHARSET */);

    if (!is_symbol_glyph_set)
        return symbol;

    if (symbol <= 0xFF)
        // TODO: Use the codepage of the language track: https://github.com/libass/libass/issues/319#issuecomment-1457223424
        // GDI use the codepage of the system to get the glyph id.
        // There is an exception to that.
        // If the system code page is 932, 936, 949, or 950, it will actually use 1252.
        return offset + symbol;
    else if (symbol >= 0xF020 && symbol <= 0xF0FF)
        return offset + (symbol & 0xFF);

    return 0;
}

/**
 * Adjust char index if the charmap is weird
 * (currently all non-Unicode Microsoft cmap)
 */

uint32_t ass_font_index_magic(FT_Face face, uint32_t symbol)
{
    if (!face->charmap)
        return symbol;

    if (face->charmap->platform_id == TT_PLATFORM_MICROSOFT) {
        switch (face->charmap->encoding_id) {
        case TT_MS_ID_SYMBOL_CS:
            return convert_unicode_to_ms_symbol(face, symbol);
        case TT_MS_ID_UNICODE_CS: {
            uint32_t legacy_symbol;
            if (convert_unicode_to_legacy_symbol(face, symbol, &legacy_symbol))
                return legacy_symbol;
            return symbol;
        }
        case TT_MS_ID_SJIS:
        case TT_MS_ID_GB2312:
        case TT_MS_ID_BIG_5:
        case TT_MS_ID_WANSUNG:
        case TT_MS_ID_JOHAB:
            return convert_unicode_to_mb(face->charmap->encoding, symbol);
        default:
            return symbol;
        }
    }

    return symbol;
}

/**
 * \brief Check for a font which consists of nothing but bitmaps with colors,
 * i.e. CBDT, or sbix as FreeType doesn't treat it as scalable either.
 */
bool ass_face_has_color_bitmaps(FT_Face face)
{
    return !FT_IS_SCALABLE(face) && FT_HAS_COLOR(face) &&
        FT_HAS_FIXED_SIZES(face) && FT_IS_SFNT(face);
}

/**
 * \brief Check for a font which has glyphs with inherent colors we can render.
 */
bool ass_face_has_color(FT_Face face)
{
#ifdef USE_COLR
    FT_ULong len = 0;
    if (FT_IS_SCALABLE(face) && FT_IS_SFNT(face) &&
            !FT_Load_Sfnt_Table(face, FT_MAKE_TAG('C', 'O', 'L', 'R'), 0, NULL, &len) && len)
        return true;
#endif
    return ass_face_has_color_bitmaps(face);
}

static void set_font_metrics(FT_Face face)
{
    if (ass_face_has_color_bitmaps(face)) {
        // FreeType only sets these for scalable fonts
        TT_Header *head = FT_Get_Sfnt_Table(face, FT_SFNT_HEAD);
        TT_HoriHeader *hhea = FT_Get_Sfnt_Table(face, FT_SFNT_HHEA);
        face->units_per_EM = head && head->Units_Per_EM ? head->Units_Per_EM : 1000;
        if (hhea) {
            face->ascender  = hhea->Ascender;
            face->descender = hhea->Descender;
            face->height    = face->ascender - face->descender;
        }
    }

    // Mimicking GDI's behavior for asc/desc/height.
    // These fields are (apparently) sometimes used for signed values,
    // despite being unsigned in the spec.
    TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
    if (os2 && ((short)os2->usWinAscent + (short)os2->usWinDescent != 0)) {
        face->ascender  =  (short)os2->usWinAscent;
        face->descender = -(short)os2->usWinDescent;
        face->height    = face->ascender - face->descender;
    }

    // If we didn't have usable Win values in the OS/2 table,
    // then the values from FreeType will still be in these fields.
    // It'll use either the OS/2 typo metrics or the hhea ones.
    // If the font has typo metrics but FreeType didn't use them
    // (either old FT or USE_TYPO_METRICS not set), we'll try those.
    // In the case of a very broken font that has none of those options,
    // we fall back on using face.bbox.
    // Anything without valid OS/2 Win values isn't supported by VSFilter,
    // so at this point compatibility's out the window and we're just
    // trying to render _something_ readable.
    if (face->ascender - face->descender == 0 || face->height == 0) {
        if (os2 && (os2->sTypoAscender - os2->sTypoDescender) != 0) {
            face->ascender = os2->sTypoAscender;
            face->descender = os2->sTypoDescender;
            face->height = face->ascender - face->descender;
        } else {
            face->ascender = face->bbox.yMax;
            face->descender = face->bbox.yMin;
            face->height = face->ascender - face->descender;
        }
    }
}

FT_Face ass_face_open(ASS_Library *lib, FT_Library ftlib, const char *path,
                      const char *postscript_name, int index)
{
    FT_Face face;
    int error = FT_New_Face(ftlib, path, index, &face);
    if (error) {
        ass_msg(lib, MSGL_WARN, "Error opening font: '%s', %d", path, index);
        return NULL;
    }

    if (index >= 0) {
        return face;
    } else {
        // The font provider gave us a postscript name and is not sure
        // about the face index.. so use the postscript name to find the
        // correct face_index in the collection!
        for (int i = 0; i < face->num_faces; i++) {
            FT_Done_Face(face);
            error = FT_New_Face(ftlib, path, i, &face);
            if (error) {
                ass_msg(lib, MSGL_WARN, "Error opening font: '%s', %d", path, i);
                return NULL;
            }

            // If there is only one face, don't bother checking the name.
            // The font might not even *have* a valid PostScript name.
            if (!i && face->num_faces == 1)
                return face;

            // Otherwise, we really need a name to search for.
            if (!postscript_name) {
                FT_Done_Face(face);
                return NULL;
            }

            const char *face_psname = FT_Get_Postscript_Name(face);
            if (face_psname != NULL &&
                strcmp(face_psname, postscript_name) == 0)
                return face;
        }

        FT_Done_Face(face);
        ass_msg(lib, MSGL_WARN, "Failed to find font '%s' in file: '%s'",
                postscript_name, path);
        return NULL;
    }
}

static unsigned long
read_stream_font(FT_Stream stream, unsigned long offset, unsigned char *buffer,
                 unsigned long count)
{
    ASS_FontStream *font = (ASS_FontStream *)stream->descriptor.pointer;

    font->func(font->priv, buffer, offset, count);
    return count;
}

static void
close_stream_font(FT_Stream stream)
{
    free(stream->descriptor.pointer);
    free(stream);
}

FT_Face ass_face_stream(ASS_Library *lib, FT_Library ftlib, const char *name,
                        const ASS_FontStream *stream, int index)
{
    ASS_FontStream *fs = calloc(1, sizeof(ASS_FontStream));
    if (!fs)
        return NULL;
    *fs = *stream;

    FT_Stream ftstream = calloc(1, sizeof(FT_StreamRec));
    if (!ftstream) {
        free(fs);
        return NULL;
    }
    ftstream->size  = stream->func(stream->priv, NULL, 0, 0);
    ftstream->read  = read_stream_font;
    ftstream->close = close_stream_font;
    ftstream->descriptor.pointer = (void *)fs;

    FT_Open_Args args = {
        .flags  = FT_OPEN_STREAM,
        .stream = ftstream,
    };

    FT_Face face;
    int error = FT_Open_Face(ftlib, &args, index, &face);
    if (error) {
        if (name) {
            ass_msg(lib, MSGL_WARN,
                    "Error opening memory font: '%s'", name);
        } else {
            ass_msg(lib, MSGL_WARN,
                    "Error opening memory font");
        }
        return NULL;
    }

    return face;
}

static void add_text_face(ASS_Font *font, int face_index)
{
    for (int i = 0; i < font->n_text_faces; i++)
        if (font->text_faces[i] == face_index)
            return;
    font->text_faces[font->n_text_faces++] = face_index;
}

/**
 * \brief Select a face with the given charcode and add it to ASS_Font
 * \param color_only only look for fonts with inherent colors
 * \param copy add the face again even if it's already available
 * \return index of the new face in font->faces, -1 if failed
 */
static int add_face(ASS_FontSelector *fontsel, ASS_Font *font, uint32_t ch,
                    bool color_only, bool copy)
{
    char *path;
    char *postscript_name = NULL;
    int i, index, uid;
    ASS_FontStream stream = { NULL, NULL };
    FT_Face face;
    int ret = -1;

    if (font->n_faces == ASS_FONT_MAX_FACES)
        return -1;

    path = ass_font_select(fontsel, font, &index,
            &postscript_name, &uid, &stream, ch, &color_only);

    if (!path)
        return -1;

    for (i = 0; i < font->n_faces && !copy; i++) {
        if (font->faces_uid[i] == uid) {
            ass_msg(font->library, MSGL_INFO,
                    "Got a font face that already is available! Skipping.");
            if (!color_only)
                add_text_face(font, i);
            return i;
        }
    }

    if (stream.func) {
        face = ass_face_stream(font->library, font->ftlibrary, path,
                               &stream, index);
    } else {
        face = ass_face_open(font->library, font->ftlibrary, path,
                             postscript_name, index);
    }

    if (!face)
        return -1;

    // Font providers may consider other fonts to be color bitmaps too
    if (!FT_IS_SCALABLE(face) && !ass_face_has_color_bitmaps(face)) {
        ass_msg(font->library, MSGL_WARN, "Unsupported font: '%s'", path);
        FT_Done_Face(face);
        return -1;
    }
    if (color_only && !ass_face_has_color(face)) {
        // Uses e.g. SVG; don't try it again, but look for another one
        FT_Done_Face(face);
        ass_font_mark_without_color(fontsel, uid);
        return add_face(fontsel, font, ch, true, copy);
    }

    ass_charmap_magic(font->library, face);
    set_font_metrics(face);

    font->faces[font->n_faces] = face;
    font->faces_uid[font->n_faces] = uid;
    if (!ass_create_hb_font(font, font->n_faces)) {
        FT_Done_Face(face);
        goto fail;
    }

    ret = font->n_faces++;
    if (!color_only)
        add_text_face(font, ret);

fail:
    return ret;
}

/**
 * \brief Create a new ASS_Font according to "desc" argument
 */
ASS_Font *ass_font_new(ASS_Renderer *render_priv, ASS_FontDesc *desc)
{
    ASS_Font *font = ass_cache_get(render_priv->cache.font_cache, desc, render_priv);
    if (!font)
        return NULL;
    if (font->library)
        return font;
    return NULL;
}

size_t ass_font_construct(void *key, void *value, void *priv)
{
    ASS_Renderer *render_priv = priv;
    ASS_FontDesc *desc = key;
    ASS_Font *font = value;

    font->library = render_priv->library;
    font->ftlibrary = render_priv->ftlibrary;
    font->n_faces = 0;
    font->n_text_faces = 0;
    memset(font->text_symbols, 0, sizeof(font->text_symbols));
    font->desc.family = desc->family;
    font->desc.bold = desc->bold;
    font->desc.italic = desc->italic;
    font->desc.vertical = desc->vertical;
    font->desc.color = desc->color;

    int error = add_face(render_priv->fontselect, font, 0, false, false);
    if (error == -1)
        font->library = NULL;
    return 1;
}

/**
 * \brief Find the smallest strike that doesn't have to be enlarged,
 * or the largest one if there is none.
 * \param size font size as passed to ass_face_set_size
 */
int ass_face_find_strike(FT_Face face, double size)
{
    int units = FFMAX(face->ascender - face->descender, 1);
    double ppem = 64 * size * face->units_per_EM / units;
    int best = 0;
    for (int i = 1; i < face->num_fixed_sizes; i++) {
        FT_Pos cur = face->available_sizes[i].y_ppem;
        FT_Pos old = face->available_sizes[best].y_ppem;
        if (old < ppem ? cur > old : cur >= ppem && cur < old)
            best = i;
    }
    return best;
}

/**
 * \brief Get the current em size in 26.6 fixed point, which for bitmap fonts
 * isn't the one of the strike.
 */
double ass_face_get_em_size(FT_Face face)
{
    return face->size->metrics.y_scale / 65536.0 * face->units_per_EM;
}

void ass_face_set_size(FT_Face face, double size)
{
    if (ass_face_has_color_bitmaps(face)) {
        // Set up scale as if this was a scalable font,
        // while ppem remains the actual size of the strike
        FT_Select_Size(face, ass_face_find_strike(face, size));
        FT_Size_Metrics *m = &face->size->metrics;
        m->x_scale = m->y_scale =
            FT_DivFix(double_to_d6(size), FFMAX(face->ascender - face->descender, 1));
        return;
    }

    FT_Size_RequestRec rq;
    memset(&rq, 0, sizeof(rq));
    rq.type = FT_SIZE_REQUEST_TYPE_REAL_DIM;
    rq.width = 0;
    rq.height = double_to_d6(size);
    rq.horiResolution = rq.vertResolution = 0;
    FT_Request_Size(face, &rq);
}

bool ass_face_is_postscript(FT_Face face)
{
    PS_FontInfoRec postscript_info;
    return !FT_Get_PS_Font_Info(face, &postscript_info);
}

/**
 * \brief Get face weight
 **/
int ass_face_get_weight(FT_Face face)
{
    TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
    FT_UShort os2Weight = os2 ? os2->usWeightClass : 0;
    switch (os2Weight) {
    case 0:
        return 300 * !!(face->style_flags & FT_STYLE_FLAG_BOLD) + 400;
    case 1:
        return 100;
    case 2:
        return 200;
    case 3:
        return 300;
    case 4:
        return 350;
    case 5:
        return 400;
    case 6:
        return 600;
    case 7:
        return 700;
    case 8:
        return 800;
    case 9:
        return 900;
    default:
        return os2Weight;
    }
}

static FT_Long fsSelection_to_style_flags(uint16_t fsSelection)
{
    FT_Long ret = 0;

    if (fsSelection & 1)
        ret |= FT_STYLE_FLAG_ITALIC;
    if (fsSelection & (1 << 5))
        ret |= FT_STYLE_FLAG_BOLD;

    return ret;
}

FT_Long ass_face_get_style_flags(FT_Face face)
{
    // If we have an OS/2 table, compute this ourselves, since FreeType
    // will mix in some flags that GDI ignores.
    TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
    if (os2)
        return fsSelection_to_style_flags(os2->fsSelection);

    return face->style_flags;
}

/**
 * \brief Get maximal font ascender and descender.
 **/
void ass_font_get_asc_desc(ASS_Font *font, int face_index,
                           int *asc, int *desc)
{
    FT_Face face = font->faces[face_index];
    int y_scale = face->size->metrics.y_scale;
    *asc  = FT_MulFix(face->ascender, y_scale);
    *desc = FT_MulFix(-face->descender, y_scale);
}

/**
 * Slightly embold a glyph without touching its metrics
 */
static void ass_glyph_embolden(FT_GlyphSlot slot)
{
    int str;

    if (slot->format != FT_GLYPH_FORMAT_OUTLINE)
        return;

    str = FT_MulFix(slot->face->units_per_EM,
                    slot->face->size->metrics.y_scale) / 64;

    FT_Outline_Embolden(&slot->outline, str);
}

/**
 * Slightly italicize a glyph
 */
static void ass_glyph_italicize(FT_Face face)
{
    FT_Matrix xfrm = {
        .xx = 0x10000L,
        .yx = 0x00000L,
        .xy = ass_face_is_postscript(face)
            ? 0x02d24L /* tan(10 deg) */
            : 0x05700L /* matches GDI; effectively tan(18.77 deg) */,
        .yy = 0x10000L,
    };

    FT_Outline_Transform(&face->glyph->outline, &xfrm);
}

// Characters which are shown as emoji unless something else is requested
static bool is_emoji(uint32_t symbol)
{
    // Characters with Emoji_Presentation=Yes according to Unicode 18
    static const struct { uint32_t first, last; } ranges[] = {
        { 0x231A, 0x231B }, { 0x23E9, 0x23EC }, { 0x23F0, 0x23F0 },
        { 0x23F3, 0x23F3 }, { 0x25FD, 0x25FE }, { 0x2614, 0x2615 },
        { 0x2648, 0x2653 }, { 0x267F, 0x267F }, { 0x2693, 0x2693 },
        { 0x26A1, 0x26A1 }, { 0x26AA, 0x26AB }, { 0x26BD, 0x26BE },
        { 0x26C4, 0x26C5 }, { 0x26CE, 0x26CE }, { 0x26D4, 0x26D4 },
        { 0x26EA, 0x26EA }, { 0x26F2, 0x26F3 }, { 0x26F5, 0x26F5 },
        { 0x26FA, 0x26FA }, { 0x26FD, 0x26FD }, { 0x2705, 0x2705 },
        { 0x270A, 0x270B }, { 0x2728, 0x2728 }, { 0x274C, 0x274C },
        { 0x274E, 0x274E }, { 0x2753, 0x2755 }, { 0x2757, 0x2757 },
        { 0x2795, 0x2797 }, { 0x27B0, 0x27B0 }, { 0x27BF, 0x27BF },
        { 0x2B1B, 0x2B1C }, { 0x2B50, 0x2B50 }, { 0x2B55, 0x2B55 },
        { 0x1F004, 0x1F004 }, { 0x1F0CF, 0x1F0CF }, { 0x1F18E, 0x1F18E },
        { 0x1F191, 0x1F19A },
        // Includes others, but those are commonly shown as emoji as well
        // or hardly found in emoji fonts
        { 0x1F1E6, 0x1FAFF },
    };
    for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++)
        if (symbol <= ranges[i].last)
            return symbol >= ranges[i].first;
    return false;
}

static int get_glyph_index(FT_Face face, uint32_t symbol)
{
    symbol = ass_font_index_magic(face, symbol);
    return symbol ? FT_Get_Char_Index(face, symbol) : 0;
}

/**
 * \brief Check whether the first face really is what was requested by name,
 * and not a substitute. Falling back to a different font is fine then.
 */
static bool is_requested_font(const ASS_Font *font)
{
    const char *name = font->faces[0]->family_name;
    size_t len = name ? strlen(name) : 0;
    ASS_StringView family = font->desc.family;
    // The request can also contain a style
    return len && family.len >= len && !ass_strncasecmp(family.str, name, len) &&
        (family.len == len || family.str[len] == ' ');
}

// Visible characters which are parts of emoji sequences.
// Their glyphs often have no colors, only those for the whole sequence do.
static bool is_emoji_component(uint32_t symbol)
{
    return symbol < 0x80 || symbol == 0x20E3 ||         // keycaps
        (symbol >= 0x1F1E6 && symbol <= 0x1F1FF) ||     // flags
        (symbol >= 0x1F3FB && symbol <= 0x1F3FF);       // skin tones
}

// Get the index of a glyph with inherent colors, 0 if there is none
static int get_color_glyph(const ASS_Font *font, int face_index, uint32_t symbol)
{
    FT_Face face = font->faces[face_index];
    if (!ass_face_has_color(face))
        return 0;
    int index = get_glyph_index(face, symbol);
    return index && (ass_face_has_color_bitmaps(face) || is_emoji_component(symbol) ||
                     ass_colr_has_glyph(font, face_index, index)) ? index : 0;
}

/**
 * \brief Like ass_font_get_index, but only finds glyphs with inherent colors.
 */
static bool get_color_index(ASS_FontSelector *fontsel, ASS_Font *font,
                            uint32_t symbol, int *face_index, int *glyph_index)
{
    for (int i = 0; i < ASS_FONT_MAX_FACES; i++) {
        // This only adds fonts which haven't been checked yet
        if (i == font->n_faces && add_face(fontsel, font, symbol, true, false) != i)
            return false;
        *face_index = i;
        *glyph_index = get_color_glyph(font, i, symbol);
        if (*glyph_index)
            return true;
    }
    return false;
}

/**
 * \brief Check whether there's nothing to be drawn without colors of the font.
 * The plain glyphs of fonts with COLR can be empty.
 */
static bool needs_color(const ASS_Font *font, int face_index, int glyph_index)
{
    FT_Face face = font->faces[face_index];
    if (ass_face_has_color_bitmaps(face))
        return true;
    return ass_colr_has_glyph(font, face_index, glyph_index) &&
        (FT_Load_Glyph(face, glyph_index, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP) ||
         face->glyph->format != FT_GLYPH_FORMAT_OUTLINE || !face->glyph->outline.n_contours);
}

/**
 * \brief Find a glyph using the other charmaps of a face
 * The charmap of a face is used for all of its text, including what will be
 * rendered later. So add a copy of the face for the glyph instead of changing it.
 * \param face_index face to search, will be replaced by the one to be used
 * \return glyph index, or 0 if there is none
 */
static int find_in_charmaps(ASS_FontSelector *fontsel, ASS_Font *font,
                            uint32_t symbol, int *face_index)
{
    FT_Face face = font->faces[*face_index];
    FT_CharMap charmap = face->charmap;
    int index = 0, i;
    for (i = 0; i < face->num_charmaps; i++) {
        FT_Set_Charmap(face, face->charmaps[i]);
        index = get_glyph_index(face, symbol);
        if (index)
            break;
    }
    FT_Set_Charmap(face, charmap);
    if (!index)
        return 0;
    int copy = add_face(fontsel, font, symbol, false, true);
    if (copy < 0 || font->faces[copy]->num_charmaps <= i)
        return 0;
    FT_Set_Charmap(font->faces[copy], font->faces[copy]->charmaps[i]);
    *face_index = copy;
    return get_glyph_index(font->faces[copy], symbol);
}

/**
 * \brief Find a glyph like if color glyphs were disabled. If there is none, or
 * only an empty one, get one with colors if they are enabled.
 * \return glyph index, or 0 if there is none
 */
static int find_text_glyph(ASS_FontSelector *fontsel, ASS_Font *font,
                           uint32_t symbol, int *face_index)
{
    int index = 0;
    int i;
    FT_Face face = 0;

    for (i = 0; i < font->n_text_faces && index == 0; ++i) {
        int face_idx = font->text_faces[i];
        face = font->faces[face_idx];
        index = ass_font_index_magic(face, symbol);
        if (index)
            index = FT_Get_Char_Index(face, index);
        // Other fonts may have a glyph that doesn't need its colors
        if (face_idx && index && font->desc.color && needs_color(font, face_idx, index))
            index = 0;
        if (index)
            *face_index = face_idx;
    }

    if (index == 0) {
        int face_idx;
        ass_msg(font->library, MSGL_INFO,
                "Glyph 0x%X not found, selecting one more "
                "font for (%.*s, %d, %d)", symbol, (int) font->desc.family.len, font->desc.family.str,
                font->desc.bold, font->desc.italic);
        face_idx = *face_index = add_face(fontsel, font, symbol, false, false);
        if (face_idx >= 0) {
            face = font->faces[face_idx];
            index = ass_font_index_magic(face, symbol);
            if (index)
                index = FT_Get_Char_Index(face, index);
            if (index == 0 && face->num_charmaps > 0) {
                ass_msg(font->library, MSGL_WARN,
                    "Glyph 0x%X not found, broken font? Trying all charmaps", symbol);
                index = find_in_charmaps(fontsel, font, symbol, face_index);
            }
            if (index == 0) {
                ass_msg(font->library, MSGL_ERR,
                        "Glyph 0x%X not found in font for (%.*s, %d, %d)",
                        symbol, (int) font->desc.family.len, font->desc.family.str, font->desc.bold,
                        font->desc.italic);
            }
        }
    }

    // FIXME: make sure we have a valid face_index. this is a HACK.
    *face_index  = FFMAX(*face_index, 0);
    return index;
}

/**
 * \brief Get glyph and face index
 * Finds a face that has the requested codepoint and returns both face
 * and glyph index.
 * \param preferred_face face to be used if it has a color glyph, or -1
 * \param use_color out: whether to use inherent colors if the glyph has any
 */
int ass_font_get_index(ASS_FontSelector *fontsel, ASS_Font *font,
                       uint32_t symbol, Presentation presentation, int preferred_face,
                       int *face_index, int *glyph_index, bool *use_color)
{
    *glyph_index = 0;
    *use_color = font->desc.color;

    if (symbol < 0x20) {
        *face_index = 0;
        return 0;
    }
    if (font->n_faces == 0) {
        *face_index = 0;
        return 0;
    }
    if (!font->desc.color) {
        *glyph_index = find_text_glyph(fontsel, font, symbol, face_index);
        return 1;
    }

    int color_face = 0, color_index = 0;
    if (presentation != PRESENTATION_TEXT &&
            preferred_face >= 0 && preferred_face < font->n_faces) {
        color_face = preferred_face;
        color_index = get_color_glyph(font, preferred_face, symbol);
    }
    if (presentation == PRESENTATION_DEFAULT && is_emoji(symbol) &&
            !(is_requested_font(font) && get_glyph_index(font->faces[0], symbol)))
        presentation = PRESENTATION_COLOR;
    if (!color_index && presentation == PRESENTATION_COLOR)
        get_color_index(fontsel, font, symbol, &color_face, &color_index);

    // Fonts which are added for one character are also used for others, so this
    // has to include emoji. Doing it only once saves time if nothing is found.
    size_t hash = symbol % (sizeof(font->text_symbols) / sizeof(font->text_symbols[0]));
    if (font->text_symbols[hash].symbol != symbol) {
        *glyph_index = find_text_glyph(fontsel, font, symbol, face_index);
        font->text_symbols[hash].symbol = symbol;
        font->text_symbols[hash].face_index = *face_index;
        font->text_symbols[hash].needs_color = needs_color(font, *face_index, *glyph_index);
    } else if (!color_index) {
        *face_index = font->text_symbols[hash].face_index;
        *glyph_index = get_glyph_index(font->faces[*face_index], symbol);
    }

    if (color_index) {
        *face_index = color_face;
        *glyph_index = color_index;
    } else {
        *use_color = font->text_symbols[hash].needs_color ||
            (!*face_index && presentation != PRESENTATION_TEXT);
    }

    return 1;
}

/**
 * \brief Get a glyph
 * \param ch character code
 **/
bool ass_font_get_glyph(ASS_Font *font, int face_index, int index,
                        ASS_Hinting hinting)
{
    FT_Int32 flags = FT_LOAD_NO_BITMAP | FT_LOAD_IGNORE_GLOBAL_ADVANCE_WIDTH
            | FT_LOAD_IGNORE_TRANSFORM;
    switch (hinting) {
    case ASS_HINTING_NONE:
        flags |= FT_LOAD_NO_HINTING;
        break;
    case ASS_HINTING_LIGHT:
        flags |= FT_LOAD_FORCE_AUTOHINT | FT_LOAD_TARGET_LIGHT;
        break;
    case ASS_HINTING_NORMAL:
        flags |= FT_LOAD_FORCE_AUTOHINT;
        break;
    case ASS_HINTING_NATIVE:
        break;
    }

    FT_Face face = font->faces[face_index];
    FT_Error error = FT_Load_Glyph(face, index, flags);
    if (error) {
        ass_msg(font->library, MSGL_WARN, "Error loading glyph, index %d",
                index);
        return false;
    }

    FT_Long style_flags = ass_face_get_style_flags(face);
    if (!(style_flags & FT_STYLE_FLAG_ITALIC) && (font->desc.italic > 55))
        ass_glyph_italicize(face);
    if (!(style_flags & FT_STYLE_FLAG_BOLD) &&
        font->desc.bold > ass_face_get_weight(face) + 150)
        ass_glyph_embolden(face->glyph);
    return true;
}

/**
 * \brief Load metrics of a color bitmap, scaled to the current size
 */
bool ass_font_load_strike_metrics(FT_Face face, int glyph_index)
{
    FT_Int32 flags = FT_LOAD_COLOR;
#ifdef FT_LOAD_BITMAP_METRICS_ONLY
    flags |= FT_LOAD_BITMAP_METRICS_ONLY;
#endif
    if (FT_Load_Glyph(face, glyph_index, flags))
        return false;

    double scale = ass_face_get_em_size(face) /
        (64.0 * FFMAX(face->size->metrics.y_ppem, 1));
    // FT_Pos can have 32 bits, which have to be enough for 16.16 too
    const double limit = INT32_MAX / 1024;
    FT_Glyph_Metrics *m = &face->glyph->metrics;
    FT_Pos *values[] = {
        &m->width, &m->height, &m->horiBearingX, &m->horiBearingY, &m->horiAdvance,
        &m->vertBearingX, &m->vertBearingY, &m->vertAdvance,
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        *values[i] = ass_lrint(FFMINMAX(*values[i] * scale, -limit, limit));
    face->glyph->advance.x = m->horiAdvance;
    face->glyph->linearVertAdvance = m->vertAdvance * 1024;     // 26.6 to 16.16
    return true;
}

/**
 * \brief Get how far bitmaps have to be moved downwards, relative to the em size.
 * Core Text does this for Apple Color Emoji, as emoji would be too high compared
 * to text otherwise. The amount can't be found in the font: all offsets in sbix
 * are 0, and other tables agree with the unshifted position. Core Text looks for
 * the name too (macOS 26.6): a copy of the font isn't shifted if just its names
 * are changed, nor is the original if it's opened from its file instead of by name.
 */
double ass_face_get_strike_shift(FT_Face face)
{
    return face->family_name && !strcmp(face->family_name, "Apple Color Emoji") ? 0.125 : 0;
}

/**
 * \brief Load a glyph without hinting and without imitating bold or italic
 */
bool ass_font_load_plain_glyph(ASS_Font *font, int face_index, int glyph_index)
{
    return !FT_Load_Glyph(font->faces[face_index], glyph_index,
                          FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING |
                          FT_LOAD_IGNORE_GLOBAL_ADVANCE_WIDTH | FT_LOAD_IGNORE_TRANSFORM);
}

/**
 * \brief Deallocate ASS_Font internals
 **/
void ass_font_clear(ASS_Font *font)
{
    int i;
    for (i = 0; i < font->n_faces; ++i) {
        if (font->faces[i])
            FT_Done_Face(font->faces[i]);
        if (font->hb_fonts[i])
            hb_font_destroy(font->hb_fonts[i]);
    }
    free((char *) font->desc.family.str);
}

/**
 * \brief Get the offset to be used when rotating the current glyph for
 * vertical layout, see ass_outline_rotate_90
 */
bool ass_get_rotation_offset(FT_Face face, ASS_Vector *offs)
{
    TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
    int64_t desc = 0;
    if (os2) {
        desc = ((int64_t) os2->sTypoDescender * face->size->metrics.y_scale + 0x8000) >> 16;
        if (llabs(desc) > 2 * OUTLINE_MAX)
            return false;
    }
    int64_t dv = face->glyph->metrics.vertAdvance + desc;
    if (llabs(dv) > 2 * OUTLINE_MAX)
        return false;
    *offs = (ASS_Vector) { dv, -desc };
    return true;
}

/**
 * \brief Convert glyph into ASS_Outline according to decoration flags
 * Bitmaps result in an outline with nothing but the decorations.
 **/
bool ass_get_glyph_outline(ASS_Outline *outline, int32_t *advance,
                           FT_Face face, unsigned flags)
{
    int32_t y_scale = face->size->metrics.y_scale;
    int32_t adv = face->glyph->advance.x;
    if (flags & DECO_ROTATE)
        adv = d16_to_d6(face->glyph->linearVertAdvance);
    *advance = adv;

    int n_lines = 0;
    int32_t line_y[2][2];
    if (adv > 0 && (flags & DECO_UNDERLINE)) {
        TT_Postscript *ps = FT_Get_Sfnt_Table(face, ft_sfnt_post);
        if (ps && ps->underlinePosition <= 0 && ps->underlineThickness > 0) {
            int64_t pos  = ((int64_t) ps->underlinePosition  * y_scale + 0x8000) >> 16;
            int64_t size = ((int64_t) ps->underlineThickness * y_scale + 0x8000) >> 16;
            pos = -pos - (size >> 1);
            if (pos >= -OUTLINE_MAX && pos + size <= OUTLINE_MAX) {
                line_y[n_lines][0] = pos;
                line_y[n_lines][1] = pos + size;
                n_lines++;
            }
        }
    }
    if (adv > 0 && (flags & DECO_STRIKETHROUGH)) {
        TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
        if (os2 && os2->yStrikeoutPosition >= 0 && os2->yStrikeoutSize > 0) {
            int64_t pos  = ((int64_t) os2->yStrikeoutPosition * y_scale + 0x8000) >> 16;
            int64_t size = ((int64_t) os2->yStrikeoutSize     * y_scale + 0x8000) >> 16;
            pos = -pos - (size >> 1);
            if (pos >= -OUTLINE_MAX && pos + size <= OUTLINE_MAX) {
                line_y[n_lines][0] = pos;
                line_y[n_lines][1] = pos + size;
                n_lines++;
            }
        }
    }

    FT_Outline empty = {0};
    FT_Outline *source = &empty;
    if (!ass_face_has_color_bitmaps(face) && !(flags & DECO_ONLY)) {
        assert(face->glyph->format == FT_GLYPH_FORMAT_OUTLINE);
        source = &face->glyph->outline;
    }
    if (!source->n_points && !n_lines) {
        ass_outline_clear(outline);
        return true;
    }

    size_t max_points = 2 * source->n_points + 4 * n_lines;
    size_t max_segments = source->n_points + 4 * n_lines;
    if (!ass_outline_alloc(outline, max_points, max_segments))
        return false;

    if (!ass_outline_convert(outline, source))
        goto fail;

    if (flags & DECO_ROTATE) {
        ASS_Vector offs;
        if (!ass_get_rotation_offset(face, &offs) ||
                !ass_outline_rotate_90(outline, offs))
            goto fail;
    }

    if (!n_lines)
        return true;
    FT_Orientation dir = FT_Outline_Get_Orientation(source);
    int iy = (dir == FT_ORIENTATION_TRUETYPE ? 0 : 1);
    for (int i = 0; i < n_lines; i++)
        ass_outline_add_rect(outline, 0, line_y[i][iy], adv, line_y[i][iy ^ 1]);
    return true;

fail:
    ass_outline_free(outline);
    return false;
}
