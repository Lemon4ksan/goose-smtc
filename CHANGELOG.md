# Changelog

## 0.1.0 (2026-12-15)


### Features

* add full Windows SMTC, Linux MPRIS2, and macOS MediaPlayer support ([1fa321e](https://github.com/Lemon4ksan/goose-smtc/commit/1fa321e8e256a1cbcdc774d53e094e11f2e2cd4a))
* implement Windows SMTC C11 bridge and Goose package ([acdd662](https://github.com/Lemon4ksan/goose-smtc/commit/acdd6625fcb0e4d9d7971cabd2ea9a640c9081b6))


### Bug Fixes

* **ci:** remove non-executable shebang from licensing script ([bc90ca6](https://github.com/Lemon4ksan/goose-smtc/commit/bc90ca62f016214ca924836efac4cf3a16942758))
* harden Windows/Linux/macOS SMTC shims, add ring tests and CI ([8972c5c](https://github.com/Lemon4ksan/goose-smtc/commit/8972c5cba62c482e92f091ecde246e6804404967))
* **macos:** define _DARWIN_C_SOURCE before headers for RTLD_DEFAULT ([51aaa11](https://github.com/Lemon4ksan/goose-smtc/commit/51aaa11434672ab06fc945f110db02bb51a5c9a5))


### Continuous Integration

* combine C11 shim checks and goose-lit tests into single OS matrix ([eb74566](https://github.com/Lemon4ksan/goose-smtc/commit/eb74566c2904ef6edc34ca5211d8947bb1dea6bd))
