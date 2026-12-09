// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// shim/smtc_win_thumb.c - Windows SMTC timeline properties and WinRT stream thumbnail helpers.

#include "smtc_win_internal.h"

#ifdef _WIN32

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_StartTime)(void *This, SmtcTimeSpan *value);
    HRESULT (STDMETHODCALLTYPE *put_StartTime)(void *This, SmtcTimeSpan value);
    HRESULT (STDMETHODCALLTYPE *get_EndTime)(void *This, SmtcTimeSpan *value);
    HRESULT (STDMETHODCALLTYPE *put_EndTime)(void *This, SmtcTimeSpan value);
    HRESULT (STDMETHODCALLTYPE *get_MinSeekTime)(void *This, SmtcTimeSpan *value);
    HRESULT (STDMETHODCALLTYPE *put_MinSeekTime)(void *This, SmtcTimeSpan value);
    HRESULT (STDMETHODCALLTYPE *get_MaxSeekTime)(void *This, SmtcTimeSpan *value);
    HRESULT (STDMETHODCALLTYPE *put_MaxSeekTime)(void *This, SmtcTimeSpan value);
    HRESULT (STDMETHODCALLTYPE *get_Position)(void *This, SmtcTimeSpan *value);
    HRESULT (STDMETHODCALLTYPE *put_Position)(void *This, SmtcTimeSpan value);
} SmtcTimelinePropsVtbl;

typedef struct {
    const SmtcTimelinePropsVtbl *lpVtbl;
} SmtcTimelineProps;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_Size)(void *This, uint64_t *value);
    HRESULT (STDMETHODCALLTYPE *put_Size)(void *This, uint64_t value);
    HRESULT (STDMETHODCALLTYPE *GetInputStreamAt)(void *This, uint64_t pos, void **stream);
    HRESULT (STDMETHODCALLTYPE *GetOutputStreamAt)(void *This, uint64_t pos, void **stream);
    HRESULT (STDMETHODCALLTYPE *get_Position)(void *This, uint64_t *value);
    HRESULT (STDMETHODCALLTYPE *Seek)(void *This, uint64_t position);
    HRESULT (STDMETHODCALLTYPE *CloneStream)(void *This, void **stream);
    HRESULT (STDMETHODCALLTYPE *get_CanRead)(void *This, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *get_CanWrite)(void *This, uint8_t *value);
} SmtcRandomAccessStreamVtbl;

typedef struct {
    const SmtcRandomAccessStreamVtbl *lpVtbl;
} SmtcRandomAccessStream;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *CreateDataWriter)(void *This, void *outputStream, void **dataWriter);
} SmtcDataWriterFactoryVtbl;

typedef struct {
    const SmtcDataWriterFactoryVtbl *lpVtbl;
} SmtcDataWriterFactory;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *get_UnstoredBufferLength)(void *This, uint32_t *value);
    HRESULT (STDMETHODCALLTYPE *get_UnicodeEncoding)(void *This, int32_t *value);
    HRESULT (STDMETHODCALLTYPE *put_UnicodeEncoding)(void *This, int32_t value);
    HRESULT (STDMETHODCALLTYPE *get_ByteOrder)(void *This, int32_t *value);
    HRESULT (STDMETHODCALLTYPE *put_ByteOrder)(void *This, int32_t value);
    HRESULT (STDMETHODCALLTYPE *WriteByte)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *WriteBytes)(void *This, uint32_t valueSize, uint8_t *value);
    HRESULT (STDMETHODCALLTYPE *WriteBuffer)(void *This, void *buffer);
    HRESULT (STDMETHODCALLTYPE *WriteBufferRange)(void *This, void *buffer, uint32_t start, uint32_t count);
    HRESULT (STDMETHODCALLTYPE *WriteBoolean)(void *This, uint8_t value);
    HRESULT (STDMETHODCALLTYPE *WriteGuid)(void *This, SmtcGuid value);
    HRESULT (STDMETHODCALLTYPE *WriteInt16)(void *This, int16_t value);
    HRESULT (STDMETHODCALLTYPE *WriteInt32)(void *This, int32_t value);
    HRESULT (STDMETHODCALLTYPE *WriteInt64)(void *This, int64_t value);
    HRESULT (STDMETHODCALLTYPE *WriteUInt16)(void *This, uint16_t value);
    HRESULT (STDMETHODCALLTYPE *WriteUInt32)(void *This, uint32_t value);
    HRESULT (STDMETHODCALLTYPE *WriteUInt64)(void *This, uint64_t value);
    HRESULT (STDMETHODCALLTYPE *WriteSingle)(void *This, float value);
    HRESULT (STDMETHODCALLTYPE *WriteDouble)(void *This, double value);
    HRESULT (STDMETHODCALLTYPE *WriteDateTime)(void *This, int64_t value);
    HRESULT (STDMETHODCALLTYPE *WriteTimeSpan)(void *This, SmtcTimeSpan value);
    HRESULT (STDMETHODCALLTYPE *WriteString)(void *This, SmtcHString value, uint32_t *codeUnitCount);
    HRESULT (STDMETHODCALLTYPE *MeasureString)(void *This, SmtcHString value, uint32_t *codeUnitCount);
    HRESULT (STDMETHODCALLTYPE *StoreAsync)(void *This, SmtcAsyncOpU32 **operation);
    HRESULT (STDMETHODCALLTYPE *FlushAsync)(void *This, SmtcAsyncOpBool **operation);
    HRESULT (STDMETHODCALLTYPE *DetachBuffer)(void *This, void **buffer);
    HRESULT (STDMETHODCALLTYPE *DetachStream)(void *This, void **outputStream);
} SmtcDataWriterVtbl;

