// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// shim/smtc_macos.c - Thin C11 macOS MediaPlayer bridge (dlopen objc/Foundation/AppKit/MediaPlayer).

#ifdef __APPLE__
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "smtc_abi.h"

#ifdef __APPLE__

#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <time.h>

#define SMTC_MAC_STATUS_UNKNOWN 0UL
#define SMTC_MAC_STATUS_PLAYING 1UL
#define SMTC_MAC_STATUS_PAUSED  2UL
#define SMTC_MAC_STATUS_STOPPED 3UL

#define SMTC_MAC_CMD_SUCCESS    0L
#define SMTC_MAC_CMD_FAILED     200L

// === macos mediaplayer bridge ===
// Caller Thread                 ObjC Runtime (dlopen libobjc/AppKit/MediaPlayer)
// +------------+   slot->mu     +----------------------------------------------+
// | set_*()    | -------------> | MPNowPlayingInfoCenter (copied dict snapshot)|
// +------------+                | MPRemoteCommandCenter  (GooseSmtcMacTarget)  |
//                               +----------------------------------------------+
//                                                  |
//                                   smtcHandle ivar (u64 gen|idx)
//                                                  v
// +------------+  smtc_ring_pop +----------------------------------------------+
// | poll_event | <------------- | smtc_mac_acquire() -> SmtcEventRing (MPMC 64)|
// +------------+                +----------------------------------------------+

typedef struct {
    double width;
    double height;
} SmtcCGSize;

typedef struct {
    unsigned long reserved;
    unsigned long size;
    void (*copy_helper)(void *dst, const void *src);
    void (*dispose_helper)(const void *src);
} SmtcBlockDesc;

typedef struct {
    void               *isa;
    int                 flags;
    int                 reserved;
    void               *(*invoke)(void *block, SmtcCGSize size);
    const SmtcBlockDesc *descriptor;
    void               *image;
} SmtcArtBlock;

typedef struct {
    void *objc_lib;
    void *found_lib;
    void *appkit_lib;
    void *mp_lib;

    void     *(*get_class)(const char *name);
    void     *(*sel_reg)(const char *name);
    void      (*msg_send)(void);
    void     *(*alloc_class_pair)(void *supercls, const char *name, size_t extra);
    void      (*reg_class_pair)(void *cls);
    uint8_t   (*class_add_method)(void *cls, void *sel, void (*imp)(void), const char *types);
    uint8_t   (*class_add_ivar)(void *cls, const char *name, size_t size, uint8_t align, const char *types);
    void     *(*class_get_ivar)(void *cls, const char *name);
    ptrdiff_t (*ivar_get_offset)(void *ivar);

    void *stack_block_isa;
    void *(*block_copy)(const void *blk);
    void  (*block_release)(const void *blk);
} SmtcMacApi;

typedef struct {
    int               active;
    uint32_t          generation;
    volatile uint32_t live_gen;
    volatile uint32_t closing;
    volatile uint32_t ops_in_flight;

    SmtcEventRing   ring;
    SmtcMacApi      api;
    pthread_mutex_t mu;
    void           *target;
    void           *now_playing_info;
    void           *artwork;

    int32_t  status;
    int32_t  media_type;
    uint64_t pos_ms;
    uint64_t dur_ms;
    double   rate;
} SmtcMacSlot;

// Invariant(file:shim/smtc_abi.h#L30): g_slots holds SMTC_MAX_SLOTS entries fenced by
// live_gen, ops_in_flight, and g_slot_poll_in_flight.
// Cost: target callbacks or pollers could read zeroed Objective-C pointers after close.
static SmtcMacSlot      g_slots[SMTC_MAX_SLOTS];
static uint32_t         g_slot_gen[SMTC_MAX_SLOTS];
static volatile int32_t g_slot_poll_in_flight[SMTC_MAX_SLOTS];
static pthread_mutex_t  g_table_mu    = PTHREAD_MUTEX_INITIALIZER;
static void           *g_target_cls   = NULL;
static ptrdiff_t       g_handle_ivar  = 0;

static int smtc_mac_sym(void *lib, void *out, const char *name) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return 0;
    }
    memcpy(out, &sym, sizeof(sym));
    return 1;
}

static void smtc_mac_unload(SmtcMacApi *api) {
    if (api->mp_lib)     dlclose(api->mp_lib);
    if (api->appkit_lib) dlclose(api->appkit_lib);
    if (api->found_lib)  dlclose(api->found_lib);
    if (api->objc_lib)   dlclose(api->objc_lib);
    memset(api, 0, sizeof(*api));
}

