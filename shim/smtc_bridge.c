// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// shim/smtc_bridge.c - Thin C11 Windows System Media Transport Controls bridge.

#include "smtc_abi.h"

#ifdef _WIN32

#include <limits.h>
#include <stdlib.h>
#include "smtc_win_internal.h"

// === windows smtc bridge ===
// Caller Thread                    STA/MTA Pump Thread (smtc_pump_thread)
// +------------+  call_mu/data_mu  +------------------------------------+
// | set_*()    | ----------------> | wake_event -> smtc_apply_pending() |
// | (pending_) | <---------------- | apply_event <- last_apply_ok       |
// +------------+                   +------------------------------------+
//                                    |                              ^
//                                    v                              |
//                              WinRT SMTC / DisplayUpdater    agile COM
//                              (owned HWND or ext_hwnd)     ITypedEventHandler
//                                                                   |
//                                                                   v
// +------------+   smtc_ring_pop   +------------------------------------+
// | poll_event | <---------------- | SmtcEventRing (lock-free MPMC 64)  |
// +------------+                   +------------------------------------+
//
// Teardown: live_gen=0 -> wait idle_event -> close_event -> join thread ->
//           wait g_slot_cb_in_flight==0 -> bump g_slot_gen -> memset slot.

#define SMTC_WIN_BTN_PLAY         0
#define SMTC_WIN_BTN_PAUSE        1
#define SMTC_WIN_BTN_STOP         2
#define SMTC_WIN_BTN_FAST_FORWARD 4
#define SMTC_WIN_BTN_REWIND       5
#define SMTC_WIN_BTN_NEXT         6
#define SMTC_WIN_BTN_PREVIOUS     7
#define SMTC_WIN_BTN_CHANNEL_UP   8
#define SMTC_WIN_BTN_CHANNEL_DOWN 9

static const SmtcGuid SMTC_IID_IUNKNOWN = {
    0x00000000u, 0x0000u, 0x0000u, { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
static const SmtcGuid SMTC_IID_IAGILEOBJECT = {
    0x94EA2B94u, 0xE9CCu, 0x49E0u, { 0xC0u, 0xFFu, 0xEEu, 0x64u, 0xCAu, 0x8Fu, 0x5Bu, 0x90u }
};
static const SmtcGuid SMTC_IID_INTEROP = {
    0xDDB0472Du, 0xC911u, 0x4A1Fu, { 0x86u, 0xD9u, 0xDCu, 0x3Du, 0x71u, 0xA9u, 0x5Fu, 0x5Au }
};
static const SmtcGuid SMTC_IID_SMTC = {
    0x99FA3FF4u, 0x1742u, 0x42A6u, { 0x90u, 0x2Eu, 0x08u, 0x7Du, 0x41u, 0xF9u, 0x65u, 0xECu }
};
static const SmtcGuid SMTC_IID_SMTC2 = {
    0xEA98D2F6u, 0x7F3Cu, 0x4AF2u, { 0xA5u, 0x86u, 0x72u, 0x88u, 0x98u, 0x08u, 0xEFu, 0xB1u }
};
static const SmtcGuid SMTC_IID_MUSIC_PROPS2 = {
    0x00368462u, 0x97D3u, 0x44B9u, { 0xB0u, 0x0Fu, 0x00u, 0x8Au, 0xFCu, 0xEFu, 0xAFu, 0x18u }
};
static const SmtcGuid SMTC_IID_BTN_HANDLER = {
    0x0557E996u, 0x7B23u, 0x5BAEu, { 0xAAu, 0x81u, 0xEAu, 0x0Du, 0x67u, 0x11u, 0x43u, 0xA4u }
};
static const SmtcGuid SMTC_IID_POS_HANDLER = {
    0x44E34F15u, 0xBDC0u, 0x50A7u, { 0xACu, 0xE4u, 0x39u, 0xE9u, 0x1Fu, 0xB7u, 0x53u, 0xF1u }
};
static const SmtcGuid SMTC_IID_RATE_HANDLER = {
    0x15EB0182u, 0x6366u, 0x5B9Fu, { 0xBDu, 0x8Cu, 0x8Au, 0xB4u, 0xFAu, 0x9Du, 0x7Cu, 0xD9u }
};
static const SmtcGuid SMTC_IID_SHUFFLE_HANDLER = {
    0x17ECEA80u, 0x27E4u, 0x5DAEu, { 0xABu, 0xB4u, 0xC8u, 0x58u, 0xADu, 0x1Cu, 0x53u, 0x07u }
};
static const SmtcGuid SMTC_IID_REPEAT_HANDLER = {
    0xA6214BDEu, 0x02D5u, 0x55B3u, { 0xABu, 0x0Du, 0xC6u, 0x03u, 0x1Bu, 0xE7u, 0x0Du, 0xA1u }
};

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *GetForWindow)(void *This, HWND appWindow, const SmtcGuid *riid, void **smtc);
} SmtcInteropVtbl;

typedef struct {
    const SmtcInteropVtbl *lpVtbl;
} SmtcInterop;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_Button)(void *This, int32_t *value);
} SmtcButtonArgsVtbl;

typedef struct {
    const SmtcButtonArgsVtbl *lpVtbl;
} SmtcButtonArgs;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_RequestedPlaybackPosition)(void *This, SmtcTimeSpan *value);
} SmtcPosArgsVtbl;

typedef struct {
    const SmtcPosArgsVtbl *lpVtbl;
} SmtcPosArgs;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_RequestedPlaybackRate)(void *This, double *value);
} SmtcRateArgsVtbl;

typedef struct {
    const SmtcRateArgsVtbl *lpVtbl;
} SmtcRateArgs;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_RequestedShuffleEnabled)(void *This, uint8_t *value);
} SmtcShuffleArgsVtbl;

typedef struct {
    const SmtcShuffleArgsVtbl *lpVtbl;
} SmtcShuffleArgs;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_RequestedAutoRepeatMode)(void *This, int32_t *value);
} SmtcRepeatArgsVtbl;

typedef struct {
    const SmtcRepeatArgsVtbl *lpVtbl;
} SmtcRepeatArgs;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_PlaybackStatus)(void *This, int32_t *value);
    HRESULT (STDMETHODCALLTYPE *put_PlaybackStatus)(void *This, int32_t value);
    HRESULT (STDMETHODCALLTYPE *get_DisplayUpdater)(void *This, SmtcDisplayUpdater **value);
    HRESULT (STDMETHODCALLTYPE *get_SoundLevel)(void *This, int32_t *value);
    HRESULT (STDMETHODCALLTYPE *get_IsEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsPlayEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsPlayEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsStopEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsStopEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsPauseEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsPauseEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsRecordEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsRecordEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsFastForwardEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsFastForwardEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsRewindEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsRewindEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsPreviousEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsPreviousEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsNextEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsNextEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsChannelUpEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsChannelUpEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_IsChannelDownEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_IsChannelDownEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *add_ButtonPressed)(void *This, void *handler, SmtcEventToken *token);
    HRESULT (STDMETHODCALLTYPE *remove_ButtonPressed)(void *This, SmtcEventToken token);
    HRESULT (STDMETHODCALLTYPE *add_PropertyChanged)(void *This, void *handler, SmtcEventToken *token);
    HRESULT (STDMETHODCALLTYPE *remove_PropertyChanged)(void *This, SmtcEventToken token);
} SmtcControlsVtbl;

typedef struct {
    const SmtcControlsVtbl *lpVtbl;
} SmtcControls;

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *This, const SmtcGuid *riid, void **ppvObject);
    ULONG   (STDMETHODCALLTYPE *AddRef)(void *This);
    ULONG   (STDMETHODCALLTYPE *Release)(void *This);
    HRESULT (STDMETHODCALLTYPE *Invoke)(void *This, void *sender, void *args);
} SmtcTypedHandlerVtbl;

typedef struct {
    int               active;
    uint32_t          generation;
    volatile uint32_t live_gen;
    volatile uint32_t closing;
    volatile uint32_t ops_in_flight;

    SmtcEventRing ring;
    SmtcWinApi    api;

    HWND   ext_hwnd;
    HANDLE thread;
    HANDLE ready_event;
    HANDLE wake_event;
    HANDLE apply_event;
    HANDLE close_event;
    HANDLE idle_event;

    CRITICAL_SECTION call_mu;
    CRITICAL_SECTION data_mu;

    volatile uint32_t init_ok;
    int               last_apply_ok;
    int32_t           current_media_type;

    int      status_dirty;
    int32_t  pending_status;
    int      media_type_dirty;
    int32_t  pending_media_type;
    int      meta_dirty;
    int      timeline_dirty;
    uint64_t pending_pos_ms;
    uint64_t pending_dur_ms;
    uint64_t pending_min_seek_ms;
    uint64_t pending_max_seek_ms;
    int      shuffle_dirty;
    uint8_t  pending_shuffle;
    int      repeat_dirty;
    int32_t  pending_repeat;
    int      rate_dirty;
    double   pending_rate;
    int      thumb_dirty;
    uint8_t *pending_thumb_buf;
    uint32_t pending_thumb_len;

    wchar_t  app_id[SMTC_APP_ID_WCHAR_CAP];
    uint32_t app_id_len;
    wchar_t  pending_title[SMTC_META_WCHAR_CAP];
    uint32_t pending_title_len;
    wchar_t  pending_artist[SMTC_META_WCHAR_CAP];
    uint32_t pending_artist_len;
    wchar_t  pending_album[SMTC_META_WCHAR_CAP];
    uint32_t pending_album_len;
} SmtcSlot;

