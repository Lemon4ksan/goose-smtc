// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// RUN: goose build -O2 -o %t.exe %s
// RUN: %t.exe
// CHECK: smtc session sim tests ok
import std;
import smtc from "..";
import smtc.session.ir;
import smtc.session.step;
import smtc.session.coalesce;
import smtc.session.adapter_smtc;
import smtc.session.sim;

fn test_lifecycle_and_reopen_race() {
    var st = smtc_session::SessionState { .. };
    var fx: smtc_session::SessionEffect[4] = [
        smtc_session::SessionEffect.DropStale { event_gen: 0, live_gen: 0 }; 4
    ];

    // Commands while Closed must reject cleanly.
    var n = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetShuffle { enabled: true },
    }, fx);
    assert(n == 1);
    match fx[0] {
        Reject r => assert(r.reason == smtc_session::RejectReason.SessionClosed),
        _ => assert(false),
    }

    // Open -> Opening -> BridgeAck ok -> Live.
    n = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.Open { app_id: smtc_session::Span { off: 0, len: 4 }, hwnd_ptr: 0 },
    }, fx);
    assert(n == 1);
    assert(st.phase == smtc_session::SessionPhase.Opening);
    let gen1 = st.live_gen;
    assert(gen1 != 0);

    // Callbacks while Opening must be dropped as stale.
    n = smtc_session::step(st, smtc_session::SessionInput.OsCallback {
        env: smtc_session::SessionEventEnvelope {
            gen: gen1,
            seq: 1,
            ev:  smtc_session::OsEvent.SeekMs { pos_ms: 5000 },
        },
    }, fx);
    assert(n == 1);
    match fx[0] {
        DropStale => {},
        _ => assert(false),
    }

    n = smtc_session::step(st, smtc_session::SessionInput.BridgeAck { gen: gen1, mask: 0, ok: true }, fx);
    assert(n == 0);
    assert(st.phase == smtc_session::SessionPhase.Live);

    // Reopen while Live fences gen1 immediately and waits for TeardownComplete before gen2.
    n = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.Open { app_id: smtc_session::Span { off: 0, len: 6 }, hwnd_ptr: 0x100 },
    }, fx);
    assert(n == 1);
    assert(st.phase == smtc_session::SessionPhase.Closing);
    assert(st.live_gen == 0);
    assert(st.closing_gen == gen1);
    match fx[0] {
        CloseBridge c => assert(c.gen == gen1),
        _ => assert(false),
    }

    // Callback from gen1 during Closing must drop.
    n = smtc_session::step(st, smtc_session::SessionInput.OsCallback {
        env: smtc_session::SessionEventEnvelope {
            gen: gen1,
            seq: 2,
            ev:  smtc_session::OsEvent.Button { button: smtc_session::TransportButton.Play },
        },
    }, fx);
    assert(n == 1);
    match fx[0] {
        DropStale => {},
        _ => assert(false),
    }

    // Matching TeardownComplete triggers pending Open with gen2 != gen1.
    n = smtc_session::step(st, smtc_session::SessionInput.TeardownComplete { gen: gen1 }, fx);
    assert(n == 1);
    assert(st.phase == smtc_session::SessionPhase.Opening);
    let gen2 = st.live_gen;
    assert(gen2 != 0 && gen2 != gen1);
    match fx[0] {
        OpenBridge o => {
            assert(o.gen == gen2);
            assert(o.hwnd_ptr == 0x100);
        },
        _ => assert(false),
    }

    // Non-button events for gen2 survive without silent dropping.
    n = smtc_session::step(st, smtc_session::SessionInput.BridgeAck { gen: gen2, mask: 0, ok: true }, fx);
    assert(n == 0);
    n = smtc_session::step(st, smtc_session::SessionInput.OsCallback {
        env: smtc_session::SessionEventEnvelope {
            gen: gen2,
            seq: 1,
            ev:  smtc_session::OsEvent.SeekMs { pos_ms: 42_000 },
        },
    }, fx);
    assert(n == 1);
    match fx[0] {
        EmitUserEvent e => match e.ev {
            SeekMs s => assert(s.pos_ms == 42_000),
            _ => assert(false),
        },
        _ => assert(false),
    }

    // Duplicate seq is rejected; stale gen1 is dropped.
    n = smtc_session::step(st, smtc_session::SessionInput.OsCallback {
        env: smtc_session::SessionEventEnvelope {
            gen: gen2,
            seq: 1,
            ev:  smtc_session::OsEvent.SetShuffle { enabled: true },
        },
    }, fx);
    assert(n == 1);
    match fx[0] {
        Reject r => assert(r.reason == smtc_session::RejectReason.DuplicateSeq),
        _ => assert(false),
    }
    n = smtc_session::step(st, smtc_session::SessionInput.OsCallback {
        env: smtc_session::SessionEventEnvelope {
            gen: gen1,
            seq: 9,
            ev:  smtc_session::OsEvent.SetRepeat { mode: smtc_session::RepeatMode.List },
        },
    }, fx);
    assert(n == 1);
    match fx[0] {
        DropStale => {},
        _ => assert(false),
    }
}

