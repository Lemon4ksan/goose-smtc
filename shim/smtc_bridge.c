// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// shim/smtc_bridge.c - Thin C11 OS System Media Transport Controls bridge for goose-smtc.
//
// Compiles cleanly under `-std=c11 -Wall -Wextra -mstackrealign` and `/std:c11`
// with zero WinRT C++ headers and zero link-time OS SDK import libraries:
// - Windows: dynamically loads `combase.dll`, `ole32.dll`, and `user32.dll`,
//   spawns a background Win32 message-only `HWND` (`HWND_MESSAGE`) pump thread,
//   activates `ISystemMediaTransportControlsInterop::GetForWindow`, handles
//   `ButtonPressed` via an agile C11 COM `ITypedEventHandler` (`IID_IAgileObject`)
//   pushing into a lock-free bounded ring, and updates status/music metadata.
// - Non-Windows: clean no-op stubs returning false / SmtcButton.None.

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#elif _WIN32_WINNT < 0x0602
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#include <windows.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif
#endif

// ============================================================================
// Goose <-> C ABI slice structs & shared constants
// ============================================================================

typedef struct {
    const uint8_t *data;
    int64_t        len;
} SmtcSliceRo;

#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__) || defined(__LP64__)
_Static_assert(sizeof(SmtcSliceRo) == 16, "SmtcSliceRo must match Goose 64-bit slice ABI");
#endif

enum {
    SMTC_BTN_NONE     = 0,
    SMTC_BTN_PLAY     = 1,
    SMTC_BTN_PAUSE    = 2,
    SMTC_BTN_NEXT     = 3,
    SMTC_BTN_PREVIOUS = 4,
    SMTC_BTN_STOP     = 5
};

enum {
    SMTC_STATUS_CLOSED   = 0,
    SMTC_STATUS_CHANGING = 1,
    SMTC_STATUS_STOPPED  = 2,
    SMTC_STATUS_PLAYING  = 3,
    SMTC_STATUS_PAUSED   = 4
};

#ifdef _WIN32

#define SMTC_MAX_SLOTS              16u
#define SMTC_BTN_RING_CAP           64u
#define SMTC_BTN_RING_MASK          (SMTC_BTN_RING_CAP - 1u)
#define SMTC_META_WCHAR_CAP         512u
#define SMTC_APP_ID_WCHAR_CAP       256u
#define SMTC_LOAD_LIB_SEARCH_SYS32  0x00000800u
#define SMTC_WM_APPLY               (WM_APP + 1u)
#define SMTC_WM_CLOSE               (WM_APP + 2u)
#define SMTC_WAIT_TIMEOUT_MS        5000u

#ifdef HWND_MESSAGE
#define SMTC_HWND_MESSAGE HWND_MESSAGE
#else
#define SMTC_HWND_MESSAGE ((HWND)(uintptr_t)(intptr_t)-3)
#endif

#define SMTC_COINIT_APARTMENTTHREADED 0x2u
#define SMTC_RO_INIT_SINGLETHREADED   0
#define SMTC_RO_INIT_MULTITHREADED    1
#define SMTC_RPC_E_CHANGED_MODE       ((HRESULT)0x80010106L)
#define SMTC_E_NOINTERFACE            ((HRESULT)0x80004002L)
#define SMTC_E_POINTER                ((HRESULT)0x80004003L)
#define SMTC_MEDIA_TYPE_MUSIC         1
#define SMTC_WIN_BTN_PLAY             0
#define SMTC_WIN_BTN_PAUSE            1
#define SMTC_WIN_BTN_STOP             2
#define SMTC_WIN_BTN_NEXT             6
#define SMTC_WIN_BTN_PREVIOUS         7

// ============================================================================
// Portable C11 atomics (MSVC intrinsics / GCC-Clang __atomic builtins)
// ============================================================================

static inline uint32_t smtc_load_u32_rlx(const volatile uint32_t *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (uint32_t)_InterlockedOr((volatile LONG *)p, 0);
#else
    return __atomic_load_n(p, __ATOMIC_RELAXED);
#endif
}

static inline uint32_t smtc_load_u32_acq(const volatile uint32_t *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (uint32_t)_InterlockedOr((volatile LONG *)p, 0);
#else
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}

static inline void smtc_store_u32_rel(volatile uint32_t *p, uint32_t v) {
#if defined(_MSC_VER) && !defined(__clang__)
    (void)_InterlockedExchange((volatile LONG *)p, (LONG)v);
#else
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
#endif
}

static inline int smtc_cas_u32(volatile uint32_t *p, uint32_t *expected, uint32_t desired) {
#if defined(_MSC_VER) && !defined(__clang__)
    LONG prev = _InterlockedCompareExchange((volatile LONG *)p, (LONG)desired, (LONG)*expected);
    if ((uint32_t)prev == *expected) {
        return 1;
    }
    *expected = (uint32_t)prev;
    return 0;
#else
    return __atomic_compare_exchange_n(p, expected, desired, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED) ? 1 : 0;
#endif
}

