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
    assert(smtc::SmtcButton.FastForward.name() == "fast_forward");
    assert(smtc::SmtcButton.Rewind.name() == "rewind");
    assert(smtc::SmtcButton.ChannelUp.name() == "channel_up");
    assert(smtc::SmtcButton.ChannelDown.name() == "channel_down");

    assert(smtc::smtc_button_from_code(0) == smtc::SmtcButton.None);
    assert(smtc::smtc_button_from_code(1) == smtc::SmtcButton.Play);
    assert(smtc::smtc_button_from_code(2) == smtc::SmtcButton.Pause);
    assert(smtc::smtc_button_from_code(3) == smtc::SmtcButton.Next);
    assert(smtc::smtc_button_from_code(4) == smtc::SmtcButton.Previous);
    assert(smtc::smtc_button_from_code(5) == smtc::SmtcButton.Stop);
    assert(smtc::smtc_button_from_code(6) == smtc::SmtcButton.FastForward);
    assert(smtc::smtc_button_from_code(7) == smtc::SmtcButton.Rewind);
    assert(smtc::smtc_button_from_code(8) == smtc::SmtcButton.ChannelUp);
    assert(smtc::smtc_button_from_code(9) == smtc::SmtcButton.ChannelDown);
    assert(smtc::smtc_button_from_code(-1) == smtc::SmtcButton.None);
    assert(smtc::smtc_button_from_code(99) == smtc::SmtcButton.None);

    assert(smtc::SmtcMediaType.Unknown.name() == "unknown");
    assert(smtc::SmtcMediaType.Music.name() == "music");
    assert(smtc::SmtcMediaType.Video.name() == "video");
    assert(smtc::SmtcMediaType.Image.name() == "image");
    assert(smtc::smtc_media_type_code(smtc::SmtcMediaType.Unknown) == 0);
    assert(smtc::smtc_media_type_code(smtc::SmtcMediaType.Music) == 1);
    assert(smtc::smtc_media_type_code(smtc::SmtcMediaType.Video) == 2);
    assert(smtc::smtc_media_type_code(smtc::SmtcMediaType.Image) == 3);
    assert(smtc::smtc_media_type_from_code(0) == smtc::SmtcMediaType.Unknown);
    assert(smtc::smtc_media_type_from_code(1) == smtc::SmtcMediaType.Music);
    assert(smtc::smtc_media_type_from_code(2) == smtc::SmtcMediaType.Video);
    assert(smtc::smtc_media_type_from_code(3) == smtc::SmtcMediaType.Image);
    assert(smtc::smtc_media_type_from_code(42) == smtc::SmtcMediaType.Unknown);

    assert(smtc::SmtcRepeatMode.Off.name() == "off");
    assert(smtc::SmtcRepeatMode.Track.name() == "track");
    assert(smtc::SmtcRepeatMode.List.name() == "list");
    assert(smtc::smtc_repeat_mode_code(smtc::SmtcRepeatMode.Off) == 0);
    assert(smtc::smtc_repeat_mode_code(smtc::SmtcRepeatMode.Track) == 1);
    assert(smtc::smtc_repeat_mode_code(smtc::SmtcRepeatMode.List) == 2);
    assert(smtc::smtc_repeat_mode_from_code(0) == smtc::SmtcRepeatMode.Off);
    assert(smtc::smtc_repeat_mode_from_code(1) == smtc::SmtcRepeatMode.Track);
    assert(smtc::smtc_repeat_mode_from_code(2) == smtc::SmtcRepeatMode.List);
    assert(smtc::smtc_repeat_mode_from_code(99) == smtc::SmtcRepeatMode.Off);

    assert(smtc::SmtcEventKind.None.name() == "none");
    assert(smtc::SmtcEventKind.Button.name() == "button");
    assert(smtc::SmtcEventKind.SeekMs.name() == "seek_ms");
    assert(smtc::SmtcEventKind.SetRate.name() == "set_rate");
    assert(smtc::SmtcEventKind.SetShuffle.name() == "set_shuffle");
    assert(smtc::SmtcEventKind.SetRepeat.name() == "set_repeat");
    assert(smtc::smtc_event_kind_from_code(0) == smtc::SmtcEventKind.None);
    assert(smtc::smtc_event_kind_from_code(1) == smtc::SmtcEventKind.Button);
    assert(smtc::smtc_event_kind_from_code(2) == smtc::SmtcEventKind.SeekMs);
    assert(smtc::smtc_event_kind_from_code(3) == smtc::SmtcEventKind.SetRate);
    assert(smtc::smtc_event_kind_from_code(4) == smtc::SmtcEventKind.SetShuffle);
    assert(smtc::smtc_event_kind_from_code(5) == smtc::SmtcEventKind.SetRepeat);
    assert(smtc::smtc_event_kind_from_code(-5) == smtc::SmtcEventKind.None);

    let ev = smtc::SmtcEvent { .. };
    assert(ev.is_none());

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
    assert(ctx.poll_event().is_none());
    assert(ctx.poll_button() == smtc::SmtcButton.None);
    assert(!ctx.set_status(true, false));
    assert(!ctx.set_playback_status(smtc::SmtcPlaybackStatus.Playing));
    assert(!ctx.set_metadata("Title", "Artist", "Album"));
    assert(!ctx.set_media_type(smtc::SmtcMediaType.Music));
    assert(!ctx.set_timeline(1_000, 10_000));
    assert(!ctx.set_shuffle(true));
    assert(!ctx.set_repeat(smtc::SmtcRepeatMode.Track));
    assert(!ctx.set_rate(1.5));
    let empty_img: u8[0] = [];
    assert(!ctx.set_thumbnail(empty_img));
    ctx.close();
    assert(!ctx.is_open);

    // Invalid / stale handle must fail closed cleanly.
    var stale = smtc::SmtcContext { handle: 0x0009000100000001, is_open: true, .. };
    assert(stale.poll_event().is_none());
    assert(stale.poll_button() == smtc::SmtcButton.None);
    assert(!stale.set_status(true, false));
    assert(!stale.set_metadata("A", "B", "C"));
    assert(!stale.set_media_type(smtc::SmtcMediaType.Video));
    assert(!stale.set_timeline(0, 10_000));
    assert(!stale.set_shuffle(true));
    assert(!stale.set_repeat(smtc::SmtcRepeatMode.List));
    assert(!stale.set_rate(1.25));
    assert(!stale.set_thumbnail(empty_img));
    stale.close();
    assert(!stale.is_open);
    assert(stale.handle == 0);
}

