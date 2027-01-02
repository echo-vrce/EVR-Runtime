# runtime/quest/platform: the Quest platform layer

The few functions the PC runtime's shared logic gets from Windows (WinHTTP, Win32 files, BCrypt, Monocypher), for
Android, under the same names and signatures. `CONTRACT.md` lists each one with the PC line it matches.

| File | What |
|---|---|
| `platform.h` | `SetDataDir`/`DataDir`, `ReadFile`, `WriteFileAtomic`, `MakeDirs`, `Sha256Hex`, `Ed25519` (namespace `evr`); `Http`, `Log` and the paths come from `runtime/include/evr/core.h` unchanged |
| `http_quest.cpp` | `evr::Http` on `crates/evr-http-quest` (C ABI in `evr_http_quest.h`) |
| `files_quest.cpp` | files, folders, paths, `evr::Log` (Android log tag `EVR` + `evr-runtime.log` in the EVR folder beside `evr-loader.log`, private values hidden; in `<data>` when that folder cannot be written; written by a thread of its own: `evr/log_writer.h`) |
| `crypto_quest.cpp` | `Sha256Hex` (RustCrypto sha2), `Ed25519` (Monocypher 4.0.2 `crypto_ed25519_check`, as on PC) |
| `CMakeLists.txt` | target `evr_quest_platform`; tests; size probe. Every download pinned by sha256 |
| `tests/platform_test.cpp` | the layer's checks as one program; `tests/run_container.sh` runs everything in a container |
| `../../../crates/evr-http-quest` | Rust static library: ureq 2.12.1 + rustls 0.23 + ring, Mozilla roots compiled in (webpki-roots); pinned in `Cargo.lock` |

Why Rust for HTTP: the NDK has no HTTP or TLS library for native code, and Android's own (Java `HttpsURLConnection`,
Conscrypt) is reachable only through JNI from inside the app. ureq is already in the workspace (`evr-updater`), every
crate is pinned in `Cargo.lock`, and it cross-compiles with the `evrq-ndk` image. Certificate checking cannot be turned
off: no code path builds an unverified TLS configuration, and the roots are compiled in, so the headset's own
certificate store is not consulted.

## Wiring it in (lane B3)
- `add_subdirectory(platform)` in `runtime/quest/CMakeLists.txt`, link `evr_quest_platform` into `evr-runtime`.
- Build the Rust library first: `cargo ndk -t arm64-v8a --platform 29 build --release --locked -p evr-http-quest`.
- In `EvrRuntimeStart`, call `evr::SetDataDir(<the folder the loader passes>)` before anything logs or reads files.
- `evr::Http` blocks: worker threads only, as on PC.

## Build and test
Container (Apple-silicon Mac or any arm64 host; image `rust:1.88-bookworm`, measured digest
`sha256:af306cfa71d987911a781c37b59d7d67d934f49684058f96cf72079c3626bfe0`), from the repo root:

    docker run --rm --platform linux/arm64 -v "$PWD":/src -v evrq-b4-build:/b \
      rust@sha256:af306cfa71d987911a781c37b59d7d67d934f49684058f96cf72079c3626bfe0 \
      bash /src/runtime/quest/platform/tests/run_container.sh

NDK (image `evrq-ndk`: NDK r27c, Rust 1.88.0, cargo-ndk 3.5.4), from the repo root:

    cargo ndk -t arm64-v8a --platform 29 build --release --locked -p evr-http-quest
    cmake -S runtime/quest/platform -B build-qp -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
      -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29
    cmake --build build-qp