typedef struct {
    const SmtcTypedHandlerVtbl *lpVtbl;
    volatile int32_t            ref_count;
    SmtcSlot                   *slot;
    uint32_t                    slot_gen;
    int32_t                     event_kind;
    SmtcGuid                    iid;
} SmtcTypedHandler;

// Invariant(file:shim/smtc_abi.h#L30): g_slots holds SMTC_MAX_SLOTS entries indexed by
// (handle_low - 1) and fenced by live_gen and g_slot_cb_in_flight.
// Cost: freeing or reusing a slot while a COM callback or poll holds it causes use-after-free.
static SmtcSlot         g_slots[SMTC_MAX_SLOTS];
static uint32_t         g_slot_gen[SMTC_MAX_SLOTS];
static volatile int32_t g_slot_cb_in_flight[SMTC_MAX_SLOTS];
static volatile int32_t g_slot_poll_in_flight[SMTC_MAX_SLOTS];
static INIT_ONCE        g_table_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_table_mu;

static BOOL CALLBACK smtc_init_table_mu(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_table_mu);
    return TRUE;
}

static void smtc_lock_table(void) {
    InitOnceExecuteOnce(&g_table_once, smtc_init_table_mu, NULL, NULL);
    EnterCriticalSection(&g_table_mu);
}

static void smtc_unlock_table(void) {
    LeaveCriticalSection(&g_table_mu);
}

static int smtc_load_sym(HMODULE lib, void *fn_ptr_out, const char *name) {
    FARPROC raw = GetProcAddress(lib, name);
    if (!raw) {
        return 0;
    }
    _Static_assert(sizeof(FARPROC) == sizeof(void *), "FARPROC size mismatch");
    memcpy(fn_ptr_out, &raw, sizeof(raw));
    return 1;
}

// Defense(dll-hijack): load system DLLs with LOAD_LIBRARY_SEARCH_SYSTEM32 before falling back
// to LoadLibraryW only on ERROR_INVALID_PARAMETER.
// Cost: searching the working directory first allows side-loaded DLL execution.
static HMODULE smtc_load_sys_dll(const wchar_t *name) {
    HMODULE h = LoadLibraryExW(name, NULL, SMTC_LOAD_LIB_SEARCH_SYS32);
    if (!h && GetLastError() == ERROR_INVALID_PARAMETER) {
        h = LoadLibraryW(name);
    }
    return h;
}

static void smtc_unload_win_api(SmtcWinApi *api) {
    if (api->shell32_lib) {
        FreeLibrary(api->shell32_lib);
    }
    if (api->combase_lib) {
        FreeLibrary(api->combase_lib);
    }
    if (api->ole32_lib) {
        FreeLibrary(api->ole32_lib);
    }
    if (api->user32_lib) {
        FreeLibrary(api->user32_lib);
    }
    memset(api, 0, sizeof(*api));
}

static int smtc_load_win_api(SmtcWinApi *api) {
    memset(api, 0, sizeof(*api));
    api->combase_lib = smtc_load_sys_dll(L"combase.dll");
    api->ole32_lib   = smtc_load_sys_dll(L"ole32.dll");
    api->user32_lib  = smtc_load_sys_dll(L"user32.dll");
    if (!api->combase_lib || !api->ole32_lib || !api->user32_lib) {
        smtc_unload_win_api(api);
        return 0;
    }
    if (!smtc_load_sym(api->combase_lib, &api->RoInitialize, "RoInitialize") ||
        !smtc_load_sym(api->combase_lib, &api->RoUninitialize, "RoUninitialize") ||
        !smtc_load_sym(api->combase_lib, &api->RoActivateInstance, "RoActivateInstance") ||
        !smtc_load_sym(api->combase_lib, &api->RoGetActivationFactory, "RoGetActivationFactory") ||
        !smtc_load_sym(api->combase_lib, &api->WindowsCreateStringReference, "WindowsCreateStringReference") ||
        !smtc_load_sym(api->combase_lib, &api->WindowsDeleteString, "WindowsDeleteString") ||
        !smtc_load_sym(api->ole32_lib, &api->CoInitializeEx, "CoInitializeEx") ||
        !smtc_load_sym(api->ole32_lib, &api->CoUninitialize, "CoUninitialize") ||
        !smtc_load_sym(api->user32_lib, &api->RegisterClassExW, "RegisterClassExW") ||
        !smtc_load_sym(api->user32_lib, &api->UnregisterClassW, "UnregisterClassW") ||
        !smtc_load_sym(api->user32_lib, &api->CreateWindowExW, "CreateWindowExW") ||
        !smtc_load_sym(api->user32_lib, &api->PeekMessageW, "PeekMessageW") ||
        !smtc_load_sym(api->user32_lib, &api->GetMessageW, "GetMessageW") ||
        !smtc_load_sym(api->user32_lib, &api->DispatchMessageW, "DispatchMessageW") ||
        !smtc_load_sym(api->user32_lib, &api->DefWindowProcW, "DefWindowProcW") ||
        !smtc_load_sym(api->user32_lib, &api->PostMessageW, "PostMessageW") ||
        !smtc_load_sym(api->user32_lib, &api->DestroyWindow, "DestroyWindow") ||
        !smtc_load_sym(api->user32_lib, &api->IsWindow, "IsWindow") ||
        !smtc_load_sym(api->user32_lib, &api->MsgWaitForMultipleObjects, "MsgWaitForMultipleObjects")) {
        smtc_unload_win_api(api);
        return 0;
    }
    api->shell32_lib = smtc_load_sys_dll(L"shell32.dll");
    if (api->shell32_lib) {
        (void)smtc_load_sym(api->shell32_lib, &api->SetCurrentProcessExplicitAppUserModelID,
                            "SetCurrentProcessExplicitAppUserModelID");
    }
    return 1;
}

static size_t smtc_utf8_prefix_for_utf16(const uint8_t *data, size_t len, size_t max_wchars) {
    size_t i     = 0u;
    size_t units = 0u;
    while (i < len && units < max_wchars) {
        uint8_t b0 = data[i];
        if (b0 < 0x80u) {
            i += 1u;
            units += 1u;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu && i + 1u < len && (data[i + 1u] & 0xC0u) == 0x80u) {
            i += 2u;
            units += 1u;
        } else if (b0 >= 0xE0u && b0 <= 0xEFu && i + 2u < len &&
                   (data[i + 1u] & 0xC0u) == 0x80u && (data[i + 2u] & 0xC0u) == 0x80u) {
            uint8_t b1 = data[i + 1u];
            if ((b0 == 0xE0u && b1 < 0xA0u) || (b0 == 0xEDu && b1 >= 0xA0u)) {
                i += 1u;
                units += 1u;
            } else {
                i += 3u;
                units += 1u;
            }
        } else if (b0 >= 0xF0u && b0 <= 0xF4u && i + 3u < len &&
                   (data[i + 1u] & 0xC0u) == 0x80u && (data[i + 2u] & 0xC0u) == 0x80u &&
                   (data[i + 3u] & 0xC0u) == 0x80u) {
            uint8_t b1 = data[i + 1u];
            if ((b0 == 0xF0u && b1 < 0x90u) || (b0 == 0xF4u && b1 >= 0x90u)) {
                i += 1u;
                units += 1u;
            } else {
                if (units + 2u > max_wchars) {
                    break;
                }
                i += 4u;
                units += 2u;
            }
        } else {
            i += 1u;
            units += 1u;
        }
    }
    return i;
}

static int smtc_utf8_to_utf16(SmtcSliceRo s, wchar_t *dst, size_t dst_cap, uint32_t *out_len) {
    *out_len = 0u;
    if (dst_cap == 0u || dst_cap - 1u > (size_t)INT_MAX || s.len < 0) {
        return 0;
    }
    dst[0] = L'\0';
    if (s.len == 0) {
        return 1;
    }
    if (!s.data) {
        return 0;
    }
    // Quirk(win32-utf16): caps input UTF-8 via smtc_utf8_prefix_for_utf16 to fit dst_cap - 1 UTF-16 units
    // and drops trailing unpaired high surrogates after MultiByteToWideChar.
    // Cost: leaving a lone high surrogate produces malformed UTF-16 passed to WinRT HSTRING.
    size_t max_wchars = dst_cap - 1u;
    size_t in_len     = (uint64_t)s.len > (uint64_t)INT_MAX ? (size_t)INT_MAX : (size_t)s.len;
    size_t ulen       = smtc_utf8_prefix_for_utf16(s.data, in_len, max_wchars);
    if (ulen == 0u) {
        return 1;
    }
    int wn = MultiByteToWideChar(CP_UTF8, 0, (const char *)s.data, (int)ulen, dst, (int)max_wchars);
    if (wn <= 0) {
        dst[0] = L'\0';
        return 0;
    }
    if ((size_t)wn >= dst_cap) {
        wn = (int)(dst_cap - 1u);
    }
    if (wn > 0 && dst[wn - 1] >= 0xD800 && dst[wn - 1] <= 0xDBFF) {
        wn--;
    }
    dst[wn]  = L'\0';
    *out_len = (uint32_t)wn;
    return 1;
}

