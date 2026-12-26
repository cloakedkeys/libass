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

// Checks which items are removed from a cache

#include "config.h"
#include "ass_compat.h"

#include <stdio.h>

#include "ass_render.h"

static int failures = 0, n_created = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("line %d: %s\n", __LINE__, #cond); \
        failures++; \
    } \
} while (0)

static ass_hashcode key_hash(void *key, ass_hashcode hval)
{
    return *(int *) key;
}

static bool key_compare(void *a, void *b)
{
    return *(int *) a == *(int *) b;
}

static bool key_move(void *dst, void *src)
{
    if (dst)
        *(int *) dst = *(int *) src;
    return true;
}

static size_t construct(void *key, void *value, void *priv)
{
    n_created++;
    *(int *) value = *(int *) key;
    return 1000;
}

static void destruct(void *key, void *value)
{
}

static const CacheDesc desc = {
    .hash_func = key_hash,
    .compare_func = key_compare,
    .key_move_func = key_move,
    .construct_func = construct,
    .destruct_func = destruct,
    .key_size = sizeof(int),
    .value_size = sizeof(int),
};

/**
 * \brief Use some items like for a frame.
 * \return how many of them had to be created
 */
static int use(Cache *cache, int first, int n)
{
    int before = n_created;
    for (int i = first; i < first + n; i++) {
        const int *value = ass_cache_get(cache, &i, NULL);
        CHECK(value && *value == i);
    }
    return n_created - before;
}

int main(void)
{
    const size_t limit = 5000;      // enough for four items
    Cache *cache = ass_cache_create(&desc);
    if (!cache)
        return 1;

    // Without exceptions, most of them have to be created again each time
    CHECK(use(cache, 0, 10) == 10);
    for (int i = 0; i < 3; i++) {
        ass_cache_cut(cache, limit, false);
        CHECK(use(cache, 0, 10) == 6);
    }

    // All of them are kept as long as they are used
    for (int i = 0; i < 3; i++) {
        ass_cache_cut(cache, limit, true);
        CHECK(use(cache, 0, 10) == 0);
    }

    // Unused ones are removed, even if there still are too many others
    ass_cache_cut(cache, limit, true);
    CHECK(use(cache, 4, 8) == 2);
    ass_cache_cut(cache, limit, true);
    CHECK(use(cache, 4, 8) == 0);
    CHECK(use(cache, 0, 4) == 4);

    // Without being used again, the limit applies to all
    ass_cache_cut(cache, limit, true);
    ass_cache_cut(cache, limit, true);
    CHECK(use(cache, 0, 4) == 0);
    CHECK(use(cache, 4, 8) == 8);

    // Within the limit, unused ones are kept too
    ass_cache_cut(cache, 0, false);
    CHECK(use(cache, 0, 4) == 4);
    for (int i = 0; i < 3; i++)
        ass_cache_cut(cache, limit, true);
    CHECK(use(cache, 0, 4) == 0);

    // This doesn't mean that they are kept once there are too many
    ass_cache_cut(cache, limit, true);
    CHECK(use(cache, 4, 4) == 4);
    ass_cache_cut(cache, limit, true);
    CHECK(use(cache, 4, 4) == 0);
    CHECK(use(cache, 0, 4) == 4);

    ass_cache_done(cache);
    if (!failures)
        printf("All checks passed\n");
    return failures != 0;
}
