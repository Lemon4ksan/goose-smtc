// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// === smtc adapter boundary ===
// Keeps smtc.goose unchanged while driving SmtcContext from pure SessionEffects.
//
//   SessionEffect.OpenBridge  --> ctx.open_with_hwnd() --> BridgeAck(gen, 0, ok)
//   SessionEffect.CommitDirty --> ctx.set_*() in order --> BridgeAck(gen, mask, ok)
//   SessionEffect.CloseBridge --> ctx.close()          --> TeardownComplete(gen)
//   ctx.poll_event()          --> SessionEventEnvelope { gen: live_gen, seq++, ev }

namespace smtc_session;

import smtc from "..";
import .ir;
import .step;
import .coalesce;

// Adapter state pairing the caller-owned SmtcContext with event sequence tracking.
struct SmtcAdapter {
    ctx:      smtc::SmtcContext = smtc::SmtcContext { .. },
    next_seq: u64               = 1,
}

// Converts MediaKind to smtc::SmtcMediaType.
fn to_smtc_media_type(kind: MediaKind) -> smtc::SmtcMediaType {
    return match kind {
        Unknown => smtc::SmtcMediaType.Unknown,
        Music => smtc::SmtcMediaType.Music,
        Video => smtc::SmtcMediaType.Video,
        Image => smtc::SmtcMediaType.Image,
    };
}

// Converts RepeatMode to smtc::SmtcRepeatMode.
fn to_smtc_repeat(mode: RepeatMode) -> smtc::SmtcRepeatMode {
    return match mode {
        Off => smtc::SmtcRepeatMode.Off,
        Track => smtc::SmtcRepeatMode.Track,
        List => smtc::SmtcRepeatMode.List,
    };
}

// Converts smtc::SmtcRepeatMode to RepeatMode.
fn from_smtc_repeat(mode: smtc::SmtcRepeatMode) -> RepeatMode {
    return match mode {
        Off => RepeatMode.Off,
        Track => RepeatMode.Track,
        List => RepeatMode.List,
    };
}

// Converts PlaybackStatus to smtc::SmtcPlaybackStatus.
fn to_smtc_status(status: PlaybackStatus) -> smtc::SmtcPlaybackStatus {
    return match status {
        Closed => smtc::SmtcPlaybackStatus.Closed,
        Changing => smtc::SmtcPlaybackStatus.Changing,
        Stopped => smtc::SmtcPlaybackStatus.Stopped,
        Playing => smtc::SmtcPlaybackStatus.Playing,
        Paused => smtc::SmtcPlaybackStatus.Paused,
    };
}

// Converts smtc::SmtcButton to TransportButton.
fn from_smtc_button(btn: smtc::SmtcButton) -> TransportButton {
    return match btn {
        None => TransportButton.None,
        Play => TransportButton.Play,
        Pause => TransportButton.Pause,
        Next => TransportButton.Next,
        Previous => TransportButton.Previous,
        Stop => TransportButton.Stop,
        FastForward => TransportButton.FastForward,
        Rewind => TransportButton.Rewind,
        ChannelUp => TransportButton.ChannelUp,
        ChannelDown => TransportButton.ChannelDown,
    };
}

// Converts a polled smtc::SmtcEvent into a typed OsEvent without dropping non-button events.
fn convert_smtc_event(ev: smtc::SmtcEvent) -> OsEvent, bool {
    match ev.kind {
        None => {
            return OsEvent.Button { button: TransportButton.None }, false;
        },
        Button => {
            let b = from_smtc_button(ev.button);
            if b == TransportButton.None {
                return OsEvent.Button { button: TransportButton.None }, false;
            }
            return OsEvent.Button { button: b }, true;
        },
        SeekMs => {
            return OsEvent.SeekMs { pos_ms: ev.position_ms }, true;
        },
        SetRate => {
            return OsEvent.SetRate { rate: ev.rate }, true;
        },
        SetShuffle => {
            return OsEvent.SetShuffle { enabled: ev.enabled }, true;
        },
        SetRepeat => {
            return OsEvent.SetRepeat { mode: from_smtc_repeat(ev.repeat) }, true;
        },
    };
}