fn test_coalescing_requeue_and_validation() {
    var st = smtc_session::SessionState { .. };
    var fx: smtc_session::SessionEffect[4] = [
        smtc_session::SessionEffect.DropStale { event_gen: 0, live_gen: 0 }; 4
    ];
    let _ = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.Open { app_id: smtc_session::Span { .. }, hwnd_ptr: 0 },
    }, fx);
    let gen = st.live_gen;
    let _ = smtc_session::step(st, smtc_session::SessionInput.BridgeAck { gen: gen, mask: 0, ok: true }, fx);

    // Back-to-back updates collapse into one CommitDirty.
    let _ = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetStatus { status: smtc_session::PlaybackStatus.Playing },
    }, fx);
    let _ = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetMetadata {
            title:  smtc_session::Span { off: 0, len: 5 },
            artist: smtc_session::Span { off: 5, len: 5 },
            album:  smtc_session::Span { off: 10, len: 5 },
        },
    }, fx);
    let _ = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetTimeline { pos_ms: 250_000, dur_ms: 180_000, min_seek_ms: 0, max_seek_ms: 0 },
    }, fx);
    assert(st.pos_ms == 180_000);
    assert(st.max_seek_ms == 180_000);
    let expected_mask = smtc_session::DIRTY_STATUS | smtc_session::DIRTY_META | smtc_session::DIRTY_TIMELINE;
    assert(st.dirty_mask == expected_mask);

    var n = smtc_session::step(st, smtc_session::SessionInput.Flush, fx);
    assert(n == 1);
    match fx[0] {
        CommitDirty c => {
            assert(c.gen == gen);
            assert(c.mask == expected_mask);
        },
        _ => assert(false),
    }

    // Overwrite META while previous batch is in flight -> requeue_mask retains DIRTY_META.
    let _ = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetMetadata {
            title:  smtc_session::Span { off: 0, len: 8 },
            artist: smtc_session::Span { off: 8, len: 4 },
            album:  smtc_session::Span { off: 12, len: 2 },
        },
    }, fx);
    assert((st.requeue_mask & smtc_session::DIRTY_META) != 0);

    // Stale-gen ack must not clear dirty_mask.
    n = smtc_session::step(st, smtc_session::SessionInput.BridgeAck { gen: gen + 10, mask: expected_mask, ok: true }, fx);
    assert(n == 1);
    assert(st.dirty_mask == expected_mask);

    // Matching ok ack clears STATUS and TIMELINE, immediately re-emitting DIRTY_META.
    n = smtc_session::step(st, smtc_session::SessionInput.BridgeAck { gen: gen, mask: expected_mask, ok: true }, fx);
    assert(n == 1);
    assert(st.dirty_mask == smtc_session::DIRTY_META);
    match fx[0] {
        CommitDirty c => assert(c.mask == smtc_session::DIRTY_META),
        _ => assert(false),
    }

    // Failed ack preserves DIRTY_META for retry.
    n = smtc_session::step(st, smtc_session::SessionInput.BridgeAck { gen: gen, mask: smtc_session::DIRTY_META, ok: false }, fx);
    assert(n == 0);
    assert(st.dirty_mask == smtc_session::DIRTY_META);
    assert(st.inflight_mask == 0);

    // Bounds rejections: invalid timeline, invalid rates, 16 MiB + 1 thumbnail.
    n = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetTimeline { pos_ms: 0, dur_ms: 1000, min_seek_ms: 100, max_seek_ms: 0 },
    }, fx);
    assert(n == 1);
    match fx[0] {
        Reject r => assert(r.reason == smtc_session::RejectReason.InvalidTimeline),
        _ => assert(false),
    }
    n = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetRate { rate: 0.0 / 0.0 },
    }, fx);
    assert(n == 1);
    match fx[0] {
        Reject r => assert(r.reason == smtc_session::RejectReason.InvalidRate),
        _ => assert(false),
    }
    n = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetRate { rate: 65.0 },
    }, fx);
    assert(n == 1);
    match fx[0] {
        Reject r => assert(r.reason == smtc_session::RejectReason.InvalidRate),
        _ => assert(false),
    }
    n = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetThumbnail { img: smtc_session::Span { off: 0, len: smtc_session::MAX_THUMB_BYTES } },
    }, fx);
    assert(n == 0);
    assert((st.dirty_mask & smtc_session::DIRTY_THUMB) != 0);
    n = smtc_session::step(st, smtc_session::SessionInput.AppCmd {
        cmd: smtc_session::SessionCmd.SetThumbnail { img: smtc_session::Span { off: 0, len: smtc_session::MAX_THUMB_BYTES + 1 } },
    }, fx);
    assert(n == 1);
    match fx[0] {
        Reject r => assert(r.reason == smtc_session::RejectReason.ThumbnailTooLarge),
        _ => assert(false),
    }
}