static void smtc_format_class_name(wchar_t *out, size_t cap, uint32_t slot_idx, uint32_t gen) {
    static const wchar_t prefix[] = L"GooseSmtcMsg_";
    static const wchar_t hex[]    = L"0123456789ABCDEF";
    size_t pos = 0u;
    for (size_t i = 0u; prefix[i] != L'\0' && pos + 1u < cap; i++) {
        out[pos++] = prefix[i];
    }
    for (int sh = 28; sh >= 0 && pos + 1u < cap; sh -= 4) {
        out[pos++] = hex[(slot_idx >> sh) & 0xFu];
    }
    if (pos + 1u < cap) {
        out[pos++] = L'_';
    }
    for (int sh = 28; sh >= 0 && pos + 1u < cap; sh -= 4) {
        out[pos++] = hex[(gen >> sh) & 0xFu];
    }
    out[pos] = L'\0';
}

// ---- Agile COM ITypedEventHandler implementation ----------------------------

static HRESULT STDMETHODCALLTYPE smtc_handler_qi(void *This, const SmtcGuid *riid, void **ppvObject) {
    if (!ppvObject) {
        return SMTC_E_POINTER;
    }
    *ppvObject          = NULL;
    SmtcTypedHandler *h = (SmtcTypedHandler *)This;
    // Quirk(winrt-agile): advertise IAgileObject so WinRT invokes ITypedEventHandler directly
    // without marshaling back onto the STA window queue.
    // Cost: omitting IAgileObject forces cross-apartment marshaling or stalls callbacks on close.
    if (smtc_guid_eq(riid, &SMTC_IID_IUNKNOWN) ||
        smtc_guid_eq(riid, &SMTC_IID_IAGILEOBJECT) ||
        (h != NULL && smtc_guid_eq(riid, &h->iid))) {
        *ppvObject = This;
        ((SmtcUnknown *)This)->lpVtbl->AddRef(This);
        return S_OK;
    }
    return SMTC_E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE smtc_handler_addref(void *This) {
    SmtcTypedHandler *h = (SmtcTypedHandler *)This;
    return (ULONG)smtc_inc_i32(&h->ref_count);
}

static ULONG STDMETHODCALLTYPE smtc_handler_release(void *This) {
    SmtcTypedHandler *h   = (SmtcTypedHandler *)This;
    uint32_t          rem = smtc_dec_i32(&h->ref_count);
    if (rem == 0u) {
        free(h);
    }
    return (ULONG)rem;
}

static int32_t smtc_map_win_button(int32_t win_btn) {
    switch (win_btn) {
        case SMTC_WIN_BTN_PLAY:         return SMTC_BTN_PLAY;
        case SMTC_WIN_BTN_PAUSE:        return SMTC_BTN_PAUSE;
        case SMTC_WIN_BTN_NEXT:         return SMTC_BTN_NEXT;
        case SMTC_WIN_BTN_PREVIOUS:     return SMTC_BTN_PREVIOUS;
        case SMTC_WIN_BTN_STOP:         return SMTC_BTN_STOP;
        case SMTC_WIN_BTN_FAST_FORWARD: return SMTC_BTN_FAST_FORWARD;
        case SMTC_WIN_BTN_REWIND:       return SMTC_BTN_REWIND;
        case SMTC_WIN_BTN_CHANNEL_UP:   return SMTC_BTN_CHANNEL_UP;
        case SMTC_WIN_BTN_CHANNEL_DOWN: return SMTC_BTN_CHANNEL_DOWN;
        default:                        return SMTC_BTN_NONE;
    }
}

static int32_t smtc_map_win_repeat(int32_t win_mode) {
    switch (win_mode) {
        case 1:  return SMTC_REPEAT_TRACK;
        case 2:  return SMTC_REPEAT_LIST;
        default: return SMTC_REPEAT_OFF;
    }
}

static HRESULT STDMETHODCALLTYPE smtc_handler_invoke(void *This, void *sender, void *args) {
    (void)sender;
    SmtcTypedHandler *h = (SmtcTypedHandler *)This;
    if (!h || !h->slot || !args) {
        return S_OK;
    }
    uint32_t idx = (uint32_t)(h->slot - g_slots);
    if (idx >= SMTC_MAX_SLOTS) {
        return S_OK;
    }
    // Defense(callback-uaf): increment g_slot_cb_in_flight before reading slot->live_gen so
    // smtc_bridge_close waits until every in-flight COM callback exits.
    // Cost: slot reset or reuse races with Invoke and corrupts the event ring.
    (void)smtc_inc_i32(&g_slot_cb_in_flight[idx]);
    if (smtc_load_u32_acq(&h->slot->live_gen) == h->slot_gen) {
        switch (h->event_kind) {
            case SMTC_EVENT_BUTTON: {
                SmtcButtonArgs *ba      = (SmtcButtonArgs *)args;
                int32_t         win_btn = -1;
                if (SUCCEEDED(ba->lpVtbl->get_Button(ba, &win_btn))) {
                    int32_t mapped = smtc_map_win_button(win_btn);
                    if (mapped != SMTC_BTN_NONE) {
                        smtc_ring_push_button(&h->slot->ring, mapped);
                    }
                }
                break;
            }
            case SMTC_EVENT_SEEK_MS: {
                SmtcPosArgs *pa = (SmtcPosArgs *)args;
                SmtcTimeSpan ts = { 0 };
                if (SUCCEEDED(pa->lpVtbl->get_RequestedPlaybackPosition(pa, &ts))) {
                    uint64_t pos_ms = ts.Duration > 0 ? (uint64_t)ts.Duration / SMTC_TIMELINE_TICKS_PER_MS : 0ULL;
                    smtc_ring_push_seek(&h->slot->ring, pos_ms);
                }
                break;
            }
            case SMTC_EVENT_SET_RATE: {
                SmtcRateArgs *ra   = (SmtcRateArgs *)args;
                double        rate = 0.0;
                if (SUCCEEDED(ra->lpVtbl->get_RequestedPlaybackRate(ra, &rate)) &&
                    rate == rate && rate > 0.0 && rate <= 64.0) {
                    smtc_ring_push_rate(&h->slot->ring, rate);
                }
                break;
            }
            case SMTC_EVENT_SET_SHUFFLE: {
                SmtcShuffleArgs *sa  = (SmtcShuffleArgs *)args;
                uint8_t          val = 0u;
                if (SUCCEEDED(sa->lpVtbl->get_RequestedShuffleEnabled(sa, &val))) {
                    smtc_ring_push_shuffle(&h->slot->ring, val ? 1u : 0u);
                }
                break;
            }
            case SMTC_EVENT_SET_REPEAT: {
                SmtcRepeatArgs *rpa  = (SmtcRepeatArgs *)args;
                int32_t         mode = 0;
                if (SUCCEEDED(rpa->lpVtbl->get_RequestedAutoRepeatMode(rpa, &mode))) {
                    smtc_ring_push_repeat(&h->slot->ring, smtc_map_win_repeat(mode));
                }
                break;
            }
            default: break;
        }
    }
    (void)smtc_dec_i32(&g_slot_cb_in_flight[idx]);
    return S_OK;
}

static const SmtcTypedHandlerVtbl g_typed_handler_vtbl = {
    smtc_handler_qi,
    smtc_handler_addref,
    smtc_handler_release,
    smtc_handler_invoke
};

static SmtcTypedHandler *smtc_handler_create(SmtcSlot *slot, uint32_t slot_gen, int32_t kind, const SmtcGuid *iid) {
    SmtcTypedHandler *h = (SmtcTypedHandler *)calloc(1u, sizeof(SmtcTypedHandler));
    if (!h) {
        return NULL;
    }
    h->lpVtbl     = &g_typed_handler_vtbl;
    h->ref_count  = 1;
    h->slot       = slot;
    h->slot_gen   = slot_gen;
    h->event_kind = kind;
    h->iid        = *iid;
    return h;
}

static int smtc_apply_subtitle_props(
    const SmtcWinApi  *api,
    SmtcSubtitleProps *props,
    const wchar_t     *title,
    uint32_t           title_len,
    const wchar_t     *sub,
    uint32_t           sub_len
) {
    int               ok = 1;
    SmtcHStringHeader hdr_t;
    SmtcHString       hs_t = NULL;
    if (SUCCEEDED(smtc_make_hstring_ref(api, title, title_len, &hdr_t, &hs_t))) {
        if (FAILED(props->lpVtbl->put_Title(props, hs_t))) {
            ok = 0;
        }
        smtc_release_hstring_ref(api, hs_t);
    } else {
        ok = 0;
    }
    SmtcHStringHeader hdr_s;
    SmtcHString       hs_s = NULL;
    if (SUCCEEDED(smtc_make_hstring_ref(api, sub, sub_len, &hdr_s, &hs_s))) {
        if (FAILED(props->lpVtbl->put_Subtitle(props, hs_s))) {
            ok = 0;
        }
        smtc_release_hstring_ref(api, hs_s);
    } else {
        ok = 0;
    }
    return ok;
}

static int smtc_apply_music_props(
    const SmtcWinApi *api,
    SmtcMusicProps   *music,
    const wchar_t    *title,
    uint32_t          title_len,
    const wchar_t    *artist,
    uint32_t          artist_len,
    const wchar_t    *album,
    uint32_t          album_len
) {
    int               ok = 1;
    SmtcHStringHeader hdr_title;
    SmtcHString       hs_title = NULL;
    if (SUCCEEDED(smtc_make_hstring_ref(api, title, title_len, &hdr_title, &hs_title))) {
        if (FAILED(music->lpVtbl->put_Title(music, hs_title))) {
            ok = 0;
        }
        smtc_release_hstring_ref(api, hs_title);
    } else {
        ok = 0;
    }
    SmtcHStringHeader hdr_artist;
    SmtcHString       hs_artist = NULL;
    if (SUCCEEDED(smtc_make_hstring_ref(api, artist, artist_len, &hdr_artist, &hs_artist))) {
        if (FAILED(music->lpVtbl->put_Artist(music, hs_artist))) {
            ok = 0;
        }
        smtc_release_hstring_ref(api, hs_artist);
    } else {
        ok = 0;
    }
    SmtcMusicProps2 *music2 = NULL;
    if (SUCCEEDED(music->lpVtbl->insp.unk.QueryInterface(music, &SMTC_IID_MUSIC_PROPS2, (void **)&music2)) &&
        music2 != NULL) {
        SmtcHStringHeader hdr_album;
        SmtcHString       hs_album = NULL;
        if (SUCCEEDED(smtc_make_hstring_ref(api, album, album_len, &hdr_album, &hs_album))) {
            if (FAILED(music2->lpVtbl->put_AlbumTitle(music2, hs_album))) {
                ok = 0;
            }
            smtc_release_hstring_ref(api, hs_album);
        } else {
            ok = 0;
        }
        music2->lpVtbl->insp.unk.Release(music2);
    }
    return ok;
}

static int smtc_apply_metadata(
    const SmtcWinApi   *api,
    SmtcDisplayUpdater *updater,
    int32_t             media_type,
    const wchar_t      *title,
    uint32_t            title_len,
    const wchar_t      *artist,
    uint32_t            artist_len,
    const wchar_t      *album,
    uint32_t            album_len
) {
    if (!updater) {
        return 0;
    }
    int ok = 1;
    if (media_type == SMTC_MEDIA_TYPE_VIDEO) {
        if (FAILED(updater->lpVtbl->put_Type(updater, SMTC_MEDIA_TYPE_VIDEO))) {
            ok = 0;
        }
        SmtcSubtitleProps *vid = NULL;
        if (SUCCEEDED(updater->lpVtbl->get_VideoProperties(updater, &vid)) && vid != NULL) {
            if (!smtc_apply_subtitle_props(api, vid, title, title_len, artist, artist_len)) {
                ok = 0;
            }
            vid->lpVtbl->insp.unk.Release(vid);
        } else {
            ok = 0;
        }
    } else if (media_type == SMTC_MEDIA_TYPE_IMAGE) {
        if (FAILED(updater->lpVtbl->put_Type(updater, SMTC_MEDIA_TYPE_IMAGE))) {
            ok = 0;
        }
        SmtcSubtitleProps *img = NULL;
        if (SUCCEEDED(updater->lpVtbl->get_ImageProperties(updater, &img)) && img != NULL) {
            if (!smtc_apply_subtitle_props(api, img, title, title_len, artist, artist_len)) {
                ok = 0;
            }
            img->lpVtbl->insp.unk.Release(img);
        } else {
            ok = 0;
        }
    } else {
        if (media_type == SMTC_MEDIA_TYPE_MUSIC && FAILED(updater->lpVtbl->put_Type(updater, SMTC_MEDIA_TYPE_MUSIC))) {
            ok = 0;
        }
        SmtcMusicProps *music = NULL;
        if (SUCCEEDED(updater->lpVtbl->get_MusicProperties(updater, &music)) && music != NULL) {
            if (!smtc_apply_music_props(api, music, title, title_len, artist, artist_len, album, album_len)) {
                ok = 0;
            }
            music->lpVtbl->insp.unk.Release(music);
        } else if (media_type == SMTC_MEDIA_TYPE_MUSIC) {
            ok = 0;
        }
    }
    if (FAILED(updater->lpVtbl->Update(updater))) {
        ok = 0;
    }
    return ok;
}

static int smtc_apply_pending(
    SmtcSlot           *slot,
    SmtcControls       *smtc,
    SmtcControls2      *smtc2,
    SmtcDisplayUpdater *updater
) {
    int      do_status     = 0;
    int32_t  status        = SMTC_STATUS_STOPPED;
    int      do_media_type = 0;
    int32_t  media_type    = slot->current_media_type;
    int      do_meta       = 0;
    int      do_timeline   = 0;
    uint64_t pos_ms        = 0u;
    uint64_t dur_ms        = 0u;
    uint64_t min_seek_ms   = 0u;
    uint64_t max_seek_ms   = 0u;
    int      do_shuffle    = 0;
    uint8_t  shuffle_en    = 0u;
    int      do_repeat     = 0;
    int32_t  repeat_mode   = SMTC_REPEAT_OFF;
    int      do_rate       = 0;
    double   rate_val      = 1.0;
    int      do_thumb      = 0;
    uint8_t *thumb_buf     = NULL;
    uint32_t thumb_len     = 0u;

    wchar_t  title[SMTC_META_WCHAR_CAP];
    wchar_t  artist[SMTC_META_WCHAR_CAP];
    wchar_t  album[SMTC_META_WCHAR_CAP];
    uint32_t title_len  = 0u;
    uint32_t artist_len = 0u;
    uint32_t album_len  = 0u;

    // Invariant(file:shim/smtc_bridge.c#L823): snapshot and apply media_type_dirty before
    // meta_dirty so DisplayUpdater updates the matching property group before Update().
    // Cost: writing music or video properties under the previous type discards metadata.
    EnterCriticalSection(&slot->data_mu);
    if (slot->media_type_dirty) {
        do_media_type          = 1;
        media_type             = slot->pending_media_type;
        slot->current_media_type = media_type;
        slot->media_type_dirty = 0;
    }
    if (slot->status_dirty) {
        do_status          = 1;
        status             = slot->pending_status;
        slot->status_dirty = 0;
    }
    if (slot->meta_dirty) {
        do_meta    = 1;
        title_len  = slot->pending_title_len;
        artist_len = slot->pending_artist_len;
        album_len  = slot->pending_album_len;
        memcpy(title, slot->pending_title, (size_t)(title_len + 1u) * sizeof(wchar_t));
        memcpy(artist, slot->pending_artist, (size_t)(artist_len + 1u) * sizeof(wchar_t));
        memcpy(album, slot->pending_album, (size_t)(album_len + 1u) * sizeof(wchar_t));
        slot->meta_dirty = 0;
    }
    if (slot->timeline_dirty) {
        do_timeline          = 1;
        pos_ms               = slot->pending_pos_ms;
        dur_ms               = slot->pending_dur_ms;
        min_seek_ms          = slot->pending_min_seek_ms;
        max_seek_ms          = slot->pending_max_seek_ms;
        slot->timeline_dirty = 0;
    }
    if (slot->shuffle_dirty) {
        do_shuffle          = 1;
        shuffle_en          = slot->pending_shuffle;
        slot->shuffle_dirty = 0;
    }
    if (slot->repeat_dirty) {
        do_repeat          = 1;
        repeat_mode        = slot->pending_repeat;
        slot->repeat_dirty = 0;
    }
    if (slot->rate_dirty) {
        do_rate          = 1;
        rate_val         = slot->pending_rate;
        slot->rate_dirty = 0;
    }
    if (slot->thumb_dirty) {
        do_thumb                = 1;
        thumb_buf               = slot->pending_thumb_buf;
        thumb_len               = slot->pending_thumb_len;
        slot->pending_thumb_buf = NULL;
        slot->pending_thumb_len = 0u;
        slot->thumb_dirty       = 0;
    }
    LeaveCriticalSection(&slot->data_mu);

    int ok = 1;
    if (do_media_type) {
        HRESULT hr_mt = E_FAIL;
        if (updater) {
            hr_mt = (media_type == SMTC_MEDIA_TYPE_UNKNOWN)
                        ? updater->lpVtbl->ClearAll(updater)
                        : updater->lpVtbl->put_Type(updater, media_type);
        }
        if (FAILED(hr_mt) || FAILED(updater->lpVtbl->Update(updater))) {
            ok = 0;
        }
    }
    if (do_status && FAILED(smtc->lpVtbl->put_PlaybackStatus(smtc, status))) {
        ok = 0;
    }
    if (do_meta && !smtc_apply_metadata(&slot->api, updater, media_type, title, title_len, artist, artist_len, album, album_len)) {
        ok = 0;
    }
    if (do_thumb) {
        if (!smtc_win_apply_thumbnail(&slot->api, updater, thumb_buf, thumb_len)) {
            ok = 0;
        }
        free(thumb_buf);
    }
    if (do_timeline && (!smtc2 || !smtc_win_apply_timeline(&slot->api, smtc2, pos_ms, dur_ms, min_seek_ms, max_seek_ms))) {
        ok = 0;
    }
    if (do_shuffle && (!smtc2 || FAILED(smtc2->lpVtbl->put_ShuffleEnabled(smtc2, shuffle_en)))) {
        ok = 0;
    }
    if (do_repeat && (!smtc2 || FAILED(smtc2->lpVtbl->put_AutoRepeatMode(smtc2, repeat_mode)))) {
        ok = 0;
    }
    if (do_rate && (!smtc2 || FAILED(smtc2->lpVtbl->put_PlaybackRate(smtc2, rate_val)))) {
        ok = 0;
    }
    return ok;
}

static DWORD WINAPI smtc_pump_thread(LPVOID param) {
    SmtcSlot           *slot          = (SmtcSlot *)param;
    uint32_t            slot_idx      = (uint32_t)(slot - g_slots);
    uint32_t            gen           = slot->generation;
    HINSTANCE           hinst         = GetModuleHandleW(NULL);
    wchar_t             cls_name[64];
    int                 api_loaded    = 0;
    int                 co_inited     = 0;
    int                 ro_inited     = 0;
    int                 owns_hwnd     = 0;
    ATOM                cls_atom      = 0;
    HWND                owned_hwnd    = NULL;
    HWND                target_hwnd   = NULL;
    SmtcInterop        *interop       = NULL;
    SmtcControls       *smtc          = NULL;
    SmtcControls2      *smtc2         = NULL;
    SmtcDisplayUpdater *updater       = NULL;
    SmtcTypedHandler   *btn_h         = NULL;
    SmtcTypedHandler   *pos_h         = NULL;
    SmtcTypedHandler   *rate_h        = NULL;
    SmtcTypedHandler   *shuf_h        = NULL;
    SmtcTypedHandler   *rep_h         = NULL;
    SmtcEventToken      btn_tok       = { 0 };
    SmtcEventToken      pos_tok       = { 0 };
    SmtcEventToken      rate_tok      = { 0 };
    SmtcEventToken      shuf_tok      = { 0 };
    SmtcEventToken      rep_tok       = { 0 };
    int                 has_btn_tok   = 0;
    int                 has_pos_tok   = 0;
    int                 has_rate_tok  = 0;
    int                 has_shuf_tok  = 0;
    int                 has_rep_tok   = 0;

    if (!smtc_load_win_api(&slot->api)) {
        goto fail_init;
    }
    api_loaded = 1;

    HRESULT hr_co = slot->api.CoInitializeEx(NULL, SMTC_COINIT_APARTMENTTHREADED);
    if (hr_co == S_OK || hr_co == S_FALSE) {
        co_inited = 1;
    } else if (hr_co != SMTC_RPC_E_CHANGED_MODE) {
        goto fail_init;
    }

    // Quirk(winrt-apartment): retry RoInitialize as multithreaded when single-threaded returns
    // RPC_E_CHANGED_MODE on a thread already initialized in another apartment.
    // Cost: aborting on RPC_E_CHANGED_MODE breaks SMTC activation inside MTA hosts.
    HRESULT hr_ro = slot->api.RoInitialize(SMTC_RO_INIT_SINGLETHREADED);
    if (hr_ro == SMTC_RPC_E_CHANGED_MODE) {
        hr_ro = slot->api.RoInitialize(SMTC_RO_INIT_MULTITHREADED);
    }
    if (hr_ro == S_OK || hr_ro == S_FALSE) {
        ro_inited = 1;
    } else if (hr_ro != SMTC_RPC_E_CHANGED_MODE) {
        goto fail_init;
    }

    if (slot->app_id_len > 0u && slot->api.SetCurrentProcessExplicitAppUserModelID) {
        (void)slot->api.SetCurrentProcessExplicitAppUserModelID(slot->app_id);
    }

    if (slot->ext_hwnd != NULL) {
        if (!slot->api.IsWindow(slot->ext_hwnd)) {
            goto fail_init;
        }
        target_hwnd = slot->ext_hwnd;
    } else {
        owns_hwnd = 1;
        smtc_format_class_name(cls_name, sizeof(cls_name) / sizeof(cls_name[0]), slot_idx, gen);
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = slot->api.DefWindowProcW;
        wc.hInstance     = hinst;
        wc.lpszClassName = cls_name;
        cls_atom         = slot->api.RegisterClassExW(&wc);
        if (cls_atom == 0) {
            goto fail_init;
        }
        owned_hwnd = slot->api.CreateWindowExW(
            0u, cls_name, L"goose-smtc", 0u, 0, 0, 0, 0, SMTC_HWND_MESSAGE, NULL, hinst, NULL
        );
        if (!owned_hwnd) {
            goto fail_init;
        }
        target_hwnd = owned_hwnd;
    }

    MSG qmsg;
    (void)slot->api.PeekMessageW(&qmsg, NULL, 0u, 0u, PM_NOREMOVE);

    static const wchar_t k_class_id[] = L"Windows.Media.SystemMediaTransportControls";
    SmtcHStringHeader    hdr_cid;
    SmtcHString          hs_cid = NULL;
    if (FAILED(smtc_make_hstring_ref(
            &slot->api, k_class_id, (uint32_t)(sizeof(k_class_id) / sizeof(wchar_t) - 1u), &hdr_cid, &hs_cid))) {
        goto fail_init;
    }
    HRESULT hr = slot->api.RoGetActivationFactory(hs_cid, &SMTC_IID_INTEROP, (void **)&interop);
    smtc_release_hstring_ref(&slot->api, hs_cid);
    if (FAILED(hr) || !interop) {
        goto fail_init;
    }

    // Quirk(win32-smtc): fall back from HWND_MESSAGE to a hidden WS_POPUP tool window when
    // GetForWindow rejects a message-only window handle.
    // Cost: headless callers without an external HWND fail SMTC binding on those Windows builds.
    hr = interop->lpVtbl->GetForWindow(interop, target_hwnd, &SMTC_IID_SMTC, (void **)&smtc);
    if ((FAILED(hr) || !smtc) && owns_hwnd) {
        slot->api.DestroyWindow(owned_hwnd);
        owned_hwnd = slot->api.CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls_name, L"goose-smtc", WS_POPUP,
            0, 0, 0, 0, NULL, NULL, hinst, NULL
        );
        if (!owned_hwnd) {
            goto fail_init;
        }
        target_hwnd = owned_hwnd;
        (void)slot->api.PeekMessageW(&qmsg, NULL, 0u, 0u, PM_NOREMOVE);
        hr = interop->lpVtbl->GetForWindow(interop, target_hwnd, &SMTC_IID_SMTC, (void **)&smtc);
    }
    interop->lpVtbl->insp.unk.Release(interop);
    interop = NULL;
    if (FAILED(hr) || !smtc) {
        goto fail_init;
    }

    if (FAILED(smtc->lpVtbl->put_IsEnabled(smtc, 1u)) ||
        FAILED(smtc->lpVtbl->put_IsPlayEnabled(smtc, 1u)) ||
        FAILED(smtc->lpVtbl->put_IsPauseEnabled(smtc, 1u)) ||
        FAILED(smtc->lpVtbl->put_IsNextEnabled(smtc, 1u)) ||
        FAILED(smtc->lpVtbl->put_IsPreviousEnabled(smtc, 1u)) ||
        FAILED(smtc->lpVtbl->put_IsStopEnabled(smtc, 1u))) {
        goto fail_init;
    }
    (void)smtc->lpVtbl->put_IsFastForwardEnabled(smtc, 1u);
    (void)smtc->lpVtbl->put_IsRewindEnabled(smtc, 1u);
    (void)smtc->lpVtbl->put_IsChannelUpEnabled(smtc, 1u);
    (void)smtc->lpVtbl->put_IsChannelDownEnabled(smtc, 1u);
    (void)smtc->lpVtbl->put_PlaybackStatus(smtc, SMTC_STATUS_STOPPED);

    hr = smtc->lpVtbl->get_DisplayUpdater(smtc, &updater);
    if (FAILED(hr) || !updater) {
        goto fail_init;
    }
    (void)updater->lpVtbl->put_Type(updater, SMTC_MEDIA_TYPE_MUSIC);
    if (slot->app_id_len > 0u) {
        SmtcHStringHeader hdr_aid;
        SmtcHString       hs_aid = NULL;
        if (SUCCEEDED(smtc_make_hstring_ref(&slot->api, slot->app_id, slot->app_id_len, &hdr_aid, &hs_aid))) {
            (void)updater->lpVtbl->put_AppMediaId(updater, hs_aid);
            smtc_release_hstring_ref(&slot->api, hs_aid);
        }
    }

    btn_h = smtc_handler_create(slot, gen, SMTC_EVENT_BUTTON, &SMTC_IID_BTN_HANDLER);
    if (!btn_h || FAILED(smtc->lpVtbl->add_ButtonPressed(smtc, btn_h, &btn_tok))) {
        goto fail_init;
    }
    has_btn_tok = 1;

    if (SUCCEEDED(smtc->lpVtbl->insp.unk.QueryInterface(smtc, &SMTC_IID_SMTC2, (void **)&smtc2)) && smtc2 != NULL) {
        pos_h  = smtc_handler_create(slot, gen, SMTC_EVENT_SEEK_MS, &SMTC_IID_POS_HANDLER);
        rate_h = smtc_handler_create(slot, gen, SMTC_EVENT_SET_RATE, &SMTC_IID_RATE_HANDLER);
        shuf_h = smtc_handler_create(slot, gen, SMTC_EVENT_SET_SHUFFLE, &SMTC_IID_SHUFFLE_HANDLER);
        rep_h  = smtc_handler_create(slot, gen, SMTC_EVENT_SET_REPEAT, &SMTC_IID_REPEAT_HANDLER);
        if (pos_h && SUCCEEDED(smtc2->lpVtbl->add_PlaybackPositionChangeRequested(smtc2, pos_h, &pos_tok))) {
            has_pos_tok = 1;
        }
        if (rate_h && SUCCEEDED(smtc2->lpVtbl->add_PlaybackRateChangeRequested(smtc2, rate_h, &rate_tok))) {
            has_rate_tok = 1;
        }
        if (shuf_h && SUCCEEDED(smtc2->lpVtbl->add_ShuffleEnabledChangeRequested(smtc2, shuf_h, &shuf_tok))) {
            has_shuf_tok = 1;
        }
        if (rep_h && SUCCEEDED(smtc2->lpVtbl->add_AutoRepeatModeChangeRequested(smtc2, rep_h, &rep_tok))) {
            has_rep_tok = 1;
        }
    }

    smtc_store_u32_rel(&slot->init_ok, 1u);
    SetEvent(slot->ready_event);

    HANDLE waits[2];
    waits[0] = slot->close_event;
    waits[1] = slot->wake_event;
    for (;;) {
        MSG msg;
        while (slot->api.PeekMessageW(&msg, NULL, 0u, 0u, PM_REMOVE)) {
            slot->api.DispatchMessageW(&msg);
        }
        DWORD w = slot->api.MsgWaitForMultipleObjects(2u, waits, FALSE, INFINITE, QS_ALLINPUT);
        if (w == WAIT_OBJECT_0 || w == WAIT_FAILED) {
            break;
        }
        if (w == WAIT_OBJECT_0 + 1u) {
            int ok = smtc_apply_pending(slot, smtc, smtc2, updater);
            EnterCriticalSection(&slot->data_mu);
            slot->last_apply_ok = ok;
            LeaveCriticalSection(&slot->data_mu);
            SetEvent(slot->apply_event);
        }
    }
    goto cleanup;

fail_init:
    smtc_store_u32_rel(&slot->init_ok, 0u);
    SetEvent(slot->ready_event);

cleanup:
    if (smtc2) {
        if (has_pos_tok)  (void)smtc2->lpVtbl->remove_PlaybackPositionChangeRequested(smtc2, pos_tok);
        if (has_rate_tok) (void)smtc2->lpVtbl->remove_PlaybackRateChangeRequested(smtc2, rate_tok);
        if (has_shuf_tok) (void)smtc2->lpVtbl->remove_ShuffleEnabledChangeRequested(smtc2, shuf_tok);
        if (has_rep_tok)  (void)smtc2->lpVtbl->remove_AutoRepeatModeChangeRequested(smtc2, rep_tok);
    }
    if (smtc) {
        if (has_btn_tok) {
            (void)smtc->lpVtbl->remove_ButtonPressed(smtc, btn_tok);
        }
        (void)smtc->lpVtbl->put_PlaybackStatus(smtc, SMTC_STATUS_CLOSED);
        (void)smtc->lpVtbl->put_IsEnabled(smtc, 0u);
    }
    if (rep_h)   rep_h->lpVtbl->Release(rep_h);
    if (shuf_h)  shuf_h->lpVtbl->Release(shuf_h);
    if (rate_h)  rate_h->lpVtbl->Release(rate_h);
    if (pos_h)   pos_h->lpVtbl->Release(pos_h);
    if (btn_h)   btn_h->lpVtbl->Release(btn_h);
    if (updater) updater->lpVtbl->insp.unk.Release(updater);
    if (smtc2)   smtc2->lpVtbl->insp.unk.Release(smtc2);
    if (smtc)    smtc->lpVtbl->insp.unk.Release(smtc);
    if (interop) interop->lpVtbl->insp.unk.Release(interop);
    if (owned_hwnd && api_loaded) {
        slot->api.DestroyWindow(owned_hwnd);
        MSG drain;
        while (slot->api.PeekMessageW(&drain, NULL, 0u, 0u, PM_REMOVE)) {
            slot->api.DispatchMessageW(&drain);
        }
    }
    if (cls_atom != 0 && owns_hwnd && api_loaded) {
        slot->api.UnregisterClassW(cls_name, hinst);
    }
    if (ro_inited && api_loaded) {
        slot->api.RoUninitialize();
    }
    if (co_inited && api_loaded) {
        slot->api.CoUninitialize();
    }
    if (api_loaded) {
        smtc_unload_win_api(&slot->api);
    }
    return 0u;
}

