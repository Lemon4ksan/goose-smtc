// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// === session step transition ===
// SessionState& + SessionInput -> out_fx: SessionEffect[:] (returns effect count)
//
// Invariant checks enforced inside step:
//   dirty_mask    := bits modified and not yet acknowledged by matching live_gen
//   inflight_mask := subset of dirty_mask currently dispatched in CommitDirty
//   requeue_mask  := subset of inflight_mask overwritten before its ack arrived
//   live_gen      != 0 iff phase is Opening or Live
//   closing_gen   != 0 iff phase is Closing

namespace smtc_session;

import .ir;

fn emit_fx(out_fx: SessionEffect[:], count: i64, fx: SessionEffect) -> i64 {
    if count >= 0 && count < out_fx.len {
        out_fx[count] = fx;
        return count + 1;
    }
    return count;
}

// Invariant(file:session/ir.goose): generation zero is reserved as the fenced/inactive sentinel
// across handles and callbacks. Cost: wrapping into 0 would let stale or zeroed envelopes pass.
fn alloc_gen(st: SessionState&) -> u32 {
    var gen = st.next_gen + 1;
    if gen == 0 {
        gen = 1;
    }
    st.next_gen = gen;
    return gen;
}

fn reset_payload_fields(st: SessionState&) {
    st.dirty_mask = 0;
    st.inflight_mask = 0;
    st.requeue_mask = 0;
    st.has_event_seq = false;
    st.last_event_seq = 0;
    st.status = PlaybackStatus.Closed;
    st.media_type = MediaKind.Music;
    st.title = Span { .. };
    st.artist = Span { .. };
    st.album = Span { .. };
    st.pos_ms = 0;
    st.dur_ms = 0;
    st.min_seek_ms = 0;
    st.max_seek_ms = 0;
    st.shuffle = false;
    st.repeat = RepeatMode.Off;
    st.rate = 1.0;
    st.thumb = Span { .. };
}

fn mark_dirty(st: SessionState&, bit: u16) {
    // Defense(coalescing): if a property is overwritten while its previous snapshot is in
    // flight, record requeue_mask so the older ack cannot clear the newer dirty bit.
    // Cost: stale ack silently drops the second update and leaves OS state behind.
    if (st.inflight_mask & bit) != 0 {
        st.requeue_mask = st.requeue_mask | bit;
    }
    st.dirty_mask = st.dirty_mask | bit;
}

fn begin_open(st: SessionState&, app_id: Span, hwnd_ptr: u64, out_fx: SessionEffect[:], n: i64) -> i64 {
    reset_payload_fields(st);
    let gen = alloc_gen(st);
    st.phase = SessionPhase.Opening;
    st.live_gen = gen;
    st.closing_gen = 0;
    st.has_pending_open = false;
    st.pending_app_id = Span { .. };
    st.pending_hwnd_ptr = 0;
    return emit_fx(out_fx, n, SessionEffect.OpenBridge { gen: gen, app_id: app_id, hwnd_ptr: hwnd_ptr });
}

fn begin_close(st: SessionState&, out_fx: SessionEffect[:], n: i64) -> i64 {
    let old_gen = st.live_gen;
    // Invariant(file:session/ir.goose): zero live_gen immediately upon entering Closing so callbacks
    // racing against bridge shutdown fail the gen check before teardown finishes.
    // Cost: late OS callbacks could reach application state after close was requested.
    st.phase = SessionPhase.Closing;
    st.closing_gen = old_gen;
    st.live_gen = 0;
    st.dirty_mask = 0;
    st.inflight_mask = 0;
    st.requeue_mask = 0;
    return emit_fx(out_fx, n, SessionEffect.CloseBridge { gen: old_gen });
}

fn handle_open_cmd(st: SessionState&, app_id: Span, hwnd_ptr: u64, out_fx: SessionEffect[:]) -> i64 {
    return match st.phase {
        Closed => begin_open(st, app_id, hwnd_ptr, out_fx, 0),
        Opening => {
            st.has_pending_open = true;
            st.pending_app_id = app_id;
            st.pending_hwnd_ptr = hwnd_ptr;
            begin_close(st, out_fx, 0)
        },
        Live => {
            st.has_pending_open = true;
            st.pending_app_id = app_id;
            st.pending_hwnd_ptr = hwnd_ptr;
            begin_close(st, out_fx, 0)
        },
        Closing => {
            st.has_pending_open = true;
            st.pending_app_id = app_id;
            st.pending_hwnd_ptr = hwnd_ptr;
            0
        },
    };
}

