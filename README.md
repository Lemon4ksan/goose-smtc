# goose-smtc

[![Goose Language](https://img.shields.io/badge/lang-goose-blue.svg?style=flat-square)](https://github.com/aardappel/goose)
[![License](https://img.shields.io/badge/license-Apache%202.0-lightgrey.svg?style=flat-square)](LICENSE)
[![CI](https://img.shields.io/github/actions/workflow/status/Lemon4ksan/goose-smtc/ci.yml?branch=main&style=flat-square)](https://github.com/Lemon4ksan/goose-smtc/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/Lemon4ksan/goose-smtc?style=flat-square)](https://github.com/Lemon4ksan/goose-smtc/releases)

System Media Transport Controls (`namespace smtc;`) for the
[Goose programming language](https://github.com/aardappel/goose) (`v2026.5+`;
Linux x64, macOS arm64, Windows x64), backed by thin C11 dynamic OS bridges
with zero link-time OS SDK dependencies across Windows (WinRT SMTC), Linux
(MPRIS2 over `libdbus-1`), and macOS (`MPNowPlayingInfoCenter` /
`MPRemoteCommandCenter`).

## Architecture

`goose-smtc` exposes an opaque generational handle (`SmtcContext`) and UFCS
API in [`smtc.goose`](smtc.goose) backed by [`shim/smtc_abi.h`](shim/smtc_abi.h):

- **Windows** ([`shim/smtc_bridge.c`](shim/smtc_bridge.c), [`shim/smtc_win_thumb.c`](shim/smtc_win_thumb.c)):
  dynamically loads `combase.dll`, `ole32.dll`, `user32.dll`, and `shell32.dll`
  at runtime using pure C11 COM vtables (`-std=c11 -Wall -Wextra -mstackrealign`),
  attaching to a caller `HWND` or owned background window via
  `ISystemMediaTransportControlsInterop::GetForWindow`, supporting
  `ISystemMediaTransportControls2` (timeline, shuffle, repeat, rate),
  WinRT `InMemoryRandomAccessStream` thumbnails, and agile COM callbacks into
  a lock-free `SmtcEventRing` polled by `poll_event` / `poll_button`.
- **Linux** ([`shim/smtc_linux.c`](shim/smtc_linux.c)): dynamically loads
  `libdbus-1.so.3` via `dlopen` and exposes MPRIS2 (`org.mpris.MediaPlayer2` +
  `org.mpris.MediaPlayer2.Player`) over the session D-Bus.
- **macOS** ([`shim/smtc_macos.c`](shim/smtc_macos.c)): dynamically loads
  `libobjc`, `Foundation`, `AppKit`, and `MediaPlayer` frameworks via `dlopen`
  to drive `MPNowPlayingInfoCenter` and `MPRemoteCommandCenter` (remote
  command callbacks require an active Cocoa/CFRunLoop event loop in the host
  process).

See [`docs/architecture.md`](docs/architecture.md) for the additive pure
`smtc_session` state machine (`session/`) and internal glossary.

## Quick start

```goose
import std;
import smtc from "github.com/Lemon4ksan/goose-smtc@v0.1.0";

fn main() {
    var ctx, ok = smtc::smtc_open("my-player");
    guard ok else { return; }
    defer ctx.close();

    let _ = ctx.set_metadata("Midnight Signal", "Kometa", "Live");
    let _ = ctx.set_status(true, false);

    let btn = ctx.poll_button();
    if !btn.is_none() {
        print("SMTC button: ", btn.name(), "\n");
    }
}
```

## Verification

```bash
just license-check
just fmt-check
just check
just test
just test-c
just lint
```

## License

`goose-smtc` uses the Apache License, Version 2.0. See [LICENSE](LICENSE) for
details.

Copyright (c) 2026 Lemon4ksan (Komolov Arsenii).
