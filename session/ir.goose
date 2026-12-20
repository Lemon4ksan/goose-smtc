// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// === session dataflow ===
// +--------+   SessionInput    +------+   SessionEffect   +--------------+
// |  App   | ----------------> |      | ----------------> | adapter_smtc |
// +--------+                   | step |                   +--------------+
//                              |      |                          |
// +----------+  OsCallback     |      |   CommitDirty / Open     v
// | OS Ring  | --------------> |      |   Close / EmitUserEv  +------+
// +----------+  (gen, seq)     +------+ <-------------------- | SMTC |
//                                 ^         BridgeAck /       +------+
//                                 |         TeardownComplete
//                              SessionState
//                              (phase, live_gen, dirty_mask,
//                               inflight_mask, requeue_mask)
//
// Phase transitions:
//   Closed  --[Open]-->           Opening --[BridgeAck ok]--> Live
//   Opening --[BridgeAck fail]--> Closed
//   Opening --[Close]-->          Closing --[TeardownComplete]--> Closed
//   Live    --[Close]-->          Closing --[TeardownComplete]--> Closed
//   Live    --[Open]-->           Closing (pending_open) --[TeardownComplete]--> Opening
//   Closing --[Open]-->           Closing (pending_open latched)

namespace smtc_session;

// Maximum encoded thumbnail payload size matching SMTC_MAX_THUMB_BYTES in shim/smtc_abi.h.
const MAX_THUMB_BYTES: u32 = 16_777_216;

// Maximum accepted playback rate multiplier matching smtc.goose and OS bridges.
const MAX_PLAYBACK_RATE: f64 = 64.0;

// Dirty bitmask bits replacing the eight separate per-field dirty flags in shim/smtc_bridge.c.
const DIRTY_STATUS:     u16 = 1;
const DIRTY_MEDIA_TYPE: u16 = 2;
const DIRTY_META:       u16 = 4;
const DIRTY_TIMELINE:   u16 = 8;
const DIRTY_SHUFFLE:    u16 = 16;
const DIRTY_REPEAT:     u16 = 32;
const DIRTY_RATE:       u16 = 64;
const DIRTY_THUMB:      u16 = 128;
const DIRTY_ALL:        u16 = 255;

// Byte offset and length indexing a caller-owned u8[:] staging buffer without copying payloads.
struct Span {
    off: u32 = 0,
    len: u32 = 0,
}

// Session lifecycle phase guarded by generation stamps across async teardown and reopen.
enum SessionPhase {
    Closed,
    Opening,
    Live,
    Closing,
}

// Media content classification matching smtc::SmtcMediaType ordinals.
enum MediaKind {
    Unknown,
    Music,
    Video,
    Image,
}

// Auto-repeat mode matching smtc::SmtcRepeatMode ordinals.
enum RepeatMode {
    Off,
    Track,
    List,
}

// Media playback state matching smtc::SmtcPlaybackStatus ordinals.
enum PlaybackStatus {
    Closed,
    Changing,
    Stopped,
    Playing,
    Paused,
}

// Transport button event matching smtc::SmtcButton ordinals.
enum TransportButton {
    None,
    Play,
    Pause,
    Next,
    Previous,
    Stop,
    FastForward,
    Rewind,
    ChannelUp,
    ChannelDown,
}

// Reason emitted via SessionEffect.Reject when an input violates lifecycle or domain bounds.
enum RejectReason {
    None,
    SessionClosed,
    SessionNotLive,
    SessionClosing,
    InvalidTimeline,
    InvalidRate,
    ThumbnailTooLarge,
    BridgeOpenFailed,
    DuplicateSeq,
    UnexpectedAck,
    InvalidCommand,
}

// App-initiated session command using Span references into caller staging storage.
enum SessionCmd {
    Open { app_id: Span, hwnd_ptr: u64 },
    Close,
    SetStatus { status: PlaybackStatus },
    SetMediaType { kind: MediaKind },
    SetMetadata { title: Span, artist: Span, album: Span },
    SetTimeline { pos_ms: u64, dur_ms: u64, min_seek_ms: u64, max_seek_ms: u64 },
    SetShuffle { enabled: bool },
    SetRepeat { mode: RepeatMode },
    SetRate { rate: f64 },
    SetThumbnail { img: Span },
}

// Tagged OS media control event preventing silent drops of non-button events.
enum OsEvent {
    Button { button: TransportButton },
    SeekMs { pos_ms: u64 },
    SetRate { rate: f64 },
    SetShuffle { enabled: bool },
    SetRepeat { mode: RepeatMode },
}

