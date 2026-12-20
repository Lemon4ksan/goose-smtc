// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// shim/smtc_linux.c - Thin C11 Linux MPRIS2 D-Bus bridge (dlopen libdbus-1.so.3).

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "smtc_abi.h"

#ifdef __linux__

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define SMTC_DBUS_BUS_SESSION           0
#define SMTC_DBUS_HANDLER_HANDLED       0
#define SMTC_DBUS_HANDLER_NOT_HANDLED   1
#define SMTC_DBUS_REQ_PRIMARY_OWNER     1
#define SMTC_DBUS_REQ_ALREADY_OWNER     4
#define SMTC_DBUS_DISPATCH_TIMEOUT_MS   50
#define SMTC_DBUS_OBJ_PATH              "/org/mpris/MediaPlayer2"
#define SMTC_DBUS_TRACK_PATH            "/org/mpris/MediaPlayer2/TrackList/Current"
#define SMTC_DBUS_IFACE_PROPS           "org.freedesktop.DBus.Properties"
#define SMTC_DBUS_IFACE_INTROSPECT      "org.freedesktop.DBus.Introspectable"
#define SMTC_DBUS_IFACE_MPRIS           "org.mpris.MediaPlayer2"
#define SMTC_DBUS_IFACE_PLAYER          "org.mpris.MediaPlayer2.Player"

#define SMTC_DIRTY_STATUS   (1u << 0)
#define SMTC_DIRTY_METADATA (1u << 1)
#define SMTC_DIRTY_SHUFFLE  (1u << 2)
#define SMTC_DIRTY_REPEAT   (1u << 3)
#define SMTC_DIRTY_RATE     (1u << 4)
#define SMTC_DIRTY_SEEKED   (1u << 5)

// === linux mpris2 bridge ===
// Caller Thread                 D-Bus Dispatch Thread (smtc_linux_thread)
// +------------+   slot->mu     +---------------------------------------+
// | set_*()    | -------------> | smtc_linux_emit_dirty()               |
// | dirty_mask |                | conn_read_write_dispatch(50 ms)       |
// +------------+                +---------------------------------------+
//                                 |                                   ^
//                                 v                                   |
//                           libdbus-1.so.3 (dlopen)              D-Bus calls
//                           PropertiesChanged / Seeked     org.mpris.MediaPlayer2
//                                                                     |
//                                                                     v
// +------------+  smtc_ring_pop +---------------------------------------+
// | poll_event | <------------- | SmtcEventRing (lock-free MPMC 64)     |
// +------------+                +---------------------------------------+

typedef struct {
    const char *name;
    const char *message;
    uint64_t    opaque[6];
} SmtcDBusError;

typedef struct {
    uint64_t opaque[16];
} SmtcDBusIter;

typedef struct {
    void (*unregister_function)(void *conn, void *user_data);
    int  (*message_function)(void *conn, void *msg, void *user_data);
    void (*pad1)(void *);
    void (*pad2)(void *);
    void (*pad3)(void *);
    void (*pad4)(void *);
} SmtcDBusVTable;

typedef struct {
    void *lib;
    int      (*threads_init_default)(void);
    void     (*error_init)(void *err);
    void     (*error_free)(void *err);
    uint32_t (*error_is_set)(const void *err);
    void    *(*bus_get_private)(int type, void *err);
    int      (*bus_request_name)(void *conn, const char *name, unsigned int flags, void *err);
    void     (*conn_set_exit_on_disconnect)(void *conn, uint32_t exit_on_disconnect);
    uint32_t (*conn_register_object_path)(void *conn, const char *path, const SmtcDBusVTable *vt, void *data);
    uint32_t (*conn_unregister_object_path)(void *conn, const char *path);
    uint32_t (*conn_read_write_dispatch)(void *conn, int timeout_ms);
    uint32_t (*conn_send)(void *conn, void *msg, uint32_t *serial);
    void     (*conn_flush)(void *conn);
    void     (*conn_close)(void *conn);
    void     (*conn_unref)(void *conn);
    void    *(*msg_new_method_return)(void *call);
    void    *(*msg_new_error)(void *reply_to, const char *name, const char *msg);
    void    *(*msg_new_signal)(const char *path, const char *iface, const char *name);
    void     (*msg_unref)(void *msg);
    uint32_t (*msg_is_method_call)(void *msg, const char *iface, const char *method);
    const char *(*msg_get_member)(void *msg);
    const char *(*msg_get_interface)(void *msg);
    uint32_t (*iter_init)(void *msg, SmtcDBusIter *iter);
    int      (*iter_get_arg_type)(SmtcDBusIter *iter);
    void     (*iter_get_basic)(SmtcDBusIter *iter, void *val);
    uint32_t (*iter_next)(SmtcDBusIter *iter);
    void     (*iter_recurse)(SmtcDBusIter *iter, SmtcDBusIter *sub);
    void     (*iter_init_append)(void *msg, SmtcDBusIter *iter);
    uint32_t (*iter_open_container)(SmtcDBusIter *iter, int type, const char *sig, SmtcDBusIter *sub);
    uint32_t (*iter_close_container)(SmtcDBusIter *iter, SmtcDBusIter *sub);
    uint32_t (*iter_append_basic)(SmtcDBusIter *iter, int type, const void *val);
} SmtcDBusApi;

typedef struct {
    int               active;
    uint32_t          generation;
    volatile uint32_t live_gen;
    volatile uint32_t closing;
    volatile uint32_t ops_in_flight;

    SmtcEventRing   ring;
    SmtcDBusApi     api;
    void           *conn;
    pthread_t       thread;
    int             thread_started;
    pthread_mutex_t mu;
    pthread_cond_t  ready_cond;
    int             ready_done;
    int             init_ok;

    char     bus_name[256];
    char     app_id[256];
    char     title[1024];
    char     artist[1024];
    char     album[1024];
    char    *art_url;
    int32_t  status;
    int32_t  media_type;
    uint64_t pos_ms;
    uint64_t pos_mono_ms;
    uint64_t dur_ms;
    uint8_t  shuffle;
    int32_t  repeat;
    double   rate;
    uint32_t dirty_mask;
} SmtcLinuxSlot;

// Invariant(file:shim/smtc_abi.h#L30): g_slots keeps SMTC_MAX_SLOTS entries fenced by
// live_gen and g_slot_poll_in_flight before memset on close.
// Cost: concurrent poll_event could pop from a cleared or reused event ring.
static SmtcLinuxSlot    g_slots[SMTC_MAX_SLOTS];
static uint32_t         g_slot_gen[SMTC_MAX_SLOTS];
static volatile int32_t g_slot_poll_in_flight[SMTC_MAX_SLOTS];
static pthread_mutex_t  g_table_mu = PTHREAD_MUTEX_INITIALIZER;

static uint64_t smtc_linux_now_mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0ULL;
    }
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static uint64_t smtc_linux_effective_pos_ms(const SmtcLinuxSlot *slot) {
    uint64_t pos = slot->pos_ms;
    if (slot->status == SMTC_STATUS_PLAYING && slot->pos_mono_ms > 0ULL) {
        uint64_t now = smtc_linux_now_mono_ms();
        if (now > slot->pos_mono_ms) {
            double delta = (double)(now - slot->pos_mono_ms) * slot->rate;
            if (delta > 0.0) {
                pos += (uint64_t)delta;
            }
        }
    }
    if (slot->dur_ms > 0ULL && pos > slot->dur_ms) {
        pos = slot->dur_ms;
    }
    return pos;
}

