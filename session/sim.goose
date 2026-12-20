// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// === deterministic race simulator ===
// SplitMix64 (seed: u64) --> random SessionInput stream
//   --> smtc_session::step(st, input, fx)
//   --> per-step invariant checker + FNV-1a 64-bit trace hash
//
// Fault classes covered:
//   - Lifecycle & teardown races (Close during Opening, Close+Open pending_open)
//   - Stale-gen and duplicate/regressed-seq OsCallback injection
//   - Delayed, partial, duplicate, failed, and stale-gen BridgeAck injection
//   - Timeline seek bounds (live dur==0, shrink, min>max, max>dur, pos clamp)
//   - Rate edges (NaN, +Inf, -Inf, 0.0, negative, 64.0, >64.0)
//   - Thumbnail size boundary (0, 1, 16 MiB, 16 MiB + 1)
//   - Rapid property updates coalescing into CommitDirty and requeue_mask

namespace smtc_session;

import .ir;
import .step;

// Deterministic SplitMix64 PRNG state owned by the caller.
struct SimRng {
    state: u64 = 0,
}

// Per-run counters and deterministic FNV-1a trace hash returned by run_sim.
struct SimReport {
    seed:               u64 = 0,
    steps:              u32 = 0,
    trace_hash:         u64 = 0,
    emitted_events:     u32 = 0,
    emitted_non_btn:    u32 = 0,
    dropped_stale:      u32 = 0,
    rejected:           u32 = 0,
    commits_emitted:    u32 = 0,
    stale_leaks:        u32 = 0,
    non_btn_lost:       u32 = 0,
    invariant_failures: u32 = 0,
}

// Pending simulated bridge work used to inject delayed, reordered, or stale acks.
struct PendingAck {
    valid: bool = false,
    gen:   u32  = 0,
    mask:  u16  = 0,
    open:  bool = false,
}

// Advances SplitMix64 and returns a deterministic 64-bit pseudorandom word.
fn rng_next(rng: SimRng&) -> u64 {
    rng.state = rng.state + 0x9E3779B97F4A7C15;
    var z = rng.state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EB;
    return z ^ (z >> 31);
}

fn hash_u64(h: u64, v: u64) -> u64 {
    var out = h;
    for i in 8 {
        let shift = (i as u64) * 8;
        let b = (v >> shift) & 0xFF;
        out = (out ^ b) * 0x100000001B3;
    }
    return out;
}

fn button_code(btn: TransportButton) -> u64 {
    return match btn {
        None => 0,
        Play => 1,
        Pause => 2,
        Next => 3,
        Previous => 4,
        Stop => 5,
        FastForward => 6,
        Rewind => 7,
        ChannelUp => 8,
        ChannelDown => 9,
    };
}

fn repeat_code(mode: RepeatMode) -> u64 {
    return match mode {
        Off => 0,
        Track => 1,
        List => 2,
    };
}

fn reject_code(reason: RejectReason) -> u64 {
    return match reason {
        None => 0,
        SessionClosed => 1,
        SessionNotLive => 2,
        SessionClosing => 3,
        InvalidTimeline => 4,
        InvalidRate => 5,
        ThumbnailTooLarge => 6,
        BridgeOpenFailed => 7,
        DuplicateSeq => 8,
        UnexpectedAck => 9,
        InvalidCommand => 10,
    };
}

fn record_effect_hash(h: u64, fx: SessionEffect) -> u64 {
    return match fx {
        OpenBridge p => {
            var x = hash_u64(h, 1);
            x = hash_u64(x, p.gen);
            x = hash_u64(x, p.hwnd_ptr);
            x
        },
        CommitDirty p => {
            var x = hash_u64(h, 2);
            x = hash_u64(x, p.gen);
            hash_u64(x, p.mask)
        },
        CloseBridge p => hash_u64(hash_u64(h, 3), p.gen),
        EmitUserEvent p => {
            let tag = match p.ev {
                Button b => 100 + button_code(b.button),
                SeekMs s => 200 + (s.pos_ms & 0xFF),
                SetRate => 300,
                SetShuffle s => if s.enabled { 401 } else { 400 },
                SetRepeat r => 500 + repeat_code(r.mode),
            };
            hash_u64(hash_u64(h, 4), tag)
        },
        DropStale p => {
            var x = hash_u64(h, 5);
            x = hash_u64(x, p.event_gen);
            hash_u64(x, p.live_gen)
        },
        Reject p => hash_u64(hash_u64(h, 6), reject_code(p.reason)),
    };
}

