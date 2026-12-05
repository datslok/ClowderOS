// A reference count, Linux's refcount_t (include/linux/refcount.h): an object freed by whoever lets go of it last.
// Saturating as Linux's: a get past the maximum, or a get or put of a count already at 0, sets REFCOUNT_SATURATED and
// the count never reaches 0 again, so a counting bug leaks the object instead of freeing it while in use (a
// use-after-free an attacker could steer). The caller reports the misuse, as Linux's refcount_warn_saturate. Cost: one
// atomic add a get or put.
#pragma once

#include <limits.h>

struct Refcount {
    int refs;
};

// Linux's INT_MIN / 2: halfway down the negatives, so gets and puts racing past a saturation stay far from 0 and
// from wrapping.
static constexpr int REFCOUNT_SATURATED = INT_MIN / 2;

// What a get or put found: the count held on, the last let go, or a misuse that saturated it (Linux's ADD_OVF,
// ADD_UAF and SUB_UAF).
enum RefcountResult { REFCOUNT_HELD, REFCOUNT_LAST, REFCOUNT_OVERFLOWED, REFCOUNT_ADD_ON_ZERO, REFCOUNT_UNDERFLOW };

static inline void refcountInit(struct Refcount *count, int refs) {
    __atomic_store_n(&count->refs, refs, __ATOMIC_RELAXED);
}

// Saturates a misused count, as refcount_warn_saturate's refcount_set.
static inline enum RefcountResult refcountSaturate(struct Refcount *count, enum RefcountResult result) {
    __atomic_store_n(&count->refs, REFCOUNT_SATURATED, __ATOMIC_RELAXED);
    return result;
}

// Linux's refcount_inc: relaxed, as the getter already holds a reference keeping the object.
static inline enum RefcountResult refcountGet(struct Refcount *count) {
    int old = __atomic_fetch_add(&count->refs, 1, __ATOMIC_RELAXED);
    if (old == 0) {
        return refcountSaturate(count, REFCOUNT_ADD_ON_ZERO);
    }
    if (old < 0 || old == INT_MAX) {
        return refcountSaturate(count, REFCOUNT_OVERFLOWED);
    }
    return REFCOUNT_HELD;
}

// Linux's refcount_dec_and_test: release, so this holder's writes come before the free; the last also acquires, so
// the freer sees every other holder's.
static inline enum RefcountResult refcountPut(struct Refcount *count) {
    int old = __atomic_fetch_sub(&count->refs, 1, __ATOMIC_RELEASE);
    if (old == 1) {
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        return REFCOUNT_LAST;
    }
    if (old <= 0) {
        return refcountSaturate(count, REFCOUNT_UNDERFLOW);
    }
    return REFCOUNT_HELD;
}

// Linux's words for a misuse, from lib/refcount.c.
static inline const char *refcountProblem(enum RefcountResult result) {
    switch (result) {
    case REFCOUNT_OVERFLOWED:
        return "saturated; leaking memory";
    case REFCOUNT_ADD_ON_ZERO:
        return "addition on 0; use-after-free";
    case REFCOUNT_UNDERFLOW:
        return "underflow; use-after-free";
    default:
        return "no problem";
    }
}