static inline int32_t smtc_load_i32_acq(const volatile LONG *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int32_t)_InterlockedOr((volatile LONG *)p, 0);
#else
    return (int32_t)__atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}

static inline uint32_t smtc_inc_i32(volatile LONG *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (uint32_t)_InterlockedIncrement(p);
#else
    return (uint32_t)__atomic_add_fetch(p, 1L, __ATOMIC_ACQ_REL);
#endif
}

static inline uint32_t smtc_dec_i32(volatile LONG *p) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (uint32_t)_InterlockedDecrement(p);
#else
    return (uint32_t)__atomic_sub_fetch(p, 1L, __ATOMIC_ACQ_REL);
#endif
}

// ============================================================================
// Lock-free bounded MPSC/MPMC ring for SmtcButton events
// ============================================================================

typedef struct {
    volatile uint32_t seq;
    int32_t           btn;
} SmtcBtnCell;

typedef struct {
    volatile uint32_t tail;
    uint8_t           pad_tail[60];
    volatile uint32_t head;
    uint8_t           pad_head[60];
    SmtcBtnCell       cells[SMTC_BTN_RING_CAP];
} SmtcBtnRing;

static void smtc_ring_init(SmtcBtnRing *q) {
    q->tail = 0u;
    q->head = 0u;
    for (uint32_t i = 0u; i < SMTC_BTN_RING_CAP; i++) {
        q->cells[i].seq = i;
        q->cells[i].btn = SMTC_BTN_NONE;
    }
}

static int smtc_ring_push(SmtcBtnRing *q, int32_t btn) {
    uint32_t     pos  = smtc_load_u32_rlx(&q->tail);
    SmtcBtnCell *cell = NULL;
    for (;;) {
        cell = &q->cells[pos & SMTC_BTN_RING_MASK];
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
    cell->btn = btn;
    smtc_store_u32_rel(&cell->seq, pos + 1u);
    return 1;
}

static int32_t smtc_ring_pop(SmtcBtnRing *q) {
    uint32_t     pos  = smtc_load_u32_rlx(&q->head);
    SmtcBtnCell *cell = NULL;
    for (;;) {
        cell = &q->cells[pos & SMTC_BTN_RING_MASK];
        uint32_t seq  = smtc_load_u32_acq(&cell->seq);
        int32_t  diff = (int32_t)(seq - (pos + 1u));
        if (diff == 0) {
            if (smtc_cas_u32(&q->head, &pos, pos + 1u)) {
                break;
            }
        } else if (diff < 0) {
            return SMTC_BTN_NONE;
        } else {
            pos = smtc_load_u32_rlx(&q->head);
        }
    }
    int32_t btn = cell->btn;
    smtc_store_u32_rel(&cell->seq, pos + SMTC_BTN_RING_CAP);
    return btn;
}

// ============================================================================
// Pure C11 WinRT / COM ABI definitions (zero SDK headers or import libs)
// ============================================================================

typedef struct {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} SmtcGuid;

_Static_assert(sizeof(SmtcGuid) == 16, "SmtcGuid ABI must be 16 bytes");

typedef struct {
    int64_t value;
} SmtcEventToken;

_Static_assert(sizeof(SmtcEventToken) == 8, "EventRegistrationToken ABI must be 8 bytes");

typedef void *SmtcHString;

typedef struct {
    union {
        void *reserved1;
#ifdef _WIN64
        char  reserved2[24];
#else
        char  reserved2[20];
#endif
    } reserved;
} SmtcHStringHeader;

#ifdef _WIN64
_Static_assert(sizeof(SmtcHStringHeader) == 24, "HSTRING_HEADER x64 ABI must be 24 bytes");
#else
_Static_assert(sizeof(SmtcHStringHeader) == 20, "HSTRING_HEADER x86 ABI must be 20 bytes");
#endif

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
static const SmtcGuid SMTC_IID_MUSIC_PROPS2 = {
    0x00368462u, 0x97D3u, 0x44B9u, { 0xB0u, 0x0Fu, 0x00u, 0x8Au, 0xFCu, 0xEFu, 0xAFu, 0x18u }
};
static const SmtcGuid SMTC_IID_BTN_HANDLER = {
    0x0557E996u, 0x7B23u, 0x5BAEu, { 0xAAu, 0x81u, 0xEAu, 0x0Du, 0x67u, 0x11u, 0x43u, 0xA4u }
};

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *This, const SmtcGuid *riid, void **ppvObject);
    ULONG   (STDMETHODCALLTYPE *AddRef)(void *This);
    ULONG   (STDMETHODCALLTYPE *Release)(void *This);
} SmtcUnknownVtbl;