static int smtc_mac_load(SmtcMacApi *api) {
    memset(api, 0, sizeof(*api));
    api->objc_lib   = dlopen("/usr/lib/libobjc.A.dylib", RTLD_LAZY | RTLD_LOCAL);
    api->found_lib  = dlopen("/System/Library/Frameworks/Foundation.framework/Foundation", RTLD_LAZY | RTLD_LOCAL);
    api->appkit_lib = dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_LAZY | RTLD_LOCAL);
    api->mp_lib     = dlopen("/System/Library/Frameworks/MediaPlayer.framework/MediaPlayer", RTLD_LAZY | RTLD_LOCAL);
    if (!api->objc_lib || !api->found_lib || !api->appkit_lib || !api->mp_lib) {
        smtc_mac_unload(api);
        return 0;
    }
    if (!smtc_mac_sym(api->objc_lib, &api->get_class, "objc_getClass") ||
        !smtc_mac_sym(api->objc_lib, &api->sel_reg, "sel_registerName") ||
        !smtc_mac_sym(api->objc_lib, &api->msg_send, "objc_msgSend") ||
        !smtc_mac_sym(api->objc_lib, &api->alloc_class_pair, "objc_allocateClassPair") ||
        !smtc_mac_sym(api->objc_lib, &api->reg_class_pair, "objc_registerClassPair") ||
        !smtc_mac_sym(api->objc_lib, &api->class_add_method, "class_addMethod") ||
        !smtc_mac_sym(api->objc_lib, &api->class_add_ivar, "class_addIvar") ||
        !smtc_mac_sym(api->objc_lib, &api->class_get_ivar, "class_getInstanceVariable") ||
        !smtc_mac_sym(api->objc_lib, &api->ivar_get_offset, "ivar_getOffset")) {
        smtc_mac_unload(api);
        return 0;
    }
    if (!api->get_class("MPNowPlayingInfoCenter") || !api->get_class("MPRemoteCommandCenter")) {
        smtc_mac_unload(api);
        return 0;
    }
    api->stack_block_isa = dlsym(RTLD_DEFAULT, "_NSConcreteStackBlock");
    (void)smtc_mac_sym(RTLD_DEFAULT, &api->block_copy, "_Block_copy");
    (void)smtc_mac_sym(RTLD_DEFAULT, &api->block_release, "_Block_release");
    return 1;
}

static inline void *smtc_msg0(const SmtcMacApi *api, void *obj, const char *sel) {
    return ((void *(*)(void *, void *))api->msg_send)(obj, api->sel_reg(sel));
}

static inline void *smtc_msg1(const SmtcMacApi *api, void *obj, const char *sel, void *a1) {
    return ((void *(*)(void *, void *, void *))api->msg_send)(obj, api->sel_reg(sel), a1);
}

static inline void *smtc_msg2(const SmtcMacApi *api, void *obj, const char *sel, void *a1, void *a2) {
    return ((void *(*)(void *, void *, void *, void *))api->msg_send)(obj, api->sel_reg(sel), a1, a2);
}

static inline void smtc_msg_void0(const SmtcMacApi *api, void *obj, const char *sel) {
    ((void (*)(void *, void *))api->msg_send)(obj, api->sel_reg(sel));
}

static inline void smtc_msg_set_bool(const SmtcMacApi *api, void *obj, const char *sel, int b) {
    ((void (*)(void *, void *, signed char))api->msg_send)(obj, api->sel_reg(sel), (signed char)(b ? 1 : 0));
}

static inline void smtc_msg_set_ulong(const SmtcMacApi *api, void *obj, const char *sel, unsigned long v) {
    ((void (*)(void *, void *, unsigned long))api->msg_send)(obj, api->sel_reg(sel), v);
}

static inline void smtc_msg_set_long(const SmtcMacApi *api, void *obj, const char *sel, long v) {
    ((void (*)(void *, void *, long))api->msg_send)(obj, api->sel_reg(sel), v);
}

static void *smtc_nsstring_from_slice(const SmtcMacApi *api, SmtcSliceRo s) {
    void *ns_str_cls = api->get_class("NSString");
    if (!ns_str_cls) {
        return NULL;
    }
    if (s.len <= 0 || !s.data) {
        return smtc_msg0(api, ns_str_cls, "string");
    }
    void *inst = smtc_msg0(api, ns_str_cls, "alloc");
    if (!inst) {
        return NULL;
    }
    return ((void *(*)(void *, void *, const void *, unsigned long, unsigned long))api->msg_send)(
        inst, api->sel_reg("initWithBytes:length:encoding:"), s.data, (unsigned long)s.len, 4UL
    );
}

static void *smtc_nsstring_cstr(const SmtcMacApi *api, const char *cstr) {
    SmtcSliceRo s;
    s.data = (const uint8_t *)cstr;
    s.len  = cstr ? (int64_t)strlen(cstr) : 0;
    return smtc_nsstring_from_slice(api, s);
}

static void *smtc_mp_const(const SmtcMacApi *api, const char *sym, const char *fallback) {
    if (api->mp_lib) {
        void **ptr = (void **)dlsym(api->mp_lib, sym);
        if (ptr && *ptr) {
            return smtc_msg0(api, *ptr, "retain");
        }
    }
    return smtc_nsstring_cstr(api, fallback);
}

static void *smtc_nsnumber_double(const SmtcMacApi *api, double v) {
    void *cls = api->get_class("NSNumber");
    return ((void *(*)(void *, void *, double))api->msg_send)(cls, api->sel_reg("numberWithDouble:"), v);
}

static void *smtc_nsnumber_ulong(const SmtcMacApi *api, unsigned long v) {
    void *cls = api->get_class("NSNumber");
    return ((void *(*)(void *, void *, unsigned long))api->msg_send)(cls, api->sel_reg("numberWithUnsignedLong:"), v);
}