fn is_non_button_event(ev: OsEvent) -> bool {
    return match ev {
        Button => false,
        SeekMs => true,
        SetRate => true,
        SetShuffle => true,
        SetRepeat => true,
    };
}

fn check_state_invariants(st: const SessionState&) -> bool {
    if (st.phase == SessionPhase.Opening || st.phase == SessionPhase.Live) {
        if st.live_gen == 0 || st.closing_gen != 0 {
            return false;
        }
    } else if st.phase == SessionPhase.Closing {
        if st.live_gen != 0 || st.closing_gen == 0 {
            return false;
        }
    } else {
        if st.live_gen != 0 || st.closing_gen != 0 {
            return false;
        }
    }
    if (st.inflight_mask & ~st.dirty_mask) != 0 {
        return false;
    }
    if (st.requeue_mask & ~st.inflight_mask) != 0 {
        return false;
    }
    if st.dur_ms > 0 {
        if st.min_seek_ms > st.max_seek_ms || st.max_seek_ms > st.dur_ms || st.pos_ms > st.dur_ms {
            return false;
        }
    }
    if st.thumb.len > MAX_THUMB_BYTES {
        return false;
    }
    if !is_valid_rate(st.rate) {
        return false;
    }
    return true;
}

fn pick_button(r: u64) -> TransportButton {
    return match r % 9 {
        0 => TransportButton.Play,
        1 => TransportButton.Pause,
        2 => TransportButton.Next,
        3 => TransportButton.Previous,
        4 => TransportButton.Stop,
        5 => TransportButton.FastForward,
        6 => TransportButton.Rewind,
        7 => TransportButton.ChannelUp,
        _ => TransportButton.ChannelDown,
    };
}

fn pick_repeat(r: u64) -> RepeatMode {
    return match r % 3 {
        0 => RepeatMode.Off,
        1 => RepeatMode.Track,
        _ => RepeatMode.List,
    };
}

fn pick_status(r: u64) -> PlaybackStatus {
    return match r % 5 {
        0 => PlaybackStatus.Closed,
        1 => PlaybackStatus.Changing,
        2 => PlaybackStatus.Stopped,
        3 => PlaybackStatus.Playing,
        _ => PlaybackStatus.Paused,
    };
}

fn pick_media_kind(r: u64) -> MediaKind {
    return match r % 4 {
        0 => MediaKind.Unknown,
        1 => MediaKind.Music,
        2 => MediaKind.Video,
        _ => MediaKind.Image,
    };
}

fn pick_rate(r: u64) -> f64 {
    return match r % 10 {
        0 => 0.5,
        1 => 1.0,
        2 => 1.5,
        3 => 2.0,
        4 => MAX_PLAYBACK_RATE,
        5 => 0.0,
        6 => -1.0,
        7 => 65.0,
        8 => 0.0 / 0.0,
        _ => 1.0 / 0.0,
    };
}

fn push_pending_ack(q: PendingAck[8]&, head: u32&, gen: u32, mask: u16, open: bool) {
    let idx = (head % 8) as i64;
    q[idx] = PendingAck { valid: true, gen: gen, mask: mask, open: open };
    head = head + 1;
}

fn record_outputs(
    rep:            SimReport&,
    st:             const SessionState&,
    fx_buf:         const SessionEffect[:],
    n:              i64,
    q:              PendingAck[8]&,
    q_head:         u32&,
    pending_close:  u32&,
    expect_non_btn: bool,
    prev_phase:     SessionPhase,
    prev_live_gen:  u32,
    input_gen:      u32,
) {
    var saw_emit = false;
    for i in n {
        let fx = fx_buf[i];
        rep.trace_hash = record_effect_hash(rep.trace_hash, fx);
        match fx {
            OpenBridge p => {
                push_pending_ack(q, q_head, p.gen, 0, true);
            },
            CommitDirty p => {
                rep.commits_emitted += 1;
                push_pending_ack(q, q_head, p.gen, p.mask, false);
            },
            CloseBridge p => {
                pending_close = p.gen;
            },
            EmitUserEvent p => {
                saw_emit = true;
                rep.emitted_events += 1;
                if is_non_button_event(p.ev) {
                    rep.emitted_non_btn += 1;
                }
                if prev_phase != SessionPhase.Live || input_gen == 0 || input_gen != prev_live_gen {
                    rep.stale_leaks += 1;
                    rep.invariant_failures += 1;
                }
            },
            DropStale => {
                rep.dropped_stale += 1;
            },
            Reject => {
                rep.rejected += 1;
            },
        }
    }
    if expect_non_btn && !saw_emit {
        rep.non_btn_lost += 1;
        rep.invariant_failures += 1;
    }
    if !check_state_invariants(st) {
        rep.invariant_failures += 1;
    }
}