Headset: push `platform_test`, `test_cdn_index`, `test_cdn_catalog` to `/data/local/tmp/<dir>` and run
`EVR_LOG_STDERR=1 ./platform_test /data/local/tmp/<dir>/scratch` (failure reasons go to stderr with that variable;
otherwise to Android's log, tag `EVR`), then the two gtest programs.

`platform_test` contacts public test services only (example.com, httpbin.org, badssl.com). Offline checks only:
`platform_test <dir> offline` (the local redirect checks below run in both modes: they need no outside network).

## Redirects and the token (since 2026-12-20, lane X1)
The rule, coded in `crates/evr-http-quest/src/lib.rs` (`same_origin`, applied in `request`): on a redirect the
`Authorization: Bearer` token is resent only when the new URL has the same ORIGIN as the original request: scheme,
host and port all equal, host case-insensitive, default ports normalised (443 https, 80 http). https -> http, another
port of the same host and another host never get it; once dropped it stays dropped for the rest of the chain
(A -> B -> A: none at the second A). The crate follows redirects itself (up to 10; ureq's own following is off,
because ureq's `RedirectAuthHeaders::SameHost` compares the host only and compares to the previous hop).

Checks (MEASURED 2026-12-20, arm64 container, gcc 12.2.0, rustc 1.88.0): `platform_test` 38/38 (the 30 before plus
8 `local-*` checks against two stand-in HTTP servers on 127.0.0.1 inside the test: same origin relative and absolute
keep the token, another port drops it, `localhost` (another host) drops it, A -> B -> A stays dropped, 10 redirects
followed and an 11th refused, with a control that the token arrives directly); `cargo test -p evr-http-quest` 4/4
(the scheme cases https <-> http, default ports, host case, subdomain, unparseable, and Location resolution: unit
level, because a local TLS stand-in cannot hold a certificate under the compiled-in roots). Planted failure: the same
tests built with the previous `lib.rs` (host-only rule) FAIL `local-other-port-drops-token` (the token arrived at
port B), `local-chain-a-b-a-stays-dropped` and `local-ten-redirects-followed-eleventh-refused` (ureq stopped at 9):
35 pass, 3 fail. Not run on the headset since this change.

## Results (MEASURED 2026-12-20T04:2x-04:33Z)
Both places: platform_test 30/30 PASS, test_cdn_index 5/5, test_cdn_catalog 9/9.
- arm64 Linux container on the Mac (gcc 12.2.0, rustc 1.88.0), and
- the Quest 3 (`getprop ro.product.model` = Quest 3), NDK r27c build, run from `/data/local/tmp/evrq-b4` by `adb shell`.

What the checks show: HTTPS GET 200 with the body's sha256 (example.com,
`25ddf2c8…62e484`); a 302 to another host followed (same body) and a chain of two relative redirects; a 64 KiB body
refused at a 1000-byte cap (`ok=0`, 1000 bytes kept); a 200-byte body dripped over 10 s refused at a 20-byte cap after
1.05 s (container) / 1.06 s (headset), while the same body under the cap takes 10.04 s (control: the cap stops the
reading); the badssl.com control connects (200) and expired, wrong.host, self-signed and untrusted-root are refused
with a certificate reason (`invalid peer certificate: certificate expired` / `not valid for name` / `UnknownIssuer`);
a POST to httpbin.org/anything arrives with method POST, `Authorization: Bearer evrq-test-token`,
`Content-Type: application/json` and the JSON byte for byte; plain `http://` works; a 404 is `ok` with status 404; the
token follows a same-host redirect; a malformed URL fails; SHA-256 (empty, "abc") and Ed25519 (RFC 8032 tests 1 and 2,
plus a wrong message, a flipped signature bit and a wrong key refused) match; atomic write: 0 torn reads in 8447
(container) / 4332 (headset) reads during 400 replacements, while the control (in-place writes) is seen torn 7416 /
6961 times.

Headset note: the first two headset runs had network timeouts to badssl.com (connect timed out, os error 11); the
first run's TLS checks therefore passed for the wrong reason, which is why the TLS checks now require a certificate
reason and retry up to four times on a network failure. The third run passed every check on its first attempt.

## Size (MEASURED, NDK r27c, Release, stripped with llvm-strip)
Two shared libraries alike but for the platform calls (`tests/size_probe.cpp` reaches every function,
`tests/size_empty.cpp` none), linked with `--gc-sections`, hidden visibility, c++_static:
`size_probe` 2,505,360 bytes, `size_empty` 266,632 bytes: the layer adds **2,238,728 bytes (about 2.1 MiB)** to
evr-runtime.so. Most is the TLS stack (rustls + ring) and the root set. Two measured facts behind that number:
- without `-Wl,--exclude-libs` for the Rust archive (now in `CMakeLists.txt`, inherited by whatever links
  `evr_quest_platform`) the probe was 4,633,624 bytes: the archive's symbols were exported and kept;
- a size-tuned Rust profile (opt-level s, fat LTO, 1 codegen unit, set by environment) measured LARGER before that fix
  (4,985,544 bytes); it was not re-measured after it.
`libevr_http_quest.a` itself is 32 MB (debug info and unused code; the linker keeps what is reached).