typedef struct {
    const SmtcUnknownVtbl *lpVtbl;
} SmtcUnknown;

typedef struct {
    SmtcUnknownVtbl unk;
    HRESULT (STDMETHODCALLTYPE *GetIids)(void *This, ULONG *iidCount, SmtcGuid **iids);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(void *This, SmtcHString *className);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(void *This, int32_t *trustLevel);
} SmtcInspectableVtbl;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *GetForWindow)(
        void           *This,
        HWND            appWindow,
        const SmtcGuid *riid,
        void          **mediaTransportControl
    );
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
    HRESULT (STDMETHODCALLTYPE *get_Title)(void *This, SmtcHString *value);
    HRESULT (STDMETHODCALLTYPE *put_Title)(void *This, SmtcHString value);
    HRESULT (STDMETHODCALLTYPE *get_AlbumArtist)(void *This, SmtcHString *value);
    HRESULT (STDMETHODCALLTYPE *put_AlbumArtist)(void *This, SmtcHString value);
    HRESULT (STDMETHODCALLTYPE *get_Artist)(void *This, SmtcHString *value);
    HRESULT (STDMETHODCALLTYPE *put_Artist)(void *This, SmtcHString value);
} SmtcMusicPropsVtbl;

typedef struct {
    const SmtcMusicPropsVtbl *lpVtbl;
} SmtcMusicProps;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_AlbumTitle)(void *This, SmtcHString *value);
    HRESULT (STDMETHODCALLTYPE *put_AlbumTitle)(void *This, SmtcHString value);
    HRESULT (STDMETHODCALLTYPE *get_TrackNumber)(void *This, uint32_t *value);
    HRESULT (STDMETHODCALLTYPE *put_TrackNumber)(void *This, uint32_t value);
    HRESULT (STDMETHODCALLTYPE *get_Genres)(void *This, void **value);
} SmtcMusicProps2Vtbl;

typedef struct {
    const SmtcMusicProps2Vtbl *lpVtbl;
} SmtcMusicProps2;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_Type)(void *This, int32_t *value);
    HRESULT (STDMETHODCALLTYPE *put_Type)(void *This, int32_t value);
    HRESULT (STDMETHODCALLTYPE *get_AppMediaId)(void *This, SmtcHString *value);
    HRESULT (STDMETHODCALLTYPE *put_AppMediaId)(void *This, SmtcHString value);
    HRESULT (STDMETHODCALLTYPE *get_Thumbnail)(void *This, void **value);
    HRESULT (STDMETHODCALLTYPE *put_Thumbnail)(void *This, void *value);
    HRESULT (STDMETHODCALLTYPE *get_MusicProperties)(void *This, SmtcMusicProps **value);
    HRESULT (STDMETHODCALLTYPE *get_VideoProperties)(void *This, void **value);
    HRESULT (STDMETHODCALLTYPE *get_ImageProperties)(void *This, void **value);
    HRESULT (STDMETHODCALLTYPE *CopyFromFileAsync)(void *This, int32_t type, void *source, void **operation);
    HRESULT (STDMETHODCALLTYPE *ClearAll)(void *This);
    HRESULT (STDMETHODCALLTYPE *Update)(void *This);
} SmtcDisplayUpdaterVtbl;

typedef struct {
    const SmtcDisplayUpdaterVtbl *lpVtbl;
} SmtcDisplayUpdater;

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
} SmtcButtonHandlerVtbl;