static int smtc_parse_handle(uint64_t handle, uint32_t *out_idx, uint32_t *out_gen) {
    if (handle == 0u) {
        return 0;
    }
    uint32_t low = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (low == 0u || gen == 0u) {
        return 0;
    }
    uint32_t idx = low - 1u;
    if (idx >= SMTC_MAX_SLOTS) {
        return 0;
    }
    *out_idx = idx;
    *out_gen = gen;
    return 1;
}

static SmtcSlot *smtc_acquire_slot(uint64_t handle, uint32_t *out_gen) {
    uint32_t idx = 0u;
    uint32_t gen = 0u;
    if (!smtc_parse_handle(handle, &idx, &gen)) {
        return NULL;
    }
    smtc_lock_table();
    SmtcSlot *slot = &g_slots[idx];
    if (!slot->active || slot->closing || slot->generation != gen) {
        smtc_unlock_table();
        return NULL;
    }
    slot->ops_in_flight++;
    *out_gen = gen;
    smtc_unlock_table();
    return slot;
}

static void smtc_release_slot_op(SmtcSlot *slot) {
    smtc_lock_table();
    if (slot->ops_in_flight > 0u) {
        slot->ops_in_flight--;
    }
    int    should_signal = (slot->closing && slot->ops_in_flight == 0u);
    HANDLE idle_ev       = slot->idle_event;
    smtc_unlock_table();
    if (should_signal && idle_ev != NULL) {
        SetEvent(idle_ev);
    }
}