// Defense(strict-aliasing): copy dlsym void pointers into typed function pointers via memcpy
// instead of direct pointer casts.
// Cost: ISO C11 forbids object-to-function casts and triggers strict compiler warnings/errors.
static int smtc_dbus_sym(void *lib, void *out, const char *name) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return 0;
    }
    memcpy(out, &sym, sizeof(sym));
    return 1;
}

static void smtc_dbus_unload(SmtcDBusApi *api) {
    if (api->lib) {
        dlclose(api->lib);
    }
    memset(api, 0, sizeof(*api));
}

static int smtc_dbus_load(SmtcDBusApi *api) {
    memset(api, 0, sizeof(*api));
    api->lib = dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!api->lib) {
        return 0;
    }
    if (!smtc_dbus_sym(api->lib, &api->threads_init_default, "dbus_threads_init_default") ||
        !smtc_dbus_sym(api->lib, &api->error_init, "dbus_error_init") ||
        !smtc_dbus_sym(api->lib, &api->error_free, "dbus_error_free") ||
        !smtc_dbus_sym(api->lib, &api->error_is_set, "dbus_error_is_set") ||
        !smtc_dbus_sym(api->lib, &api->bus_get_private, "dbus_bus_get_private") ||
        !smtc_dbus_sym(api->lib, &api->bus_request_name, "dbus_bus_request_name") ||
        !smtc_dbus_sym(api->lib, &api->conn_set_exit_on_disconnect, "dbus_connection_set_exit_on_disconnect") ||
        !smtc_dbus_sym(api->lib, &api->conn_register_object_path, "dbus_connection_register_object_path") ||
        !smtc_dbus_sym(api->lib, &api->conn_unregister_object_path, "dbus_connection_unregister_object_path") ||
        !smtc_dbus_sym(api->lib, &api->conn_read_write_dispatch, "dbus_connection_read_write_dispatch") ||
        !smtc_dbus_sym(api->lib, &api->conn_send, "dbus_connection_send") ||
        !smtc_dbus_sym(api->lib, &api->conn_flush, "dbus_connection_flush") ||
        !smtc_dbus_sym(api->lib, &api->conn_close, "dbus_connection_close") ||
        !smtc_dbus_sym(api->lib, &api->conn_unref, "dbus_connection_unref") ||
        !smtc_dbus_sym(api->lib, &api->msg_new_method_return, "dbus_message_new_method_return") ||
        !smtc_dbus_sym(api->lib, &api->msg_new_error, "dbus_message_new_error") ||
        !smtc_dbus_sym(api->lib, &api->msg_new_signal, "dbus_message_new_signal") ||
        !smtc_dbus_sym(api->lib, &api->msg_unref, "dbus_message_unref") ||
        !smtc_dbus_sym(api->lib, &api->msg_is_method_call, "dbus_message_is_method_call") ||
        !smtc_dbus_sym(api->lib, &api->msg_get_member, "dbus_message_get_member") ||
        !smtc_dbus_sym(api->lib, &api->msg_get_interface, "dbus_message_get_interface") ||
        !smtc_dbus_sym(api->lib, &api->iter_init, "dbus_message_iter_init") ||
        !smtc_dbus_sym(api->lib, &api->iter_get_arg_type, "dbus_message_iter_get_arg_type") ||
        !smtc_dbus_sym(api->lib, &api->iter_get_basic, "dbus_message_iter_get_basic") ||
        !smtc_dbus_sym(api->lib, &api->iter_next, "dbus_message_iter_next") ||
        !smtc_dbus_sym(api->lib, &api->iter_recurse, "dbus_message_iter_recurse") ||
        !smtc_dbus_sym(api->lib, &api->iter_init_append, "dbus_message_iter_init_append") ||
        !smtc_dbus_sym(api->lib, &api->iter_open_container, "dbus_message_iter_open_container") ||
        !smtc_dbus_sym(api->lib, &api->iter_close_container, "dbus_message_iter_close_container") ||
        !smtc_dbus_sym(api->lib, &api->iter_append_basic, "dbus_message_iter_append_basic")) {
        smtc_dbus_unload(api);
        return 0;
    }
    return 1;
}

static void smtc_copy_slice_cstr(SmtcSliceRo s, char *dst, size_t cap) {
    if (cap == 0u) {
        return;
    }
    dst[0] = '\0';
    if (s.len <= 0 || !s.data) {
        return;
    }
    size_t n = (size_t)s.len;
    if (n >= cap) {
        n = cap - 1u;
        while (n > 0u && (s.data[n] & 0xC0u) == 0x80u) {
            n--;
        }
    }
    if (n > 0u) {
        memcpy(dst, s.data, n);
    }
    dst[n] = '\0';
}

static char *smtc_encode_art_data_url(const uint8_t *bytes, size_t len) {
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!bytes || len == 0u) {
        return NULL;
    }
    const char *mime = "image/png";
    if (len >= 3u && bytes[0] == 0xFFu && bytes[1] == 0xD8u && bytes[2] == 0xFFu) {
        mime = "image/jpeg";
    } else if (len >= 4u && bytes[0] == 'G' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == '8') {
        mime = "image/gif";
    } else if (len >= 12u && memcmp(bytes, "RIFF", 4) == 0 && memcmp(bytes + 8, "WEBP", 4) == 0) {
        mime = "image/webp";
    }
    size_t prefix_len = strlen("data:") + strlen(mime) + strlen(";base64,");
    size_t b64_len    = ((len + 2u) / 3u) * 4u;
    char  *out        = (char *)malloc(prefix_len + b64_len + 1u);
    if (!out) {
        return NULL;
    }
    int p = snprintf(out, prefix_len + 1u, "data:%s;base64,", mime);
    size_t j = (p > 0) ? (size_t)p : 0u;
    for (size_t i = 0u; i < len; i += 3u) {
        uint32_t v = (uint32_t)bytes[i] << 16;
        if (i + 1u < len) v |= (uint32_t)bytes[i + 1u] << 8;
        if (i + 2u < len) v |= (uint32_t)bytes[i + 2u];
        out[j++] = b64[(v >> 18) & 0x3Fu];
        out[j++] = b64[(v >> 12) & 0x3Fu];
        out[j++] = (i + 1u < len) ? b64[(v >> 6) & 0x3Fu] : '=';
        out[j++] = (i + 2u < len) ? b64[v & 0x3Fu] : '=';
    }
    out[j] = '\0';
    return out;
}

static const char *smtc_mpris_status_str(int32_t status) {
    switch (status) {
        case SMTC_STATUS_PLAYING: return "Playing";
        case SMTC_STATUS_PAUSED:  return "Paused";
        default:                  return "Stopped";
    }
}

static const char *smtc_mpris_loop_str(int32_t mode) {
    switch (mode) {
        case SMTC_REPEAT_TRACK: return "Track";
        case SMTC_REPEAT_LIST:  return "Playlist";
        default:                return "None";
    }
}