fn test_staging_and_adapter() {
    var buf: u8[256] = [0; 256];
    var stg, ok = smtc_session::init_staging(256, 32, 64, 32, 32, 96);
    assert(ok);
    let _, bad = smtc_session::init_staging(64, 32, 32, 32, 32, 0);
    assert(!bad);

    let app_s, ok_app = smtc_session::stage_app_id(stg, buf, "goose-smtc");
    assert(ok_app);
    assert(smtc_session::read_span(buf, app_s) == "goose-smtc");

    // UTF-8 boundary check: 4-byte emoji must not be split across slot cap.
    let ts, as_, bs, ok_meta = smtc_session::stage_metadata(stg, buf, "Привет 🎵", "Artist", "Album");
    assert(ok_meta);
    assert(smtc_session::read_span(buf, ts) == "Привет 🎵");
    assert(smtc_session::read_span(buf, as_) == "Artist");
    assert(smtc_session::read_span(buf, bs) == "Album");

    assert(smtc_session::utf8_trunc_len("ab🎵cd", 4) == 2);
    assert(smtc_session::utf8_trunc_len("ab🎵cd", 6) == 6);

    var thumb_ok_bytes: u8[4] = [0x89, 0x50, 0x4E, 0x47];
    let th, ok_th = smtc_session::stage_thumbnail(stg, buf, thumb_ok_bytes);
    assert(ok_th && th.len == 4);
    var big_bytes: u8[100] = [0; 100];
    let _, ok_big = smtc_session::stage_thumbnail(stg, buf, big_bytes);
    assert(!ok_big);

    // Adapter event conversion keeps all non-button events intact.
    let raw_seek = smtc::SmtcEvent { kind: smtc::SmtcEventKind.SeekMs, position_ms: 9999, .. };
    let os_seek, ok_seek = smtc_session::convert_smtc_event(raw_seek);
    assert(ok_seek);
    match os_seek {
        SeekMs p => assert(p.pos_ms == 9999),
        _ => assert(false),
    }
    let raw_rate = smtc::SmtcEvent { kind: smtc::SmtcEventKind.SetRate, rate: 1.25, .. };
    let os_rate, ok_rate = smtc_session::convert_smtc_event(raw_rate);
    assert(ok_rate);
    match os_rate {
        SetRate p => assert(p.rate == 1.25),
        _ => assert(false),
    }

    // Closed adapter fails safe without requiring OS backend.
    var adapter = smtc_session::SmtcAdapter { .. };
    let _, has_env = smtc_session::poll_envelope(adapter, 1);
    assert(!has_env);

    var st = smtc_session::SessionState { .. };
    var ack_fx: smtc_session::SessionEffect[4] = [
        smtc_session::SessionEffect.DropStale { event_gen: 0, live_gen: 0 }; 4
    ];
    let n_drop, ok_drop = smtc_session::exec_effect(
        adapter,
        st,
        buf,
        smtc_session::SessionEffect.DropStale { event_gen: 1, live_gen: 0 },
        ack_fx,
    );
    assert(n_drop == 0 && ok_drop);
    let n_commit, ok_commit = smtc_session::exec_effect(
        adapter,
        st,
        buf,
        smtc_session::SessionEffect.CommitDirty { gen: 1, mask: smtc_session::DIRTY_STATUS },
        ack_fx,
    );
    assert(n_commit == 1 && !ok_commit);
    let n_close, ok_close = smtc_session::exec_effect(
        adapter,
        st,
        buf,
        smtc_session::SessionEffect.CloseBridge { gen: 1 },
        ack_fx,
    );
    assert(n_close == 1 && ok_close);

    // Name helpers stay covered and stable.
    assert(smtc_session::phase_name(smtc_session::SessionPhase.Live) == "live");
    assert(smtc_session::reject_name(smtc_session::RejectReason.InvalidRate) == "invalid_rate");
    assert(smtc_session::event_kind_name(os_seek) == "seek_ms");
}

fn test_deterministic_sim() {
    for i in 16 {
        let seed = 0x1000_0000_0000_0001 + (i as u64) * 0x9E37_79B9;
        let r1 = smtc_session::run_sim(seed, 256);
        let r2 = smtc_session::run_sim(seed, 256);
        assert(r1.invariant_failures == 0);
        assert(r1.stale_leaks == 0);
        assert(r1.non_btn_lost == 0);
        assert(r1.trace_hash == r2.trace_hash);
        assert(r1.emitted_events == r2.emitted_events);
        assert(r1.commits_emitted == r2.commits_emitted);
    }
}

fn main() {
    test_lifecycle_and_reopen_race();
    test_coalescing_requeue_and_validation();
    test_staging_and_adapter();
    test_deterministic_sim();
    print("smtc session sim tests ok\n");
}