static int smtc_wait_event_pumping(HANDLE ev, DWORD timeout_ms, int pump_msgs) {
    if (!pump_msgs) {
        return WaitForSingleObject(ev, timeout_ms) == WAIT_OBJECT_0;
    }
    HMODULE u32 = smtc_load_sys_dll(L"user32.dll");
    if (!u32) {
        return WaitForSingleObject(ev, timeout_ms) == WAIT_OBJECT_0;
    }
    BOOL    (WINAPI *pPeek)(LPMSG, HWND, UINT, UINT, UINT) = NULL;
    LRESULT (WINAPI *pDispatch)(const MSG *) = NULL;
    DWORD   (WINAPI *pMsgWait)(DWORD, const HANDLE *, BOOL, DWORD, DWORD) = NULL;
    if (!smtc_load_sym(u32, &pPeek, "PeekMessageW") ||
        !smtc_load_sym(u32, &pDispatch, "DispatchMessageW") ||
        !smtc_load_sym(u32, &pMsgWait, "MsgWaitForMultipleObjects")) {
        FreeLibrary(u32);
        return WaitForSingleObject(ev, timeout_ms) == WAIT_OBJECT_0;
    }
    DWORD start = GetTickCount();
    int   ok    = 0;
    for (;;) {
        MSG msg;
        while (pPeek(&msg, NULL, 0u, 0u, PM_REMOVE)) {
            pDispatch(&msg);
        }
        if (WaitForSingleObject(ev, 0u) == WAIT_OBJECT_0) {
            ok = 1;
            break;
        }
        DWORD wait_slice = INFINITE;
        if (timeout_ms != INFINITE) {
            DWORD elapsed = (DWORD)(GetTickCount() - start);
            if (elapsed >= timeout_ms) {
                break;
            }
            wait_slice = timeout_ms - elapsed;
        }
        DWORD w = pMsgWait(1u, &ev, FALSE, wait_slice, QS_ALLINPUT);
        if (w == WAIT_OBJECT_0) {
            ok = 1;
            break;
        }
        if (w == WAIT_TIMEOUT || w == WAIT_FAILED) {
            break;
        }
    }
    FreeLibrary(u32);
    return ok;
}