static void smtc_dbus_append_dict_var(
    const SmtcDBusApi *api,
    SmtcDBusIter      *dict,
    const char        *key,
    int                type,
    const char        *sig,
    const void        *val
) {
    SmtcDBusIter entry, var;
    if (!api->iter_open_container(dict, 'e', NULL, &entry)) {
        return;
    }
    (void)api->iter_append_basic(&entry, 's', &key);
    if (api->iter_open_container(&entry, 'v', sig, &var)) {
        (void)api->iter_append_basic(&var, type, val);
        (void)api->iter_close_container(&entry, &var);
    }
    (void)api->iter_close_container(dict, &entry);
}

static void smtc_dbus_append_metadata_dict(const SmtcLinuxSlot *slot, SmtcDBusIter *dict) {
    const SmtcDBusApi *api        = &slot->api;
    const char        *track_path = SMTC_DBUS_TRACK_PATH;
    const char        *title      = slot->title;
    const char        *artist     = slot->artist;
    const char        *album      = slot->album;
    int64_t            len_us     = (int64_t)(slot->dur_ms * 1000ULL);

    smtc_dbus_append_dict_var(api, dict, "mpris:trackid", 'o', "o", &track_path);
    smtc_dbus_append_dict_var(api, dict, "xesam:title", 's', "s", &title);
    smtc_dbus_append_dict_var(api, dict, "xesam:album", 's', "s", &album);
    smtc_dbus_append_dict_var(api, dict, "mpris:length", 'x', "x", &len_us);
    if (slot->art_url && slot->art_url[0] != '\0') {
        const char *art = slot->art_url;
        smtc_dbus_append_dict_var(api, dict, "mpris:artUrl", 's', "s", &art);
    }
    SmtcDBusIter entry, var, arr;
    const char  *akey = "xesam:artist";
    if (api->iter_open_container(dict, 'e', NULL, &entry)) {
        (void)api->iter_append_basic(&entry, 's', &akey);
        if (api->iter_open_container(&entry, 'v', "as", &var)) {
            if (api->iter_open_container(&var, 'a', "s", &arr)) {
                (void)api->iter_append_basic(&arr, 's', &artist);
                (void)api->iter_close_container(&var, &arr);
            }
            (void)api->iter_close_container(&entry, &var);
        }
        (void)api->iter_close_container(dict, &entry);
    }
}

static int smtc_dbus_append_player_prop(const SmtcLinuxSlot *slot, SmtcDBusIter *iter, const char *prop) {
    const SmtcDBusApi *api = &slot->api;
    SmtcDBusIter       var;
    if (strcmp(prop, "PlaybackStatus") == 0) {
        const char *st = smtc_mpris_status_str(slot->status);
        if (api->iter_open_container(iter, 'v', "s", &var)) {
            (void)api->iter_append_basic(&var, 's', &st);
            (void)api->iter_close_container(iter, &var);
            return 1;
        }
    } else if (strcmp(prop, "LoopStatus") == 0) {
        const char *lp = smtc_mpris_loop_str(slot->repeat);
        if (api->iter_open_container(iter, 'v', "s", &var)) {
            (void)api->iter_append_basic(&var, 's', &lp);
            (void)api->iter_close_container(iter, &var);
            return 1;
        }
    } else if (strcmp(prop, "Rate") == 0 || strcmp(prop, "Volume") == 0 ||
               strcmp(prop, "MinimumRate") == 0 || strcmp(prop, "MaximumRate") == 0) {
        double v = 1.0;
        if (strcmp(prop, "Rate") == 0)        v = slot->rate;
        if (strcmp(prop, "MinimumRate") == 0) v = 0.1;
        if (strcmp(prop, "MaximumRate") == 0) v = 64.0;
        if (api->iter_open_container(iter, 'v', "d", &var)) {
            (void)api->iter_append_basic(&var, 'd', &v);
            (void)api->iter_close_container(iter, &var);
            return 1;
        }
    } else if (strcmp(prop, "Shuffle") == 0) {
        uint32_t b = slot->shuffle ? 1u : 0u;
        if (api->iter_open_container(iter, 'v', "b", &var)) {
            (void)api->iter_append_basic(&var, 'b', &b);
            (void)api->iter_close_container(iter, &var);
            return 1;
        }
    } else if (strcmp(prop, "Position") == 0) {
        int64_t pos_us = (int64_t)(smtc_linux_effective_pos_ms(slot) * 1000ULL);
        if (api->iter_open_container(iter, 'v', "x", &var)) {
            (void)api->iter_append_basic(&var, 'x', &pos_us);
            (void)api->iter_close_container(iter, &var);
            return 1;
        }
    } else if (strcmp(prop, "Metadata") == 0) {
        SmtcDBusIter dict;
        if (api->iter_open_container(iter, 'v', "a{sv}", &var)) {
            if (api->iter_open_container(&var, 'a', "{sv}", &dict)) {
                smtc_dbus_append_metadata_dict(slot, &dict);
                (void)api->iter_close_container(&var, &dict);
            }
            (void)api->iter_close_container(iter, &var);
            return 1;
        }
    } else if (strcmp(prop, "CanSeek") == 0) {
        uint32_t can_seek = slot->dur_ms > 0ULL ? 1u : 0u;
        if (api->iter_open_container(iter, 'v', "b", &var)) {
            (void)api->iter_append_basic(&var, 'b', &can_seek);
            (void)api->iter_close_container(iter, &var);
            return 1;
        }
    } else if (strcmp(prop, "CanGoNext") == 0 || strcmp(prop, "CanGoPrevious") == 0 ||
               strcmp(prop, "CanPlay") == 0 || strcmp(prop, "CanPause") == 0 ||
               strcmp(prop, "CanControl") == 0) {
        uint32_t yes = 1u;
        if (api->iter_open_container(iter, 'v', "b", &var)) {
            (void)api->iter_append_basic(&var, 'b', &yes);
            (void)api->iter_close_container(iter, &var);
            return 1;
        }
    }
    return 0;
}

static void smtc_dbus_append_root_dict(const SmtcLinuxSlot *slot, SmtcDBusIter *dict) {
    const SmtcDBusApi *api  = &slot->api;
    uint32_t           no   = 0u;
    const char        *id   = slot->app_id[0] ? slot->app_id : "goose-smtc";
    smtc_dbus_append_dict_var(api, dict, "CanQuit", 'b', "b", &no);
    smtc_dbus_append_dict_var(api, dict, "CanRaise", 'b', "b", &no);
    smtc_dbus_append_dict_var(api, dict, "HasTrackList", 'b', "b", &no);
    smtc_dbus_append_dict_var(api, dict, "Identity", 's', "s", &id);
    const char  *arr_keys[2] = { "SupportedUriSchemes", "SupportedMimeTypes" };
    SmtcDBusIter entry, var, arr;
    for (int i = 0; i < 2; i++) {
        if (api->iter_open_container(dict, 'e', NULL, &entry)) {
            (void)api->iter_append_basic(&entry, 's', &arr_keys[i]);
            if (api->iter_open_container(&entry, 'v', "as", &var)) {
                if (api->iter_open_container(&var, 'a', "s", &arr)) {
                    (void)api->iter_close_container(&var, &arr);
                }
                (void)api->iter_close_container(&entry, &var);
            }
            (void)api->iter_close_container(dict, &entry);
        }
    }
}

