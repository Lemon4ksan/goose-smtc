# goose-smtc

[![Goose Language](https://img.shields.io/badge/lang-goose-blue.svg?style=flat-square)](https://github.com/aardappel/goose)
[![License](https://img.shields.io/badge/license-Apache%202.0-lightgrey.svg?style=flat-square)](LICENSE)

System Media Transport Controls (`namespace smtc;`) for the
[Goose programming language](https://github.com/aardappel/goose), backed on
Windows by a thin C11 dynamic WinRT/COM bridge with zero link-time OS SDK
dependencies and clean no-op stubs on Linux and macOS.

## Architecture

`goose-smtc` exposes an opaque generational handle (`SmtcContext`) and UFCS
API in [`smtc.goose`](smtc.goose) backed by [`shim/smtc_bridge.c`](shim/smtc_bridge.c):

- **Windows**: dynamically loads `combase.dll` (`RoInitialize`, `RoUninitialize`,
  `RoGetActivationFactory`, `WindowsCreateStringReference`, `WindowsDeleteString`),
  `ole32.dll` (`CoInitializeEx`, `CoUninitialize`), and `user32.dll`
  (`RegisterClassExW`, `CreateWindowExW`, `PeekMessageW`, `GetMessageW`,
  `DispatchMessageW`, `DefWindowProcW`, `PostMessageW`, `DestroyWindow`) at
  runtime using pure C11 COM vtables (`-std=c11 -Wall -Wextra -mstackrealign`).
- **Background message-only `HWND`**: runs a dedicated `HWND_MESSAGE` Win32
  pump thread activating `ISystemMediaTransportControlsInterop::GetForWindow`,
  enabling `Play`, `Pause`, `Next`, `Previous`, and `Stop`, updating status and
  `MusicDisplayProperties` (`Title`, `Artist`, `AlbumTitle`), and handling
  `ButtonPressed` via an agile C11 `ITypedEventHandler` (`IID_IAgileObject`)
  into a lock-free bounded ring polled by `poll_button(ctx)`.
- **Linux / macOS**: `#else` stubs return `false` / `SmtcButton.None` so
  dependent applications and test suites compile and pass cross-platform.

## Quick start

```goose
import std;
import smtc from "../goose-smtc";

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
just lint
```

## License

`goose-smtc` uses the Apache License, Version 2.0. See [LICENSE](LICENSE) for
details.

Copyright (c) 2026 Lemon4ksan (Komolov Arsenii).