fn handle_close_cmd(st: SessionState&, out_fx: SessionEffect[:]) -> i64 {
    st.has_pending_open = false;
    st.pending_app_id = Span { .. };
    st.pending_hwnd_ptr = 0;
    return match st.phase {
        Closed => 0,
        Opening => begin_close(st, out_fx, 0),
        Live => begin_close(st, out_fx, 0),
        Closing => 0,
    };
}

fn reject_non_live(phase: SessionPhase, out_fx: SessionEffect[:]) -> i64 {
    let reason = match phase {
        Closed => RejectReason.SessionClosed,
        Opening => RejectReason.SessionNotLive,
        Closing => RejectReason.SessionClosing,
        Live => RejectReason.InvalidCommand,
    };
    return emit_fx(out_fx, 0, SessionEffect.Reject { reason: reason });
}

fn handle_live_cmd(st: SessionState&, cmd: SessionCmd, out_fx: SessionEffect[:]) -> i64 {
    return match cmd {
        Open p => handle_open_cmd(st, p.app_id, p.hwnd_ptr, out_fx),
        Close => handle_close_cmd(st, out_fx),
        SetStatus p => {
            st.status = p.status;
            mark_dirty(st, DIRTY_STATUS);
            0
        },
        SetMediaType p => {
            st.media_type = p.kind;
            mark_dirty(st, DIRTY_MEDIA_TYPE);
            0
        },
        SetMetadata p => {
            st.title = p.title;
            st.artist = p.artist;
            st.album = p.album;
            mark_dirty(st, DIRTY_META);
            0
        },
        SetTimeline p => {
            let eff_pos, eff_max, ok = validate_timeline(p.pos_ms, p.dur_ms, p.min_seek_ms, p.max_seek_ms);
            guard ok else {
                return emit_fx(out_fx, 0, SessionEffect.Reject { reason: RejectReason.InvalidTimeline });
            }
            st.pos_ms = eff_pos;
            st.dur_ms = p.dur_ms;
            st.min_seek_ms = p.min_seek_ms;
            st.max_seek_ms = eff_max;
            mark_dirty(st, DIRTY_TIMELINE);
            0
        },
        SetShuffle p => {
            st.shuffle = p.enabled;
            mark_dirty(st, DIRTY_SHUFFLE);
            0
        },
        SetRepeat p => {
            st.repeat = p.mode;
            mark_dirty(st, DIRTY_REPEAT);
            0
        },
        SetRate p => {
            guard is_valid_rate(p.rate) else {
                return emit_fx(out_fx, 0, SessionEffect.Reject { reason: RejectReason.InvalidRate });
            }
            st.rate = p.rate;
            mark_dirty(st, DIRTY_RATE);
            0
        },
        SetThumbnail p => {
            guard p.img.len <= MAX_THUMB_BYTES else {
                return emit_fx(out_fx, 0, SessionEffect.Reject { reason: RejectReason.ThumbnailTooLarge });
            }
            st.thumb = p.img;
            mark_dirty(st, DIRTY_THUMB);
            0
        },
    };
}

fn handle_app_cmd(st: SessionState&, cmd: SessionCmd, out_fx: SessionEffect[:]) -> i64 {
    if st.phase == SessionPhase.Live {
        return handle_live_cmd(st, cmd, out_fx);
    }
    return match cmd {
        Open p => handle_open_cmd(st, p.app_id, p.hwnd_ptr, out_fx),
        Close => handle_close_cmd(st, out_fx),
        _ => reject_non_live(st.phase, out_fx),
    };
}

fn handle_flush(st: SessionState&, out_fx: SessionEffect[:]) -> i64 {
    guard st.phase == SessionPhase.Live else {
        return 0;
    }
    guard st.inflight_mask == 0 && st.dirty_mask != 0 else {
        return 0;
    }
    st.inflight_mask = st.dirty_mask & DIRTY_ALL;
    st.requeue_mask = 0;
    return emit_fx(out_fx, 0, SessionEffect.CommitDirty { gen: st.live_gen, mask: st.inflight_mask });
}

