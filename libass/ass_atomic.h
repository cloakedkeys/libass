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

#ifndef LIBASS_ATOMIC_H
#define LIBASS_ATOMIC_H

#include <stdbool.h>

/*
 * Reference counter that can be used from multiple threads
 *
 * ass_refcount_dec returns true if this was the last reference. In this case,
 * everything done by other threads before dropping theirs is visible.
 *
 * ass_refcount_is_unique does the same check without dropping a reference. If
 * it returns true, nobody else can get one except from the caller.
 *
 * ass_counter_next returns a different value each time, but never 0, until the
 * counter overflows after 2^32 calls. The counter has to be 0 at first.
 */

#ifdef __ATOMIC_RELAXED   // GCC, Clang and compatible compilers

typedef unsigned ASS_RefCount;
typedef ASS_RefCount ASS_Counter;

static inline void ass_refcount_init(ASS_RefCount *count)
{
    *count = 1;
}

static inline void ass_refcount_inc(ASS_RefCount *count)
{
    __atomic_fetch_add(count, 1, __ATOMIC_RELAXED);
}

static inline bool ass_refcount_dec(ASS_RefCount *count)
{
    return __atomic_fetch_sub(count, 1, __ATOMIC_ACQ_REL) == 1;
}

static inline bool ass_refcount_is_unique(ASS_RefCount *count)
{
    return __atomic_load_n(count, __ATOMIC_ACQUIRE) == 1;
}

static inline unsigned ass_counter_next(ASS_Counter *count)
{
    return __atomic_add_fetch(count, 1, __ATOMIC_RELAXED);
}

#elif defined(_MSC_VER)

#include <intrin.h>

typedef volatile long ASS_RefCount;
typedef ASS_RefCount ASS_Counter;

static inline void ass_refcount_init(ASS_RefCount *count)
{
    *count = 1;
}

static inline void ass_refcount_inc(ASS_RefCount *count)
{
    _InterlockedIncrement(count);
}

static inline bool ass_refcount_dec(ASS_RefCount *count)
{
    return !_InterlockedDecrement(count);
}

static inline bool ass_refcount_is_unique(ASS_RefCount *count)
{
    return _InterlockedCompareExchange(count, 1, 1) == 1;
}

static inline unsigned ass_counter_next(ASS_Counter *count)
{
    return _InterlockedIncrement(count);
}

#elif __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_ATOMICS__)

#include <stdatomic.h>

typedef atomic_uint ASS_RefCount;
typedef ASS_RefCount ASS_Counter;

static inline void ass_refcount_init(ASS_RefCount *count)
{
    atomic_init(count, 1);
}

static inline void ass_refcount_inc(ASS_RefCount *count)
{
    atomic_fetch_add_explicit(count, 1, memory_order_relaxed);
}

static inline bool ass_refcount_dec(ASS_RefCount *count)
{
    return atomic_fetch_sub_explicit(count, 1, memory_order_acq_rel) == 1;
}

static inline bool ass_refcount_is_unique(ASS_RefCount *count)
{
    return atomic_load_explicit(count, memory_order_acquire) == 1;
}

static inline unsigned ass_counter_next(ASS_Counter *count)
{
    return atomic_fetch_add_explicit(count, 1, memory_order_relaxed) + 1;
}

#elif defined(__TINYC__) && (defined(__i386__) || defined(__x86_64__))

typedef volatile unsigned ASS_RefCount;
typedef ASS_RefCount ASS_Counter;

static inline unsigned ass_refcount_add(ASS_RefCount *count, unsigned val)
{
    __asm__ __volatile__("lock; xaddl %0, %1" : "+r"(val), "+m"(*count) : : "memory");
    return val;     // previous value
}

static inline void ass_refcount_init(ASS_RefCount *count)
{
    *count = 1;
}

static inline void ass_refcount_inc(ASS_RefCount *count)
{
    ass_refcount_add(count, 1);
}

static inline bool ass_refcount_dec(ASS_RefCount *count)
{
    return ass_refcount_add(count, -1) == 1;
}

static inline bool ass_refcount_is_unique(ASS_RefCount *count)
{
    return ass_refcount_add(count, 0) == 1;
}

static inline unsigned ass_counter_next(ASS_Counter *count)
{
    return ass_refcount_add(count, 1) + 1;
}

#else
#error "No atomic operations known for this compiler"
#endif

#endif /* LIBASS_ATOMIC_H */