// Polls one event from adapter.ctx and wraps it in a generation-stamped envelope.
fn poll_envelope(adapter: SmtcAdapter&, live_gen: u32) -> SessionEventEnvelope, bool {
    let raw = adapter.ctx.poll_event();
    let ev, ok = convert_smtc_event(raw);
    guard ok else {
        return SessionEventEnvelope { .. }, false;
    }
    let seq = adapter.next_seq;
    adapter.next_seq = seq + 1;
    return SessionEventEnvelope { gen: live_gen, seq: seq, ev: ev }, true;
}

// Applies all bits present in mask to adapter.ctx in Windows SMTC dependency order.
fn apply_dirty_mask(
    adapter: SmtcAdapter&,
    st:      const SessionState&,
    buf:     const u8[:],
    mask:    u16,
) -> bool {
    var ok = true;
    // Invariant(file:shim/smtc_bridge.c#L726): apply media type before metadata so Windows
    // DisplayUpdater selects the matching property group before Update().
    // Cost: setting title/artist under the wrong media type drops or misplaces fields.
    if (mask & DIRTY_MEDIA_TYPE) != 0 {
        if !adapter.ctx.set_media_type(to_smtc_media_type(st.media_type)) {
            ok = false;
        }
    }
    if (mask & DIRTY_STATUS) != 0 {
        if !adapter.ctx.set_playback_status(to_smtc_status(st.status)) {
            ok = false;
        }
    }
    if (mask & DIRTY_META) != 0 {
        let t = read_span(buf, st.title);
        let a = read_span(buf, st.artist);
        let b = read_span(buf, st.album);
        if !adapter.ctx.set_metadata(t, a, b) {
            ok = false;
        }
    }
    if (mask & DIRTY_THUMB) != 0 {
        let img = read_span(buf, st.thumb);
        if !adapter.ctx.set_thumbnail(img) {
            ok = false;
        }
    }
    if (mask & DIRTY_TIMELINE) != 0 {
        if !adapter.ctx.set_timeline(st.pos_ms, st.dur_ms, st.min_seek_ms, st.max_seek_ms) {
            ok = false;
        }
    }
    if (mask & DIRTY_SHUFFLE) != 0 {
        if !adapter.ctx.set_shuffle(st.shuffle) {
            ok = false;
        }
    }
    if (mask & DIRTY_REPEAT) != 0 {
        if !adapter.ctx.set_repeat(to_smtc_repeat(st.repeat)) {
            ok = false;
        }
    }
    if (mask & DIRTY_RATE) != 0 {
        if !adapter.ctx.set_rate(st.rate) {
            ok = false;
        }
    }
    return ok;
}

// Executes one SessionEffect against adapter.ctx and feeds any completion back into step.
fn exec_effect(
    adapter: SmtcAdapter&,
    st:      SessionState&,
    buf:     const u8[:],
    fx:      SessionEffect,
    out_ack: SessionEffect[:],
) -> i64, bool {
    match fx {
        OpenBridge p => {
            adapter.next_seq = 1;
            let app_id = read_span(buf, p.app_id);
            let ok = adapter.ctx.open_with_hwnd(app_id, p.hwnd_ptr);
            let n = step(st, SessionInput.BridgeAck { gen: p.gen, mask: 0, ok: ok }, out_ack);
            return n, ok;
        },
        CommitDirty p => {
            let ok = apply_dirty_mask(adapter, st, buf, p.mask);
            let n = step(st, SessionInput.BridgeAck { gen: p.gen, mask: p.mask, ok: ok }, out_ack);
            return n, ok;
        },
        CloseBridge p => {
            adapter.ctx.close();
            let n = step(st, SessionInput.TeardownComplete { gen: p.gen }, out_ack);
            return n, true;
        },
        EmitUserEvent => {
            return 0, true;
        },
        DropStale => {
            return 0, true;
        },
        Reject => {
            return 0, false;
        },
    };
}
