# Task runner recipes for goose-smtc

set windows-shell := ["powershell.exe", "-NoLogo", "-ExecutionPolicy", "Bypass", "-Command"]

default:
    @just --list

check target=".":
    goose-lit check "{{ target }}"

[unix]
test pattern="tests" *args:
    #!/usr/bin/env sh
    set -eu
    if [ -z "${CLUTCH_DISABLE:-}" ] || [ "${CLUTCH_DISABLE:-}" = "0" ]; then
        if command -v clutch >/dev/null 2>&1; then
            export GOOSE_CC=clutch
        fi
    fi
    goose-lit "{{ pattern }}" {{ args }}

[windows]
test pattern="tests" *args:
    $env:GOOSE_CC = (Resolve-Path tools/gcc_noavx.cmd).Path; goose-lit "{{ pattern }}" {{ args }}

[unix]
lit pattern="tests" *args:
    #!/usr/bin/env sh
    set -eu
    if [ -z "${CLUTCH_DISABLE:-}" ] || [ "${CLUTCH_DISABLE:-}" = "0" ]; then
        if command -v clutch >/dev/null 2>&1; then
            export GOOSE_CC=clutch
        fi
    fi
    goose-lit "{{ pattern }}" {{ args }}

[windows]
lit pattern="tests" *args:
    $env:GOOSE_CC = (Resolve-Path tools/gcc_noavx.cmd).Path; goose-lit "{{ pattern }}" {{ args }}

[unix]
test-c:
    mkdir -p bin && cc -std=c11 -Wall -Wextra -Werror tests/smtc_ring_test.c -o bin/smtc_ring_test -lm && ./bin/smtc_ring_test

[windows]
test-c:
    New-Item -ItemType Directory -Force -Path bin | Out-Null; gcc -std=c11 -Wall -Wextra -Werror tests/smtc_ring_test.c -o bin/smtc_ring_test.exe -lm; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }; ./bin/smtc_ring_test.exe; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }; gcc -std=c11 -Wall -Wextra -Werror -mstackrealign tests/smtc_win_bridge_test.c shim/smtc_win_thumb.c -o bin/smtc_win_bridge_test.exe -lm; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }; ./bin/smtc_win_bridge_test.exe

crap target="." threshold="25.0":
    goose-lit crap "{{ target }}" --threshold {{ threshold }}

fmt:
    goose format .

fmt-check:
    goose format --check .

[unix]
bloat target="--last" top="10" sort="text":
    clutch bloat "{{ target }}" --top "{{ top }}" --sort "{{ sort }}"

[windows]
bloat target="--last" top="10" sort="text":
    $clutch = (Get-Command clutch.exe -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Source); if (-not $clutch -and (Test-Path 'C:\dev\tools\bin\clutch.exe')) { $clutch = 'C:\dev\tools\bin\clutch.exe' }; if (-not $clutch) { throw 'clutch.exe not found on PATH or C:\dev\tools\bin\clutch.exe' }; & $clutch bloat "{{ target }}" --top "{{ top }}" --sort "{{ sort }}"

[unix]
clutch-doctor:
    clutch doctor

[windows]
clutch-doctor:
    $clutch = (Get-Command clutch.exe -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Source); if (-not $clutch -and (Test-Path 'C:\dev\tools\bin\clutch.exe')) { $clutch = 'C:\dev\tools\bin\clutch.exe' }; if (-not $clutch) { throw 'clutch.exe not found on PATH or C:\dev\tools\bin\clutch.exe' }; & $clutch doctor

license-check:
    python tools/licensing.py --check

license-fix:
    python tools/licensing.py --fix

lint:
    ruff check tools/

logbook:
    python tools/logbook.py

logbook-check:
    python tools/logbook.py --check

sloc target=".":
    goose-lit sloc "{{ target }}" --smells --bce