static void smtc_dbus_append_player_dict(const SmtcLinuxSlot *slot, SmtcDBusIter *dict, uint32_t mask) {
    const SmtcDBusApi *api = &slot->api;
    static const char *const k_props[] = {
        "PlaybackStatus", "LoopStatus", "Rate", "Shuffle", "Metadata",
        "Volume", "Position", "MinimumRate", "MaximumRate",
        "CanGoNext", "CanGoPrevious", "CanPlay", "CanPause", "CanSeek", "CanControl"
    };
    static const uint32_t k_bits[] = {
        SMTC_DIRTY_STATUS, SMTC_DIRTY_REPEAT, SMTC_DIRTY_RATE, SMTC_DIRTY_SHUFFLE, SMTC_DIRTY_METADATA,
        0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
    };
    for (size_t i = 0u; i < sizeof(k_props) / sizeof(k_props[0]); i++) {
        if (mask != 0xFFFFFFFFu && (mask & k_bits[i]) == 0u) {
            continue;
        }
        SmtcDBusIter entry;
        if (api->iter_open_container(dict, 'e', NULL, &entry)) {
            const char *k = k_props[i];
            (void)api->iter_append_basic(&entry, 's', &k);
            (void)smtc_dbus_append_player_prop(slot, &entry, k);
            (void)api->iter_close_container(dict, &entry);
        }
    }
}

static int smtc_linux_msg_handler(void *conn, void *msg, void *user_data) {
    SmtcLinuxSlot     *slot = (SmtcLinuxSlot *)user_data;
    const SmtcDBusApi *api  = &slot->api;
    // Defense(gen-fence): ignore D-Bus method calls once live_gen no longer matches
    // slot->generation during disconnect or close.
    // Cost: late MPRIS2 calls could enqueue events into a tearing-down or reused slot.
    if (smtc_load_u32_acq(&slot->live_gen) != slot->generation) {
        return SMTC_DBUS_HANDLER_NOT_HANDLED;
    }

    const char *iface  = api->msg_get_interface(msg);
    const char *member = api->msg_get_member(msg);
    if (!iface || !member) {
        return SMTC_DBUS_HANDLER_NOT_HANDLED;
    }

    void *reply = NULL;
    if (strcmp(iface, SMTC_DBUS_IFACE_INTROSPECT) == 0 && strcmp(member, "Introspect") == 0) {
        static const char k_xml[] =
            "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
            "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
            "<node>\n"
            "  <interface name=\"org.mpris.MediaPlayer2\">\n"
            "    <method name=\"Raise\"/><method name=\"Quit\"/>\n"
            "    <property name=\"CanQuit\" type=\"b\" access=\"read\"/>\n"
            "    <property name=\"CanRaise\" type=\"b\" access=\"read\"/>\n"
            "    <property name=\"HasTrackList\" type=\"b\" access=\"read\"/>\n"
            "    <property name=\"Identity\" type=\"s\" access=\"read\"/>\n"
            "  </interface>\n"
            "  <interface name=\"org.mpris.MediaPlayer2.Player\">\n"
            "    <method name=\"Next\"/><method name=\"Previous\"/>\n"
            "    <method name=\"Pause\"/><method name=\"PlayPause\"/>\n"
            "    <method name=\"Stop\"/><method name=\"Play\"/>\n"
            "    <method name=\"Seek\"><arg name=\"Offset\" type=\"x\" direction=\"in\"/></method>\n"
            "    <method name=\"SetPosition\"><arg name=\"TrackId\" type=\"o\" direction=\"in\"/>"
            "<arg name=\"Position\" type=\"x\" direction=\"in\"/></method>\n"
            "    <signal name=\"Seeked\"><arg name=\"Position\" type=\"x\"/></signal>\n"
            "    <property name=\"PlaybackStatus\" type=\"s\" access=\"read\"/>\n"
            "    <property name=\"LoopStatus\" type=\"s\" access=\"readwrite\"/>\n"
            "    <property name=\"Rate\" type=\"d\" access=\"readwrite\"/>\n"
            "    <property name=\"Shuffle\" type=\"b\" access=\"readwrite\"/>\n"
            "    <property name=\"Metadata\" type=\"a{sv}\" access=\"read\"/>\n"
            "    <property name=\"Position\" type=\"x\" access=\"read\"/>\n"
            "    <property name=\"CanGoNext\" type=\"b\" access=\"read\"/>\n"
            "    <property name=\"CanGoPrevious\" type=\"b\" access=\"read\"/>\n"
            "    <property name=\"CanPlay\" type=\"b\" access=\"read\"/>\n"
            "    <property name=\"CanPause\" type=\"b\" access=\"read\"/>\n"
            "    <property name=\"CanSeek\" type=\"b\" access=\"read\"/>\n"
            "    <property name=\"CanControl\" type=\"b\" access=\"read\"/>\n"
            "  </interface>\n"
            "</node>\n";
        const char *xml = k_xml;
        reply           = api->msg_new_method_return(msg);
        if (reply) {
            SmtcDBusIter it;
            api->iter_init_append(reply, &it);
            (void)api->iter_append_basic(&it, 's', &xml);
        }
    } else if (strcmp(iface, SMTC_DBUS_IFACE_PROPS) == 0) {
        SmtcDBusIter it;
        const char  *req_iface = NULL;
        const char  *req_prop  = NULL;
        if (api->iter_init(msg, &it) && api->iter_get_arg_type(&it) == 's') {
            api->iter_get_basic(&it, &req_iface);
        }
        if (strcmp(member, "GetAll") == 0 && req_iface) {
            reply = api->msg_new_method_return(msg);
            if (reply) {
                SmtcDBusIter app, dict;
                api->iter_init_append(reply, &app);
                pthread_mutex_lock(&slot->mu);
                if (api->iter_open_container(&app, 'a', "{sv}", &dict)) {
                    if (strcmp(req_iface, SMTC_DBUS_IFACE_MPRIS) == 0) {
                        smtc_dbus_append_root_dict(slot, &dict);
                    } else if (strcmp(req_iface, SMTC_DBUS_IFACE_PLAYER) == 0) {
                        smtc_dbus_append_player_dict(slot, &dict, 0xFFFFFFFFu);
                    }
                    (void)api->iter_close_container(&app, &dict);
                }
                pthread_mutex_unlock(&slot->mu);
            }
        } else if (strcmp(member, "Get") == 0 && req_iface && api->iter_next(&it) &&
                   api->iter_get_arg_type(&it) == 's') {
            api->iter_get_basic(&it, &req_prop);
            pthread_mutex_lock(&slot->mu);
            reply = api->msg_new_method_return(msg);
            int ok = 0;
            if (reply) {
                SmtcDBusIter app;
                api->iter_init_append(reply, &app);
                if (strcmp(req_iface, SMTC_DBUS_IFACE_PLAYER) == 0) {
                    ok = smtc_dbus_append_player_prop(slot, &app, req_prop);
                } else if (strcmp(req_iface, SMTC_DBUS_IFACE_MPRIS) == 0) {
                    if (strcmp(req_prop, "Identity") == 0) {
                        SmtcDBusIter var;
                        const char  *id = slot->app_id[0] ? slot->app_id : "goose-smtc";
                        if (api->iter_open_container(&app, 'v', "s", &var)) {
                            (void)api->iter_append_basic(&var, 's', &id);
                            (void)api->iter_close_container(&app, &var);
                            ok = 1;
                        }
                    } else if (strcmp(req_prop, "CanQuit") == 0 || strcmp(req_prop, "CanRaise") == 0 ||
                               strcmp(req_prop, "HasTrackList") == 0) {
                        SmtcDBusIter var;
                        uint32_t     no = 0u;
                        if (api->iter_open_container(&app, 'v', "b", &var)) {
                            (void)api->iter_append_basic(&var, 'b', &no);
                            (void)api->iter_close_container(&app, &var);
                            ok = 1;
                        }
                    } else if (strcmp(req_prop, "SupportedUriSchemes") == 0 ||
                               strcmp(req_prop, "SupportedMimeTypes") == 0) {
                        SmtcDBusIter var, arr;
                        if (api->iter_open_container(&app, 'v', "as", &var)) {
                            if (api->iter_open_container(&var, 'a', "s", &arr)) {
                                (void)api->iter_close_container(&var, &arr);
                            }
                            (void)api->iter_close_container(&app, &var);
                            ok = 1;
                        }
                    }
                }
            }
            pthread_mutex_unlock(&slot->mu);
            if (!ok && reply) {
                api->msg_unref(reply);
                reply = api->msg_new_error(msg, "org.freedesktop.DBus.Error.InvalidArgs", "Unknown property");
            }
        } else if (strcmp(member, "Set") == 0 && req_iface && api->iter_next(&it) &&
                   api->iter_get_arg_type(&it) == 's') {
            api->iter_get_basic(&it, &req_prop);
            if (api->iter_next(&it) && api->iter_get_arg_type(&it) == 'v' &&
                strcmp(req_iface, SMTC_DBUS_IFACE_PLAYER) == 0) {
                SmtcDBusIter sub;
                api->iter_recurse(&it, &sub);
                int vt = api->iter_get_arg_type(&sub);
                if (strcmp(req_prop, "Shuffle") == 0 && vt == 'b') {
                    uint32_t b = 0u;
                    api->iter_get_basic(&sub, &b);
                    smtc_ring_push_shuffle(&slot->ring, b ? 1u : 0u);
                } else if (strcmp(req_prop, "LoopStatus") == 0 && vt == 's') {
                    const char *ls = NULL;
                    api->iter_get_basic(&sub, &ls);
                    int32_t rep = SMTC_REPEAT_OFF;
                    if (ls && strcmp(ls, "Track") == 0)         rep = SMTC_REPEAT_TRACK;
                    else if (ls && strcmp(ls, "Playlist") == 0) rep = SMTC_REPEAT_LIST;
                    smtc_ring_push_repeat(&slot->ring, rep);
                } else if (strcmp(req_prop, "Rate") == 0 && vt == 'd') {
                    double r = 0.0;
                    api->iter_get_basic(&sub, &r);
                    if (r == r && r > 0.0 && r <= 64.0) {
                        smtc_ring_push_rate(&slot->ring, r);
                    }
                }
            }
            reply = api->msg_new_method_return(msg);
        }
    } else if (strcmp(iface, SMTC_DBUS_IFACE_MPRIS) == 0) {
        if (strcmp(member, "Raise") == 0 || strcmp(member, "Quit") == 0) {
            reply = api->msg_new_method_return(msg);
        }
    } else if (strcmp(iface, SMTC_DBUS_IFACE_PLAYER) == 0) {
        int handled = 1;
        if (strcmp(member, "Play") == 0)          smtc_ring_push_button(&slot->ring, SMTC_BTN_PLAY);
        else if (strcmp(member, "Pause") == 0)    smtc_ring_push_button(&slot->ring, SMTC_BTN_PAUSE);
        else if (strcmp(member, "Stop") == 0)     smtc_ring_push_button(&slot->ring, SMTC_BTN_STOP);
        else if (strcmp(member, "Next") == 0)     smtc_ring_push_button(&slot->ring, SMTC_BTN_NEXT);
        else if (strcmp(member, "Previous") == 0) smtc_ring_push_button(&slot->ring, SMTC_BTN_PREVIOUS);
        else if (strcmp(member, "PlayPause") == 0) {
            pthread_mutex_lock(&slot->mu);
            int32_t st = slot->status;
            pthread_mutex_unlock(&slot->mu);
            smtc_ring_push_button(&slot->ring, st == SMTC_STATUS_PLAYING ? SMTC_BTN_PAUSE : SMTC_BTN_PLAY);
        } else if (strcmp(member, "Seek") == 0) {
            SmtcDBusIter it;
            if (api->iter_init(msg, &it) && api->iter_get_arg_type(&it) == 'x') {
                int64_t off_us = 0;
                api->iter_get_basic(&it, &off_us);
                pthread_mutex_lock(&slot->mu);
                int64_t cur = (int64_t)smtc_linux_effective_pos_ms(slot);
                pthread_mutex_unlock(&slot->mu);
                int64_t next_ms = cur + off_us / 1000;
                smtc_ring_push_seek(&slot->ring, next_ms > 0 ? (uint64_t)next_ms : 0ULL);
            }
        } else if (strcmp(member, "SetPosition") == 0) {
            SmtcDBusIter it;
            if (api->iter_init(msg, &it) && api->iter_next(&it) && api->iter_get_arg_type(&it) == 'x') {
                int64_t pos_us = 0;
                api->iter_get_basic(&it, &pos_us);
                smtc_ring_push_seek(&slot->ring, pos_us > 0 ? (uint64_t)pos_us / 1000ULL : 0ULL);
            }
        } else {
            handled = 0;
        }
        if (handled) {
            reply = api->msg_new_method_return(msg);
        }
    }

    if (reply) {
        (void)api->conn_send(conn, reply, NULL);
        api->msg_unref(reply);
        return SMTC_DBUS_HANDLER_HANDLED;
    }
    return SMTC_DBUS_HANDLER_NOT_HANDLED;
}