static int smtc_mac_parse_handle(uint64_t handle, uint32_t *out_idx, uint32_t *out_gen) {
    if (handle == 0u) return 0;
    uint32_t low = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (low == 0u || gen == 0u || low - 1u >= SMTC_MAX_SLOTS) return 0;
    *out_idx = low - 1u;
    *out_gen = gen;
    return 1;
}

static SmtcMacSlot *smtc_mac_acquire(uint64_t handle, uint32_t *out_gen) {
    uint32_t idx = 0u, gen = 0u;
    if (!smtc_mac_parse_handle(handle, &idx, &gen)) return NULL;
    pthread_mutex_lock(&g_table_mu);
    SmtcMacSlot *slot = &g_slots[idx];
    if (!slot->active || slot->closing || slot->generation != gen) {
        pthread_mutex_unlock(&g_table_mu);
        return NULL;
    }
    slot->ops_in_flight++;
    *out_gen = gen;
    pthread_mutex_unlock(&g_table_mu);
    return slot;
}

static void smtc_mac_release(SmtcMacSlot *slot) {
    pthread_mutex_lock(&g_table_mu);
    if (slot->ops_in_flight > 0u) slot->ops_in_flight--;
    pthread_mutex_unlock(&g_table_mu);
}

// Defense(objc-uaf): store the generational u64 handle in the smtcHandle ivar rather than a
// raw SmtcMacSlot pointer.
// Cost: remote command callbacks firing after close would dereference a stale or reused slot.
static SmtcMacSlot *smtc_mac_from_target(void *self, uint32_t *out_gen) {
    if (!self || g_handle_ivar == 0) return NULL;
    uint64_t handle = 0u;
    memcpy(&handle, (const uint8_t *)self + g_handle_ivar, sizeof(handle));
    return smtc_mac_acquire(handle, out_gen);
}

static void (*g_art_msg_send)(void) = NULL;
static void *g_sel_retain           = NULL;
static void *g_sel_release          = NULL;

// Quirk(macos-blocks): construct a stack block descriptor with retain and release helpers for
// initWithBoundsSize:requestHandler: because C11 lacks Objective-C block syntax.
// Cost: copying the block without retain/release leaks or crashes on NSImage use-after-free.
static void smtc_art_block_copy(void *dst_raw, const void *src_raw) {
    SmtcArtBlock       *dst = (SmtcArtBlock *)dst_raw;
    const SmtcArtBlock *src = (const SmtcArtBlock *)src_raw;
    dst->image              = src->image;
    if (dst->image && g_art_msg_send && g_sel_retain) {
        ((void *(*)(void *, void *))g_art_msg_send)(dst->image, g_sel_retain);
    }
}

static void smtc_art_block_dispose(const void *src_raw) {
    const SmtcArtBlock *src = (const SmtcArtBlock *)src_raw;
    if (src->image && g_art_msg_send && g_sel_release) {
        ((void (*)(void *, void *))g_art_msg_send)(src->image, g_sel_release);
    }
}

static void *smtc_art_block_invoke(void *block_raw, SmtcCGSize size) {
    (void)size;
    SmtcArtBlock *blk = (SmtcArtBlock *)block_raw;
    return blk->image;
}

static const SmtcBlockDesc g_art_block_desc = {
    0UL,
    sizeof(SmtcArtBlock),
    smtc_art_block_copy,
    smtc_art_block_dispose
};

static long smtc_mac_push_btn_cb(SmtcMacSlot *slot, int32_t btn) {
    smtc_ring_push_button(&slot->ring, btn);
    smtc_mac_release(slot);
    return SMTC_MAC_CMD_SUCCESS;
}

static long smtc_imp_play(void *self, void *sel, void *ev) {
    (void)sel; (void)ev; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    return s ? smtc_mac_push_btn_cb(s, SMTC_BTN_PLAY) : SMTC_MAC_CMD_FAILED;
}

static long smtc_imp_pause(void *self, void *sel, void *ev) {
    (void)sel; (void)ev; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    return s ? smtc_mac_push_btn_cb(s, SMTC_BTN_PAUSE) : SMTC_MAC_CMD_FAILED;
}

static long smtc_imp_toggle(void *self, void *sel, void *ev) {
    (void)sel; (void)ev; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    if (!s) return SMTC_MAC_CMD_FAILED;
    pthread_mutex_lock(&s->mu);
    int32_t st = s->status;
    pthread_mutex_unlock(&s->mu);
    return smtc_mac_push_btn_cb(s, st == SMTC_STATUS_PLAYING ? SMTC_BTN_PAUSE : SMTC_BTN_PLAY);
}

static long smtc_imp_stop(void *self, void *sel, void *ev) {
    (void)sel; (void)ev; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    return s ? smtc_mac_push_btn_cb(s, SMTC_BTN_STOP) : SMTC_MAC_CMD_FAILED;
}

static long smtc_imp_next(void *self, void *sel, void *ev) {
    (void)sel; (void)ev; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    return s ? smtc_mac_push_btn_cb(s, SMTC_BTN_NEXT) : SMTC_MAC_CMD_FAILED;
}

static long smtc_imp_prev(void *self, void *sel, void *ev) {
    (void)sel; (void)ev; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    return s ? smtc_mac_push_btn_cb(s, SMTC_BTN_PREVIOUS) : SMTC_MAC_CMD_FAILED;
}

