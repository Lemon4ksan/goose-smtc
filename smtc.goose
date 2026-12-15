// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// Cross-platform OS Media Session binding (`Windows` WinRT SMTC, `Linux` MPRIS2
// over `libdbus-1`, `macOS` `MPNowPlayingInfoCenter`/`MPRemoteCommandCenter`)
// backed by a thin C11 dynamic bridge (`shim/smtc_bridge.c`) with zero link-time
// OS SDK dependencies.
namespace smtc;

const SMTC_VERSION: const u8[:] = "0.1.0";

// Media content classification reported to OS media session display updaters.
enum SmtcMediaType {
    Unknown,
    Music,
    Video,
    Image,
}

// Auto-repeat mode reported to and requested by OS media transport controls.
enum SmtcRepeatMode {
    Off,
    Track,
    List,
}

// Media transport button events emitted by the OS overlay / hardware keys.
// Variants `0..5` preserve legacy ordinal compatibility.
enum SmtcButton {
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

// OS media playback state reported to Windows SMTC / MPRIS2 / Now Playing.
enum SmtcPlaybackStatus {
    Closed,
    Changing,
    Stopped,
    Playing,
    Paused,
}

// Event category returned by `poll_event`.
enum SmtcEventKind {
    None,
    Button,
    SeekMs,
    SetRate,
    SetShuffle,
    SetRepeat,
}

// Event polled from the OS media transport lock-free callback ring.
struct SmtcEvent {
    kind:        SmtcEventKind  = SmtcEventKind.None,
    button:      SmtcButton     = SmtcButton.None,
    position_ms: u64            = 0,
    rate:        f64            = 0.0,
    enabled:     bool           = false,
    repeat:      SmtcRepeatMode = SmtcRepeatMode.Off,
}

// Active OS media session handle owning background bridge resources.
struct SmtcContext {
    handle:          u64                = 0,
    is_open:         bool               = false,
    last_status:     SmtcPlaybackStatus = SmtcPlaybackStatus.Closed,
    media_type:      SmtcMediaType      = SmtcMediaType.Music,
    shuffle_enabled: bool               = false,
    repeat_mode:     SmtcRepeatMode     = SmtcRepeatMode.Off,
    playback_rate:   f64                = 1.0,
}

// ---- C11 OS bridge externs (shim/smtc_bridge.c) ----------------------------

extern fn native_smtc_is_supported() -> i32 = "smtc_bridge_is_supported";
extern fn native_smtc_open_with_hwnd(app_id: const u8[:], hwnd_ptr: u64) -> u64 = "smtc_bridge_open_with_hwnd";
extern fn native_smtc_close(handle: u64) = "smtc_bridge_close";
extern fn native_smtc_poll_event(
    handle:     u64,
    out_kind:   i32&,
    out_btn:    i32&,
    out_pos_ms: u64&,
    out_rate:   f64&,
    out_enable: u8&,
    out_repeat: i32&,
) -> i32 = "smtc_bridge_poll_event";
extern fn native_smtc_set_status(handle: u64, status: i32) -> i32 = "smtc_bridge_set_status";
extern fn native_smtc_set_metadata(
    handle: u64,
    title:  const u8[:],
    artist: const u8[:],
    album:  const u8[:],
) -> i32 = "smtc_bridge_set_metadata";
extern fn native_smtc_set_media_type(handle: u64, media_type: i32) -> i32 = "smtc_bridge_set_media_type";
extern fn native_smtc_set_timeline(
    handle:      u64,
    pos_ms:      u64,
    dur_ms:      u64,
    min_seek_ms: u64,
    max_seek_ms: u64,
) -> i32 = "smtc_bridge_set_timeline";
extern fn native_smtc_set_shuffle(handle: u64, enabled: i32) -> i32 = "smtc_bridge_set_shuffle";
extern fn native_smtc_set_repeat(handle: u64, mode: i32) -> i32 = "smtc_bridge_set_repeat";
extern fn native_smtc_set_rate(handle: u64, rate: f64) -> i32 = "smtc_bridge_set_rate";
extern fn native_smtc_set_thumbnail(handle: u64, img: const u8[:]) -> i32 = "smtc_bridge_set_thumbnail";

// Returns the current semantic version string of `goose-smtc`.
fn smtc_version() -> const u8[:] {
    return SMTC_VERSION;
}

// Probes whether the host OS exposes a supported media session backend.
fn smtc_is_supported() -> bool {
    return native_smtc_is_supported() != 0;
}

// Returns true when `btn` represents no pending button event (`SmtcButton.None`).
inline fn is_none(btn: SmtcButton) -> bool {
    return btn == SmtcButton.None;
}

// Returns true when `ev` carries no event (`SmtcEventKind.None`).
inline fn is_none(ev: SmtcEvent) -> bool {
    return ev.kind == SmtcEventKind.None;
}

// Returns the lowercase canonical name for `btn`.
fn name(btn: SmtcButton) -> const u8[:] {
    return match btn {
        None => "none",
        Play => "play",
        Pause => "pause",
        Next => "next",
        Previous => "previous",
        Stop => "stop",
        FastForward => "fast_forward",
        Rewind => "rewind",
        ChannelUp => "channel_up",
        ChannelDown => "channel_down",
    };
}

// Returns the lowercase canonical name for `kind`.
fn name(kind: SmtcMediaType) -> const u8[:] {
    return match kind {
        Unknown => "unknown",
        Music => "music",
        Video => "video",
        Image => "image",
    };
}

// Returns the lowercase canonical name for `mode`.
fn name(mode: SmtcRepeatMode) -> const u8[:] {
    return match mode {
        Off => "off",
        Track => "track",
        List => "list",
    };
}

// Returns the lowercase canonical name for `kind`.
fn name(kind: SmtcEventKind) -> const u8[:] {
    return match kind {
        None => "none",
        Button => "button",
        SeekMs => "seek_ms",
        SetRate => "set_rate",
        SetShuffle => "set_shuffle",
        SetRepeat => "set_repeat",
    };
}

// Maps an integer bridge code (`0..9`) to `SmtcButton`, defaulting to `None`.
fn smtc_button_from_code(code: i32) -> SmtcButton {
    return match code {
        1 => SmtcButton.Play,
        2 => SmtcButton.Pause,
        3 => SmtcButton.Next,
        4 => SmtcButton.Previous,
        5 => SmtcButton.Stop,
        6 => SmtcButton.FastForward,
        7 => SmtcButton.Rewind,
        8 => SmtcButton.ChannelUp,
        9 => SmtcButton.ChannelDown,
        _ => SmtcButton.None,
    };
}

// Maps `SmtcMediaType` to its integer bridge code (`0..3`).
fn smtc_media_type_code(kind: SmtcMediaType) -> i32 {
    return match kind {
        Unknown => 0,
        Music => 1,
        Video => 2,
        Image => 3,
    };
}

// Maps an integer bridge code (`0..3`) to `SmtcMediaType`, defaulting to `Unknown`.
fn smtc_media_type_from_code(code: i32) -> SmtcMediaType {
    return match code {
        1 => SmtcMediaType.Music,
        2 => SmtcMediaType.Video,
        3 => SmtcMediaType.Image,
        _ => SmtcMediaType.Unknown,
    };
}

// Maps `SmtcRepeatMode` to its integer bridge code (`0..2`).
fn smtc_repeat_mode_code(mode: SmtcRepeatMode) -> i32 {
    return match mode {
        Off => 0,
        Track => 1,
        List => 2,
    };
}

// Maps an integer bridge code (`0..2`) to `SmtcRepeatMode`, defaulting to `Off`.
fn smtc_repeat_mode_from_code(code: i32) -> SmtcRepeatMode {
    return match code {
        1 => SmtcRepeatMode.Track,
        2 => SmtcRepeatMode.List,
        _ => SmtcRepeatMode.Off,
    };
}

// Maps an integer bridge code (`0..5`) to `SmtcEventKind`, defaulting to `None`.
fn smtc_event_kind_from_code(code: i32) -> SmtcEventKind {
    return match code {
        1 => SmtcEventKind.Button,
        2 => SmtcEventKind.SeekMs,
        3 => SmtcEventKind.SetRate,
        4 => SmtcEventKind.SetShuffle,
        5 => SmtcEventKind.SetRepeat,
        _ => SmtcEventKind.None,
    };
}

// Maps `SmtcPlaybackStatus` to its Windows `MediaPlaybackStatus` integer value.
fn smtc_status_code(status: SmtcPlaybackStatus) -> i32 {
    return match status {
        Closed => 0,
        Changing => 1,
        Stopped => 2,
        Playing => 3,
        Paused => 4,
    };
}

// Returns the lowercase canonical name for `status`.
fn status_name(status: SmtcPlaybackStatus) -> const u8[:] {
    return match status {
        Closed => "closed",
        Changing => "changing",
        Stopped => "stopped",
        Playing => "playing",
        Paused => "paused",
    };
}

// Opens an OS media session on `ctx` (closing any previously open handle first).
// On Windows, `hwnd_ptr != 0` attaches SMTC to an existing GUI `HWND`; `0` creates
// an internal background window. On Linux/macOS, `hwnd_ptr` is ignored.
//
// Example:
//   var ctx = smtc::SmtcContext { .. };
//   if ctx.open_with_hwnd("kometa-fm", hwnd) { defer ctx.close(); }
fn open_with_hwnd(ctx: SmtcContext&, app_id: const u8[:] = "", hwnd_ptr: u64 = 0) -> bool {
    if ctx.is_open || ctx.handle != 0 {
        ctx.close();
    }
    let handle = native_smtc_open_with_hwnd(app_id, hwnd_ptr);
    guard handle != 0 else {
        return false;
    }
    ctx = SmtcContext {
        handle:      handle,
        is_open:     true,
        last_status: SmtcPlaybackStatus.Stopped,
        ..
    };
    return true;
}

// Opens an OS media session on `ctx` using a background window (`hwnd_ptr == 0`).
//
// Example:
//   var ctx = smtc::SmtcContext { .. };
//   if ctx.open("kometa-fm") { defer ctx.close(); }
fn open(ctx: SmtcContext&, app_id: const u8[:] = "") -> bool {
    return ctx.open_with_hwnd(app_id, 0);
}

// Allocates and opens an `SmtcContext` using a background window, returning `(ctx, ok)`.
//
// Example:
//   var ctx, ok = smtc::smtc_open("kometa-fm");
fn smtc_open(app_id: const u8[:] = "") -> SmtcContext, bool {
    var ctx = SmtcContext { .. };
    let ok = ctx.open_with_hwnd(app_id, 0);
    return ctx, ok;
}

// Allocates and opens an `SmtcContext` attached to `hwnd_ptr`, returning `(ctx, ok)`.
//
// Example:
//   var ctx, ok = smtc::smtc_open_with_hwnd("anser", hwnd);
fn smtc_open_with_hwnd(app_id: const u8[:] = "", hwnd_ptr: u64 = 0) -> SmtcContext, bool {
    var ctx = SmtcContext { .. };
    let ok = ctx.open_with_hwnd(app_id, hwnd_ptr);
    return ctx, ok;
}

// Closes `ctx`, unregisters OS event handlers, and joins any background worker cleanly.
fn close(ctx: SmtcContext&) {
    if !ctx.is_open && ctx.handle == 0 {
        return;
    }
    if ctx.handle != 0 {
        native_smtc_close(ctx.handle);
    }
    ctx = SmtcContext { .. };
}

// Returns true when `ctx` holds an active OS media session handle.
inline fn is_active(ctx: const SmtcContext&) -> bool {
    return ctx.is_open && ctx.handle != 0;
}

// Polls the next queued media transport event from the lock-free callback ring.
// Returns `SmtcEvent { kind: None, .. }` when no events are queued or `ctx` is closed.
//
// Example:
//   let ev = ctx.poll_event();
fn poll_event(ctx: SmtcContext&) -> SmtcEvent {
    guard ctx.is_open && ctx.handle != 0 else {
        return SmtcEvent { .. };
    }
    var ev = SmtcEvent { .. };
    var kind_code:   i32 = 0;
    var btn_code:    i32 = 0;
    var enabled_u8:  u8  = 0;
    var repeat_code: i32 = 0;
    let has_ev = native_smtc_poll_event(
        ctx.handle,
        kind_code,
        btn_code,
        ev.position_ms,
        ev.rate,
        enabled_u8,
        repeat_code,
    );
    guard has_ev != 0 else {
        return SmtcEvent { .. };
    }
    let kind = smtc_event_kind_from_code(kind_code);
    guard kind != SmtcEventKind.None else {
        return SmtcEvent { .. };
    }
    ev.kind = kind;
    ev.button = smtc_button_from_code(btn_code);
    ev.enabled = enabled_u8 != 0;
    ev.repeat = smtc_repeat_mode_from_code(repeat_code);
    return ev;
}

// Polls the next queued media button press cleanly on top of `poll_event`.
// Returns `SmtcButton.None` when no button event is queued or `ctx` is closed.
// Note: non-button events (`SeekMs`, `SetRate`, `SetShuffle`, `SetRepeat`) are
// consumed and discarded by `poll_button`; use `poll_event()` to handle all events.
//
// Example:
//   let btn = ctx.poll_button();
fn poll_button(ctx: SmtcContext&) -> SmtcButton {
    let ev = ctx.poll_event();
    if ev.kind == SmtcEventKind.Button {
        return ev.button;
    }
    return SmtcButton.None;
}

// Sets the OS playback status using a typed `SmtcPlaybackStatus` enum.
fn set_playback_status(ctx: SmtcContext&, status: SmtcPlaybackStatus) -> bool {
    guard ctx.is_open && ctx.handle != 0 else {
        return false;
    }
    guard native_smtc_set_status(ctx.handle, smtc_status_code(status)) != 0 else {
        return false;
    }
    ctx.last_status = status;
    return true;
}

// Updates the OS playback status from `playing` / `paused` flags.
// Maps `paused => Paused`, `playing => Playing`, otherwise `Stopped`.
//
// Example:
//   let _ = ctx.set_status(true, false);
fn set_status(ctx: SmtcContext&, playing: bool, paused: bool) -> bool {
    let status = if paused {
        SmtcPlaybackStatus.Paused
    } else if playing {
        SmtcPlaybackStatus.Playing
    } else {
        SmtcPlaybackStatus.Stopped
    };
    return ctx.set_playback_status(status);
}

// Updates OS media display metadata (`Title`, `Artist`, `AlbumTitle`) and commits it.
//
// Example:
//   let _ = ctx.set_metadata("Track", "Artist", "Album");
fn set_metadata(
    ctx:    SmtcContext&,
    title:  const u8[:],
    artist: const u8[:],
    album:  const u8[:],
) -> bool {
    guard ctx.is_open && ctx.handle != 0 else {
        return false;
    }
    return native_smtc_set_metadata(ctx.handle, title, artist, album) != 0;
}

// Sets the OS display media classification (`Unknown`, `Music`, `Video`, `Image`).
//
// Example:
//   let _ = ctx.set_media_type(smtc::SmtcMediaType.Music);
fn set_media_type(ctx: SmtcContext&, kind: SmtcMediaType) -> bool {
    guard ctx.is_open && ctx.handle != 0 else {
        return false;
    }
    guard native_smtc_set_media_type(ctx.handle, smtc_media_type_code(kind)) != 0 else {
        return false;
    }
    ctx.media_type = kind;
    return true;
}

// Updates the OS playback timeline position and seek window in milliseconds.
// When `min_seek_ms == 0` and `max_seek_ms == 0`, `max_seek_ms` defaults to `dur_ms`.
// Rejects inconsistent bounds (`min_seek_ms > max_seek_ms` or `max_seek_ms > dur_ms` when `dur_ms > 0`).
//
// Example:
//   let _ = ctx.set_timeline(15_000, 180_000);
fn set_timeline(
    ctx:         SmtcContext&,
    pos_ms:      u64,
    dur_ms:      u64,
    min_seek_ms: u64 = 0,
    max_seek_ms: u64 = 0,
) -> bool {
    guard ctx.is_open && ctx.handle != 0 else {
        return false;
    }
    guard !(min_seek_ms > 0 && max_seek_ms == 0) else {
        return false;
    }
    guard max_seek_ms == 0 || min_seek_ms <= max_seek_ms else {
        return false;
    }
    let eff_max = if min_seek_ms == 0 && max_seek_ms == 0 { dur_ms } else { max_seek_ms };
    guard dur_ms == 0 || eff_max <= dur_ms else {
        return false;
    }
    let eff_pos = if dur_ms > 0 && pos_ms > dur_ms { dur_ms } else { pos_ms };
    return native_smtc_set_timeline(ctx.handle, eff_pos, dur_ms, min_seek_ms, eff_max) != 0;
}

// Updates the OS shuffle toggle state.
//
// Example:
//   let _ = ctx.set_shuffle(true);
fn set_shuffle(ctx: SmtcContext&, enabled: bool) -> bool {
    guard ctx.is_open && ctx.handle != 0 else {
        return false;
    }
    guard native_smtc_set_shuffle(ctx.handle, if enabled { 1 } else { 0 }) != 0 else {
        return false;
    }
    ctx.shuffle_enabled = enabled;
    return true;
}

// Updates the OS auto-repeat mode (`Off`, `Track`, `List`).
//
// Example:
//   let _ = ctx.set_repeat(smtc::SmtcRepeatMode.Track);
fn set_repeat(ctx: SmtcContext&, mode: SmtcRepeatMode) -> bool {
    guard ctx.is_open && ctx.handle != 0 else {
        return false;
    }
    guard native_smtc_set_repeat(ctx.handle, smtc_repeat_mode_code(mode)) != 0 else {
        return false;
    }
    ctx.repeat_mode = mode;
    return true;
}

// Updates the OS playback rate multiplier (must be finite and strictly positive, <= 64.0).
//
// Example:
//   let _ = ctx.set_rate(1.25);
fn set_rate(ctx: SmtcContext&, rate: f64) -> bool {
    guard ctx.is_open && ctx.handle != 0 else {
        return false;
    }
    guard rate == rate && rate > 0.0 && rate <= 64.0 else {
        return false;
    }
    guard native_smtc_set_rate(ctx.handle, rate) != 0 else {
        return false;
    }
    ctx.playback_rate = rate;
    return true;
}

// Sets or clears the OS media artwork from encoded JPEG/PNG bytes (`[]` clears artwork).
//
// Example:
//   let _ = ctx.set_thumbnail(png_bytes);
fn set_thumbnail(ctx: SmtcContext&, encoded_img_bytes: const u8[:]) -> bool {
    guard ctx.is_open && ctx.handle != 0 else {
        return false;
    }
    return native_smtc_set_thumbnail(ctx.handle, encoded_img_bytes) != 0;
}