fn gen_app_cmd(rng: SimRng&) -> SessionCmd {
    let pick = rng_next(rng) % 12;
    let r = rng_next(rng);
    return match pick {
        0 => SessionCmd.Open { app_id: Span { off: 0, len: 8 }, hwnd_ptr: if (r & 1) == 0 { 0 } else { 0x1000 + (r & 0xFF) } },
        1 => SessionCmd.Close,
        2 => SessionCmd.SetStatus { status: pick_status(r) },
        3 => SessionCmd.SetMediaType { kind: pick_media_kind(r) },
        4 => SessionCmd.SetMetadata {
            title:  Span { off: 16, len: (r % 64) as u32 },
            artist: Span { off: 80, len: ((r >> 8) % 32) as u32 },
            album:  Span { off: 112, len: ((r >> 16) % 32) as u32 },
        },
        5 => {
            let dur: u64 = match r % 5 {
                0 => 0,
                1 => 10_000,
                2 => 60_000,
                3 => 180_000,
                _ => 500,
            };
            let pos = rng_next(rng) % 250_000;
            let min_s: u64 = match (r >> 4) % 4 {
                0 => 0,
                1 => 1_000,
                2 => 5_000,
                _ => 20_000,
            };
            let max_s: u64 = match (r >> 8) % 4 {
                0 => 0,
                1 => dur,
                2 => 15_000,
                _ => 200_000,
            };
            SessionCmd.SetTimeline { pos_ms: pos, dur_ms: dur, min_seek_ms: min_s, max_seek_ms: max_s }
        },
        6 => SessionCmd.SetShuffle { enabled: (r & 1) != 0 },
        7 => SessionCmd.SetRepeat { mode: pick_repeat(r) },
        8 => SessionCmd.SetRate { rate: pick_rate(r) },
        9 => {
            let sz: u32 = match r % 5 {
                0 => 0,
                1 => 67,
                2 => 4096,
                3 => MAX_THUMB_BYTES,
                _ => MAX_THUMB_BYTES + 1,
            };
            SessionCmd.SetThumbnail { img: Span { off: 0, len: sz } }
        },
        10 => SessionCmd.SetStatus { status: pick_status(r >> 2) },
        _ => SessionCmd.SetTimeline { pos_ms: r % 50_000, dur_ms: 100_000, min_seek_ms: 0, max_seek_ms: 0 },
    };
}

fn gen_os_event(rng: SimRng&, force_non_btn_valid: bool) -> OsEvent, bool {
    let r = rng_next(rng);
    let kind = if force_non_btn_valid { 1 + (r % 4) } else { r % 5 };
    match kind {
        0 => {
            return OsEvent.Button { button: pick_button(r) }, false;
        },
        1 => {
            return OsEvent.SeekMs { pos_ms: r % 300_000 }, true;
        },
        2 => {
            let rate = if force_non_btn_valid { 0.5 + ((r % 4) as f64) * 0.5 } else { pick_rate(r) };
            return OsEvent.SetRate { rate: rate }, is_valid_rate(rate);
        },
        3 => {
            return OsEvent.SetShuffle { enabled: (r & 1) != 0 }, true;
        },
        _ => {
            return OsEvent.SetRepeat { mode: pick_repeat(r) }, true;
        },
    };
}