typedef struct {
    const SmtcDataWriterVtbl *lpVtbl;
} SmtcDataWriter;

typedef struct {
    SmtcInspectableVtbl insp;
    HRESULT (STDMETHODCALLTYPE *CreateFromFile)(void *This, void *file, void **streamReference);
    HRESULT (STDMETHODCALLTYPE *CreateFromUri)(void *This, void *uri, void **streamReference);
    HRESULT (STDMETHODCALLTYPE *CreateFromStream)(void *This, void *stream, void **streamReference);
} SmtcRasRefStaticsVtbl;

typedef struct {
    const SmtcRasRefStaticsVtbl *lpVtbl;
} SmtcRasRefStatics;

static const SmtcGuid SMTC_IID_TIMELINE_PROPS = {
    0x5125316Au, 0xC3A2u, 0x475Bu, { 0x85u, 0x07u, 0x93u, 0x53u, 0x4Du, 0xC8u, 0x8Fu, 0x15u }
};
static const SmtcGuid SMTC_IID_ASYNC_INFO = {
    0x00000036u, 0x0000u, 0x0000u, { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
static const SmtcGuid SMTC_IID_RANDOM_ACCESS_STREAM = {
    0x905A0FE1u, 0xBC53u, 0x11DFu, { 0x8Cu, 0x49u, 0x00u, 0x1Eu, 0x4Fu, 0xC6u, 0x86u, 0xDAu }
};
static const SmtcGuid SMTC_IID_OUTPUT_STREAM = {
    0x905A0FE6u, 0xBC53u, 0x11DFu, { 0x8Cu, 0x49u, 0x00u, 0x1Eu, 0x4Fu, 0xC6u, 0x86u, 0xDAu }
};
static const SmtcGuid SMTC_IID_DATA_WRITER_FACTORY = {
    0x338C67C2u, 0x8B84u, 0x4C2Bu, { 0x9Cu, 0x50u, 0x7Bu, 0x87u, 0x67u, 0x84u, 0x7Au, 0x1Fu }
};
static const SmtcGuid SMTC_IID_RAS_REF_STATICS = {
    0x857309DCu, 0x3FBFu, 0x4E7Du, { 0x98u, 0x6Fu, 0xEFu, 0x3Bu, 0x1Au, 0x07u, 0xA9u, 0x64u }
};

static inline void smtc_com_release(void *obj) {
    if (obj != NULL) {
        ((SmtcUnknown *)obj)->lpVtbl->Release(obj);
    }
}

static SmtcTimeSpan smtc_ms_to_timespan(uint64_t ms) {
    uint64_t max_ms = (uint64_t)INT64_MAX / SMTC_TIMELINE_TICKS_PER_MS;
    if (ms > max_ms) {
        ms = max_ms;
    }
    SmtcTimeSpan ts;
    ts.Duration = (int64_t)(ms * SMTC_TIMELINE_TICKS_PER_MS);
    return ts;
}

static int smtc_wait_async_op(const SmtcWinApi *api, void *op, DWORD timeout_ms) {
    SmtcAsyncInfo *info = NULL;
    HRESULT        hr   = ((SmtcUnknown *)op)->lpVtbl->QueryInterface(op, &SMTC_IID_ASYNC_INFO, (void **)&info);
    if (FAILED(hr) || !info) {
        return 0;
    }

    int   done  = 0;
    DWORD start = GetTickCount();
    for (;;) {
        int32_t status = -1;
        hr             = info->lpVtbl->get_Status(info, &status);
        if (FAILED(hr)) {
            break;
        }
        if (status == 1) {
            done = 1;
            break;
        }
        if (status != 0) {
            break;
        }
        MSG msg;
        while (api->PeekMessageW(&msg, NULL, 0u, 0u, PM_REMOVE)) {
            api->DispatchMessageW(&msg);
        }
        if ((DWORD)(GetTickCount() - start) >= timeout_ms) {
            (void)info->lpVtbl->Cancel(info);
            (void)info->lpVtbl->Close(info);
            break;
        }
        Sleep(1u);
    }
    smtc_com_release(info);
    return done;
}

int smtc_win_apply_timeline(
    const SmtcWinApi *api,
    SmtcControls2    *smtc2,
    uint64_t          pos_ms,
    uint64_t          dur_ms,
    uint64_t          min_seek_ms,
    uint64_t          max_seek_ms
) {
    if (!api || !smtc2 || !api->RoActivateInstance) {
        return 0;
    }

    static const wchar_t k_tl_cid[] = L"Windows.Media.SystemMediaTransportControlsTimelineProperties";
    SmtcHStringHeader    hdr;
    SmtcHString          hs_cid = NULL;
    if (FAILED(smtc_make_hstring_ref(api, k_tl_cid, (uint32_t)(sizeof(k_tl_cid) / sizeof(wchar_t) - 1u), &hdr, &hs_cid))) {
        return 0;
    }

    SmtcInspectable   *insp = NULL;
    SmtcTimelineProps *tl   = NULL;
    HRESULT            hr   = api->RoActivateInstance(hs_cid, (void **)&insp);
    smtc_release_hstring_ref(api, hs_cid);
    if (FAILED(hr) || !insp) {
        return 0;
    }

    hr = insp->lpVtbl->unk.QueryInterface(insp, &SMTC_IID_TIMELINE_PROPS, (void **)&tl);
    smtc_com_release(insp);
    if (FAILED(hr) || !tl) {
        return 0;
    }

    SmtcTimeSpan start_ts = { 0 };
    int          ok       = 0;
    if (SUCCEEDED(tl->lpVtbl->put_StartTime(tl, start_ts)) &&
        SUCCEEDED(tl->lpVtbl->put_EndTime(tl, smtc_ms_to_timespan(dur_ms))) &&
        SUCCEEDED(tl->lpVtbl->put_MinSeekTime(tl, smtc_ms_to_timespan(min_seek_ms))) &&
        SUCCEEDED(tl->lpVtbl->put_MaxSeekTime(tl, smtc_ms_to_timespan(max_seek_ms))) &&
        SUCCEEDED(tl->lpVtbl->put_Position(tl, smtc_ms_to_timespan(pos_ms))) &&
        SUCCEEDED(smtc2->lpVtbl->UpdateTimelineProperties(smtc2, tl))) {
        ok = 1;
    }
    smtc_com_release(tl);
    return ok;
}

int smtc_win_apply_thumbnail(
    const SmtcWinApi   *api,
    SmtcDisplayUpdater *updater,
    const uint8_t      *bytes,
    uint32_t            len
) {
    if (!api || !updater) {
        return 0;
    }
    if (len == 0u) {
        return SUCCEEDED(updater->lpVtbl->put_Thumbnail(updater, NULL)) &&
               SUCCEEDED(updater->lpVtbl->Update(updater));
    }
    if (!bytes || !api->RoActivateInstance) {
        return 0;
    }

    static const wchar_t k_ras_cid[] = L"Windows.Storage.Streams.InMemoryRandomAccessStream";
    static const wchar_t k_dw_cid[]  = L"Windows.Storage.Streams.DataWriter";
    static const wchar_t k_ref_cid[] = L"Windows.Storage.Streams.RandomAccessStreamReference";

    SmtcInspectable        *ras_insp    = NULL;
    SmtcRandomAccessStream *ras         = NULL;
    void                   *out_stream  = NULL;
    SmtcDataWriterFactory  *dw_factory  = NULL;
    SmtcDataWriter         *dw          = NULL;
    SmtcAsyncOpU32         *store_op    = NULL;
    SmtcAsyncOpBool        *flush_op    = NULL;
    void                   *detached    = NULL;
    SmtcRasRefStatics      *ref_statics = NULL;
    void                   *thumb_ref   = NULL;
    int                     ok          = 0;

    SmtcHStringHeader hdr_ras;
    SmtcHString       hs_ras = NULL;
    if (FAILED(smtc_make_hstring_ref(api, k_ras_cid, (uint32_t)(sizeof(k_ras_cid) / sizeof(wchar_t) - 1u), &hdr_ras, &hs_ras))) {
        goto cleanup;
    }
    HRESULT hr = api->RoActivateInstance(hs_ras, (void **)&ras_insp);
    smtc_release_hstring_ref(api, hs_ras);
    if (FAILED(hr) || !ras_insp) {
        goto cleanup;
    }

    if (FAILED(ras_insp->lpVtbl->unk.QueryInterface(ras_insp, &SMTC_IID_RANDOM_ACCESS_STREAM, (void **)&ras)) || !ras ||
        FAILED(ras_insp->lpVtbl->unk.QueryInterface(ras_insp, &SMTC_IID_OUTPUT_STREAM, &out_stream)) || !out_stream) {
        goto cleanup;
    }

    SmtcHStringHeader hdr_dw;
    SmtcHString       hs_dw = NULL;
    if (FAILED(smtc_make_hstring_ref(api, k_dw_cid, (uint32_t)(sizeof(k_dw_cid) / sizeof(wchar_t) - 1u), &hdr_dw, &hs_dw))) {
        goto cleanup;
    }
    hr = api->RoGetActivationFactory(hs_dw, &SMTC_IID_DATA_WRITER_FACTORY, (void **)&dw_factory);
    smtc_release_hstring_ref(api, hs_dw);
    if (FAILED(hr) || !dw_factory) {
        goto cleanup;
    }

    if (FAILED(dw_factory->lpVtbl->CreateDataWriter(dw_factory, out_stream, (void **)&dw)) || !dw) {
        goto cleanup;
    }
    if (FAILED(dw->lpVtbl->WriteBytes(dw, len, (uint8_t *)bytes))) {
        goto cleanup;
    }

    if (FAILED(dw->lpVtbl->StoreAsync(dw, &store_op)) || !store_op ||
        !smtc_wait_async_op(api, store_op, SMTC_ASYNC_TIMEOUT_MS)) {
        goto cleanup;
    }
    uint32_t written = 0u;
    if (FAILED(store_op->lpVtbl->GetResults(store_op, &written)) || written != len) {
        goto cleanup;
    }

    if (FAILED(dw->lpVtbl->FlushAsync(dw, &flush_op)) || !flush_op ||
        !smtc_wait_async_op(api, flush_op, SMTC_ASYNC_TIMEOUT_MS)) {
        goto cleanup;
    }
    uint8_t flushed = 0u;
    (void)flush_op->lpVtbl->GetResults(flush_op, &flushed);

    if (FAILED(dw->lpVtbl->DetachStream(dw, &detached))) {
        goto cleanup;
    }
    if (FAILED(ras->lpVtbl->Seek(ras, 0ULL))) {
        goto cleanup;
    }

    SmtcHStringHeader hdr_ref;
    SmtcHString       hs_ref = NULL;
    if (FAILED(smtc_make_hstring_ref(api, k_ref_cid, (uint32_t)(sizeof(k_ref_cid) / sizeof(wchar_t) - 1u), &hdr_ref, &hs_ref))) {
        goto cleanup;
    }
    hr = api->RoGetActivationFactory(hs_ref, &SMTC_IID_RAS_REF_STATICS, (void **)&ref_statics);
    smtc_release_hstring_ref(api, hs_ref);
    if (FAILED(hr) || !ref_statics) {
        goto cleanup;
    }

    if (FAILED(ref_statics->lpVtbl->CreateFromStream(ref_statics, ras, &thumb_ref)) || !thumb_ref) {
        goto cleanup;
    }
    if (SUCCEEDED(updater->lpVtbl->put_Thumbnail(updater, thumb_ref)) &&
        SUCCEEDED(updater->lpVtbl->Update(updater))) {
        ok = 1;
    }

cleanup:
    smtc_com_release(thumb_ref);
    smtc_com_release(ref_statics);
    smtc_com_release(detached);
    smtc_com_release(flush_op);
    smtc_com_release(store_op);
    smtc_com_release(dw);
    smtc_com_release(dw_factory);
    smtc_com_release(out_stream);
    smtc_com_release(ras);
    smtc_com_release(ras_insp);
    return ok;
}

#else

typedef int smtc_win_thumb_non_windows_unit_t;

#endif