static int smtc_dispatch_apply(SmtcSlot *slot) {
    ResetEvent(slot->apply_event);
    if (!SetEvent(slot->wake_event)) {
        return 0;
    }
    if (!smtc_wait_event_pumping(slot->apply_event, SMTC_WAIT_TIMEOUT_MS, slot->ext_hwnd != NULL)) {
        return 0;
    }
    EnterCriticalSection(&slot->data_mu);
    int ok = slot->last_apply_ok;
    LeaveCriticalSection(&slot->data_mu);
    return ok;
}

// ============================================================================
// Public C ABI exported to Goose (Windows)
// ============================================================================

int32_t smtc_bridge_is_supported(void) {
    SmtcWinApi probe;
    if (!smtc_load_win_api(&probe)) {
        return 0;
    }
    smtc_unload_win_api(&probe);
    return 1;
}

uint64_t smtc_bridge_open_with_hwnd(SmtcSliceRo app_id, uint64_t hwnd_ptr) {
    wchar_t  app_w[SMTC_APP_ID_WCHAR_CAP];
    uint32_t app_wlen = 0u;
    if (!smtc_utf8_to_utf16(app_id, app_w, SMTC_APP_ID_WCHAR_CAP, &app_wlen)) {
        return 0u;
    }

    smtc_lock_table();
    int idx = -1;
    for (uint32_t i = 0u; i < SMTC_MAX_SLOTS; i++) {
        if (!g_slots[i].active) {
            idx = (int)i;
            break;
        }
    }
    if (idx < 0) {
        smtc_unlock_table();
        return 0u;
    }

    uint32_t gen = g_slot_gen[idx] + 1u;
    if (gen == 0u) {
        gen = 1u;
    }
    g_slot_gen[idx] = gen;

    SmtcSlot *slot = &g_slots[idx];
    memset(slot, 0, sizeof(*slot));
    slot->active             = 1;
    slot->generation         = gen;
    slot->current_media_type = SMTC_MEDIA_TYPE_MUSIC;
    slot->ext_hwnd           = (HWND)(uintptr_t)hwnd_ptr;
    smtc_ring_init(&slot->ring);
    memcpy(slot->app_id, app_w, (size_t)(app_wlen + 1u) * sizeof(wchar_t));
    slot->app_id_len = app_wlen;

    slot->ready_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    slot->wake_event  = CreateEventW(NULL, FALSE, FALSE, NULL);
    slot->apply_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    slot->close_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    slot->idle_event  = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!slot->ready_event || !slot->wake_event || !slot->apply_event ||
        !slot->close_event || !slot->idle_event) {
        if (slot->ready_event) CloseHandle(slot->ready_event);
        if (slot->wake_event)  CloseHandle(slot->wake_event);
        if (slot->apply_event) CloseHandle(slot->apply_event);
        if (slot->close_event) CloseHandle(slot->close_event);
        if (slot->idle_event)  CloseHandle(slot->idle_event);
        memset(slot, 0, sizeof(*slot));
        smtc_unlock_table();
        return 0u;
    }

    InitializeCriticalSection(&slot->call_mu);
    InitializeCriticalSection(&slot->data_mu);
    smtc_store_u32_rel(&slot->live_gen, gen);

    slot->thread = CreateThread(NULL, 0u, smtc_pump_thread, slot, 0u, NULL);
    if (!slot->thread) {
        smtc_store_u32_rel(&slot->live_gen, 0u);
        DeleteCriticalSection(&slot->data_mu);
        DeleteCriticalSection(&slot->call_mu);
        CloseHandle(slot->ready_event);
        CloseHandle(slot->wake_event);
        CloseHandle(slot->apply_event);
        CloseHandle(slot->close_event);
        CloseHandle(slot->idle_event);
        memset(slot, 0, sizeof(*slot));
        smtc_unlock_table();
        return 0u;
    }
    smtc_unlock_table();

    (void)smtc_wait_event_pumping(slot->ready_event, SMTC_WAIT_TIMEOUT_MS, hwnd_ptr != 0u);
    if (!smtc_load_u32_acq(&slot->init_ok)) {
        smtc_store_u32_rel(&slot->live_gen, 0u);
        if (slot->close_event) {
            SetEvent(slot->close_event);
        }
        WaitForSingleObject(slot->thread, INFINITE);
        smtc_lock_table();
        CloseHandle(slot->thread);
        CloseHandle(slot->ready_event);
        CloseHandle(slot->wake_event);
        CloseHandle(slot->apply_event);
        CloseHandle(slot->close_event);
        CloseHandle(slot->idle_event);
        DeleteCriticalSection(&slot->data_mu);
        DeleteCriticalSection(&slot->call_mu);
        memset(slot, 0, sizeof(*slot));
        smtc_unlock_table();
        return 0u;
    }

    return ((uint64_t)gen << 32) | (uint64_t)((uint32_t)idx + 1u);
}

