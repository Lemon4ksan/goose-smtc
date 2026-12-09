// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// shim/smtc_abi.h - Shared Goose <-> C11 ABI types, constants, and lock-free event ring.

#ifndef GOOSE_SMTC_ABI_H
#define GOOSE_SMTC_ABI_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

// ============================================================================
// Goose <-> C ABI slice struct & shared protocol constants
// ============================================================================

typedef struct {
    const uint8_t *data;
    int64_t        len;
} SmtcSliceRo;

#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__) || defined(__LP64__)
_Static_assert(sizeof(SmtcSliceRo) == 16, "SmtcSliceRo must match Goose 64-bit slice ABI");
#endif

#define SMTC_MAX_SLOTS       16u
#define SMTC_EVENT_RING_CAP  64u
#define SMTC_EVENT_RING_MASK (SMTC_EVENT_RING_CAP - 1u)
#define SMTC_MAX_THUMB_BYTES (16u * 1024u * 1024u)

enum {
    SMTC_BTN_NONE         = 0,
    SMTC_BTN_PLAY         = 1,
    SMTC_BTN_PAUSE        = 2,
    SMTC_BTN_NEXT         = 3,
    SMTC_BTN_PREVIOUS     = 4,
    SMTC_BTN_STOP         = 5,
    SMTC_BTN_FAST_FORWARD = 6,
    SMTC_BTN_REWIND       = 7,
    SMTC_BTN_CHANNEL_UP   = 8,
    SMTC_BTN_CHANNEL_DOWN = 9
};

enum {
    SMTC_STATUS_CLOSED   = 0,
    SMTC_STATUS_CHANGING = 1,
    SMTC_STATUS_STOPPED  = 2,
    SMTC_STATUS_PLAYING  = 3,
    SMTC_STATUS_PAUSED   = 4
};

enum {
    SMTC_MEDIA_TYPE_UNKNOWN = 0,
    SMTC_MEDIA_TYPE_MUSIC   = 1,
    SMTC_MEDIA_TYPE_VIDEO   = 2,
    SMTC_MEDIA_TYPE_IMAGE   = 3
};

enum {
    SMTC_REPEAT_OFF   = 0,
    SMTC_REPEAT_TRACK = 1,
    SMTC_REPEAT_LIST  = 2
};

enum {
    SMTC_EVENT_NONE        = 0,
    SMTC_EVENT_BUTTON      = 1,
    SMTC_EVENT_SEEK_MS     = 2,
    SMTC_EVENT_SET_RATE    = 3,
    SMTC_EVENT_SET_SHUFFLE = 4,
    SMTC_EVENT_SET_REPEAT  = 5
};

typedef struct {
    int32_t  kind;
    int32_t  btn;
    uint64_t pos_ms;
    double   rate;
    uint8_t  enabled;
    int32_t  repeat;
} SmtcEventPayload;

// ============================================================================
// Portable C11 atomics (MSVC intrinsics / GCC-Clang __atomic builtins)
// ============================================================================

static inline uint32_t smtc_load_u32_rlx(const volatile uint32_t *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (uint32_t)_InterlockedOr((volatile long *)p, 0);
#else
    return __atomic_load_n(p, __ATOMIC_RELAXED);
#endif
}

static inline uint32_t smtc_load_u32_acq(const volatile uint32_t *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (uint32_t)_InterlockedOr((volatile long *)p, 0);
#else
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}

static inline void smtc_store_u32_rel(volatile uint32_t *p, uint32_t v) {
#if defined(_MSC_VER) && !defined(__clang__)
    (void)_InterlockedExchange((volatile long *)p, (long)v);
#else
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
#endif
}

static inline int smtc_cas_u32(volatile uint32_t *p, uint32_t *expected, uint32_t desired) {
#if defined(_MSC_VER) && !defined(__clang__)
    long prev = _InterlockedCompareExchange((volatile long *)p, (long)desired, (long)*expected);
    if ((uint32_t)prev == *expected) {
        return 1;
    }
    *expected = (uint32_t)prev;
    return 0;
#else
    return __atomic_compare_exchange_n(p, expected, desired, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED) ? 1 : 0;
#endif
}

static inline int32_t smtc_load_i32_acq(const volatile int32_t *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int32_t)_InterlockedOr((volatile long *)p, 0);
#else
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}

