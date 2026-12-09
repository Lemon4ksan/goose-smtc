// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// Windows System Media Transport Controls (SMTC) binding backed by a thin C11
// dynamic WinRT/COM bridge (`shim/smtc_bridge.c`) with clean non-Windows stubs.
namespace smtc;

const SMTC_VERSION: const u8[:] = "0.1.0";

// Media transport button events emitted by the OS SMTC overlay / hardware keys.
enum SmtcButton {
    None,
    Play,
    Pause,
    Next,
    Previous,
    Stop,
}

// OS media playback state reported to Windows SMTC (`MediaPlaybackStatus`).
enum SmtcPlaybackStatus {
    Closed,
    Changing,
    Stopped,
    Playing,
    Paused,
}

// Active SMTC session handle owning a background Win32 message-only window.
struct SmtcContext {
    handle:      u64                = 0,
    is_open:     bool               = false,
    last_status: SmtcPlaybackStatus = SmtcPlaybackStatus.Closed,
}

// ---- C11 OS bridge externs (shim/smtc_bridge.c) ----------------------------

extern fn native_smtc_is_supported() -> i32 = "smtc_bridge_is_supported";
extern fn native_smtc_open(app_id: const u8[:]) -> u64 = "smtc_bridge_open";
extern fn native_smtc_close(handle: u64) = "smtc_bridge_close";
extern fn native_smtc_poll_button(handle: u64) -> i32 = "smtc_bridge_poll_button";
extern fn native_smtc_set_status(handle: u64, status: i32) -> i32 = "smtc_bridge_set_status";
extern fn native_smtc_set_metadata(
    handle: u64,
    title:  const u8[:],
    artist: const u8[:],
    album:  const u8[:],
) -> i32 = "smtc_bridge_set_metadata";

// Returns the current semantic version string of `goose-smtc`.
fn smtc_version() -> const u8[:] {
    return SMTC_VERSION;
}

// Probes whether the host OS exposes the required SMTC WinRT/COM libraries.
fn smtc_is_supported() -> bool {
    return native_smtc_is_supported() != 0;
}

// Returns true when `btn` represents no pending button event (`SmtcButton.None`).
inline fn is_none(btn: SmtcButton) -> bool {
    return btn == SmtcButton.None;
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
    };
}

// Maps an integer bridge code (`0..5`) to `SmtcButton`, defaulting to `None`.
fn smtc_button_from_code(code: i32) -> SmtcButton {
    return match code {
        1 => SmtcButton.Play,
        2 => SmtcButton.Pause,
        3 => SmtcButton.Next,
        4 => SmtcButton.Previous,
        5 => SmtcButton.Stop,
        _ => SmtcButton.None,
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

// Opens an OS SMTC session on `ctx` (closing any previously open handle first).
// Returns `false` cleanly on non-Windows platforms or when WinRT SMTC cannot init.
//
// Example:
//   var ctx = smtc::SmtcContext { .. };
//   if ctx.open("kometa-fm") { defer ctx.close(); }
fn open(ctx: SmtcContext&, app_id: const u8[:] = "") -> bool {
    if ctx.is_open || ctx.handle != 0 {
        ctx.close();
    }
    let handle = native_smtc_open(app_id);
    guard handle != 0 else {
        return false;
    }
    ctx.handle = handle;
    ctx.is_open = true;
    ctx.last_status = SmtcPlaybackStatus.Stopped;
    return true;
}

// Allocates and opens an `SmtcContext`, returning `(ctx, ok)`.
//
// Example:
//   var ctx, ok = smtc::smtc_open();
fn smtc_open(app_id: const u8[:] = "") -> SmtcContext, bool {
    var ctx = SmtcContext { .. };
    let ok = ctx.open(app_id);
    return ctx, ok;
}

// Closes `ctx`, unregisters COM event handlers, and joins the pump thread cleanly.
fn close(ctx: SmtcContext&) {
    if !ctx.is_open && ctx.handle == 0 {
        return;
    }
    if ctx.handle != 0 {
        native_smtc_close(ctx.handle);
    }
    ctx = SmtcContext { .. };
}

// Returns true when `ctx` holds an active OS SMTC handle.
inline fn is_active(ctx: const SmtcContext&) -> bool {
    return ctx.is_open && ctx.handle != 0;
}

// Polls the next queued media button press from the lock-free callback ring.
// Returns `SmtcButton.None` when no events are queued, `ctx` is closed, or on non-Windows.
//
// Example:
//   let btn = ctx.poll_button();
fn poll_button(ctx: SmtcContext&) -> SmtcButton {
    guard ctx.is_open && ctx.handle != 0 else {
        return SmtcButton.None;
    }
    return smtc_button_from_code(native_smtc_poll_button(ctx.handle));
}

// Sets the OS SMTC playback status using a typed `SmtcPlaybackStatus` enum.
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

// Updates the OS SMTC playback status from `playing` / `paused` flags.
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

// Updates Windows SMTC music display properties (`Title`, `Artist`, `AlbumTitle`) and
// commits them via `DisplayUpdater::Update()`.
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
