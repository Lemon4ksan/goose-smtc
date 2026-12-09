// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// shim/smtc_win_internal.h - Internal C11 WinRT/COM ABI definitions for Windows SMTC.

#ifndef GOOSE_SMTC_WIN_INTERNAL_H
#define GOOSE_SMTC_WIN_INTERNAL_H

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

#include "smtc_abi.h"

#define SMTC_META_WCHAR_CAP         512u
#define SMTC_APP_ID_WCHAR_CAP       256u
#define SMTC_LOAD_LIB_SEARCH_SYS32  0x00000800u
#define SMTC_WAIT_TIMEOUT_MS        5000u
#define SMTC_ASYNC_TIMEOUT_MS       2000u
#define SMTC_TIMELINE_TICKS_PER_MS  10000ULL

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

typedef struct {
    int64_t Duration;
} SmtcTimeSpan;

_Static_assert(sizeof(SmtcTimeSpan) == 8, "TimeSpan ABI must be 8 bytes");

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
    const SmtcInspectableVtbl *lpVtbl;
} SmtcInspectable;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_Id)(void *This, uint32_t *id);
    HRESULT (STDMETHODCALLTYPE *get_Status)(void *This, int32_t *status);
    HRESULT (STDMETHODCALLTYPE *get_ErrorCode)(void *This, HRESULT *errorCode);
    HRESULT (STDMETHODCALLTYPE *Cancel)(void *This);
    HRESULT (STDMETHODCALLTYPE *Close)(void *This);
} SmtcAsyncInfoVtbl;

typedef struct {
    const SmtcAsyncInfoVtbl *lpVtbl;
} SmtcAsyncInfo;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *put_Completed)(void *This, void *handler);
    HRESULT (STDMETHODCALLTYPE *get_Completed)(void *This, void **handler);
    HRESULT (STDMETHODCALLTYPE *GetResults)(void *This, uint32_t *results);
} SmtcAsyncOpU32Vtbl;

typedef struct {
    const SmtcAsyncOpU32Vtbl *lpVtbl;
} SmtcAsyncOpU32;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *put_Completed)(void *This, void *handler);
    HRESULT (STDMETHODCALLTYPE *get_Completed)(void *This, void **handler);
    HRESULT (STDMETHODCALLTYPE *GetResults)(void *This, uint8_t *results);
} SmtcAsyncOpBoolVtbl;

typedef struct {
    const SmtcAsyncOpBoolVtbl *lpVtbl;
} SmtcAsyncOpBool;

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
    HRESULT (STDMETHODCALLTYPE *get_Title)(void *This, SmtcHString *value);
    HRESULT (STDMETHODCALLTYPE *put_Title)(void *This, SmtcHString value);
    HRESULT (STDMETHODCALLTYPE *get_Subtitle)(void *This, SmtcHString *value);
    HRESULT (STDMETHODCALLTYPE *put_Subtitle)(void *This, SmtcHString value);
} SmtcSubtitlePropsVtbl;

typedef struct {
    const SmtcSubtitlePropsVtbl *lpVtbl;
} SmtcSubtitleProps;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_Type)(void *This, int32_t *value);
    HRESULT (STDMETHODCALLTYPE *put_Type)(void *This, int32_t value);
    HRESULT (STDMETHODCALLTYPE *get_AppMediaId)(void *This, SmtcHString *value);
    HRESULT (STDMETHODCALLTYPE *put_AppMediaId)(void *This, SmtcHString value);
    HRESULT (STDMETHODCALLTYPE *get_Thumbnail)(void *This, void **value);
    HRESULT (STDMETHODCALLTYPE *put_Thumbnail)(void *This, void *value);
    HRESULT (STDMETHODCALLTYPE *get_MusicProperties)(void *This, SmtcMusicProps **value);
    HRESULT (STDMETHODCALLTYPE *get_VideoProperties)(void *This, SmtcSubtitleProps **value);
    HRESULT (STDMETHODCALLTYPE *get_ImageProperties)(void *This, SmtcSubtitleProps **value);
    HRESULT (STDMETHODCALLTYPE *CopyFromFileAsync)(void *This, int32_t type, void *source, void **operation);
    HRESULT (STDMETHODCALLTYPE *ClearAll)(void *This);
    HRESULT (STDMETHODCALLTYPE *Update)(void *This);
} SmtcDisplayUpdaterVtbl;

