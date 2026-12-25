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

/*
 * Counter that can be used from multiple threads. It has to be 0 at first.
 * ass_counter_next returns a different value each time, but never 0.
 */

#ifdef __ATOMIC_RELAXED   // GCC, Clang and compatible compilers

typedef unsigned ASS_Counter;

static inline unsigned ass_counter_next(ASS_Counter *counter)
{
    return __atomic_add_fetch(counter, 1, __ATOMIC_RELAXED);
}

#elif defined(_MSC_VER)

#include <intrin.h>

typedef volatile long ASS_Counter;

static inline unsigned ass_counter_next(ASS_Counter *counter)
{
    return _InterlockedIncrement(counter);
}

#elif __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_ATOMICS__)

#include <stdatomic.h>

typedef atomic_uint ASS_Counter;

static inline unsigned ass_counter_next(ASS_Counter *counter)
{
    return atomic_fetch_add_explicit(counter, 1, memory_order_relaxed) + 1;
}

#elif defined(__TINYC__) && (defined(__i386__) || defined(__x86_64__))

typedef volatile unsigned ASS_Counter;

static inline unsigned ass_counter_next(ASS_Counter *counter)
{
    unsigned val = 1;
    __asm__ __volatile__("lock; xaddl %0, %1" : "+r"(val), "+m"(*counter) : : "memory");
    return val + 1;
}

#else
#error "No atomic operations known for this compiler"
#endif

#endif /* LIBASS_ATOMIC_H */
