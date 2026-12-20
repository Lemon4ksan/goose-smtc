// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// === staging buffer layout ===
// Caller-owned buf: u8[:] partitioned into five non-overlapping fixed slots:
// +----------+--------+--------+--------+---------------+
// |  app_id  | title  | artist | album  |     thumb     |
// +----------+--------+--------+--------+---------------+
//  ^0         ^off_1   ^off_2   ^off_3   ^off_4          ^buf.len
//
// Each slot returns a Span { off, len } into buf without heap allocation.
// Text writes truncate on valid UTF-8 codepoint boundaries; thumbnail writes
// reject sizes exceeding slot capacity or MAX_THUMB_BYTES (16 MiB).

namespace smtc_session;

import .ir;

// Non-overlapping slot descriptors over a caller-owned u8[:] staging buffer.
struct StagingLayout {
    app_id_off: u32 = 0,
    app_id_cap: u32 = 0,
    title_off:  u32 = 0,
    title_cap:  u32 = 0,
    artist_off: u32 = 0,
    artist_cap: u32 = 0,
    album_off:  u32 = 0,
    album_cap:  u32 = 0,
    thumb_off:  u32 = 0,
    thumb_cap:  u32 = 0,
}

// Active staged spans mirroring the latest accepted bytes in the caller buffer.
struct StagingState {
    layout: StagingLayout = StagingLayout { .. },
    app_id: Span          = Span { .. },
    title:  Span          = Span { .. },
    artist: Span          = Span { .. },
    album:  Span          = Span { .. },
    thumb:  Span          = Span { .. },
}

// Computes the byte width implied by a UTF-8 lead byte, or 0 for continuation/invalid bytes.
fn utf8_seq_width(b: u8) -> i64 {
    if (b & 0x80) == 0 {
        return 1;
    }
    if (b & 0xE0) == 0xC0 {
        return 2;
    }
    if (b & 0xF0) == 0xE0 {
        return 3;
    }
    if (b & 0xF8) == 0xF0 {
        return 4;
    }
    return 0;
}

// Returns the largest prefix length <= max_bytes that does not split a UTF-8 sequence.
fn utf8_trunc_len(src: const u8[:], max_bytes: i64) -> i64 {
    if max_bytes <= 0 || src.len <= 0 {
        return 0;
    }
    if src.len <= max_bytes {
        return src.len;
    }
    // Defense(utf8-boundary): walk back over trailing continuation bytes and confirm the lead
    // byte's full sequence fits inside max_bytes. Cost: splitting a codepoint produces invalid
    // UTF-8 strings rejected or corrupted by D-Bus and WinRT decoders.
    var cut = max_bytes;
    while cut > 0 && (src[cut] & 0xC0) == 0x80 {
        cut -= 1;
    }
    if cut == 0 {
        return 0;
    }
    let lead_w = utf8_seq_width(src[cut]);
    if lead_w == 0 {
        return cut;
    }
    if cut + lead_w <= max_bytes {
        return cut + lead_w;
    }
    return cut;
}

// Builds a non-overlapping staging layout inside buf_len bytes; returns false on overflow.
fn init_staging(
    buf_len:    u64,
    app_id_cap: u32,
    title_cap:  u32,
    artist_cap: u32,
    album_cap:  u32,
    thumb_cap:  u32,
) -> StagingState, bool {
    guard thumb_cap <= MAX_THUMB_BYTES else {
        return StagingState { .. }, false;
    }
    let c0: u64 = app_id_cap;
    let c1: u64 = title_cap;
    let c2: u64 = artist_cap;
    let c3: u64 = album_cap;
    let c4: u64 = thumb_cap;
    guard c0 <= buf_len else { return StagingState { .. }, false; }
    let o1 = c0;
    guard c1 <= buf_len - o1 else { return StagingState { .. }, false; }
    let o2 = o1 + c1;
    guard c2 <= buf_len - o2 else { return StagingState { .. }, false; }
    let o3 = o2 + c2;
    guard c3 <= buf_len - o3 else { return StagingState { .. }, false; }
    let o4 = o3 + c3;
    guard c4 <= buf_len - o4 else { return StagingState { .. }, false; }
    let st = StagingState {
        layout: StagingLayout {
            app_id_off: 0,
            app_id_cap: app_id_cap,
            title_off:  o1 as u32,
            title_cap:  title_cap,
            artist_off: o2 as u32,
            artist_cap: artist_cap,
            album_off:  o3 as u32,
            album_cap:  album_cap,
            thumb_off:  o4 as u32,
            thumb_cap:  thumb_cap,
        },
        ..
    };
    return st, true;
}