fn handle_os_callback(st: SessionState&, env: SessionEventEnvelope, out_fx: SessionEffect[:]) -> i64 {
    // Defense(gen-fence): reject callbacks arriving while non-live, with gen 0, or stamped for
    // an older session generation. Cost: cross-session button or seek events leak into active media.
    if st.phase != SessionPhase.Live || env.gen == 0 || env.gen != st.live_gen {
        return emit_fx(out_fx, 0, SessionEffect.DropStale { event_gen: env.gen, live_gen: st.live_gen });
    }
    if st.has_event_seq && env.seq <= st.last_event_seq {
        return emit_fx(out_fx, 0, SessionEffect.Reject { reason: RejectReason.DuplicateSeq });
    }
    match env.ev {
        SetRate p => {
            guard is_valid_rate(p.rate) else {
                st.has_event_seq = true;
                st.last_event_seq = env.seq;
                return emit_fx(out_fx, 0, SessionEffect.Reject { reason: RejectReason.InvalidRate });
            }
        },
        _ => {},
    }
    st.has_event_seq = true;
    st.last_event_seq = env.seq;
    return emit_fx(out_fx, 0, SessionEffect.EmitUserEvent { ev: env.ev });
}

fn handle_bridge_ack(st: SessionState&, gen: u32, mask: u16, ok: bool, out_fx: SessionEffect[:]) -> i64 {
    if st.phase == SessionPhase.Opening {
        if gen == 0 || gen != st.live_gen {
            return emit_fx(out_fx, 0, SessionEffect.DropStale { event_gen: gen, live_gen: st.live_gen });
        }
        if mask != 0 {
            return emit_fx(out_fx, 0, SessionEffect.Reject { reason: RejectReason.UnexpectedAck });
        }
        if ok {
            st.phase = SessionPhase.Live;
            st.status = PlaybackStatus.Stopped;
            return 0;
        }
        st.phase = SessionPhase.Closed;
        st.live_gen = 0;
        reset_payload_fields(st);
        return emit_fx(out_fx, 0, SessionEffect.Reject { reason: RejectReason.BridgeOpenFailed });
    }
    if st.phase != SessionPhase.Live || gen == 0 || gen != st.live_gen {
        return emit_fx(out_fx, 0, SessionEffect.DropStale { event_gen: gen, live_gen: st.live_gen });
    }
    let acked = mask & st.inflight_mask;
    if acked == 0 {
        return emit_fx(out_fx, 0, SessionEffect.Reject { reason: RejectReason.UnexpectedAck });
    }
    st.inflight_mask = st.inflight_mask & ~acked;
    if ok {
        let clearable = acked & ~st.requeue_mask;
        st.dirty_mask = st.dirty_mask & ~clearable;
    }
    st.requeue_mask = st.requeue_mask & ~acked;
    // Emit follow-up batch immediately only after a clean ack once the current batch drains.
    if ok && st.inflight_mask == 0 && st.dirty_mask != 0 {
        st.inflight_mask = st.dirty_mask & DIRTY_ALL;
        st.requeue_mask = 0;
        return emit_fx(out_fx, 0, SessionEffect.CommitDirty { gen: st.live_gen, mask: st.inflight_mask });
    }
    return 0;
}

fn handle_teardown(st: SessionState&, gen: u32, out_fx: SessionEffect[:]) -> i64 {
    if st.phase != SessionPhase.Closing || gen == 0 || gen != st.closing_gen {
        return emit_fx(out_fx, 0, SessionEffect.DropStale { event_gen: gen, live_gen: st.live_gen });
    }
    st.closing_gen = 0;
    if st.has_pending_open {
        let app_id = st.pending_app_id;
        let hwnd = st.pending_hwnd_ptr;
        return begin_open(st, app_id, hwnd, out_fx, 0);
    }
    reset_payload_fields(st);
    st.phase = SessionPhase.Closed;
    return 0;
}

// Pure transition function: performs zero OS calls, touches zero globals, and allocates zero heap.
fn step(st: SessionState&, input: SessionInput, out_fx: SessionEffect[:]) -> i64 {
    return match input {
        AppCmd p => handle_app_cmd(st, p.cmd, out_fx),
        Flush => handle_flush(st, out_fx),
        OsCallback p => handle_os_callback(st, p.env, out_fx),
        BridgeAck p => handle_bridge_ack(st, p.gen, p.mask, p.ok, out_fx),
        TeardownComplete p => handle_teardown(st, p.gen, out_fx),
    };
}
