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
 * Tests that trying to read a directory fails with a message. On Linux, its size
 * can be LONG_MAX. Calculating the buffer size used to overflow then, and only
 * the allocation failed, without any message about it. NetBSD allows reading
 * directories, so their raw content was parsed as a subtitle file.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ass.h"

static void msg_callback(int level, const char *fmt, va_list va, void *data)
{
    (void) level;
    char *last = data;
    vsnprintf(last, 256, fmt, va);
    printf("%s\n", last);
}

int main(void)
{
    char last[256] = "";
    ASS_Library *lib = ass_library_init();
    if (!lib)
        return 1;
    ass_set_message_cb(lib, msg_callback, last);

    ASS_Track *track = ass_read_file(lib, ".", NULL);
    bool ok = !track && last[0] && strncmp(last, "File size", 9);
    if (track)
        ass_free_track(track);
    ass_library_done(lib);
    printf(ok ? "All checks passed\n" : "Reading a directory didn't fail as expected\n");
    return !ok;
}