static long smtc_imp_ff(void *self, void *sel, void *ev) {
    (void)sel; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    if (!s) return SMTC_MAC_CMD_FAILED;
    if (ev) {
        unsigned long kind = ((unsigned long (*)(void *, void *))s->api.msg_send)(ev, s->api.sel_reg("type"));
        if (kind == 0UL) {
            smtc_ring_push_button(&s->ring, SMTC_BTN_FAST_FORWARD);
        }
    }
    smtc_mac_release(s);
    return SMTC_MAC_CMD_SUCCESS;
}

static long smtc_imp_rew(void *self, void *sel, void *ev) {
    (void)sel; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    if (!s) return SMTC_MAC_CMD_FAILED;
    if (ev) {
        unsigned long kind = ((unsigned long (*)(void *, void *))s->api.msg_send)(ev, s->api.sel_reg("type"));
        if (kind == 0UL) {
            smtc_ring_push_button(&s->ring, SMTC_BTN_REWIND);
        }
    }
    smtc_mac_release(s);
    return SMTC_MAC_CMD_SUCCESS;
}

static long smtc_imp_pos(void *self, void *sel, void *ev) {
    (void)sel; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    if (!s) return SMTC_MAC_CMD_FAILED;
    if (ev) {
        double sec = ((double (*)(void *, void *))s->api.msg_send)(ev, s->api.sel_reg("positionTime"));
        if (sec == sec && sec >= 0.0) {
            smtc_ring_push_seek(&s->ring, (uint64_t)(sec * 1000.0));
        }
    }
    smtc_mac_release(s);
    return SMTC_MAC_CMD_SUCCESS;
}

static long smtc_imp_rate(void *self, void *sel, void *ev) {
    (void)sel; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    if (!s) return SMTC_MAC_CMD_FAILED;
    if (ev) {
        float r = ((float (*)(void *, void *))s->api.msg_send)(ev, s->api.sel_reg("playbackRate"));
        if (r == r && r > 0.0f && r <= 64.0f) {
            smtc_ring_push_rate(&s->ring, (double)r);
        }
    }
    smtc_mac_release(s);
    return SMTC_MAC_CMD_SUCCESS;
}

static long smtc_imp_shuffle(void *self, void *sel, void *ev) {
    (void)sel; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    if (!s) return SMTC_MAC_CMD_FAILED;
    if (ev) {
        long st = ((long (*)(void *, void *))s->api.msg_send)(ev, s->api.sel_reg("shuffleType"));
        smtc_ring_push_shuffle(&s->ring, st != 0L ? 1u : 0u);
    }
    smtc_mac_release(s);
    return SMTC_MAC_CMD_SUCCESS;
}

static long smtc_imp_repeat(void *self, void *sel, void *ev) {
    (void)sel; uint32_t gen = 0u;
    SmtcMacSlot *s = smtc_mac_from_target(self, &gen);
    if (!s) return SMTC_MAC_CMD_FAILED;
    if (ev) {
        long rp = ((long (*)(void *, void *))s->api.msg_send)(ev, s->api.sel_reg("repeatType"));
        int32_t mapped = SMTC_REPEAT_OFF;
        if (rp == 1L) mapped = SMTC_REPEAT_TRACK;
        else if (rp == 2L) mapped = SMTC_REPEAT_LIST;
        smtc_ring_push_repeat(&s->ring, mapped);
    }
    smtc_mac_release(s);
    return SMTC_MAC_CMD_SUCCESS;
}

static int smtc_mac_ensure_target_class(const SmtcMacApi *api) {
    if (g_target_cls != NULL) {
        return 1;
    }
    void *ns_obj = api->get_class("NSObject");
    if (!ns_obj) return 0;

    void *cls = api->get_class("GooseSmtcMacTarget");
    if (!cls) {
        cls = api->alloc_class_pair(ns_obj, "GooseSmtcMacTarget", 0u);
        if (!cls) return 0;
// Quirk(objc-abi): match NSInteger return encoding between LP64 (q) and ILP32 (l) when
// registering MPRemoteCommandCenter target methods.
// Cost: mismatched ObjC type encodings break runtime dispatch or argument inspection.
#if defined(__LP64__)
#define SMTC_OBJC_CMD_TYPES "q@:@"
#else
#define SMTC_OBJC_CMD_TYPES "l@:@"
#endif

        (void)api->class_add_ivar(cls, "smtcHandle", sizeof(uint64_t), 3u, "Q");
        (void)api->class_add_method(cls, api->sel_reg("onPlay:"), (void (*)(void))smtc_imp_play, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onPause:"), (void (*)(void))smtc_imp_pause, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onToggle:"), (void (*)(void))smtc_imp_toggle, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onStop:"), (void (*)(void))smtc_imp_stop, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onNext:"), (void (*)(void))smtc_imp_next, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onPrev:"), (void (*)(void))smtc_imp_prev, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onFF:"), (void (*)(void))smtc_imp_ff, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onRew:"), (void (*)(void))smtc_imp_rew, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onPos:"), (void (*)(void))smtc_imp_pos, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onRate:"), (void (*)(void))smtc_imp_rate, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onShuffle:"), (void (*)(void))smtc_imp_shuffle, SMTC_OBJC_CMD_TYPES);
        (void)api->class_add_method(cls, api->sel_reg("onRepeat:"), (void (*)(void))smtc_imp_repeat, SMTC_OBJC_CMD_TYPES);
        api->reg_class_pair(cls);
    }
    void *ivar = api->class_get_ivar(cls, "smtcHandle");
    if (!ivar) return 0;
    g_handle_ivar  = api->ivar_get_offset(ivar);
    g_art_msg_send = api->msg_send;
    g_sel_retain   = api->sel_reg("retain");
    g_sel_release  = api->sel_reg("release");
    g_target_cls   = cls;
    return 1;
}