static inline uint32_t smtc_inc_i32(volatile int32_t *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (uint32_t)_InterlockedIncrement((volatile long *)p);
#else
    return (uint32_t)__atomic_add_fetch(p, 1, __ATOMIC_ACQ_REL);
#endif
}

static inline uint32_t smtc_dec_i32(volatile int32_t *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (uint32_t)_InterlockedDecrement((volatile long *)p);
#else
    return (uint32_t)__atomic_sub_fetch(p, 1, __ATOMIC_ACQ_REL);
#endif
}

// ============================================================================
// Lock-free bounded MPMC ring for SmtcEventPayload
// ============================================================================

typedef struct {
    volatile uint32_t seq;
    SmtcEventPayload  ev;
} SmtcEventCell;

typedef struct {
    volatile uint32_t tail;
    uint8_t           pad_tail[60];
    volatile uint32_t head;
    uint8_t           pad_head[60];
    SmtcEventCell     cells[SMTC_EVENT_RING_CAP];
} SmtcEventRing;

static inline void smtc_ring_init(SmtcEventRing *q) {
    q->tail = 0u;
    q->head = 0u;
    for (uint32_t i = 0u; i < SMTC_EVENT_RING_CAP; i++) {
        q->cells[i].seq = i;
        memset(&q->cells[i].ev, 0, sizeof(q->cells[i].ev));
    }
}

static inline int smtc_ring_push(SmtcEventRing *q, const SmtcEventPayload *ev) {
    uint32_t       pos  = smtc_load_u32_rlx(&q->tail);
    SmtcEventCell *cell = NULL;
    for (;;) {
        cell          = &q->cells[pos & SMTC_EVENT_RING_MASK];
        uint32_t seq  = smtc_load_u32_acq(&cell->seq);
        int32_t  diff = (int32_t)(seq - pos);
        if (diff == 0) {
            if (smtc_cas_u32(&q->tail, &pos, pos + 1u)) {
                break;
            }
        } else if (diff < 0) {
            return 0;
        } else {
            pos = smtc_load_u32_rlx(&q->tail);
        }
    }
    cell->ev = *ev;
    smtc_store_u32_rel(&cell->seq, pos + 1u);
    return 1;
}

static inline int smtc_ring_pop(SmtcEventRing *q, SmtcEventPayload *out) {
    uint32_t       pos  = smtc_load_u32_rlx(&q->head);
    SmtcEventCell *cell = NULL;
    for (;;) {
        cell          = &q->cells[pos & SMTC_EVENT_RING_MASK];
        uint32_t seq  = smtc_load_u32_acq(&cell->seq);
        int32_t  diff = (int32_t)(seq - (pos + 1u));
        if (diff == 0) {
            if (smtc_cas_u32(&q->head, &pos, pos + 1u)) {
                break;
            }
        } else if (diff < 0) {
            return 0;
        } else {
            pos = smtc_load_u32_rlx(&q->head);
        }
    }
    *out = cell->ev;
    smtc_store_u32_rel(&cell->seq, pos + SMTC_EVENT_RING_CAP);
    return 1;
}

static inline void smtc_ring_push_button(SmtcEventRing *q, int32_t btn) {
    SmtcEventPayload ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = SMTC_EVENT_BUTTON;
    ev.btn  = btn;
    (void)smtc_ring_push(q, &ev);
}

static inline void smtc_ring_push_seek(SmtcEventRing *q, uint64_t pos_ms) {
    SmtcEventPayload ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind   = SMTC_EVENT_SEEK_MS;
    ev.pos_ms = pos_ms;
    (void)smtc_ring_push(q, &ev);
}

static inline void smtc_ring_push_rate(SmtcEventRing *q, double rate) {
    SmtcEventPayload ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = SMTC_EVENT_SET_RATE;
    ev.rate = rate;
    (void)smtc_ring_push(q, &ev);
}

static inline void smtc_ring_push_shuffle(SmtcEventRing *q, uint8_t enabled) {
    SmtcEventPayload ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind    = SMTC_EVENT_SET_SHUFFLE;
    ev.enabled = enabled ? 1u : 0u;
    (void)smtc_ring_push(q, &ev);
}

static inline void smtc_ring_push_repeat(SmtcEventRing *q, int32_t repeat) {
    SmtcEventPayload ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind   = SMTC_EVENT_SET_REPEAT;
    ev.repeat = repeat;
    (void)smtc_ring_push(q, &ev);
}

#endif