// Generation-stamped and sequence-numbered event envelope delivered from the OS callback ring.
struct SessionEventEnvelope {
    gen: u32     = 0,
    seq: u64     = 0,
    ev:  OsEvent = OsEvent.Button { button: TransportButton.None },
}

// All inputs accepted by the pure session state machine.
enum SessionInput {
    AppCmd { cmd: SessionCmd },
    Flush,
    OsCallback { env: SessionEventEnvelope },
    BridgeAck { gen: u32, mask: u16, ok: bool },
    TeardownComplete { gen: u32 },
}

// Side effects emitted into caller-owned storage by smtc_session::step.
enum SessionEffect {
    OpenBridge { gen: u32, app_id: Span, hwnd_ptr: u64 },
    CommitDirty { gen: u32, mask: u16 },
    CloseBridge { gen: u32 },
    EmitUserEvent { ev: OsEvent },
    DropStale { event_gen: u32, live_gen: u32 },
    Reject { reason: RejectReason },
}

// Caller-owned session ledger with zero mutable globals and zero heap-backed fields.
struct SessionState {
    phase:            SessionPhase   = SessionPhase.Closed,
    next_gen:         u32            = 0,
    live_gen:         u32            = 0,
    closing_gen:      u32            = 0,
    has_pending_open: bool           = false,
    pending_app_id:   Span           = Span { .. },
    pending_hwnd_ptr: u64            = 0,
    dirty_mask:       u16            = 0,
    inflight_mask:    u16            = 0,
    requeue_mask:     u16            = 0,
    has_event_seq:    bool           = false,
    last_event_seq:   u64            = 0,
    status:           PlaybackStatus = PlaybackStatus.Closed,
    media_type:       MediaKind      = MediaKind.Music,
    title:            Span           = Span { .. },
    artist:           Span           = Span { .. },
    album:            Span           = Span { .. },
    pos_ms:           u64            = 0,
    dur_ms:           u64            = 0,
    min_seek_ms:      u64            = 0,
    max_seek_ms:      u64            = 0,
    shuffle:          bool           = false,
    repeat:           RepeatMode     = RepeatMode.Off,
    rate:             f64            = 1.0,
    thumb:            Span           = Span { .. },
}

// Returns true when rate is finite, strictly positive, and within MAX_PLAYBACK_RATE.
fn is_valid_rate(rate: f64) -> bool {
    return rate == rate && rate > 0.0 && rate <= MAX_PLAYBACK_RATE;
}

// Validates and normalizes timeline bounds, matching smtc::set_timeline semantics.
fn validate_timeline(
    pos_ms:      u64,
    dur_ms:      u64,
    min_seek_ms: u64,
    max_seek_ms: u64,
) -> u64, u64, bool {
    if min_seek_ms > 0 && max_seek_ms == 0 {
        return 0, 0, false;
    }
    if max_seek_ms > 0 && min_seek_ms > max_seek_ms {
        return 0, 0, false;
    }
    let eff_max = if min_seek_ms == 0 && max_seek_ms == 0 { dur_ms } else { max_seek_ms };
    if dur_ms > 0 && eff_max > dur_ms {
        return 0, 0, false;
    }
    let eff_pos = if dur_ms > 0 && pos_ms > dur_ms { dur_ms } else { pos_ms };
    return eff_pos, eff_max, true;
}

// Returns true when span lies completely within a buffer of buf_len bytes without overflow.
fn span_in_bounds(s: Span, buf_len: u64) -> bool {
    let off: u64 = s.off;
    let len: u64 = s.len;
    return off <= buf_len && len <= buf_len - off;
}

// Returns a compact lowercase name for RejectReason.
fn reject_name(reason: RejectReason) -> const u8[:] {
    return match reason {
        None => "none",
        SessionClosed => "session_closed",
        SessionNotLive => "session_not_live",
        SessionClosing => "session_closing",
        InvalidTimeline => "invalid_timeline",
        InvalidRate => "invalid_rate",
        ThumbnailTooLarge => "thumbnail_too_large",
        BridgeOpenFailed => "bridge_open_failed",
        DuplicateSeq => "duplicate_seq",
        UnexpectedAck => "unexpected_ack",
        InvalidCommand => "invalid_command",
    };
}

// Returns a compact lowercase name for SessionPhase.
fn phase_name(phase: SessionPhase) -> const u8[:] {
    return match phase {
        Closed => "closed",
        Opening => "opening",
        Live => "live",
        Closing => "closing",
    };
}

// Returns a compact lowercase name for OsEvent kind.
fn event_kind_name(ev: OsEvent) -> const u8[:] {
    return match ev {
        Button => "button",
        SeekMs => "seek_ms",
        SetRate => "set_rate",
        SetShuffle => "set_shuffle",
        SetRepeat => "set_repeat",
    };
}