static void smtc_mac_commit_info(SmtcMacSlot *slot) {
    const SmtcMacApi *api = &slot->api;
    void *center = smtc_msg0(api, api->get_class("MPNowPlayingInfoCenter"), "defaultCenter");
    if (!center) return;
    void *copy = smtc_msg0(api, slot->now_playing_info, "copy");
    if (copy) {
        (void)smtc_msg1(api, center, "setNowPlayingInfo:", copy);
        smtc_msg_void0(api, copy, "release");
    }
}

static void smtc_mac_set_info_kv(const SmtcMacApi *api, void *dict, const char *sym, const char *fb, void *val) {
    void *key = smtc_mp_const(api, sym, fb);
    if (key) {
        if (val) {
            (void)smtc_msg2(api, dict, "setObject:forKey:", val, key);
        } else {
            (void)smtc_msg1(api, dict, "removeObjectForKey:", key);
        }
        smtc_msg_void0(api, key, "release");
    }
}

static void smtc_mac_bind_commands(SmtcMacSlot *slot, int bind) {
    static const char *const k_cmds[] = {
        "playCommand", "pauseCommand", "togglePlayPauseCommand", "stopCommand",
        "nextTrackCommand", "previousTrackCommand", "seekForwardCommand", "seekBackwardCommand",
        "changePlaybackPositionCommand", "changePlaybackRateCommand",
        "changeShuffleModeCommand", "changeRepeatModeCommand"
    };
    static const char *const k_sels[] = {
        "onPlay:", "onPause:", "onToggle:", "onStop:",
        "onNext:", "onPrev:", "onFF:", "onRew:",
        "onPos:", "onRate:", "onShuffle:", "onRepeat:"
    };
    const SmtcMacApi *api    = &slot->api;
    void             *center = smtc_msg0(api, api->get_class("MPRemoteCommandCenter"), "sharedCommandCenter");
    if (!center) return;

    for (size_t i = 0u; i < sizeof(k_cmds) / sizeof(k_cmds[0]); i++) {
        void *cmd = smtc_msg0(api, center, k_cmds[i]);
        if (!cmd) continue;
        if (bind) {
            smtc_msg_set_bool(api, cmd, "setEnabled:", 1);
            (void)smtc_msg2(api, cmd, "addTarget:action:", slot->target, api->sel_reg(k_sels[i]));
        } else {
            (void)smtc_msg1(api, cmd, "removeTarget:", slot->target);
        }
    }
    if (bind) {
        void *rate_cmd = smtc_msg0(api, center, "changePlaybackRateCommand");
        if (rate_cmd) {
            void *nums[5];
            nums[0] = smtc_nsnumber_double(api, 0.5);
            nums[1] = smtc_nsnumber_double(api, 1.0);
            nums[2] = smtc_nsnumber_double(api, 1.25);
            nums[3] = smtc_nsnumber_double(api, 1.5);
            nums[4] = smtc_nsnumber_double(api, 2.0);
            void *arr = ((void *(*)(void *, void *, void **, unsigned long))api->msg_send)(
                api->get_class("NSArray"), api->sel_reg("arrayWithObjects:count:"), nums, 5UL
            );
            if (arr) {
                (void)smtc_msg1(api, rate_cmd, "setSupportedPlaybackRates:", arr);
            }
        }
    }
}

int32_t smtc_bridge_is_supported(void) {
    SmtcMacApi probe;
    if (!smtc_mac_load(&probe)) return 0;
    smtc_mac_unload(&probe);
    return 1;
}