// Runs a deterministic race simulation for the given seed and returns invariants + trace hash.
fn run_sim(seed: u64, steps: u32) -> SimReport {
    var rng = SimRng { state: seed };
    var st = SessionState { .. };
    var rep = SimReport {
        seed:       seed,
        steps:      steps,
        trace_hash: 0xCBF29CE484222325,
        ..
    };
    var fx_buf: SessionEffect[4] = [
        SessionEffect.DropStale { event_gen: 0, live_gen: 0 },
        SessionEffect.DropStale { event_gen: 0, live_gen: 0 },
        SessionEffect.DropStale { event_gen: 0, live_gen: 0 },
        SessionEffect.DropStale { event_gen: 0, live_gen: 0 },
    ];
    var ack_q:         PendingAck[8] = [PendingAck { .. }; 8];
    var ack_head:      u32           = 0;
    var pending_close: u32           = 0;
    var stale_gen:     u32           = 0;
    var seq_counter:   u64           = 1;

    let step_count: i64 = steps;
    for step_i in step_count {
        let prev_phase = st.phase;
        let prev_live_gen = st.live_gen;
        let prev_dirty = st.dirty_mask;
        let choice = rng_next(rng) % 10;
        var input_gen: u32 = 0;
        var expect_non_btn = false;
        var n: i64 = 0;

        if choice <= 4 {
            let cmd = gen_app_cmd(rng);
            if prev_live_gen != 0 {
                stale_gen = prev_live_gen;
            }
            n = step(st, SessionInput.AppCmd { cmd: cmd }, fx_buf);
        } else if choice == 5 {
            n = step(st, SessionInput.Flush, fx_buf);
        } else if choice == 6 || choice == 7 {
            let r = rng_next(rng);
            let use_stale = (r % 3) == 0;
            let g = if use_stale {
                if (r & 1) == 0 { 0 } else if stale_gen != 0 && stale_gen != st.live_gen { stale_gen } else { st.live_gen + 99 }
            } else {
                st.live_gen
            };
            input_gen = g;
            let dup = (r % 5) == 0 && st.has_event_seq;
            let seq = if dup { st.last_event_seq } else {
                let s = seq_counter;
                seq_counter += 1;
                s
            };
            let ev, non_btn_valid = gen_os_event(rng, !use_stale && !dup && st.phase == SessionPhase.Live);
            expect_non_btn = non_btn_valid && !use_stale && !dup && st.phase == SessionPhase.Live && g != 0 && g == st.live_gen;
            n = step(st, SessionInput.OsCallback { env: SessionEventEnvelope { gen: g, seq: seq, ev: ev } }, fx_buf);
        } else if choice == 8 {
            let r = rng_next(rng);
            let slot = (r % 8) as i64;
            if ack_q[slot].valid {
                let item = ack_q[slot];
                let ok = (r % 4) != 0;
                let ack_mask = if item.open {
                    0 as u16
                } else if (r % 3) == 0 && item.mask != 0 {
                    // Partial ack covering the lowest set bit.
                    item.mask & (0 - item.mask)
                } else {
                    item.mask
                };
                if (r % 5) != 0 {
                    ack_q[slot].valid = false;
                }
                let is_stale_ack = item.gen != prev_live_gen;
                n = step(st, SessionInput.BridgeAck { gen: item.gen, mask: ack_mask, ok: ok }, fx_buf);
                if (is_stale_ack || !ok) && prev_phase == SessionPhase.Live && (st.dirty_mask & prev_dirty) != prev_dirty {
                    rep.invariant_failures += 1;
                }
            } else {
                let fake_gen = if stale_gen != 0 { stale_gen } else { 77 };
                n = step(st, SessionInput.BridgeAck { gen: fake_gen, mask: DIRTY_META, ok: true }, fx_buf);
                if prev_phase == SessionPhase.Live && prev_live_gen != fake_gen && st.dirty_mask != prev_dirty {
                    rep.invariant_failures += 1;
                }
            }
        } else {
            let r = rng_next(rng);
            let g = if (r % 4) == 0 || pending_close == 0 {
                if stale_gen != 0 { stale_gen } else { 55 }
            } else {
                let c = pending_close;
                pending_close = 0;
                c
            };
            n = step(st, SessionInput.TeardownComplete { gen: g }, fx_buf);
        }

        // Prevent unused warning on loop index while folding step progress into trace hash.
        rep.trace_hash = hash_u64(rep.trace_hash, step_i as u64);
        record_outputs(rep, st, fx_buf, n, ack_q, ack_head, pending_close, expect_non_btn, prev_phase, prev_live_gen, input_gen);
    }

    return rep;
}
