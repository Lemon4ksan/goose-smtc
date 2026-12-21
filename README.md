# goose-smtc

<p>
  <a href="https://github.com/Lemon4ksan/goose-smtc/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/Lemon4ksan/goose-smtc/ci.yml?branch=main&style=flat-square" alt="CI"></a>
  <a href="https://github.com/Lemon4ksan/goose-smtc/releases"><img src="https://img.shields.io/github/v/release/Lemon4ksan/goose-smtc?style=flat-square" alt="Release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache%202.0-lightgrey.svg?style=flat-square" alt="License"></a>
  <a href="https://github.com/aardappel/goose"><img src="https://img.shields.io/badge/goose-v2026.5+-1f2328.svg?style=flat-square" alt="Goose"></a>
</p>

Cross-platform System Media Transport Controls (`namespace smtc;`) for [Goose](https://github.com/aardappel/goose) (`v2026.5+`), with zero link-time OS SDK dependencies.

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

## Platform backends

`SmtcContext` exposes generational handles and a lock-free `SmtcEventRing` over dynamic C11 bridges (`shim/smtc_abi.h`):

| Platform | Dynamic loader / API | Details |
| :--- | :--- | :--- |
| Windows | `combase.dll`, `ole32.dll`, `user32.dll`, `shell32.dll` | Pure C11 COM vtables for WinRT `ISystemMediaTransportControls2` (timeline, shuffle, repeat, rate, thumbnails). |
| Linux | `libdbus-1.so.3` (`dlopen`) | MPRIS2 (`org.mpris.MediaPlayer2` + `.Player`) over session D-Bus. |
| macOS | `libobjc`, `Foundation`, `AppKit`, `MediaPlayer` | `MPNowPlayingInfoCenter` and `MPRemoteCommandCenter` (callbacks need active Cocoa/CFRunLoop). |

## Verification

```bash
just license-check
just fmt-check
just check
just test
just test-c
just lint
```

See [`docs/architecture.md`](docs/architecture.md) for the pure `smtc_session` state machine (`session/`).

## License

Apache License 2.0. See [LICENSE](LICENSE).

Copyright (c) 2026 Lemon4ksan (Komolov Arsenii).
