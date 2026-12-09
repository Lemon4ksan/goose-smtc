// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Lemon4ksan

// RUN: goose build -O2 -o %t.exe %s
// RUN: %t.exe
// CHECK: smtc tests ok
import std;
import smtc from "..";

fn test_enums_and_helpers() {
    assert(smtc::smtc_version() == "0.1.0");

    assert(smtc::SmtcButton.None.is_none());
    assert(!smtc::SmtcButton.Play.is_none());
    assert(smtc::SmtcButton.None.name() == "none");
    assert(smtc::SmtcButton.Play.name() == "play");
    assert(smtc::SmtcButton.Pause.name() == "pause");
    assert(smtc::SmtcButton.Next.name() == "next");
    assert(smtc::SmtcButton.Previous.name() == "previous");
    assert(smtc::SmtcButton.Stop.name() == "stop");

    assert(smtc::smtc_button_from_code(0) == smtc::SmtcButton.None);
    assert(smtc::smtc_button_from_code(1) == smtc::SmtcButton.Play);
    assert(smtc::smtc_button_from_code(2) == smtc::SmtcButton.Pause);
    assert(smtc::smtc_button_from_code(3) == smtc::SmtcButton.Next);
    assert(smtc::smtc_button_from_code(4) == smtc::SmtcButton.Previous);
    assert(smtc::smtc_button_from_code(5) == smtc::SmtcButton.Stop);
    assert(smtc::smtc_button_from_code(-1) == smtc::SmtcButton.None);
    assert(smtc::smtc_button_from_code(99) == smtc::SmtcButton.None);

    assert(smtc::smtc_status_code(smtc::SmtcPlaybackStatus.Closed) == 0);
    assert(smtc::smtc_status_code(smtc::SmtcPlaybackStatus.Changing) == 1);
    assert(smtc::smtc_status_code(smtc::SmtcPlaybackStatus.Stopped) == 2);
    assert(smtc::smtc_status_code(smtc::SmtcPlaybackStatus.Playing) == 3);
    assert(smtc::smtc_status_code(smtc::SmtcPlaybackStatus.Paused) == 4);

    assert(smtc::status_name(smtc::SmtcPlaybackStatus.Closed) == "closed");
    assert(smtc::status_name(smtc::SmtcPlaybackStatus.Changing) == "changing");
    assert(smtc::status_name(smtc::SmtcPlaybackStatus.Stopped) == "stopped");
    assert(smtc::status_name(smtc::SmtcPlaybackStatus.Playing) == "playing");
    assert(smtc::status_name(smtc::SmtcPlaybackStatus.Paused) == "paused");
}

fn test_closed_and_stale_handles() {
    var ctx = smtc::SmtcContext { .. };
    assert(!ctx.is_open);
    assert(!ctx.is_active());
    assert(ctx.last_status == smtc::SmtcPlaybackStatus.Closed);
    assert(ctx.poll_button() == smtc::SmtcButton.None);
    assert(!ctx.set_status(true, false));
    assert(!ctx.set_playback_status(smtc::SmtcPlaybackStatus.Playing));
    assert(!ctx.set_metadata("Title", "Artist", "Album"));
    ctx.close();
    assert(!ctx.is_open);

    // Invalid / stale handle must fail closed cleanly.
    var stale = smtc::SmtcContext { handle: 0x0009000100000001, is_open: true, .. };
    assert(stale.poll_button() == smtc::SmtcButton.None);
    assert(!stale.set_status(true, false));
    assert(!stale.set_metadata("A", "B", "C"));
    stale.close();
    assert(!stale.is_open);
    assert(stale.handle == 0);
}

fn test_lifecycle_and_metadata() {
    let supported = smtc::smtc_is_supported();
    var ctx, ok = smtc::smtc_open("goose-smtc-test");

    if ok {
        assert(supported);
        assert(ctx.is_open);
        assert(ctx.is_active());
        assert(ctx.handle != 0);
        assert(ctx.last_status == smtc::SmtcPlaybackStatus.Stopped);
        assert(ctx.poll_button() == smtc::SmtcButton.None);

        // Status transitions via boolean helper and typed enum helper.
        assert(ctx.set_status(true, false));
        assert(ctx.last_status == smtc::SmtcPlaybackStatus.Playing);

        assert(ctx.set_status(false, true));
        assert(ctx.last_status == smtc::SmtcPlaybackStatus.Paused);

        assert(ctx.set_status(true, true));
        assert(ctx.last_status == smtc::SmtcPlaybackStatus.Paused);

        assert(ctx.set_status(false, false));
        assert(ctx.last_status == smtc::SmtcPlaybackStatus.Stopped);

        assert(ctx.set_playback_status(smtc::SmtcPlaybackStatus.Changing));
        assert(ctx.last_status == smtc::SmtcPlaybackStatus.Changing);

        // Metadata updates: ASCII, Unicode + emoji, empty strings, and >512 byte truncation.
        assert(ctx.set_metadata("Midnight Signal", "Kometa", "Live Broadcast"));
        assert(ctx.set_metadata("Привет Мир 🎵", "Исполнитель", "Альбом 2026"));
        assert(ctx.set_metadata("", "", ""));

        var long_title: u8[640] = [0; 640];
        for i in 640 {
            long_title[i] = 'A';
        }
        assert(ctx.set_metadata(long_title, "Artist", "Album"));

        // Re-opening an open context must close the prior handle first without leaking.
        assert(ctx.open("goose-smtc-reopen"));
        assert(ctx.is_active());
        assert(ctx.set_status(true, false));

        // Multiple independent contexts must coexist and close cleanly.
        var ctx2, ok2 = smtc::smtc_open("goose-smtc-second");
        assert(ok2);
        assert(ctx2.is_active());
        assert(ctx2.handle != ctx.handle);
        assert(ctx2.set_metadata("Second", "Artist 2", "Album 2"));
        ctx2.close();
        assert(!ctx2.is_active());

        // Original context remains functional until closed.
        assert(ctx.set_metadata("Still Active", "Kometa", "Live"));
        assert(ctx.poll_button() == smtc::SmtcButton.None);

        ctx.close();
        assert(!ctx.is_open);
        assert(!ctx.is_active());
        assert(ctx.handle == 0);
        assert(!ctx.set_status(true, false));
        assert(!ctx.set_metadata("After Close", "X", "Y"));
        assert(ctx.poll_button() == smtc::SmtcButton.None);
        ctx.close();
    } else {
        // Headless CI or non-Windows stub path: must fail closed and stay a safe no-op.
        assert(!ctx.is_open);
        assert(!ctx.is_active());
        assert(ctx.handle == 0);
        assert(ctx.poll_button() == smtc::SmtcButton.None);
        assert(!ctx.set_status(true, false));
        assert(!ctx.set_metadata("Title", "Artist", "Album"));
        ctx.close();
    }
}

fn main() {
    test_enums_and_helpers();
    test_closed_and_stale_handles();
    test_lifecycle_and_metadata();
    print("smtc tests ok\n");
}