uint64_t smtc_bridge_open_with_hwnd(SmtcSliceRo app_id, uint64_t hwnd_ptr) {
    (void)app_id;
    (void)hwnd_ptr;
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

    SmtcMacSlot *slot = &g_slots[idx];
    memset(slot, 0, sizeof(*slot));
    if (!smtc_mac_load(&slot->api) || !smtc_mac_ensure_target_class(&slot->api)) {
        smtc_mac_unload(&slot->api);
        pthread_mutex_unlock(&g_table_mu);
        return 0u;
    }
    g_slot_gen[idx]  = gen;
    slot->active     = 1;
    slot->generation = gen;
    slot->status     = SMTC_STATUS_STOPPED;
    slot->media_type = SMTC_MEDIA_TYPE_MUSIC;
    slot->rate       = 1.0;
    smtc_ring_init(&slot->ring);
    pthread_mutex_init(&slot->mu, NULL);

    uint64_t handle = ((uint64_t)gen << 32) | (uint64_t)((uint32_t)idx + 1u);
    // Quirk(macos-autorelease): wrap Objective-C calls in a manual NSAutoreleasePool because
    // callers may run outside an AppKit event loop.
    // Cost: autoreleased NSString, NSNumber, and NSData objects leak on every metadata update.
    void    *pool   = smtc_msg0(&slot->api, slot->api.get_class("NSAutoreleasePool"), "new");
    slot->target    = smtc_msg0(&slot->api, g_target_cls, "new");
    slot->now_playing_info = smtc_msg0(&slot->api, slot->api.get_class("NSMutableDictionary"), "new");
    if (!slot->target || !slot->now_playing_info) {
        if (slot->target) smtc_msg_void0(&slot->api, slot->target, "release");
        if (slot->now_playing_info) smtc_msg_void0(&slot->api, slot->now_playing_info, "release");
        if (pool) smtc_msg_void0(&slot->api, pool, "drain");
        pthread_mutex_destroy(&slot->mu);
        smtc_mac_unload(&slot->api);
        memset(slot, 0, sizeof(*slot));
        pthread_mutex_unlock(&g_table_mu);
        return 0u;
    }
    memcpy((uint8_t *)slot->target + g_handle_ivar, &handle, sizeof(handle));
    smtc_store_u32_rel(&slot->live_gen, gen);
    smtc_mac_bind_commands(slot, 1);
    if (pool) smtc_msg_void0(&slot->api, pool, "drain");
    pthread_mutex_unlock(&g_table_mu);
    return handle;
}

void smtc_bridge_close(uint64_t handle) {
    uint32_t idx = 0u, gen = 0u;
    if (!smtc_mac_parse_handle(handle, &idx, &gen)) return;

    pthread_mutex_lock(&g_table_mu);
    SmtcMacSlot *slot = &g_slots[idx];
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
    pthread_mutex_unlock(&g_table_mu);

    const SmtcMacApi *api  = &slot->api;
    void             *pool = smtc_msg0(api, api->get_class("NSAutoreleasePool"), "new");
    smtc_mac_bind_commands(slot, 0);
    void *center = smtc_msg0(api, api->get_class("MPNowPlayingInfoCenter"), "defaultCenter");
    if (center) {
        (void)smtc_msg1(api, center, "setNowPlayingInfo:", NULL);
        smtc_msg_set_ulong(api, center, "setPlaybackState:", SMTC_MAC_STATUS_STOPPED);
    }
    if (slot->artwork)          smtc_msg_void0(api, slot->artwork, "release");
    if (slot->now_playing_info) smtc_msg_void0(api, slot->now_playing_info, "release");
    if (slot->target)           smtc_msg_void0(api, slot->target, "release");
    if (pool)                   smtc_msg_void0(api, pool, "drain");

    pthread_mutex_lock(&g_table_mu);
    uint32_t next_gen = g_slot_gen[idx] + 1u;
    if (next_gen == 0u) next_gen = 1u;
    g_slot_gen[idx] = next_gen;
    pthread_mutex_destroy(&slot->mu);
    smtc_mac_unload(&slot->api);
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
    if (!smtc_mac_parse_handle(handle, &idx, &gen)) return 0;
    SmtcMacSlot *slot = &g_slots[idx];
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
    SmtcMacSlot *slot = smtc_mac_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    slot->status = status;
    const SmtcMacApi *api  = &slot->api;
    void             *pool = smtc_msg0(api, api->get_class("NSAutoreleasePool"), "new");
    void             *ctr  = smtc_msg0(api, api->get_class("MPNowPlayingInfoCenter"), "defaultCenter");
    unsigned long     st   = SMTC_MAC_STATUS_STOPPED;
    if (status == SMTC_STATUS_PLAYING)     st = SMTC_MAC_STATUS_PLAYING;
    else if (status == SMTC_STATUS_PAUSED) st = SMTC_MAC_STATUS_PAUSED;
    else if (status == SMTC_STATUS_CLOSED) st = SMTC_MAC_STATUS_UNKNOWN;
    if (ctr) smtc_msg_set_ulong(api, ctr, "setPlaybackState:", st);
    double eff_rate = (status == SMTC_STATUS_PLAYING) ? slot->rate : 0.0;
    smtc_mac_set_info_kv(api, slot->now_playing_info, "MPNowPlayingInfoPropertyPlaybackRate",
                         "MPNowPlayingInfoPropertyPlaybackRate", smtc_nsnumber_double(api, eff_rate));
    smtc_mac_commit_info(slot);
    if (pool) smtc_msg_void0(api, pool, "drain");
    pthread_mutex_unlock(&slot->mu);
    smtc_mac_release(slot);
    return 1;
}

int32_t smtc_bridge_set_metadata(uint64_t handle, SmtcSliceRo title, SmtcSliceRo artist, SmtcSliceRo album) {
    if (title.len < 0 || artist.len < 0 || album.len < 0 ||
        (title.len > 0 && !title.data) || (artist.len > 0 && !artist.data) || (album.len > 0 && !album.data)) {
        return 0;
    }
    uint32_t gen = 0u;
    SmtcMacSlot *slot = smtc_mac_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    const SmtcMacApi *api  = &slot->api;
    void             *pool = smtc_msg0(api, api->get_class("NSAutoreleasePool"), "new");
    void *t = smtc_nsstring_from_slice(api, title);
    void *a = smtc_nsstring_from_slice(api, artist);
    void *b = smtc_nsstring_from_slice(api, album);
    smtc_mac_set_info_kv(api, slot->now_playing_info, "MPMediaItemPropertyTitle", "title", t);
    smtc_mac_set_info_kv(api, slot->now_playing_info, "MPMediaItemPropertyArtist", "artist", a);
    smtc_mac_set_info_kv(api, slot->now_playing_info, "MPMediaItemPropertyAlbumTitle", "albumTitle", b);
    if (title.len > 0 && t)  smtc_msg_void0(api, t, "release");
    if (artist.len > 0 && a) smtc_msg_void0(api, a, "release");
    if (album.len > 0 && b)  smtc_msg_void0(api, b, "release");
    smtc_mac_commit_info(slot);
    if (pool) smtc_msg_void0(api, pool, "drain");
    pthread_mutex_unlock(&slot->mu);
    smtc_mac_release(slot);
    return 1;
}