typedef struct {
    const SmtcDisplayUpdaterVtbl *lpVtbl;
} SmtcDisplayUpdater;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_AutoRepeatMode)(void *This, int32_t *value);
    HRESULT (STDMETHODCALLTYPE *put_AutoRepeatMode)(void *This, int32_t value);
    HRESULT (STDMETHODCALLTYPE *get_ShuffleEnabled)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *put_ShuffleEnabled)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *get_PlaybackRate)(void *This, double *value);
    HRESULT (STDMETHODCALLTYPE *put_PlaybackRate)(void *This, double value);
    HRESULT (STDMETHODCALLTYPE *UpdateTimelineProperties)(void *This, void *timelineProperties);
    HRESULT (STDMETHODCALLTYPE *add_PlaybackPositionChangeRequested)(void *This, void *handler, SmtcEventToken *token);
    HRESULT (STDMETHODCALLTYPE *remove_PlaybackPositionChangeRequested)(void *This, SmtcEventToken token);
    HRESULT (STDMETHODCALLTYPE *add_PlaybackRateChangeRequested)(void *This, void *handler, SmtcEventToken *token);
    HRESULT (STDMETHODCALLTYPE *remove_PlaybackRateChangeRequested)(void *This, SmtcEventToken token);
    HRESULT (STDMETHODCALLTYPE *add_ShuffleEnabledChangeRequested)(void *This, void *handler, SmtcEventToken *token);
    HRESULT (STDMETHODCALLTYPE *remove_ShuffleEnabledChangeRequested)(void *This, SmtcEventToken token);
    HRESULT (STDMETHODCALLTYPE *add_AutoRepeatModeChangeRequested)(void *This, void *handler, SmtcEventToken *token);
    HRESULT (STDMETHODCALLTYPE *remove_AutoRepeatModeChangeRequested)(void *This, SmtcEventToken token);
} SmtcControls2Vtbl;

typedef struct {
    const SmtcControls2Vtbl *lpVtbl;
} SmtcControls2;

typedef struct {
    HMODULE combase_lib;
    HRESULT (WINAPI *RoInitialize)(int initType);
    void    (WINAPI *RoUninitialize)(void);
    HRESULT (WINAPI *RoActivateInstance)(SmtcHString activatableClassId, void **instance);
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
    BOOL    (WINAPI *IsWindow)(HWND hWnd);
    DWORD   (WINAPI *MsgWaitForMultipleObjects)(
        DWORD         nCount,
        const HANDLE *pHandles,
        BOOL          fWaitAll,
        DWORD         dwMilliseconds,
        DWORD         dwWakeMask
    );

    HMODULE shell32_lib;
    HRESULT (WINAPI *SetCurrentProcessExplicitAppUserModelID)(const wchar_t *AppID);
} SmtcWinApi;

static inline int smtc_guid_eq(const SmtcGuid *a, const SmtcGuid *b) {
    return a != NULL && b != NULL && memcmp(a, b, sizeof(*a)) == 0;
}

static inline HRESULT smtc_make_hstring_ref(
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

static inline void smtc_release_hstring_ref(const SmtcWinApi *api, SmtcHString hstr) {
    if (hstr != NULL) {
        (void)api->WindowsDeleteString(hstr);
    }
}

int smtc_win_apply_timeline(
    const SmtcWinApi *api,
    SmtcControls2    *smtc2,
    uint64_t          pos_ms,
    uint64_t          dur_ms,
    uint64_t          min_seek_ms,
    uint64_t          max_seek_ms
);

int smtc_win_apply_thumbnail(
    const SmtcWinApi   *api,
    SmtcDisplayUpdater *updater,
    const uint8_t      *bytes,
    uint32_t            len
);

#endif
#endif
