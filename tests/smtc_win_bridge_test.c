// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32

#include "../shim/smtc_bridge.c"

typedef struct {
    const SmtcRateArgsVtbl *lpVtbl;
    double                  rate;
    uint32_t                slot_idx;
    int32_t                 seen_cb_in_flight;
    int32_t                 seen_poll_in_flight;
} FakeRateArgs;

static HRESULT STDMETHODCALLTYPE fake_qi(void *This, const SmtcGuid *riid, void **ppv) {
    (void)This;
    (void)riid;
    if (ppv) {
        *ppv = NULL;
    }
    return SMTC_E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE fake_addref(void *This) {
    (void)This;
    return 1u;
}

static ULONG STDMETHODCALLTYPE fake_release(void *This) {
    (void)This;
    return 1u;
}

static HRESULT STDMETHODCALLTYPE fake_get_iids(void *This, ULONG *cnt, SmtcGuid **iids) {
    (void)This;
    (void)cnt;
    (void)iids;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE fake_get_class(void *This, SmtcHString *cls) {
    (void)This;
    (void)cls;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE fake_get_trust(void *This, int32_t *lvl) {
    (void)This;
    (void)lvl;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE fake_get_rate(void *This, double *value) {
    FakeRateArgs *ra        = (FakeRateArgs *)This;
    ra->seen_cb_in_flight   = smtc_load_i32_acq(&g_slot_cb_in_flight[ra->slot_idx]);
    ra->seen_poll_in_flight = smtc_load_i32_acq(&g_slot_poll_in_flight[ra->slot_idx]);
    *value                  = ra->rate;
    return S_OK;
}

static const SmtcRateArgsVtbl g_fake_rate_vtbl = {
    {
        { fake_qi, fake_addref, fake_release },
        fake_get_iids,
        fake_get_class,
        fake_get_trust
    },
    fake_get_rate
};

static void reset_test_slot(uint32_t idx, uint32_t gen) {
    SmtcSlot *slot = &g_slots[idx];
    memset(slot, 0, sizeof(*slot));
    g_slot_gen[idx]            = gen;
    g_slot_cb_in_flight[idx]   = 0;
    g_slot_poll_in_flight[idx] = 0;
    slot->active               = 1;
    slot->generation           = gen;
    smtc_ring_init(&slot->ring);
    smtc_store_u32_rel(&slot->live_gen, gen);
}

static void init_closeable_slot(uint32_t idx, uint32_t gen) {
    reset_test_slot(idx, gen);
    SmtcSlot *slot    = &g_slots[idx];
    slot->idle_event  = CreateEventW(NULL, TRUE, FALSE, NULL);
    slot->close_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    assert(slot->idle_event != NULL && slot->close_event != NULL);
    InitializeCriticalSection(&slot->call_mu);
    InitializeCriticalSection(&slot->data_mu);
}

static DWORD WINAPI close_slot_thread(LPVOID param) {
    uint64_t handle = *(const uint64_t *)param;
    smtc_bridge_close(handle);
    return 0u;
}

static void test_utf8_to_utf16(void) {
    wchar_t  dst[SMTC_META_WCHAR_CAP];
    uint32_t out_len = 0u;

    // 300 2-byte Cyrillic 'Д' (U+0414, 0xD0 0x94) = 600 bytes -> 300 UTF-16 code units.
    uint8_t cyr[600];
    for (size_t i = 0u; i < 300u; i++) {
        cyr[i * 2u]      = 0xD0u;
        cyr[i * 2u + 1u] = 0x94u;
    }
    SmtcSliceRo s_cyr = { cyr, (int64_t)sizeof(cyr) };
    assert(smtc_utf8_to_utf16(s_cyr, dst, SMTC_META_WCHAR_CAP, &out_len) == 1);
    assert(out_len == 300u);
    assert(dst[300] == L'\0');
    for (size_t i = 0u; i < 300u; i++) {
        assert(dst[i] == (wchar_t)0x0414);
    }

    // 511 3-byte CJK '中' (U+4E2D, 0xE4 0xB8 0xAD) = 1533 bytes -> fills dst_cap - 1 exactly.
    uint8_t cjk[1533];
    for (size_t i = 0u; i < 511u; i++) {
        cjk[i * 3u]      = 0xE4u;
        cjk[i * 3u + 1u] = 0xB8u;
        cjk[i * 3u + 2u] = 0xADu;
    }
    SmtcSliceRo s_cjk = { cjk, (int64_t)sizeof(cjk) };
    assert(smtc_utf8_to_utf16(s_cjk, dst, SMTC_META_WCHAR_CAP, &out_len) == 1);
    assert(out_len == 511u);
    assert(dst[511] == L'\0');
    for (size_t i = 0u; i < 511u; i++) {
        assert(dst[i] == (wchar_t)0x4E2D);
    }

    // 510 ASCII + 4-byte emoji U+1F3B5 (0xF0 0x9F 0x8E 0xB5) must not write a lone high surrogate.
    uint8_t edge_drop[514];
    memset(edge_drop, 'A', 510u);
    edge_drop[510] = 0xF0u;
    edge_drop[511] = 0x9Fu;
    edge_drop[512] = 0x8Eu;
    edge_drop[513] = 0xB5u;
    SmtcSliceRo s_drop = { edge_drop, (int64_t)sizeof(edge_drop) };
    assert(smtc_utf8_to_utf16(s_drop, dst, SMTC_META_WCHAR_CAP, &out_len) == 1);
    assert(out_len == 510u);
    assert(dst[510] == L'\0');
    assert(dst[509] == L'A');

    // 509 ASCII + 4-byte emoji U+1F3B5 + trailing 'Z' keeps the full surrogate pair at [509..510].
    uint8_t edge_fit[514];
    memset(edge_fit, 'A', 509u);
    edge_fit[509] = 0xF0u;
    edge_fit[510] = 0x9Fu;
    edge_fit[511] = 0x8Eu;
    edge_fit[512] = 0xB5u;
    edge_fit[513] = 'Z';
    SmtcSliceRo s_fit = { edge_fit, (int64_t)sizeof(edge_fit) };
    assert(smtc_utf8_to_utf16(s_fit, dst, SMTC_META_WCHAR_CAP, &out_len) == 1);
    assert(out_len == 511u);
    assert(dst[509] == (wchar_t)0xD83C);
    assert(dst[510] == (wchar_t)0xDFB5);
    assert(dst[511] == L'\0');

    // 256 4-byte emoji (1024 bytes -> 512 UTF-16 units) truncates cleanly to 255 pairs (510 units).
    uint8_t emojis[1024];
    for (size_t i = 0u; i < 256u; i++) {
        emojis[i * 4u]      = 0xF0u;
        emojis[i * 4u + 1u] = 0x9Fu;
        emojis[i * 4u + 2u] = 0x8Eu;
        emojis[i * 4u + 3u] = 0xB5u;
    }
    SmtcSliceRo s_emojis = { emojis, (int64_t)sizeof(emojis) };
    assert(smtc_utf8_to_utf16(s_emojis, dst, SMTC_META_WCHAR_CAP, &out_len) == 1);
    assert(out_len == 510u);
    assert(dst[510] == L'\0');
    assert(dst[508] == (wchar_t)0xD83C && dst[509] == (wchar_t)0xDFB5);

    // Small capacities and invalid inputs.
    wchar_t tiny[2];
    SmtcSliceRo s_one_emoji = { emojis, 4 };
    assert(smtc_utf8_to_utf16(s_one_emoji, tiny, 2u, &out_len) == 1);
    assert(out_len == 0u && tiny[0] == L'\0');
    assert(smtc_utf8_to_utf16(s_fit, tiny, 1u, &out_len) == 1);
    assert(out_len == 0u && tiny[0] == L'\0');
    SmtcSliceRo s_empty = { NULL, 0 };
    assert(smtc_utf8_to_utf16(s_empty, tiny, 2u, &out_len) == 1);
    assert(out_len == 0u && tiny[0] == L'\0');
    SmtcSliceRo s_neg = { cyr, -1 };
    assert(smtc_utf8_to_utf16(s_neg, dst, SMTC_META_WCHAR_CAP, &out_len) == 0);
    SmtcSliceRo s_null = { NULL, 4 };
    assert(smtc_utf8_to_utf16(s_null, dst, SMTC_META_WCHAR_CAP, &out_len) == 0);
    assert(smtc_utf8_to_utf16(s_empty, dst, 0u, &out_len) == 0);

    // Ill-formed UTF-8 sequences (overlong, surrogate, >U+10FFFF) must stay bounded and NUL-terminated.
    const uint8_t bad[] = {
        0xE0u, 0x80u, 0x80u,
        0xEDu, 0xA0u, 0x80u,
        0xF0u, 0x80u, 0x80u, 0x80u,
        0xF4u, 0x90u, 0x80u, 0x80u,
        'A'
    };
    SmtcSliceRo s_bad = { bad, (int64_t)sizeof(bad) };
    assert(smtc_utf8_to_utf16(s_bad, dst, SMTC_META_WCHAR_CAP, &out_len) == 1);
    assert(out_len > 0u && out_len < SMTC_META_WCHAR_CAP);
    assert(dst[out_len] == L'\0');
    assert(dst[out_len - 1u] == L'A');
}

static void test_rate_callback_bounds(void) {
    const uint32_t idx = 0u;
    const uint32_t gen = 7u;
    reset_test_slot(idx, gen);

    SmtcTypedHandler *h = smtc_handler_create(&g_slots[idx], gen, SMTC_EVENT_SET_RATE, &SMTC_IID_RATE_HANDLER);
    assert(h != NULL);

    const double rejected[] = { 0.0, -1.0, (double)NAN, (double)INFINITY, 64.0001 };
    for (size_t i = 0u; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        FakeRateArgs ra = { &g_fake_rate_vtbl, rejected[i], idx, -1, -1 };
        assert(h->lpVtbl->Invoke(h, NULL, &ra) == S_OK);
        assert(ra.seen_cb_in_flight == 1);
        assert(ra.seen_poll_in_flight == 0);
        SmtcEventPayload ev;
        assert(smtc_ring_pop(&g_slots[idx].ring, &ev) == 0);
    }

    const double accepted[] = { 64.0, 0.25 };
    for (size_t i = 0u; i < sizeof(accepted) / sizeof(accepted[0]); i++) {
        FakeRateArgs ra = { &g_fake_rate_vtbl, accepted[i], idx, -1, -1 };
        assert(h->lpVtbl->Invoke(h, NULL, &ra) == S_OK);
        assert(ra.seen_cb_in_flight == 1);
        assert(ra.seen_poll_in_flight == 0);
        SmtcEventPayload ev;
        assert(smtc_ring_pop(&g_slots[idx].ring, &ev) == 1);
        assert(ev.kind == SMTC_EVENT_SET_RATE);
        assert(fabs(ev.rate - accepted[i]) < 1e-12);
    }

    assert(smtc_load_i32_acq(&g_slot_cb_in_flight[idx]) == 0);
    assert(smtc_load_i32_acq(&g_slot_poll_in_flight[idx]) == 0);
    h->lpVtbl->Release(h);
    memset(&g_slots[idx], 0, sizeof(g_slots[idx]));
}

static void test_poll_counter_isolation(void) {
    const uint32_t idx = 0u;
    assert(&g_slot_cb_in_flight[idx] != &g_slot_poll_in_flight[idx]);

    // Active COM callback count must not be touched by smtc_bridge_poll_event.
    const uint32_t gen1 = 11u;
    init_closeable_slot(idx, gen1);
    uint64_t handle1 = ((uint64_t)gen1 << 32) | (uint64_t)(idx + 1u);
    smtc_ring_push_button(&g_slots[idx].ring, SMTC_BTN_PLAY);
    (void)smtc_inc_i32(&g_slot_cb_in_flight[idx]);
    int32_t kind = 0, btn = 0;
    assert(smtc_bridge_poll_event(handle1, &kind, &btn, NULL, NULL, NULL, NULL) == 1);
    assert(kind == SMTC_EVENT_BUTTON && btn == SMTC_BTN_PLAY);
    assert(smtc_load_i32_acq(&g_slot_cb_in_flight[idx]) == 1);
    assert(smtc_load_i32_acq(&g_slot_poll_in_flight[idx]) == 0);

    // smtc_bridge_close must wait for g_slot_cb_in_flight[idx] == 0.
    HANDLE th = CreateThread(NULL, 0u, close_slot_thread, &handle1, 0u, NULL);
    assert(th != NULL);
    assert(WaitForSingleObject(th, 30u) == WAIT_TIMEOUT);
    (void)smtc_dec_i32(&g_slot_cb_in_flight[idx]);
    assert(WaitForSingleObject(th, 2000u) == WAIT_OBJECT_0);
    CloseHandle(th);
    assert(g_slots[idx].active == 0);

    // smtc_bridge_close must also wait for g_slot_poll_in_flight[idx] == 0.
    const uint32_t gen2 = 13u;
    init_closeable_slot(idx, gen2);
    uint64_t handle2 = ((uint64_t)gen2 << 32) | (uint64_t)(idx + 1u);
    (void)smtc_inc_i32(&g_slot_poll_in_flight[idx]);
    th = CreateThread(NULL, 0u, close_slot_thread, &handle2, 0u, NULL);
    assert(th != NULL);
    assert(WaitForSingleObject(th, 30u) == WAIT_TIMEOUT);
    (void)smtc_dec_i32(&g_slot_poll_in_flight[idx]);
    assert(WaitForSingleObject(th, 2000u) == WAIT_OBJECT_0);
    CloseHandle(th);
    assert(g_slots[idx].active == 0);
}

int main(void) {
    test_utf8_to_utf16();
    test_rate_callback_bounds();
    test_poll_counter_isolation();
    printf("smtc_win_bridge_test ok\n");
    return 0;
}

#else

int main(void) {
    printf("smtc_win_bridge_test skipped (non-Windows)\n");
    return 0;
}

#endif