fn test_controls_and_metadata(ctx: smtc::SmtcContext&) {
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

    // Media types and metadata updates (ASCII, Unicode + emoji, empty, >512B).
    assert(ctx.set_media_type(smtc::SmtcMediaType.Video));
    assert(ctx.media_type == smtc::SmtcMediaType.Video);
    assert(ctx.set_metadata("Broadcast Feed", "Kometa", ""));

    assert(ctx.set_media_type(smtc::SmtcMediaType.Image));
    assert(ctx.media_type == smtc::SmtcMediaType.Image);
    assert(ctx.set_metadata("Cover Frame", "Studio", ""));

    assert(ctx.set_media_type(smtc::SmtcMediaType.Unknown));
    assert(ctx.media_type == smtc::SmtcMediaType.Unknown);

    assert(ctx.set_media_type(smtc::SmtcMediaType.Music));
    assert(ctx.media_type == smtc::SmtcMediaType.Music);
    assert(ctx.set_metadata("Midnight Signal", "Kometa", "Live Broadcast"));
    assert(ctx.set_metadata("Привет Мир 🎵", "Исполнитель", "Альбом 2026"));
    assert(ctx.set_metadata("", "", ""));

    var long_title: u8[640] = [0; 640];
    for i in 640 {
        long_title[i] = 'A';
    }
    assert(ctx.set_metadata(long_title, "Artist", "Album"));

    // Timeline valid + invalid seek bounds.
    assert(ctx.set_timeline(15_000, 180_000));
    assert(ctx.set_timeline(30_000, 180_000, 5_000, 175_000));
    assert(ctx.set_timeline(250_000, 180_000));
    assert(ctx.set_timeline(0, 0));
    assert(!ctx.set_timeline(0, 1000, 100, 0));
    assert(!ctx.set_timeline(0, 1000, 500, 200));
    assert(!ctx.set_timeline(0, 1000, 0, 1500));

    // Shuffle, repeat, and rate controls + invalid rate guards.
    assert(ctx.set_shuffle(true));
    assert(ctx.shuffle_enabled);
    assert(ctx.set_shuffle(false));
    assert(!ctx.shuffle_enabled);

    assert(ctx.set_repeat(smtc::SmtcRepeatMode.Track));
    assert(ctx.repeat_mode == smtc::SmtcRepeatMode.Track);
    assert(ctx.set_repeat(smtc::SmtcRepeatMode.List));
    assert(ctx.repeat_mode == smtc::SmtcRepeatMode.List);
    assert(ctx.set_repeat(smtc::SmtcRepeatMode.Off));
    assert(ctx.repeat_mode == smtc::SmtcRepeatMode.Off);

    assert(ctx.set_rate(1.5));
    assert(ctx.playback_rate == 1.5);
    assert(ctx.set_rate(1.0));
    assert(ctx.playback_rate == 1.0);
    assert(!ctx.set_rate(0.0));
    assert(!ctx.set_rate(-0.5));
    assert(!ctx.set_rate(65.0));
    assert(!ctx.set_rate(0.0 / 0.0));

    // Thumbnail set (1x1 RGBA PNG) and clear (empty slice).
    let png_1x1: u8[67] = [
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4,
        0x89, 0x00, 0x00, 0x00, 0x0A, 0x49, 0x44, 0x41,
        0x54, 0x78, 0x9C, 0x63, 0x00, 0x01, 0x00, 0x00,
        0x05, 0x00, 0x01, 0x0D, 0x0A, 0x2D, 0xB4, 0x00,
        0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE,
        0x42, 0x60, 0x82,
    ];
    assert(ctx.set_thumbnail(png_1x1));
    let empty_img: u8[0] = [];
    assert(ctx.set_thumbnail(empty_img));
}