static void smtc_linux_emit_dirty(SmtcLinuxSlot *slot) {
    const SmtcDBusApi *api        = &slot->api;
    void              *props_sig  = NULL;
    void              *seeked_sig = NULL;

    // Invariant(file:shim/smtc_abi.h#L161): clear slot->dirty_mask under slot->mu before
    // sending D-Bus signals after releasing the lock.
    // Cost: holding slot->mu across conn_send stalls callers while D-Bus socket I/O blocks.
    pthread_mutex_lock(&slot->mu);
    uint32_t mask = slot->dirty_mask;
    if (mask == 0u) {
        pthread_mutex_unlock(&slot->mu);
        return;
    }
    slot->dirty_mask = 0u;

    uint32_t prop_mask = mask & (SMTC_DIRTY_STATUS | SMTC_DIRTY_METADATA |
                                 SMTC_DIRTY_SHUFFLE | SMTC_DIRTY_REPEAT | SMTC_DIRTY_RATE);
    if (prop_mask != 0u) {
        props_sig = api->msg_new_signal(SMTC_DBUS_OBJ_PATH, SMTC_DBUS_IFACE_PROPS, "PropertiesChanged");
        if (props_sig) {
            SmtcDBusIter it, dict, inv;
            const char  *pi = SMTC_DBUS_IFACE_PLAYER;
            api->iter_init_append(props_sig, &it);
            (void)api->iter_append_basic(&it, 's', &pi);
            if (api->iter_open_container(&it, 'a', "{sv}", &dict)) {
                smtc_dbus_append_player_dict(slot, &dict, prop_mask);
                (void)api->iter_close_container(&it, &dict);
            }
            if (api->iter_open_container(&it, 'a', "s", &inv)) {
                (void)api->iter_close_container(&it, &inv);
            }
        }
    }
    if ((mask & SMTC_DIRTY_SEEKED) != 0u) {
        seeked_sig = api->msg_new_signal(SMTC_DBUS_OBJ_PATH, SMTC_DBUS_IFACE_PLAYER, "Seeked");
        if (seeked_sig) {
            SmtcDBusIter it;
            int64_t      pos_us = (int64_t)(smtc_linux_effective_pos_ms(slot) * 1000ULL);
            api->iter_init_append(seeked_sig, &it);
            (void)api->iter_append_basic(&it, 'x', &pos_us);
        }
    }
    pthread_mutex_unlock(&slot->mu);

    if (props_sig) {
        (void)api->conn_send(slot->conn, props_sig, NULL);
        api->msg_unref(props_sig);
    }
    if (seeked_sig) {
        (void)api->conn_send(slot->conn, seeked_sig, NULL);
        api->msg_unref(seeked_sig);
    }
    api->conn_flush(slot->conn);
}

