// Streaming HTTP and file hashing for the CDN's downloads (crates/evr-http-quest: ureq + rustls, no credential ever).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "cdn/cdn_fetch.h"

extern "C" {
int32_t evr_http_stream(const char* url, uint64_t from, int32_t head, int32_t (*on_head)(void*, int64_t, int64_t, const char*, const char*),
                        int32_t (*on_data)(void*, const uint8_t*, size_t), void* user, char* err, size_t err_cap);
int32_t evr_sha256_file(const char* path, uint8_t* out);
}

namespace evr::quest::cdn {

enum class Transfer { Failed = 0, Done = 1, Stopped = 2 };

/// GET `url` from byte `from`. `onHead` gets the status and the body length (-1: not said) once, `onData` the body.
/// Either returns false to stop.
Transfer Stream(const std::string& url, std::uint64_t from, const std::function<bool(long, std::int64_t)>& onHead,
                const std::function<bool(const std::uint8_t*, std::size_t)>& onData);

/// What the server says about its file (HEAD).
evr_cdn::Remote AskAbout(const std::string& url);

/// Lower-case sha256 of a file's bytes on disk; empty when it cannot be read.
std::string HashFile(const std::string& path);

}  // namespace evr::quest::cdn
