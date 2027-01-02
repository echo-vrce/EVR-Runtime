# The platform contract: what the PC runtime's shared code gets from Windows, and the Quest functions that match it

Read at the clone's `quest-port` head (EVR-Runtime 71ec7be0 + lane B2's runtime/quest), 2026-12-20. Every PC line
below is READ at the `path:line` given. The Quest column names the function in this folder that keeps the same name
and signature.

## Http (core.h)

| | |
|---|---|
| Declaration | `struct HttpReply { bool ok = false; long status = 0; std::string body; };` and `HttpReply Http(const char* method, const std::string& url, const std::string& bearer, const std::string& payload, std::size_t maxBytes = 4u << 20);` in `namespace evr` (READ `runtime/include/evr/core.h:46-52`) |
| PC body | `runtime/src/core/core_pc.cpp:106-166` (WinHTTP) |
| Quest | `http_quest.cpp` (same declaration, compiled against `core.h` itself) on `crates/evr-http-quest` (ureq 2.12.1 + rustls) |

What the PC version guarantees, each READ in `core_pc.cpp`:
- A new WinHTTP session per call, user agent `evr-runtime`, the system's automatic proxy (`:120`). Quest: one shared
  agent (connection reuse), same user agent, no proxy (a headset has none configured for native code).
- Timeouts `WinHttpSetTimeouts(s, 10000, 10000, 20000, 20000)` = resolve 10 s, connect 10 s, send 20 s, receive 20 s
  (`:122`). Quest: connect 10 s (ureq's connect timeout covers resolve + connect), write 20 s, read 20 s.
- Every request sends `Content-Type: application/json` (`:130`), and `Authorization: Bearer <bearer>` when `bearer`
  is not empty (`:131`). Quest: the same.
- A non-empty `payload` is the request body; an empty one sends no body (`:134-136`). Quest: the same.
- Redirects: `WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS` (`:132-133`), which in WinHTTP also follows an HTTPS-to-HTTP
  redirect and keeps the added headers (INFERRED from the option's documented meaning, not run). Quest: up to 10
  redirects (WinHTTP's default count, INFERRED likewise; an 11th is a failure, `ok = false`, `status = 0`), followed
  by `crates/evr-http-quest` itself (ureq's own following is off). A deliberate narrowing, the **token rule**: the
  `Authorization: Bearer` header (the only credential header this layer adds) is resent on a redirect only when the
  new URL has the SAME ORIGIN as the ORIGINAL request: scheme, host and port all equal, the host compared
  case-insensitively, default ports normalised (443 for https, 80 for http). So https -> http never carries it, nor
  http -> https, nor another port of the same host, nor another host. Once a hop leaves the origin the token stays
  dropped for the rest of the chain, also if a later hop returns to the original origin (A -> B -> A: none at the
  second A). Methods on a redirect as ureq 2.12.1 does them: 301/302/303 turn POST etc. into a body-less GET;
  307/308 are followed only for GET/HEAD/OPTIONS/TRACE, otherwise the 3xx is the reply.
- `ok` turns true as soon as a response is received, WHATEVER the status (`:138-143`); `status` is the final status.
  `runtime/src/friends/friends_panel_platform.h:38-41` documents the same: "the transfer completed (any HTTP status)".
  Quest: the same (ureq's status errors are taken as completed transfers).
- Size cap: before each read the PC checks `body.size() + avail > maxBytes`; when over, `ok = false` and it stops
  reading, keeping the part already read (`:147-150`). A read error also gives `ok = false` (`:154-157`). Quest:
  reads at most `maxBytes + 1` bytes; one byte over gives `ok = false` and the body truncated to `maxBytes`.
- Failure before a response (bad URL `:119`, no session `:121`, connect/TLS/send failure `:134-138`): `ok = false`,
  `status = 0`, `body` empty. Quest: the same, and the reason goes to `evr::Log` as a Warning.
- Certificates: nothing in `core_pc.cpp` sets `SECURITY_FLAG_IGNORE_*` (searched the file for `SECURITY_FLAG`: NOT
  FOUND), so WinHTTP's default verification applies. Quest: rustls with the Mozilla root set compiled in
  (webpki-roots); there is no code path or setting that disables verification.
- Plain `http://` works (WinHTTP opens without `WINHTTP_FLAG_SECURE` for that scheme, `:125-127`). Quest: the same.
- Worker threads only: it blocks (`core.h:45`). Quest: the same.

A second declaration with the same shape but no `maxBytes` exists in `runtime/src/friends/friends_panel_platform.h:38-43`
(the friends panel's own platform seam, implemented per platform elsewhere). Not ported here; it can forward to
`evr::Http` with the 4 MiB default.

## Files (cdn_pc.cpp, file-local there; shared in `platform.h` here)

| Name and signature | PC (READ) | PC guarantee | Quest (`files_quest.cpp`) |
|---|---|---|---|
| `std::string ReadFile(const std::string& path)` | `runtime/src/cdn/cdn_pc.cpp:69-78` | whole file in 64 KiB reads; `""` when it cannot be opened | same, with `open`/`read` (EINTR retried) |
| `bool WriteFileAtomic(const std::string& path, const std::string& bytes)` | `cdn_pc.cpp:80-87` | writes `path + ".tmp"`, then `MoveFileExA(..., MOVEFILE_REPLACE_EXISTING)`; false on open/short write/move failure | temporary name unique per process and call (`path.tmp.<pid>.<n>`), `fsync`, then `rename` (atomic on one filesystem); the temporary file is removed on failure. MEASURED: platform_test `atomic-write-no-torn-reads` |
| `bool MakeDirs(const std::string& path)` | `CreateDirectoryA` calls, `cdn_pc.cpp:360-361`, `:295` | one level per call, result ignored | creates parents too; true when the folder exists |

## Paths

| Name | PC (READ) | Quest |
|---|---|---|
| `std::string GameDir()` | `core.h:55`, `core_pc.cpp:168-173` (folder of echovr.exe) | NOT defined: the game's files are inside its APK; a caller that needs it fails to link, on purpose |
| `std::string PluginsDir()` | `core.h:56`, `core_pc.cpp:174` | `DataDir()` |
| `std::string CdnDir()` | `core.h:57`, `core_pc.cpp:175` | `DataDir() + "/CDN"` |
| `std::string ContentDir()` | `core.h:58`, `core_pc.cpp:176` | `DataDir() + "/content"` |
| `Dir()` (the CDN cache) | `cdn_pc.cpp:114`, `PluginsDir() + "\\cdn"`, file-local | not a platform function: a Quest CDN file defines it as `evr::DataDir() + "/cdn"` |
| `void SetDataDir(const std::string&)`, `std::string DataDir()` | none (PC derives everything from the exe) | new: the runtime sets it at start from the folder the loader passes to `EvrRuntimeStart` (READ `crates/evr-loader-quest/src/lib.rs`, per RULES). Nothing in this folder names a package |

Separator: the PC shared code builds paths with `"\\"` (`cdn_pc.cpp:117,138,154,225,292-298`). Those are PC files and are
not compiled for Quest; a Quest port of them uses `"/"`.

## Crypto

| Name and signature | PC (READ) | Quest (`crypto_quest.cpp`) |
|---|---|---|
| `std::string Sha256Hex(const std::string& bytes)` | `cdn_pc.cpp:89-108`, BCrypt SHA-256, lower-case hex, `""` on a BCrypt failure | RustCrypto `sha2` 0.10 (already in `Cargo.lock`) through `evr_sha256`; cannot fail. Monocypher has no SHA-256, so it cannot come from there |
| `bool Ed25519(const std::uint8_t* sig, const std::uint8_t* key, const std::string& msg)` | `cdn_pc.cpp:110-112`, `crypto_ed25519_check` of Monocypher | the same call of the same library: Monocypher 4.0.2 (`runtime/CMakeLists.txt:76-81` fetches it UNPINNED); here pinned by sha256 `38d07179…0879c` in `CMakeLists.txt` and `tests/run_container.sh` |

## Log (core.h)

| Name | PC (READ) | Quest (`files_quest.cpp`) |
|---|---|---|
| `enum class LogLevel { Info, Warning, Error }; void Log(LogLevel level, const char* format, ...)` | `core.h:11-12`, `core_pc.cpp:42-56`: printf into 2048 bytes, appended with a time and I/W/E to `<plugins>\evr-runtime.log` | the same line to Android's log, tag `EVR` (Info/Warn/Error priority), and to `evr-runtime.log` in the EVR folder (`SetLogDir`, private values hidden), else in `<data>`; stderr off Android |

B2's `runtime/quest/log/log.h` (`evr::quest::log::Log(fmt, ...)`) is a different function in another namespace; the two
do not collide. Which one the runtime keeps is lane B3's call.

## The two platform-free CDN tests

`runtime/tests/cdn/test_cdn_index.cpp` and `test_cdn_catalog.cpp` need, beyond the C++ standard library:
gtest (1.15.2), nlohmann/json (3.11.3, `cdn_index.h:24`), and for the catalog test `cdn_catalog.h:39-40` pulls
`evr/symbol.h` and `friends/friends_package.h`, which includes `<zstd.h>` (`friends_package.h:25`) and
`friends/friends_canvas.h` → `friends/ui_canvas.h`. All of those headers are platform-free (their includes are the
standard library, zstd and each other; READ at the lines above): none needed porting. zstd 1.5.6 is built from source,
pinned by sha256.
