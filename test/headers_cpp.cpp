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
 * Checks that the public headers can be used from C++.
 */

#include "ass.h"

static void convert(float rgb[3], ASS_ColorSource source, ASS_RegionRole role, void *)
{
    if (source == ASS_COLOR_SCRIPT && role == ASS_ROLE_TYPESETTING)
        rgb[0] = 0;
}

int main()
{
    ASS_Library *lib = ass_library_init();
    if (!lib)
        return 1;
    ASS_Track *track = ass_new_track(lib);
    ASS_Renderer *renderer = ass_renderer_init(lib);
    ASS_Compositor *comp = ass_compositor_new(renderer, ASS_PIXFMT_RGBA16);
    bool ok = track && track->ColorPrimaries == ASS_PRIMARIES_DEFAULT &&
        track->TransferFunction == ASS_TRANSFER_DEFAULT && renderer && comp;
    if (comp)
        ass_compositor_set_color_func(comp, convert, nullptr);
    ass_compositor_free(comp);
    if (renderer)
        ass_renderer_done(renderer);
    if (track)
        ass_free_track(track);
    ass_library_done(lib);
    return !ok;
}