static void smtc_format_bus_name(const char *app_id, uint32_t idx, uint32_t gen, int fallback, char *out, size_t cap) {
    char clean[96];
    size_t j = 0u;
    if (app_id && app_id[0] != '\0') {
        if (app_id[0] >= '0' && app_id[0] <= '9') {
            clean[j++] = 'a';
        }
        for (size_t i = 0u; app_id[i] != '\0' && j + 1u < sizeof(clean); i++) {
            unsigned char c = (unsigned char)app_id[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
                clean[j++] = (char)c;
            } else {
                clean[j++] = '_';
            }
        }
    }
    if (j == 0u) {
        snprintf(clean, sizeof(clean), "goose_smtc");
    } else {
        clean[j] = '\0';
    }
    if (fallback) {
        (void)snprintf(out, cap, "org.mpris.MediaPlayer2.%s.instance%lu_%u_%u",
                       clean, (unsigned long)getpid(), idx, gen);
    } else {
        (void)snprintf(out, cap, "org.mpris.MediaPlayer2.%s", clean);
    }
}

static void *smtc_linux_thread(void *param) {
    SmtcLinuxSlot *slot = (SmtcLinuxSlot *)param;
    uint32_t       idx  = (uint32_t)(slot - g_slots);
    uint32_t       gen  = slot->generation;

    if (!smtc_dbus_load(&slot->api)) {
        goto signal_fail;
    }
    (void)slot->api.threads_init_default();

    SmtcDBusError err;
    memset(&err, 0, sizeof(err));
    slot->api.error_init(&err);
    slot->conn = slot->api.bus_get_private(SMTC_DBUS_BUS_SESSION, &err);
    if (!slot->conn || slot->api.error_is_set(&err)) {
        slot->api.error_free(&err);
        goto cleanup;
    }
    // Quirk(libdbus): disable exit-on-disconnect on the private session connection so bus
    // restarts do not terminate the host process.
    // Cost: session D-Bus loss would abort the entire player process via _exit.
    slot->api.conn_set_exit_on_disconnect(slot->conn, 0u);

    smtc_format_bus_name(slot->app_id, idx, gen, 0, slot->bus_name, sizeof(slot->bus_name));
    int rc = slot->api.bus_request_name(slot->conn, slot->bus_name, 0u, &err);
    if (slot->api.error_is_set(&err) || (rc != SMTC_DBUS_REQ_PRIMARY_OWNER && rc != SMTC_DBUS_REQ_ALREADY_OWNER)) {
        slot->api.error_free(&err);
        slot->api.error_init(&err);
        smtc_format_bus_name(slot->app_id, idx, gen, 1, slot->bus_name, sizeof(slot->bus_name));
        rc = slot->api.bus_request_name(slot->conn, slot->bus_name, 0u, &err);
        if (slot->api.error_is_set(&err) || (rc != SMTC_DBUS_REQ_PRIMARY_OWNER && rc != SMTC_DBUS_REQ_ALREADY_OWNER)) {
            slot->api.error_free(&err);
            goto cleanup;
        }
    }

    SmtcDBusVTable vt;
    memset(&vt, 0, sizeof(vt));
    vt.message_function = smtc_linux_msg_handler;
    if (!slot->api.conn_register_object_path(slot->conn, SMTC_DBUS_OBJ_PATH, &vt, slot)) {
        goto cleanup;
    }

    pthread_mutex_lock(&slot->mu);
    slot->init_ok    = 1;
    slot->ready_done = 1;
    pthread_cond_signal(&slot->ready_cond);
    pthread_mutex_unlock(&slot->mu);

    while (smtc_load_u32_acq(&slot->live_gen) == gen && !smtc_load_u32_acq(&slot->closing)) {
        smtc_linux_emit_dirty(slot);
        if (!slot->api.conn_read_write_dispatch(slot->conn, SMTC_DBUS_DISPATCH_TIMEOUT_MS)) {
            smtc_store_u32_rel(&slot->live_gen, 0u);
            break;
        }
    }
    (void)slot->api.conn_unregister_object_path(slot->conn, SMTC_DBUS_OBJ_PATH);
    goto cleanup;

signal_fail:
    pthread_mutex_lock(&slot->mu);
    slot->init_ok    = 0;
    slot->ready_done = 1;
    pthread_cond_signal(&slot->ready_cond);
    pthread_mutex_unlock(&slot->mu);

cleanup:
    if (slot->conn) {
        slot->api.conn_close(slot->conn);
        slot->api.conn_unref(slot->conn);
        slot->conn = NULL;
    }
    if (!slot->init_ok) {
        pthread_mutex_lock(&slot->mu);
        if (!slot->ready_done) {
            slot->ready_done = 1;
            pthread_cond_signal(&slot->ready_cond);
        }
        pthread_mutex_unlock(&slot->mu);
    }
    smtc_dbus_unload(&slot->api);
    return NULL;
}

static int smtc_linux_parse_handle(uint64_t handle, uint32_t *out_idx, uint32_t *out_gen) {
    if (handle == 0u) return 0;
    uint32_t low = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (low == 0u || gen == 0u || low - 1u >= SMTC_MAX_SLOTS) return 0;
    *out_idx = low - 1u;
    *out_gen = gen;
    return 1;
}

static SmtcLinuxSlot *smtc_linux_acquire(uint64_t handle, uint32_t *out_gen) {
    uint32_t idx = 0u, gen = 0u;
    if (!smtc_linux_parse_handle(handle, &idx, &gen)) return NULL;
    pthread_mutex_lock(&g_table_mu);
    SmtcLinuxSlot *slot = &g_slots[idx];
    if (!slot->active || slot->closing || slot->generation != gen || smtc_load_u32_acq(&slot->live_gen) != gen) {
        pthread_mutex_unlock(&g_table_mu);
        return NULL;
    }
    slot->ops_in_flight++;
    *out_gen = gen;
    pthread_mutex_unlock(&g_table_mu);
    return slot;
}

static void smtc_linux_release(SmtcLinuxSlot *slot) {
    pthread_mutex_lock(&g_table_mu);
    if (slot->ops_in_flight > 0u) slot->ops_in_flight--;
    pthread_mutex_unlock(&g_table_mu);
}

