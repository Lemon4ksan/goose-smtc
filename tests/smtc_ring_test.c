// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "../shim/smtc_abi.h"

int main(void) {
    SmtcEventRing ring;
    smtc_ring_init(&ring);

    SmtcEventPayload ev;
    assert(smtc_ring_pop(&ring, &ev) == 0);

    smtc_ring_push_button(&ring, SMTC_BTN_NEXT);
    smtc_ring_push_seek(&ring, 42500ULL);
    smtc_ring_push_rate(&ring, 1.75);
    smtc_ring_push_shuffle(&ring, 1u);
    smtc_ring_push_repeat(&ring, SMTC_REPEAT_TRACK);

    assert(smtc_ring_pop(&ring, &ev) == 1);
    assert(ev.kind == SMTC_EVENT_BUTTON && ev.btn == SMTC_BTN_NEXT);

    assert(smtc_ring_pop(&ring, &ev) == 1);
    assert(ev.kind == SMTC_EVENT_SEEK_MS && ev.pos_ms == 42500ULL);

    assert(smtc_ring_pop(&ring, &ev) == 1);
    assert(ev.kind == SMTC_EVENT_SET_RATE && fabs(ev.rate - 1.75) < 1e-9);

    assert(smtc_ring_pop(&ring, &ev) == 1);
    assert(ev.kind == SMTC_EVENT_SET_SHUFFLE && ev.enabled == 1u);

    assert(smtc_ring_pop(&ring, &ev) == 1);
    assert(ev.kind == SMTC_EVENT_SET_REPEAT && ev.repeat == SMTC_REPEAT_TRACK);

    assert(smtc_ring_pop(&ring, &ev) == 0);

    for (uint32_t i = 0u; i < SMTC_EVENT_RING_CAP; i++) {
        SmtcEventPayload in;
        memset(&in, 0, sizeof(in));
        in.kind   = SMTC_EVENT_SEEK_MS;
        in.pos_ms = 1000ULL + (uint64_t)i;
        assert(smtc_ring_push(&ring, &in) == 1);
    }
    SmtcEventPayload overflow;
    memset(&overflow, 0, sizeof(overflow));
    overflow.kind   = SMTC_EVENT_BUTTON;
    overflow.btn    = SMTC_BTN_STOP;
    assert(smtc_ring_push(&ring, &overflow) == 0);

    for (uint32_t i = 0u; i < SMTC_EVENT_RING_CAP; i++) {
        assert(smtc_ring_pop(&ring, &ev) == 1);
        assert(ev.kind == SMTC_EVENT_SEEK_MS);
        assert(ev.pos_ms == 1000ULL + (uint64_t)i);
    }
    assert(smtc_ring_pop(&ring, &ev) == 0);

    for (uint32_t cycle = 0u; cycle < 256u; cycle++) {
        smtc_ring_push_button(&ring, (int32_t)((cycle % 9u) + 1u));
        assert(smtc_ring_pop(&ring, &ev) == 1);
        assert(ev.kind == SMTC_EVENT_BUTTON);
        assert(ev.btn == (int32_t)((cycle % 9u) + 1u));
    }
    assert(smtc_ring_pop(&ring, &ev) == 0);

    printf("smtc_ring_test ok\n");
    return 0;
}