fn test_lifecycle_and_hwnd() {
    let supported = smtc::smtc_is_supported();
    var ctx, ok = smtc::smtc_open("goose-smtc-test");

    if ok {
        assert(supported);
        assert(ctx.is_open);
        assert(ctx.is_active());
        assert(ctx.handle != 0);
        assert(ctx.last_status == smtc::SmtcPlaybackStatus.Stopped);
        assert(ctx.poll_event().is_none());
        assert(ctx.poll_button() == smtc::SmtcButton.None);

        test_controls_and_metadata(ctx);

        // Re-opening with empty app_id must close the prior handle cleanly.
        assert(ctx.open(""));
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

        // Bogus external HWND must fail safely on Windows (or be ignored on Unix).
        var ctx_hwnd, ok_hwnd = smtc::smtc_open_with_hwnd("goose-smtc-hwnd", 0x1234);
        if ok_hwnd {
            assert(ctx_hwnd.is_active());
            ctx_hwnd.close();
            assert(!ctx_hwnd.is_active());
        } else {
            assert(!ctx_hwnd.is_active());
            assert(ctx_hwnd.handle == 0);
        }

        // Original context remains functional until closed.
        assert(ctx.set_metadata("Still Active", "Kometa", "Live"));
        assert(ctx.poll_event().is_none());

        ctx.close();
        assert(!ctx.is_open);
        assert(!ctx.is_active());
        assert(ctx.handle == 0);
        assert(!ctx.set_status(true, false));
        assert(!ctx.set_metadata("After Close", "X", "Y"));
        assert(ctx.poll_event().is_none());
        ctx.close();
    } else {
        assert(!ctx.is_open);
        assert(!ctx.is_active());
        assert(ctx.handle == 0);
        assert(ctx.poll_event().is_none());
        assert(ctx.poll_button() == smtc::SmtcButton.None);
        assert(!ctx.set_status(true, false));
        assert(!ctx.set_metadata("Title", "Artist", "Album"));
        ctx.close();
    }
}

fn main() {
    test_enums_and_helpers();
    test_closed_and_stale_handles();
    test_lifecycle_and_hwnd();
    print("smtc tests ok\n");
}
