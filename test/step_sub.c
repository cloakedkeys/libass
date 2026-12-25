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

#include <stdio.h>

#include "ass.h"

int main(void)
{
    static const struct {
        int now, movement, start;
    } tests[] = {
        { 1500, 1, 3000 }, { 1500, 2, 5000 }, { 0, 1, 1000 }, { 0, 3, 5000 },
        { 5500, -1, 3000 }, { 5500, -2, 1000 }, { 9000, -1, 5000 }, { 9000, -3, 1000 },
        { 3500, 0, 3000 }, { 4500, 0, 3000 },
        // Nothing in this direction
        { 5500, 1, 5500 }, { 5500, 3, 5500 }, { 1500, -1, 1500 }, { 1500, -2, 1500 },
        // Fewer events than steps
        { 0, 4, 5000 }, { 0, 5, 5000 }, { 0, 6, 5000 }, { 0, 100, 5000 }, { 1500, 4, 5000 },
        { 9000, -4, 1000 }, { 9000, -5, 1000 }, { 9000, -6, 1000 }, { 9000, -100, 1000 },
    };

    ASS_Library *lib = ass_library_init();
    ASS_Track *track = lib ? ass_new_track(lib) : NULL;
    if (!track)
        return 1;
    int failures = !!ass_step_sub(track, 0, 1);
    for (int i = 0; i < 3; i++) {
        int eid = ass_alloc_event(track);
        track->events[eid].Start = 1000 + 2000 * i;
        track->events[eid].Duration = 1000;
    }
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        long long start = tests[i].now + ass_step_sub(track, tests[i].now, tests[i].movement);
        if (start != tests[i].start) {
            printf("time %d, movement %d: %lld instead of %d\n",
                   tests[i].now, tests[i].movement, start, tests[i].start);
            failures++;
        }
    }
    ass_free_track(track);
    ass_library_done(lib);
    return !!failures;
}