void smtc_bridge_close(uint64_t handle) {
    uint32_t idx = 0u;
    uint32_t gen = 0u;
    if (!smtc_parse_handle(handle, &idx, &gen)) {
        return;
    }

    smtc_lock_table();
    SmtcSlot *slot = &g_slots[idx];
    if (!slot->active || slot->closing || slot->generation != gen) {
        smtc_unlock_table();
        return;
    }
    // Invariant(file:shim/smtc_bridge.c#L510): zero live_gen before waiting on idle_ev, thread
    // exit, and both g_slot_cb_in_flight and g_slot_poll_in_flight to reach zero.
    // Cost: callbacks or callers could still mutate slot state or push events during teardown.
    slot->closing = 1u;
    smtc_store_u32_rel(&slot->live_gen, 0u);
    if (slot->ops_in_flight == 0u) {
        SetEvent(slot->idle_event);
    }
    HANDLE idle_ev  = slot->idle_event;
    HANDLE close_ev = slot->close_event;
    HANDLE thread   = slot->thread;
    int    pump_ext = (slot->ext_hwnd != NULL);
    smtc_unlock_table();

    (void)smtc_wait_event_pumping(idle_ev, INFINITE, pump_ext);
    if (close_ev) {
        SetEvent(close_ev);
    }
    if (thread) {
        (void)smtc_wait_event_pumping(thread, INFINITE, pump_ext);
    }
    while (smtc_load_i32_acq(&g_slot_cb_in_flight[idx]) > 0 ||
           smtc_load_i32_acq(&g_slot_poll_in_flight[idx]) > 0) {
        Sleep(0u);
    }

    smtc_lock_table();
    uint32_t next_gen = g_slot_gen[idx] + 1u;
    if (next_gen == 0u) {
        next_gen = 1u;
    }
    g_slot_gen[idx] = next_gen;
    free(slot->pending_thumb_buf);
    if (slot->thread)      CloseHandle(slot->thread);
    if (slot->ready_event) CloseHandle(slot->ready_event);
    if (slot->wake_event)  CloseHandle(slot->wake_event);
    if (slot->apply_event) CloseHandle(slot->apply_event);
    if (slot->close_event) CloseHandle(slot->close_event);
    if (slot->idle_event)  CloseHandle(slot->idle_event);
    DeleteCriticalSection(&slot->data_mu);
    DeleteCriticalSection(&slot->call_mu);
    memset(slot, 0, sizeof(*slot));
    smtc_unlock_table();
}

int32_t smtc_bridge_poll_event(
    uint64_t  handle,
    int32_t  *out_kind,
    int32_t  *out_btn,
    uint64_t *out_pos_ms,
    double   *out_rate,
    uint8_t  *out_enable,
    int32_t  *out_repeat
) {
    if (out_kind)   *out_kind   = SMTC_EVENT_NONE;
    if (out_btn)    *out_btn    = SMTC_BTN_NONE;
    if (out_pos_ms) *out_pos_ms = 0u;
    if (out_rate)   *out_rate   = 0.0;
    if (out_enable) *out_enable = 0u;
    if (out_repeat) *out_repeat = SMTC_REPEAT_OFF;

    uint32_t idx = 0u;
    uint32_t gen = 0u;
    if (!smtc_parse_handle(handle, &idx, &gen)) {
        return 0;
    }
    SmtcSlot *slot = &g_slots[idx];
    // Defense(poll-uaf): increment g_slot_poll_in_flight before checking live_gen and popping
    // from slot->ring so smtc_bridge_close waits for active pollers to exit without blocking callbacks.
    // Cost: clearing the slot while polling races with smtc_ring_pop and reads stale state.
    (void)smtc_inc_i32(&g_slot_poll_in_flight[idx]);
    int              popped = 0;
    SmtcEventPayload ev;
    if (smtc_load_u32_acq(&slot->live_gen) == gen &&
        smtc_ring_pop(&slot->ring, &ev) &&
        smtc_load_u32_acq(&slot->live_gen) == gen) {
        popped = 1;
    }
    (void)smtc_dec_i32(&g_slot_poll_in_flight[idx]);
    if (!popped) {
        return 0;
    }
    if (out_kind)   *out_kind   = ev.kind;
    if (out_btn)    *out_btn    = ev.btn;
    if (out_pos_ms) *out_pos_ms = ev.pos_ms;
    if (out_rate)   *out_rate   = ev.rate;
    if (out_enable) *out_enable = ev.enabled;
    if (out_repeat) *out_repeat = ev.repeat;
    return 1;
}

int32_t smtc_bridge_set_status(uint64_t handle, int32_t status) {
    if (status < SMTC_STATUS_CLOSED || status > SMTC_STATUS_PAUSED) {
        return 0;
    }
    uint32_t  gen  = 0u;
    SmtcSlot *slot = smtc_acquire_slot(handle, &gen);
    if (!slot) {
        return 0;
    }
    int ok = 0;
    EnterCriticalSection(&slot->call_mu);
    if (smtc_load_u32_acq(&slot->live_gen) == gen) {
        EnterCriticalSection(&slot->data_mu);
        slot->pending_status = status;
        slot->status_dirty   = 1;
        LeaveCriticalSection(&slot->data_mu);
        ok = smtc_dispatch_apply(slot);
    }
    LeaveCriticalSection(&slot->call_mu);
    smtc_release_slot_op(slot);
    return ok;
}

int32_t smtc_bridge_set_metadata(uint64_t handle, SmtcSliceRo title, SmtcSliceRo artist, SmtcSliceRo album) {
    wchar_t  w_title[SMTC_META_WCHAR_CAP];
    wchar_t  w_artist[SMTC_META_WCHAR_CAP];
    wchar_t  w_album[SMTC_META_WCHAR_CAP];
    uint32_t w_title_len  = 0u;
    uint32_t w_artist_len = 0u;
    uint32_t w_album_len  = 0u;

    if (!smtc_utf8_to_utf16(title, w_title, SMTC_META_WCHAR_CAP, &w_title_len) ||
        !smtc_utf8_to_utf16(artist, w_artist, SMTC_META_WCHAR_CAP, &w_artist_len) ||
        !smtc_utf8_to_utf16(album, w_album, SMTC_META_WCHAR_CAP, &w_album_len)) {
        return 0;
    }

    uint32_t  gen  = 0u;
    SmtcSlot *slot = smtc_acquire_slot(handle, &gen);
    if (!slot) {
        return 0;
    }
    int ok = 0;
    EnterCriticalSection(&slot->call_mu);
    if (smtc_load_u32_acq(&slot->live_gen) == gen) {
        EnterCriticalSection(&slot->data_mu);
        memcpy(slot->pending_title, w_title, (size_t)(w_title_len + 1u) * sizeof(wchar_t));
        memcpy(slot->pending_artist, w_artist, (size_t)(w_artist_len + 1u) * sizeof(wchar_t));
        memcpy(slot->pending_album, w_album, (size_t)(w_album_len + 1u) * sizeof(wchar_t));
        slot->pending_title_len  = w_title_len;
        slot->pending_artist_len = w_artist_len;
        slot->pending_album_len  = w_album_len;
        slot->meta_dirty         = 1;
        LeaveCriticalSection(&slot->data_mu);
        ok = smtc_dispatch_apply(slot);
    }
    LeaveCriticalSection(&slot->call_mu);
    smtc_release_slot_op(slot);
    return ok;
}