// Returns a read-only zero-copy slice for span inside buf, or an empty slice if out of bounds.
fn read_span(buf: const u8[:], s: Span) -> const u8[:] {
    let empty: const u8[:] = buf[0..0];
    guard span_in_bounds(s, buf.len as u64) else {
        return empty;
    }
    let off = s.off as i64;
    let len = s.len as i64;
    return buf[off..off + len];
}

fn write_text_slot(buf: u8[:], slot_off: u32, slot_cap: u32, src: const u8[:]) -> Span, bool {
    let off64: u64 = slot_off;
    let cap64: u64 = slot_cap;
    let blen:  u64 = buf.len as u64;
    guard off64 <= blen && cap64 <= blen - off64 else {
        return Span { .. }, false;
    }
    let n = utf8_trunc_len(src, slot_cap);
    let base = slot_off as i64;
    for i in n {
        buf[base + i] = src[i];
    }
    return Span { off: slot_off, len: n as u32 }, true;
}

// Stages app_id into its reserved buffer slot on a UTF-8 boundary and records the active Span.
fn stage_app_id(stg: StagingState&, buf: u8[:], app_id: const u8[:]) -> Span, bool {
    let s, ok = write_text_slot(buf, stg.layout.app_id_off, stg.layout.app_id_cap, app_id);
    if ok {
        stg.app_id = s;
    }
    return s, ok;
}

// Stages title, artist, and album atomically; leaves previous spans intact on capacity mismatch.
fn stage_metadata(
    stg:    StagingState&,
    buf:    u8[:],
    title:  const u8[:],
    artist: const u8[:],
    album:  const u8[:],
) -> Span, Span, Span, bool {
    let t, ok_t = write_text_slot(buf, stg.layout.title_off, stg.layout.title_cap, title);
    let a, ok_a = write_text_slot(buf, stg.layout.artist_off, stg.layout.artist_cap, artist);
    let b, ok_b = write_text_slot(buf, stg.layout.album_off, stg.layout.album_cap, album);
    guard ok_t && ok_a && ok_b else {
        return Span { .. }, Span { .. }, Span { .. }, false;
    }
    stg.title = t;
    stg.artist = a;
    stg.album = b;
    return t, a, b, true;
}

// Stages raw thumbnail bytes (empty slice clears artwork); rejects payloads exceeding slot cap or 16 MiB.
fn stage_thumbnail(stg: StagingState&, buf: u8[:], img: const u8[:]) -> Span, bool {
    guard img.len >= 0 else {
        return Span { .. }, false;
    }
    let ilen: u64 = img.len as u64;
    guard ilen <= MAX_THUMB_BYTES && ilen <= stg.layout.thumb_cap else {
        return Span { .. }, false;
    }
    let off64: u64 = stg.layout.thumb_off;
    let blen:  u64 = buf.len as u64;
    guard off64 <= blen && ilen <= blen - off64 else {
        return Span { .. }, false;
    }
    let base = stg.layout.thumb_off as i64;
    for i in img.len {
        buf[base + i] = img[i];
    }
    let s = Span { off: stg.layout.thumb_off, len: img.len as u32 };
    stg.thumb = s;
    return s, true;
}