int32_t smtc_bridge_is_supported(void) {
    SmtcDBusApi probe;
    if (!smtc_dbus_load(&probe)) {
        return 0;
    }
    smtc_dbus_unload(&probe);
    return 1;
}

uint64_t smtc_bridge_open_with_hwnd(SmtcSliceRo app_id, uint64_t hwnd_ptr) {
    (void)hwnd_ptr;
    if (app_id.len < 0 || (app_id.len > 0 && !app_id.data)) {
        return 0u;
    }
    pthread_mutex_lock(&g_table_mu);
    int idx = -1;
    for (uint32_t i = 0u; i < SMTC_MAX_SLOTS; i++) {
        if (!g_slots[i].active) {
            idx = (int)i;
            break;
        }
    }
    if (idx < 0) {
        pthread_mutex_unlock(&g_table_mu);
        return 0u;
    }
    uint32_t gen = g_slot_gen[idx] + 1u;
    if (gen == 0u) gen = 1u;
    g_slot_gen[idx] = gen;

    SmtcLinuxSlot *slot = &g_slots[idx];
    memset(slot, 0, sizeof(*slot));
    slot->active     = 1;
    slot->generation = gen;
    slot->status     = SMTC_STATUS_STOPPED;
    slot->media_type = SMTC_MEDIA_TYPE_MUSIC;
    slot->rate       = 1.0;
    smtc_ring_init(&slot->ring);
    smtc_copy_slice_cstr(app_id, slot->app_id, sizeof(slot->app_id));
    pthread_mutex_init(&slot->mu, NULL);
    pthread_cond_init(&slot->ready_cond, NULL);
    smtc_store_u32_rel(&slot->live_gen, gen);

    if (pthread_create(&slot->thread, NULL, smtc_linux_thread, slot) != 0) {
        smtc_store_u32_rel(&slot->live_gen, 0u);
        pthread_cond_destroy(&slot->ready_cond);
        pthread_mutex_destroy(&slot->mu);
        memset(slot, 0, sizeof(*slot));
        pthread_mutex_unlock(&g_table_mu);
        return 0u;
    }
    slot->thread_started = 1;
    pthread_mutex_unlock(&g_table_mu);

    pthread_mutex_lock(&slot->mu);
    while (!slot->ready_done) {
        pthread_cond_wait(&slot->ready_cond, &slot->mu);
    }
    int ok = slot->init_ok;
    pthread_mutex_unlock(&slot->mu);

    if (!ok) {
        smtc_store_u32_rel(&slot->live_gen, 0u);
        pthread_join(slot->thread, NULL);
        pthread_mutex_lock(&g_table_mu);
        pthread_cond_destroy(&slot->ready_cond);
        pthread_mutex_destroy(&slot->mu);
        memset(slot, 0, sizeof(*slot));
        pthread_mutex_unlock(&g_table_mu);
        return 0u;
    }
    return ((uint64_t)gen << 32) | (uint64_t)((uint32_t)idx + 1u);
}

void smtc_bridge_close(uint64_t handle) {
    uint32_t idx = 0u, gen = 0u;
    if (!smtc_linux_parse_handle(handle, &idx, &gen)) return;

    pthread_mutex_lock(&g_table_mu);
    SmtcLinuxSlot *slot = &g_slots[idx];
    if (!slot->active || slot->closing || slot->generation != gen) {
        pthread_mutex_unlock(&g_table_mu);
        return;
    }
    slot->closing = 1u;
    smtc_store_u32_rel(&slot->live_gen, 0u);
    while (slot->ops_in_flight > 0u || smtc_load_i32_acq(&g_slot_poll_in_flight[idx]) > 0) {
        pthread_mutex_unlock(&g_table_mu);
        struct timespec ts = { 0, 1000000L };
        nanosleep(&ts, NULL);
        pthread_mutex_lock(&g_table_mu);
    }
    pthread_t th       = slot->thread;
    int       has_th   = slot->thread_started;
    pthread_mutex_unlock(&g_table_mu);

    if (has_th) {
        pthread_join(th, NULL);
    }

    pthread_mutex_lock(&g_table_mu);
    uint32_t next_gen = g_slot_gen[idx] + 1u;
    if (next_gen == 0u) next_gen = 1u;
    g_slot_gen[idx] = next_gen;
    free(slot->art_url);
    pthread_cond_destroy(&slot->ready_cond);
    pthread_mutex_destroy(&slot->mu);
    memset(slot, 0, sizeof(*slot));
    pthread_mutex_unlock(&g_table_mu);
}

int32_t smtc_bridge_poll_event(
    uint64_t handle, int32_t *out_kind, int32_t *out_btn,
    uint64_t *out_pos_ms, double *out_rate, uint8_t *out_enable, int32_t *out_repeat
) {
    if (out_kind)   *out_kind   = SMTC_EVENT_NONE;
    if (out_btn)    *out_btn    = SMTC_BTN_NONE;
    if (out_pos_ms) *out_pos_ms = 0u;
    if (out_rate)   *out_rate   = 0.0;
    if (out_enable) *out_enable = 0u;
    if (out_repeat) *out_repeat = SMTC_REPEAT_OFF;

    uint32_t idx = 0u, gen = 0u;
    if (!smtc_linux_parse_handle(handle, &idx, &gen)) return 0;
    SmtcLinuxSlot *slot = &g_slots[idx];
    (void)smtc_inc_i32(&g_slot_poll_in_flight[idx]);
    int              popped = 0;
    SmtcEventPayload ev;
    if (smtc_load_u32_acq(&slot->live_gen) == gen &&
        smtc_ring_pop(&slot->ring, &ev) &&
        smtc_load_u32_acq(&slot->live_gen) == gen) {
        popped = 1;
    }
    (void)smtc_dec_i32(&g_slot_poll_in_flight[idx]);
    if (!popped) return 0;
    if (out_kind)   *out_kind   = ev.kind;
    if (out_btn)    *out_btn    = ev.btn;
    if (out_pos_ms) *out_pos_ms = ev.pos_ms;
    if (out_rate)   *out_rate   = ev.rate;
    if (out_enable) *out_enable = ev.enabled;
    if (out_repeat) *out_repeat = ev.repeat;
    return 1;
}

int32_t smtc_bridge_set_status(uint64_t handle, int32_t status) {
    if (status < SMTC_STATUS_CLOSED || status > SMTC_STATUS_PAUSED) return 0;
    uint32_t gen = 0u;
    SmtcLinuxSlot *slot = smtc_linux_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    slot->pos_ms      = smtc_linux_effective_pos_ms(slot);
    slot->pos_mono_ms = smtc_linux_now_mono_ms();
    slot->status      = status;
    slot->dirty_mask |= SMTC_DIRTY_STATUS;
    pthread_mutex_unlock(&slot->mu);
    smtc_linux_release(slot);
    return 1;
}