int32_t smtc_bridge_set_media_type(uint64_t handle, int32_t media_type) {
    if (media_type < SMTC_MEDIA_TYPE_UNKNOWN || media_type > SMTC_MEDIA_TYPE_IMAGE) {
        return 0;
    }
    uint32_t  gen  = 0u;
    SmtcSlot *slot = smtc_acquire_slot(handle, &gen);
    if (!slot) {
        return 0;
    }
    int ok = 0;
    EnterCriticalSection(&slot->call_mu);
    if (smtc_load_u32_acq(&slot->live_gen) == gen) {
        EnterCriticalSection(&slot->data_mu);
        slot->pending_media_type = media_type;
        slot->media_type_dirty   = 1;
        LeaveCriticalSection(&slot->data_mu);
        ok = smtc_dispatch_apply(slot);
    }
    LeaveCriticalSection(&slot->call_mu);
    smtc_release_slot_op(slot);
    return ok;
}

int32_t smtc_bridge_set_timeline(
    uint64_t handle,
    uint64_t pos_ms,
    uint64_t dur_ms,
    uint64_t min_seek_ms,
    uint64_t max_seek_ms
) {
    if ((min_seek_ms > 0u && max_seek_ms == 0u) ||
        (max_seek_ms > 0u && min_seek_ms > max_seek_ms) ||
        (dur_ms > 0u && max_seek_ms > dur_ms)) {
        return 0;
    }
    uint32_t  gen  = 0u;
    SmtcSlot *slot = smtc_acquire_slot(handle, &gen);
    if (!slot) {
        return 0;
    }
    int ok = 0;
    EnterCriticalSection(&slot->call_mu);
    if (smtc_load_u32_acq(&slot->live_gen) == gen) {
        EnterCriticalSection(&slot->data_mu);
        slot->pending_pos_ms      = (dur_ms > 0u && pos_ms > dur_ms) ? dur_ms : pos_ms;
        slot->pending_dur_ms      = dur_ms;
        slot->pending_min_seek_ms = min_seek_ms;
        slot->pending_max_seek_ms = (min_seek_ms == 0u && max_seek_ms == 0u) ? dur_ms : max_seek_ms;
        slot->timeline_dirty      = 1;
        LeaveCriticalSection(&slot->data_mu);
        ok = smtc_dispatch_apply(slot);
    }
    LeaveCriticalSection(&slot->call_mu);
    smtc_release_slot_op(slot);
    return ok;
}

int32_t smtc_bridge_set_shuffle(uint64_t handle, int32_t enabled) {
    uint32_t  gen  = 0u;
    SmtcSlot *slot = smtc_acquire_slot(handle, &gen);
    if (!slot) {
        return 0;
    }
    int ok = 0;
    EnterCriticalSection(&slot->call_mu);
    if (smtc_load_u32_acq(&slot->live_gen) == gen) {
        EnterCriticalSection(&slot->data_mu);
        slot->pending_shuffle = enabled ? 1u : 0u;
        slot->shuffle_dirty   = 1;
        LeaveCriticalSection(&slot->data_mu);
        ok = smtc_dispatch_apply(slot);
    }
    LeaveCriticalSection(&slot->call_mu);
    smtc_release_slot_op(slot);
    return ok;
}

int32_t smtc_bridge_set_repeat(uint64_t handle, int32_t mode) {
    if (mode < SMTC_REPEAT_OFF || mode > SMTC_REPEAT_LIST) {
        return 0;
    }
    uint32_t  gen  = 0u;
    SmtcSlot *slot = smtc_acquire_slot(handle, &gen);
    if (!slot) {
        return 0;
    }
    int ok = 0;
    EnterCriticalSection(&slot->call_mu);
    if (smtc_load_u32_acq(&slot->live_gen) == gen) {
        EnterCriticalSection(&slot->data_mu);
        slot->pending_repeat = mode;
        slot->repeat_dirty   = 1;
        LeaveCriticalSection(&slot->data_mu);
        ok = smtc_dispatch_apply(slot);
    }
    LeaveCriticalSection(&slot->call_mu);
    smtc_release_slot_op(slot);
    return ok;
}

int32_t smtc_bridge_set_rate(uint64_t handle, double rate) {
    if (!(rate == rate && rate > 0.0 && rate <= 64.0)) {
        return 0;
    }
    uint32_t  gen  = 0u;
    SmtcSlot *slot = smtc_acquire_slot(handle, &gen);
    if (!slot) {
        return 0;
    }
    int ok = 0;
    EnterCriticalSection(&slot->call_mu);
    if (smtc_load_u32_acq(&slot->live_gen) == gen) {
        EnterCriticalSection(&slot->data_mu);
        slot->pending_rate = rate;
        slot->rate_dirty   = 1;
        LeaveCriticalSection(&slot->data_mu);
        ok = smtc_dispatch_apply(slot);
    }
    LeaveCriticalSection(&slot->call_mu);
    smtc_release_slot_op(slot);
    return ok;
}

int32_t smtc_bridge_set_thumbnail(uint64_t handle, SmtcSliceRo img) {
    if (img.len < 0 || (uint64_t)img.len > SMTC_MAX_THUMB_BYTES || (img.len > 0 && !img.data)) {
        return 0;
    }
    uint32_t len = (uint32_t)img.len;
    uint8_t *buf = NULL;
    if (len > 0u) {
        buf = (uint8_t *)malloc((size_t)len);
        if (!buf) {
            return 0;
        }
        memcpy(buf, img.data, (size_t)len);
    }

    uint32_t  gen  = 0u;
    SmtcSlot *slot = smtc_acquire_slot(handle, &gen);
    if (!slot) {
        free(buf);
        return 0;
    }
    int ok = 0;
    EnterCriticalSection(&slot->call_mu);
    if (smtc_load_u32_acq(&slot->live_gen) == gen) {
        EnterCriticalSection(&slot->data_mu);
        free(slot->pending_thumb_buf);
        slot->pending_thumb_buf = buf;
        slot->pending_thumb_len = len;
        slot->thumb_dirty       = 1;
        buf                     = NULL;
        LeaveCriticalSection(&slot->data_mu);
        ok = smtc_dispatch_apply(slot);
    }
    LeaveCriticalSection(&slot->call_mu);
    free(buf);
    smtc_release_slot_op(slot);
    return ok;
}

#else

int32_t smtc_bridge_is_supported(void) {
    return 0;
}

uint64_t smtc_bridge_open_with_hwnd(SmtcSliceRo app_id, uint64_t hwnd_ptr) {
    (void)app_id;
    (void)hwnd_ptr;
    return 0u;
}

void smtc_bridge_close(uint64_t handle) {
    (void)handle;
}

int32_t smtc_bridge_poll_event(
    uint64_t  handle,
    int32_t  *out_kind,
    int32_t  *out_btn,
    uint64_t *out_pos_ms,
    double   *out_rate,
    uint8_t  *out_enable,
    int32_t  *out_repeat
) {
    (void)handle;
    if (out_kind)   *out_kind   = SMTC_EVENT_NONE;
    if (out_btn)    *out_btn    = SMTC_BTN_NONE;
    if (out_pos_ms) *out_pos_ms = 0u;
    if (out_rate)   *out_rate   = 0.0;
    if (out_enable) *out_enable = 0u;
    if (out_repeat) *out_repeat = SMTC_REPEAT_OFF;
    return 0;
}

int32_t smtc_bridge_set_status(uint64_t handle, int32_t status) {
    (void)handle;
    (void)status;
    return 0;
}

int32_t smtc_bridge_set_metadata(uint64_t handle, SmtcSliceRo title, SmtcSliceRo artist, SmtcSliceRo album) {
    (void)handle;
    (void)title;
    (void)artist;
    (void)album;
    return 0;
}

int32_t smtc_bridge_set_media_type(uint64_t handle, int32_t media_type) {
    (void)handle;
    (void)media_type;
    return 0;
}

int32_t smtc_bridge_set_timeline(
    uint64_t handle,
    uint64_t pos_ms,
    uint64_t dur_ms,
    uint64_t min_seek_ms,
    uint64_t max_seek_ms
) {
    (void)handle;
    (void)pos_ms;
    (void)dur_ms;
    (void)min_seek_ms;
    (void)max_seek_ms;
    return 0;
}

int32_t smtc_bridge_set_shuffle(uint64_t handle, int32_t enabled) {
    (void)handle;
    (void)enabled;
    return 0;
}

int32_t smtc_bridge_set_repeat(uint64_t handle, int32_t mode) {
    (void)handle;
    (void)mode;
    return 0;
}

int32_t smtc_bridge_set_rate(uint64_t handle, double rate) {
    (void)handle;
    (void)rate;
    return 0;
}

int32_t smtc_bridge_set_thumbnail(uint64_t handle, SmtcSliceRo img) {
    (void)handle;
    (void)img;
    return 0;
}

#endif