typedef struct {
    HMODULE combase_lib;
    HRESULT (WINAPI *RoInitialize)(int initType);
    void    (WINAPI *RoUninitialize)(void);
    HRESULT (WINAPI *RoGetActivationFactory)(SmtcHString activatableClassId, const SmtcGuid *iid, void **factory);
    HRESULT (WINAPI *WindowsCreateStringReference)(
        const wchar_t     *sourceString,
        uint32_t           length,
        SmtcHStringHeader *hstringHeader,
        SmtcHString       *string
    );
    HRESULT (WINAPI *WindowsDeleteString)(SmtcHString string);

    HMODULE ole32_lib;
    HRESULT (WINAPI *CoInitializeEx)(void *pvReserved, DWORD dwCoInit);
    void    (WINAPI *CoUninitialize)(void);

    HMODULE user32_lib;
    ATOM    (WINAPI *RegisterClassExW)(const WNDCLASSEXW *lpWndClass);
    BOOL    (WINAPI *UnregisterClassW)(LPCWSTR lpClassName, HINSTANCE hInstance);
    HWND    (WINAPI *CreateWindowExW)(
        DWORD     dwExStyle,
        LPCWSTR   lpClassName,
        LPCWSTR   lpWindowName,
        DWORD     dwStyle,
        int       X,
        int       Y,
        int       nWidth,
        int       nHeight,
        HWND      hWndParent,
        HMENU     hMenu,
        HINSTANCE hInstance,
        LPVOID    lpParam
    );
    BOOL    (WINAPI *PeekMessageW)(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg);
    BOOL    (WINAPI *GetMessageW)(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax);
    LRESULT (WINAPI *DispatchMessageW)(const MSG *lpMsg);
    LRESULT (WINAPI *DefWindowProcW)(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
    BOOL    (WINAPI *PostMessageW)(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
    BOOL    (WINAPI *DestroyWindow)(HWND hWnd);
} SmtcWinApi;

// ============================================================================
// Slot state & Win32 COM / HWND_MESSAGE pump implementation
// ============================================================================

typedef struct {
    int               active;
    uint32_t          generation;
    volatile uint32_t live_gen;
    volatile uint32_t closing;
    volatile uint32_t ops_in_flight;

    SmtcBtnRing ring;
    SmtcWinApi  api;

    HWND   hwnd;
    HANDLE thread;
    HANDLE ready_event;
    HANDLE apply_event;
    HANDLE idle_event;

    CRITICAL_SECTION call_mu;
    CRITICAL_SECTION data_mu;

    volatile uint32_t init_ok;
    int               status_dirty;
    int32_t           pending_status;
    int               meta_dirty;
    int               last_apply_ok;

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
    const SmtcButtonHandlerVtbl *lpVtbl;
    volatile LONG                ref_count;
    SmtcSlot                    *slot;
    uint32_t                     slot_gen;
} SmtcButtonHandler;

static SmtcSlot         g_slots[SMTC_MAX_SLOTS];
static uint32_t         g_slot_gen[SMTC_MAX_SLOTS];
static volatile LONG    g_slot_cb_in_flight[SMTC_MAX_SLOTS];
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

static int smtc_guid_eq(const SmtcGuid *a, const SmtcGuid *b) {
    return a != NULL && b != NULL && memcmp(a, b, sizeof(*a)) == 0;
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

static HMODULE smtc_load_sys_dll(const wchar_t *name) {
    HMODULE h = LoadLibraryExW(name, NULL, SMTC_LOAD_LIB_SEARCH_SYS32);
    if (!h && GetLastError() == ERROR_INVALID_PARAMETER) {
        h = LoadLibraryW(name);
    }
    return h;
}

static void smtc_unload_win_api(SmtcWinApi *api) {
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
        !smtc_load_sym(api->user32_lib, &api->DestroyWindow, "DestroyWindow")) {
        smtc_unload_win_api(api);
        return 0;
    }
    return 1;
}

static int smtc_utf8_to_utf16(SmtcSliceRo s, wchar_t *dst, size_t dst_cap, uint32_t *out_len) {
    *out_len = 0u;
    if (dst_cap == 0u) {
        return 0;
    }
    dst[0] = L'\0';
    if (s.len < 0) {
        return 0;
    }
    if (s.len == 0) {
        return 1;
    }
    if (!s.data) {
        return 0;
    }
    size_t ulen = (size_t)s.len;
    if (ulen > dst_cap - 1u) {
        ulen = dst_cap - 1u;
        while (ulen > 0u && (s.data[ulen] & 0xC0u) == 0x80u) {
            ulen--;
        }
    }
    if (ulen == 0u) {
        return 1;
    }
    int wn = MultiByteToWideChar(CP_UTF8, 0, (const char *)s.data, (int)ulen, dst, (int)(dst_cap - 1u));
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
    dst[wn] = L'\0';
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

static HRESULT smtc_make_hstring_ref(
    const SmtcWinApi  *api,
    const wchar_t     *str,
    uint32_t           len,
    SmtcHStringHeader *hdr,
    SmtcHString       *out
) {
    *out = NULL;
    if (!str || len == 0u) {
        return api->WindowsCreateStringReference(L"", 0u, hdr, out);
    }
    return api->WindowsCreateStringReference(str, len, hdr, out);
}

static void smtc_release_hstring_ref(const SmtcWinApi *api, SmtcHString hstr) {
    if (hstr != NULL) {
        (void)api->WindowsDeleteString(hstr);
    }
}

// ---- Agile COM ITypedEventHandler implementation ----------------------------

static HRESULT STDMETHODCALLTYPE smtc_handler_qi(void *This, const SmtcGuid *riid, void **ppvObject) {
    if (!ppvObject) {
        return SMTC_E_POINTER;
    }
    *ppvObject = NULL;
    if (smtc_guid_eq(riid, &SMTC_IID_IUNKNOWN) ||
        smtc_guid_eq(riid, &SMTC_IID_BTN_HANDLER) ||
        smtc_guid_eq(riid, &SMTC_IID_IAGILEOBJECT)) {
        *ppvObject = This;
        ((SmtcUnknown *)This)->lpVtbl->AddRef(This);
        return S_OK;
    }
    return SMTC_E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE smtc_handler_addref(void *This) {
    SmtcButtonHandler *h = (SmtcButtonHandler *)This;
    return (ULONG)smtc_inc_i32(&h->ref_count);
}

static ULONG STDMETHODCALLTYPE smtc_handler_release(void *This) {
    SmtcButtonHandler *h   = (SmtcButtonHandler *)This;
    uint32_t           rem = smtc_dec_i32(&h->ref_count);
    if (rem == 0u) {
        free(h);
    }
    return (ULONG)rem;
}

static int32_t smtc_map_win_button(int32_t win_btn) {
    switch (win_btn) {
        case SMTC_WIN_BTN_PLAY:     return SMTC_BTN_PLAY;
        case SMTC_WIN_BTN_PAUSE:    return SMTC_BTN_PAUSE;
        case SMTC_WIN_BTN_NEXT:     return SMTC_BTN_NEXT;
        case SMTC_WIN_BTN_PREVIOUS: return SMTC_BTN_PREVIOUS;
        case SMTC_WIN_BTN_STOP:     return SMTC_BTN_STOP;
        default:                    return SMTC_BTN_NONE;
    }
}

static HRESULT STDMETHODCALLTYPE smtc_handler_invoke(void *This, void *sender, void *args) {
    (void)sender;
    SmtcButtonHandler *h = (SmtcButtonHandler *)This;
    if (!h || !h->slot || !args) {
        return S_OK;
    }
    uint32_t idx = (uint32_t)(h->slot - g_slots);
    if (idx >= SMTC_MAX_SLOTS) {
        return S_OK;
    }
    (void)smtc_inc_i32(&g_slot_cb_in_flight[idx]);
    if (smtc_load_u32_acq(&h->slot->live_gen) == h->slot_gen) {
        SmtcButtonArgs *bargs   = (SmtcButtonArgs *)args;
        int32_t         win_btn = -1;
        if (SUCCEEDED(bargs->lpVtbl->get_Button(bargs, &win_btn))) {
            int32_t mapped = smtc_map_win_button(win_btn);
            if (mapped != SMTC_BTN_NONE) {
                (void)smtc_ring_push(&h->slot->ring, mapped);
            }
        }
    }
    (void)smtc_dec_i32(&g_slot_cb_in_flight[idx]);
    return S_OK;
}

static const SmtcButtonHandlerVtbl g_btn_handler_vtbl = {
    smtc_handler_qi,
    smtc_handler_addref,
    smtc_handler_release,
    smtc_handler_invoke
};

static SmtcButtonHandler *smtc_handler_create(SmtcSlot *slot, uint32_t slot_gen) {
    SmtcButtonHandler *h = (SmtcButtonHandler *)calloc(1u, sizeof(SmtcButtonHandler));
    if (!h) {
        return NULL;
    }
    h->lpVtbl    = &g_btn_handler_vtbl;
    h->ref_count = 1;
    h->slot      = slot;
    h->slot_gen  = slot_gen;
    return h;
}

static int smtc_apply_pending(SmtcSlot *slot, SmtcControls *smtc, SmtcDisplayUpdater *updater) {
    int      do_status = 0;
    int32_t  status    = SMTC_STATUS_STOPPED;
    int      do_meta   = 0;
    wchar_t  title[SMTC_META_WCHAR_CAP];
    wchar_t  artist[SMTC_META_WCHAR_CAP];
    wchar_t  album[SMTC_META_WCHAR_CAP];
    uint32_t title_len  = 0u;
    uint32_t artist_len = 0u;
    uint32_t album_len  = 0u;

    EnterCriticalSection(&slot->data_mu);
    if (slot->status_dirty) {
        do_status          = 1;
        status             = slot->pending_status;
        slot->status_dirty = 0;
    }
    if (slot->meta_dirty) {
        do_meta          = 1;
        title_len        = slot->pending_title_len;
        artist_len       = slot->pending_artist_len;
        album_len        = slot->pending_album_len;
        memcpy(title, slot->pending_title, (size_t)(title_len + 1u) * sizeof(wchar_t));
        memcpy(artist, slot->pending_artist, (size_t)(artist_len + 1u) * sizeof(wchar_t));
        memcpy(album, slot->pending_album, (size_t)(album_len + 1u) * sizeof(wchar_t));
        slot->meta_dirty = 0;
    }
    LeaveCriticalSection(&slot->data_mu);

    int ok = 1;
    if (do_status) {
        HRESULT hr = smtc->lpVtbl->put_PlaybackStatus(smtc, status);
        if (FAILED(hr)) {
            ok = 0;
        }
    }

    if (do_meta) {
        if (!updater) {
            return 0;
        }
        HRESULT hr = updater->lpVtbl->put_Type(updater, SMTC_MEDIA_TYPE_MUSIC);
        if (FAILED(hr)) {
            ok = 0;
        }
        SmtcMusicProps *music = NULL;
        hr = updater->lpVtbl->get_MusicProperties(updater, &music);
        if (FAILED(hr) || !music) {
            return 0;
        }

        SmtcHStringHeader hdr_title;
        SmtcHString       hs_title = NULL;
        if (SUCCEEDED(smtc_make_hstring_ref(&slot->api, title, title_len, &hdr_title, &hs_title))) {
            if (FAILED(music->lpVtbl->put_Title(music, hs_title))) {
                ok = 0;
            }
            smtc_release_hstring_ref(&slot->api, hs_title);
        } else {
            ok = 0;
        }

        SmtcHStringHeader hdr_artist;
        SmtcHString       hs_artist = NULL;
        if (SUCCEEDED(smtc_make_hstring_ref(&slot->api, artist, artist_len, &hdr_artist, &hs_artist))) {
            if (FAILED(music->lpVtbl->put_Artist(music, hs_artist))) {
                ok = 0;
            }
            smtc_release_hstring_ref(&slot->api, hs_artist);
        } else {
            ok = 0;
        }

        SmtcMusicProps2 *music2 = NULL;
        if (SUCCEEDED(music->lpVtbl->insp.unk.QueryInterface(music, &SMTC_IID_MUSIC_PROPS2, (void **)&music2)) &&
            music2 != NULL) {
            SmtcHStringHeader hdr_album;
            SmtcHString       hs_album = NULL;
            if (SUCCEEDED(smtc_make_hstring_ref(&slot->api, album, album_len, &hdr_album, &hs_album))) {
                if (FAILED(music2->lpVtbl->put_AlbumTitle(music2, hs_album))) {
                    ok = 0;
                }
                smtc_release_hstring_ref(&slot->api, hs_album);
            } else {
                ok = 0;
            }
            music2->lpVtbl->insp.unk.Release(music2);
        }

        music->lpVtbl->insp.unk.Release(music);

        if (FAILED(updater->lpVtbl->Update(updater))) {
            ok = 0;
        }
    }

    return ok;
}

static DWORD WINAPI smtc_pump_thread(LPVOID param) {
    SmtcSlot          *slot          = (SmtcSlot *)param;
    uint32_t           slot_idx      = (uint32_t)(slot - g_slots);
    uint32_t           gen           = slot->generation;
    HINSTANCE          hinst         = GetModuleHandleW(NULL);
    wchar_t            cls_name[64];
    int                api_loaded    = 0;
    int                co_inited     = 0;
    int                ro_inited     = 0;
    ATOM               cls_atom      = 0;
    HWND               hwnd          = NULL;
    SmtcInterop       *interop       = NULL;
    SmtcControls      *smtc          = NULL;
    SmtcDisplayUpdater *updater      = NULL;
    SmtcButtonHandler *handler       = NULL;
    SmtcEventToken     btn_token     = { 0 };
    int                has_btn_token = 0;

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

    HRESULT hr_ro = slot->api.RoInitialize(SMTC_RO_INIT_SINGLETHREADED);
    if (hr_ro == SMTC_RPC_E_CHANGED_MODE) {
        hr_ro = slot->api.RoInitialize(SMTC_RO_INIT_MULTITHREADED);
    }
    if (hr_ro == S_OK || hr_ro == S_FALSE) {
        ro_inited = 1;
    } else if (hr_ro != SMTC_RPC_E_CHANGED_MODE) {
        goto fail_init;
    }

    smtc_format_class_name(cls_name, sizeof(cls_name) / sizeof(cls_name[0]), slot_idx, gen);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = slot->api.DefWindowProcW;
    wc.hInstance     = hinst;
    wc.lpszClassName = cls_name;
    cls_atom = slot->api.RegisterClassExW(&wc);
    if (cls_atom == 0) {
        goto fail_init;
    }

    hwnd = slot->api.CreateWindowExW(
        0u,
        cls_name,
        L"goose-smtc",
        0u,
        0,
        0,
        0,
        0,
        SMTC_HWND_MESSAGE,
        NULL,
        hinst,
        NULL
    );
    if (!hwnd) {
        goto fail_init;
    }

    MSG qmsg;
    (void)slot->api.PeekMessageW(&qmsg, NULL, 0u, 0u, PM_NOREMOVE);

    static const wchar_t k_class_id[] = L"Windows.Media.SystemMediaTransportControls";
    SmtcHStringHeader    hdr_cid;
    SmtcHString          hs_cid = NULL;
    if (FAILED(smtc_make_hstring_ref(
            &slot->api,
            k_class_id,
            (uint32_t)(sizeof(k_class_id) / sizeof(wchar_t) - 1u),
            &hdr_cid,
            &hs_cid
        ))) {
        goto fail_init;
    }
    HRESULT hr = slot->api.RoGetActivationFactory(hs_cid, &SMTC_IID_INTEROP, (void **)&interop);
    smtc_release_hstring_ref(&slot->api, hs_cid);
    if (FAILED(hr) || !interop) {
        goto fail_init;
    }

    // Try message-only HWND first; Windows 10/11 GetForWindow returns E_INVALIDARG
    // for HWND_MESSAGE, in which case fall back to an invisible tool window.
    hr = interop->lpVtbl->GetForWindow(interop, hwnd, &SMTC_IID_SMTC, (void **)&smtc);
    if (FAILED(hr) || !smtc) {
        slot->api.DestroyWindow(hwnd);
        hwnd = slot->api.CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            cls_name,
            L"goose-smtc",
            WS_POPUP,
            0,
            0,
            0,
            0,
            NULL,
            NULL,
            hinst,
            NULL
        );
        if (!hwnd) {
            goto fail_init;
        }
        (void)slot->api.PeekMessageW(&qmsg, NULL, 0u, 0u, PM_NOREMOVE);
        hr = interop->lpVtbl->GetForWindow(interop, hwnd, &SMTC_IID_SMTC, (void **)&smtc);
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

    handler = smtc_handler_create(slot, gen);
    if (!handler) {
        goto fail_init;
    }
    hr = smtc->lpVtbl->add_ButtonPressed(smtc, handler, &btn_token);
    if (FAILED(hr)) {
        goto fail_init;
    }
    has_btn_token = 1;

    slot->hwnd = hwnd;
    smtc_store_u32_rel(&slot->init_ok, 1u);
    SetEvent(slot->ready_event);

    MSG msg;
    while (slot->api.GetMessageW(&msg, NULL, 0u, 0u) > 0) {
        if (msg.hwnd == hwnd && msg.message == SMTC_WM_CLOSE) {
            break;
        }
        if (msg.hwnd == hwnd && msg.message == SMTC_WM_APPLY) {
            int ok = smtc_apply_pending(slot, smtc, updater);
            EnterCriticalSection(&slot->data_mu);
            slot->last_apply_ok = ok;
            LeaveCriticalSection(&slot->data_mu);
            SetEvent(slot->apply_event);
            continue;
        }
        slot->api.DispatchMessageW(&msg);
    }
    goto cleanup;

fail_init:
    smtc_store_u32_rel(&slot->init_ok, 0u);
    SetEvent(slot->ready_event);

cleanup:
    if (smtc) {
        if (has_btn_token) {
            (void)smtc->lpVtbl->remove_ButtonPressed(smtc, btn_token);
        }
        (void)smtc->lpVtbl->put_PlaybackStatus(smtc, SMTC_STATUS_CLOSED);
        (void)smtc->lpVtbl->put_IsEnabled(smtc, 0u);
    }
    if (handler) {
        handler->lpVtbl->Release(handler);
        handler = NULL;
    }
    if (updater) {
        updater->lpVtbl->insp.unk.Release(updater);
        updater = NULL;
    }
    if (smtc) {
        smtc->lpVtbl->insp.unk.Release(smtc);
        smtc = NULL;
    }
    if (interop) {
        interop->lpVtbl->insp.unk.Release(interop);
        interop = NULL;
    }
    if (hwnd && api_loaded) {
        slot->api.DestroyWindow(hwnd);
        hwnd       = NULL;
        slot->hwnd = NULL;
        MSG drain;
        while (slot->api.PeekMessageW(&drain, NULL, 0u, 0u, PM_REMOVE)) {
            slot->api.DispatchMessageW(&drain);
        }
    }
    if (cls_atom != 0 && api_loaded) {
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

static SmtcSlot *smtc_acquire_slot(uint64_t handle, uint32_t *out_gen) {
    if (handle == 0u) {
        return NULL;
    }
    uint32_t low = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (low == 0u || gen == 0u) {
        return NULL;
    }
    uint32_t idx = low - 1u;
    if (idx >= SMTC_MAX_SLOTS) {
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
    int should_signal = (slot->closing && slot->ops_in_flight == 0u);
    HANDLE idle_ev    = slot->idle_event;
    smtc_unlock_table();
    if (should_signal && idle_ev != NULL) {
        SetEvent(idle_ev);
    }
}

static int smtc_dispatch_apply(SmtcSlot *slot) {
    ResetEvent(slot->apply_event);
    if (!slot->hwnd || !slot->api.PostMessageW(slot->hwnd, SMTC_WM_APPLY, 0u, 0)) {
        return 0;
    }
    if (WaitForSingleObject(slot->apply_event, SMTC_WAIT_TIMEOUT_MS) != WAIT_OBJECT_0) {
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

uint64_t smtc_bridge_open(SmtcSliceRo app_id) {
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
    slot->active     = 1;
    slot->generation = gen;
    smtc_ring_init(&slot->ring);
    memcpy(slot->app_id, app_w, (size_t)(app_wlen + 1u) * sizeof(wchar_t));
    slot->app_id_len = app_wlen;

    slot->ready_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    slot->apply_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    slot->idle_event  = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!slot->ready_event || !slot->apply_event || !slot->idle_event) {
        if (slot->ready_event) {
            CloseHandle(slot->ready_event);
        }
        if (slot->apply_event) {
            CloseHandle(slot->apply_event);
        }
        if (slot->idle_event) {
            CloseHandle(slot->idle_event);
        }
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
        CloseHandle(slot->apply_event);
        CloseHandle(slot->idle_event);
        memset(slot, 0, sizeof(*slot));
        smtc_unlock_table();
        return 0u;
    }
    smtc_unlock_table();

    (void)WaitForSingleObject(slot->ready_event, SMTC_WAIT_TIMEOUT_MS);
    if (!smtc_load_u32_acq(&slot->init_ok)) {
        smtc_store_u32_rel(&slot->live_gen, 0u);
        WaitForSingleObject(slot->thread, INFINITE);
        smtc_lock_table();
        CloseHandle(slot->thread);
        CloseHandle(slot->ready_event);
        CloseHandle(slot->apply_event);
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
    if (handle == 0u) {
        return;
    }
    uint32_t low = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (low == 0u || gen == 0u) {
        return;
    }
    uint32_t idx = low - 1u;
    if (idx >= SMTC_MAX_SLOTS) {
        return;
    }

    smtc_lock_table();
    SmtcSlot *slot = &g_slots[idx];
    if (!slot->active || slot->closing || slot->generation != gen) {
        smtc_unlock_table();
        return;
    }
    slot->closing = 1u;
    smtc_store_u32_rel(&slot->live_gen, 0u);
    if (slot->ops_in_flight == 0u) {
        SetEvent(slot->idle_event);
    }
    HANDLE idle_ev = slot->idle_event;
    HANDLE thread  = slot->thread;
    smtc_unlock_table();

    (void)WaitForSingleObject(idle_ev, INFINITE);

    if (slot->hwnd && slot->api.PostMessageW) {
        (void)slot->api.PostMessageW(slot->hwnd, SMTC_WM_CLOSE, 0u, 0);
    }
    if (thread) {
        (void)WaitForSingleObject(thread, INFINITE);
    }
    while (smtc_load_i32_acq(&g_slot_cb_in_flight[idx]) > 0) {
        Sleep(0);
    }

    smtc_lock_table();
    uint32_t next_gen = g_slot_gen[idx] + 1u;
    if (next_gen == 0u) {
        next_gen = 1u;
    }
    g_slot_gen[idx] = next_gen;
    if (slot->thread) {
        CloseHandle(slot->thread);
    }
    if (slot->ready_event) {
        CloseHandle(slot->ready_event);
    }
    if (slot->apply_event) {
        CloseHandle(slot->apply_event);
    }
    if (slot->idle_event) {
        CloseHandle(slot->idle_event);
    }
    DeleteCriticalSection(&slot->data_mu);
    DeleteCriticalSection(&slot->call_mu);
    memset(slot, 0, sizeof(*slot));
    smtc_unlock_table();
}

int32_t smtc_bridge_poll_button(uint64_t handle) {
    if (handle == 0u) {
        return SMTC_BTN_NONE;
    }
    uint32_t low = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (low == 0u || gen == 0u) {
        return SMTC_BTN_NONE;
    }
    uint32_t idx = low - 1u;
    if (idx >= SMTC_MAX_SLOTS) {
        return SMTC_BTN_NONE;
    }
    SmtcSlot *slot = &g_slots[idx];
    if (smtc_load_u32_acq(&slot->live_gen) != gen) {
        return SMTC_BTN_NONE;
    }
    int32_t btn = smtc_ring_pop(&slot->ring);
    if (smtc_load_u32_acq(&slot->live_gen) != gen) {
        return SMTC_BTN_NONE;
    }
    return btn;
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

#else

// ============================================================================
// Non-Windows no-op stubs (Linux / macOS cross-platform compilation)
// ============================================================================

int32_t smtc_bridge_is_supported(void) {
    return 0;
}

uint64_t smtc_bridge_open(SmtcSliceRo app_id) {
    (void)app_id;
    return 0u;
}

void smtc_bridge_close(uint64_t handle) {
    (void)handle;
}

int32_t smtc_bridge_poll_button(uint64_t handle) {
    (void)handle;
    return SMTC_BTN_NONE;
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

#endif