int32_t smtc_bridge_set_metadata(uint64_t handle, SmtcSliceRo title, SmtcSliceRo artist, SmtcSliceRo album) {
    if (title.len < 0 || artist.len < 0 || album.len < 0 ||
        (title.len > 0 && !title.data) || (artist.len > 0 && !artist.data) || (album.len > 0 && !album.data)) {
        return 0;
    }
    uint32_t gen = 0u;
    SmtcLinuxSlot *slot = smtc_linux_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    smtc_copy_slice_cstr(title, slot->title, sizeof(slot->title));
    smtc_copy_slice_cstr(artist, slot->artist, sizeof(slot->artist));
    smtc_copy_slice_cstr(album, slot->album, sizeof(slot->album));
    slot->dirty_mask |= SMTC_DIRTY_METADATA;
    pthread_mutex_unlock(&slot->mu);
    smtc_linux_release(slot);
    return 1;
}

int32_t smtc_bridge_set_media_type(uint64_t handle, int32_t media_type) {
    if (media_type < SMTC_MEDIA_TYPE_UNKNOWN || media_type > SMTC_MEDIA_TYPE_IMAGE) return 0;
    uint32_t gen = 0u;
    SmtcLinuxSlot *slot = smtc_linux_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    slot->media_type = media_type;
    pthread_mutex_unlock(&slot->mu);
    smtc_linux_release(slot);
    return 1;
}

int32_t smtc_bridge_set_timeline(uint64_t handle, uint64_t pos_ms, uint64_t dur_ms, uint64_t min_seek_ms, uint64_t max_seek_ms) {
    if ((min_seek_ms > 0u && max_seek_ms == 0u) ||
        (max_seek_ms > 0u && min_seek_ms > max_seek_ms) ||
        (dur_ms > 0u && max_seek_ms > dur_ms)) return 0;
    uint32_t gen = 0u;
    SmtcLinuxSlot *slot = smtc_linux_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    uint64_t eff_pos  = (dur_ms > 0u && pos_ms > dur_ms) ? dur_ms : pos_ms;
    uint64_t expected = smtc_linux_effective_pos_ms(slot);
    int      seeked   = 0;
    // Quirk(mpris2-seek): emit Seeked only when playing position jumps past a 2000 ms drift
    // window or changes while non-playing.
    // Cost: emitting Seeked on periodic ticks floods D-Bus clients and causes scrubber jitter.
    if (slot->status == SMTC_STATUS_PLAYING) {
        if (eff_pos > expected + 2000ULL || expected > eff_pos + 2000ULL) {
            seeked = 1;
        }
    } else if (eff_pos != slot->pos_ms) {
        seeked = 1;
    }
    if (dur_ms != slot->dur_ms) {
        slot->dirty_mask |= SMTC_DIRTY_METADATA;
    }
    if (seeked) {
        slot->dirty_mask |= SMTC_DIRTY_SEEKED;
    }
    slot->pos_ms      = eff_pos;
    slot->pos_mono_ms = smtc_linux_now_mono_ms();
    slot->dur_ms      = dur_ms;
    pthread_mutex_unlock(&slot->mu);
    smtc_linux_release(slot);
    return 1;
}

int32_t smtc_bridge_set_shuffle(uint64_t handle, int32_t enabled) {
    uint32_t gen = 0u;
    SmtcLinuxSlot *slot = smtc_linux_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    slot->shuffle     = enabled ? 1u : 0u;
    slot->dirty_mask |= SMTC_DIRTY_SHUFFLE;
    pthread_mutex_unlock(&slot->mu);
    smtc_linux_release(slot);
    return 1;
}

int32_t smtc_bridge_set_repeat(uint64_t handle, int32_t mode) {
    if (mode < SMTC_REPEAT_OFF || mode > SMTC_REPEAT_LIST) return 0;
    uint32_t gen = 0u;
    SmtcLinuxSlot *slot = smtc_linux_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    slot->repeat      = mode;
    slot->dirty_mask |= SMTC_DIRTY_REPEAT;
    pthread_mutex_unlock(&slot->mu);
    smtc_linux_release(slot);
    return 1;
}

int32_t smtc_bridge_set_rate(uint64_t handle, double rate) {
    if (!(rate == rate && rate > 0.0 && rate <= 64.0)) return 0;
    uint32_t gen = 0u;
    SmtcLinuxSlot *slot = smtc_linux_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    slot->pos_ms      = smtc_linux_effective_pos_ms(slot);
    slot->pos_mono_ms = smtc_linux_now_mono_ms();
    slot->rate        = rate;
    slot->dirty_mask |= SMTC_DIRTY_RATE;
    pthread_mutex_unlock(&slot->mu);
    smtc_linux_release(slot);
    return 1;
}

int32_t smtc_bridge_set_thumbnail(uint64_t handle, SmtcSliceRo img) {
    if (img.len < 0 || (uint64_t)img.len > SMTC_MAX_THUMB_BYTES || (img.len > 0 && !img.data)) return 0;
    // Defense(thumb-alloc): encode art data URL before taking g_table_mu or slot->mu and
    // free it if acquiring the handle fails.
    // Cost: holding mutexes during base64 encoding stalls D-Bus replies and risks leaks on close.
    char *url = (img.len > 0) ? smtc_encode_art_data_url(img.data, (size_t)img.len) : NULL;
    if (img.len > 0 && !url) return 0;
    uint32_t gen = 0u;
    SmtcLinuxSlot *slot = smtc_linux_acquire(handle, &gen);
    if (!slot) {
        free(url);
        return 0;
    }
    pthread_mutex_lock(&slot->mu);
    free(slot->art_url);
    slot->art_url     = url;
    slot->dirty_mask |= SMTC_DIRTY_METADATA;
    pthread_mutex_unlock(&slot->mu);
    smtc_linux_release(slot);
    return 1;
}

#else

int32_t smtc_bridge_is_supported(void) { return 0; }
uint64_t smtc_bridge_open_with_hwnd(SmtcSliceRo app_id, uint64_t hwnd_ptr) { (void)app_id; (void)hwnd_ptr; return 0u; }
void smtc_bridge_close(uint64_t handle) { (void)handle; }
int32_t smtc_bridge_poll_event(
    uint64_t handle, int32_t *out_kind, int32_t *out_btn,
    uint64_t *out_pos_ms, double *out_rate, uint8_t *out_enable, int32_t *out_repeat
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
int32_t smtc_bridge_set_status(uint64_t handle, int32_t status) { (void)handle; (void)status; return 0; }
int32_t smtc_bridge_set_metadata(uint64_t handle, SmtcSliceRo title, SmtcSliceRo artist, SmtcSliceRo album) {
    (void)handle; (void)title; (void)artist; (void)album; return 0;
}
int32_t smtc_bridge_set_media_type(uint64_t handle, int32_t media_type) { (void)handle; (void)media_type; return 0; }
int32_t smtc_bridge_set_timeline(uint64_t handle, uint64_t pos_ms, uint64_t dur_ms, uint64_t min_seek_ms, uint64_t max_seek_ms) {
    (void)handle; (void)pos_ms; (void)dur_ms; (void)min_seek_ms; (void)max_seek_ms; return 0;
}
int32_t smtc_bridge_set_shuffle(uint64_t handle, int32_t enabled) { (void)handle; (void)enabled; return 0; }
int32_t smtc_bridge_set_repeat(uint64_t handle, int32_t mode) { (void)handle; (void)mode; return 0; }
int32_t smtc_bridge_set_rate(uint64_t handle, double rate) { (void)handle; (void)rate; return 0; }
int32_t smtc_bridge_set_thumbnail(uint64_t handle, SmtcSliceRo img) { (void)handle; (void)img; return 0; }

#endif