int32_t smtc_bridge_set_media_type(uint64_t handle, int32_t media_type) {
    if (media_type < SMTC_MEDIA_TYPE_UNKNOWN || media_type > SMTC_MEDIA_TYPE_IMAGE) return 0;
    uint32_t gen = 0u;
    SmtcMacSlot *slot = smtc_mac_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    slot->media_type = media_type;
    const SmtcMacApi *api  = &slot->api;
    void             *pool = smtc_msg0(api, api->get_class("NSAutoreleasePool"), "new");
    unsigned long     mt   = (media_type == SMTC_MEDIA_TYPE_VIDEO) ? 2UL :
                             (media_type == SMTC_MEDIA_TYPE_MUSIC ? 1UL : 0UL);
    smtc_mac_set_info_kv(api, slot->now_playing_info, "MPNowPlayingInfoPropertyMediaType",
                         "MPNowPlayingInfoPropertyMediaType", smtc_nsnumber_ulong(api, mt));
    smtc_mac_commit_info(slot);
    if (pool) smtc_msg_void0(api, pool, "drain");
    pthread_mutex_unlock(&slot->mu);
    smtc_mac_release(slot);
    return 1;
}

int32_t smtc_bridge_set_timeline(uint64_t handle, uint64_t pos_ms, uint64_t dur_ms, uint64_t min_seek_ms, uint64_t max_seek_ms) {
    if ((min_seek_ms > 0u && max_seek_ms == 0u) ||
        (max_seek_ms > 0u && min_seek_ms > max_seek_ms) ||
        (dur_ms > 0u && max_seek_ms > dur_ms)) return 0;
    uint32_t gen = 0u;
    SmtcMacSlot *slot = smtc_mac_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    slot->pos_ms = (dur_ms > 0u && pos_ms > dur_ms) ? dur_ms : pos_ms;
    slot->dur_ms = dur_ms;
    const SmtcMacApi *api  = &slot->api;
    void             *pool = smtc_msg0(api, api->get_class("NSAutoreleasePool"), "new");
    smtc_mac_set_info_kv(api, slot->now_playing_info, "MPNowPlayingInfoPropertyElapsedPlaybackTime",
                         "MPNowPlayingInfoPropertyElapsedPlaybackTime",
                         smtc_nsnumber_double(api, (double)slot->pos_ms / 1000.0));
    smtc_mac_set_info_kv(api, slot->now_playing_info, "MPMediaItemPropertyPlaybackDuration",
                         "playbackDuration", smtc_nsnumber_double(api, (double)dur_ms / 1000.0));
    smtc_mac_commit_info(slot);
    if (pool) smtc_msg_void0(api, pool, "drain");
    pthread_mutex_unlock(&slot->mu);
    smtc_mac_release(slot);
    return 1;
}

int32_t smtc_bridge_set_shuffle(uint64_t handle, int32_t enabled) {
    uint32_t gen = 0u;
    SmtcMacSlot *slot = smtc_mac_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    const SmtcMacApi *api  = &slot->api;
    void             *pool = smtc_msg0(api, api->get_class("NSAutoreleasePool"), "new");
    void             *ctr  = smtc_msg0(api, api->get_class("MPRemoteCommandCenter"), "sharedCommandCenter");
    void             *cmd  = ctr ? smtc_msg0(api, ctr, "changeShuffleModeCommand") : NULL;
    if (cmd) smtc_msg_set_long(api, cmd, "setCurrentShuffleType:", enabled ? 1L : 0L);
    if (pool) smtc_msg_void0(api, pool, "drain");
    pthread_mutex_unlock(&slot->mu);
    smtc_mac_release(slot);
    return 1;
}

int32_t smtc_bridge_set_repeat(uint64_t handle, int32_t mode) {
    if (mode < SMTC_REPEAT_OFF || mode > SMTC_REPEAT_LIST) return 0;
    uint32_t gen = 0u;
    SmtcMacSlot *slot = smtc_mac_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    const SmtcMacApi *api  = &slot->api;
    void             *pool = smtc_msg0(api, api->get_class("NSAutoreleasePool"), "new");
    void             *ctr  = smtc_msg0(api, api->get_class("MPRemoteCommandCenter"), "sharedCommandCenter");
    void             *cmd  = ctr ? smtc_msg0(api, ctr, "changeRepeatModeCommand") : NULL;
    if (cmd) smtc_msg_set_long(api, cmd, "setCurrentRepeatType:", (long)mode);
    if (pool) smtc_msg_void0(api, pool, "drain");
    pthread_mutex_unlock(&slot->mu);
    smtc_mac_release(slot);
    return 1;
}

int32_t smtc_bridge_set_rate(uint64_t handle, double rate) {
    if (!(rate == rate && rate > 0.0 && rate <= 64.0)) return 0;
    uint32_t gen = 0u;
    SmtcMacSlot *slot = smtc_mac_acquire(handle, &gen);
    if (!slot) return 0;
    pthread_mutex_lock(&slot->mu);
    slot->rate = rate;
    const SmtcMacApi *api  = &slot->api;
    void             *pool = smtc_msg0(api, api->get_class("NSAutoreleasePool"), "new");
    smtc_mac_set_info_kv(api, slot->now_playing_info, "MPNowPlayingInfoPropertyDefaultPlaybackRate",
                         "MPNowPlayingInfoPropertyDefaultPlaybackRate", smtc_nsnumber_double(api, rate));
    if (slot->status == SMTC_STATUS_PLAYING) {
        smtc_mac_set_info_kv(api, slot->now_playing_info, "MPNowPlayingInfoPropertyPlaybackRate",
                             "MPNowPlayingInfoPropertyPlaybackRate", smtc_nsnumber_double(api, rate));
    }
    smtc_mac_commit_info(slot);
    if (pool) smtc_msg_void0(api, pool, "drain");
    pthread_mutex_unlock(&slot->mu);
    smtc_mac_release(slot);
    return 1;
}

int32_t smtc_bridge_set_thumbnail(uint64_t handle, SmtcSliceRo img) {
    if (img.len < 0 || (uint64_t)img.len > SMTC_MAX_THUMB_BYTES || (img.len > 0 && !img.data)) return 0;
    uint32_t gen = 0u;
    SmtcMacSlot *slot = smtc_mac_acquire(handle, &gen);
    if (!slot) return 0;

    int ok = 0;
    pthread_mutex_lock(&slot->mu);
    const SmtcMacApi *api  = &slot->api;
    void             *pool = smtc_msg0(api, api->get_class("NSAutoreleasePool"), "new");
    if (img.len == 0) {
        if (slot->artwork) {
            smtc_msg_void0(api, slot->artwork, "release");
            slot->artwork = NULL;
        }
        smtc_mac_set_info_kv(api, slot->now_playing_info, "MPMediaItemPropertyArtwork", "artwork", NULL);
        smtc_mac_commit_info(slot);
        ok = 1;
    } else {
        void *ns_data = ((void *(*)(void *, void *, const void *, unsigned long))api->msg_send)(
            api->get_class("NSData"), api->sel_reg("dataWithBytes:length:"), img.data, (unsigned long)img.len
        );
        void *ns_img = ns_data ? smtc_msg1(api, smtc_msg0(api, api->get_class("NSImage"), "alloc"),
                                           "initWithData:", ns_data) : NULL;
        if (ns_img) {
            SmtcCGSize sz = ((SmtcCGSize (*)(void *, void *))api->msg_send)(ns_img, api->sel_reg("size"));
            // Defense(artwork-bounds): reject decoded NSImage objects with non-positive width
            // or height before allocating MPMediaItemArtwork.
            // Cost: invalid or zero-size image data can raise ObjC exceptions in MediaPlayer.
            if (sz.width > 0.0 && sz.height > 0.0) {
                void *art_cls = api->get_class("MPMediaItemArtwork");
                void *art     = NULL;
                void *alloc   = smtc_msg0(api, art_cls, "alloc");
                uint8_t has_modern = ((uint8_t (*)(void *, void *, void *))api->msg_send)(
                    alloc, api->sel_reg("respondsToSelector:"), api->sel_reg("initWithBoundsSize:requestHandler:")
                );
                if (has_modern && api->stack_block_isa && api->block_copy && api->block_release) {
                    SmtcArtBlock stk;
                    stk.isa        = api->stack_block_isa;
                    stk.flags      = 1 << 25;
                    stk.reserved   = 0;
                    stk.invoke     = smtc_art_block_invoke;
                    stk.descriptor = &g_art_block_desc;
                    stk.image      = ns_img;
                    void *heap_blk = api->block_copy(&stk);
                    if (heap_blk) {
                        art = ((void *(*)(void *, void *, SmtcCGSize, void *))api->msg_send)(
                            alloc, api->sel_reg("initWithBoundsSize:requestHandler:"), sz, heap_blk
                        );
                        api->block_release(heap_blk);
                    } else {
                        art = smtc_msg1(api, alloc, "initWithImage:", ns_img);
                    }
                } else {
                    art = smtc_msg1(api, alloc, "initWithImage:", ns_img);
                }
                if (art) {
                    if (slot->artwork) smtc_msg_void0(api, slot->artwork, "release");
                    slot->artwork = art;
                    smtc_mac_set_info_kv(api, slot->now_playing_info, "MPMediaItemPropertyArtwork", "artwork", art);
                    smtc_mac_commit_info(slot);
                    ok = 1;
                }
            }
            smtc_msg_void0(api, ns_img, "release");
        }
    }
    if (pool) smtc_msg_void0(api, pool, "drain");
    pthread_mutex_unlock(&slot->mu);
    smtc_mac_release(slot);
    return ok;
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
