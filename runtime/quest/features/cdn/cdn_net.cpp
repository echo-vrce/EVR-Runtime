#include "features/cdn/cdn_net.h"

#include "features/profiler/stopwatch.h"

namespace evr::quest::cdn {
namespace {
struct Calls {
    const std::function<bool(long, std::int64_t)>& head;
    const std::function<bool(const std::uint8_t*, std::size_t)>& data;
    evr_cdn::Remote* remote;  // HEAD: what the headers say
};
int32_t OnHead(void* user, int64_t status, int64_t length, const char* tag, const char* sha256) {
    const Calls& c = *static_cast<Calls*>(user);
    if (c.remote != nullptr && status == 200 && length > 0)
        *c.remote = evr_cdn::MakeRemote(static_cast<std::uint64_t>(length), tag, sha256);
    return c.head(static_cast<long>(status), length) ? 1 : 0;
}
int32_t OnData(void* user, const uint8_t* p, size_t n) { return static_cast<Calls*>(user)->data(p, n) ? 1 : 0; }

Transfer Run(const std::string& url, std::uint64_t from, bool head, Calls calls) {
    // The reason text may name the address, so it is not logged (platform rule, http_quest.cpp).
    const int32_t r = evr_http_stream(url.c_str(), from, head ? 1 : 0, &OnHead, &OnData, &calls, nullptr, 0);
    return r == 1 ? Transfer::Done : r == 2 ? Transfer::Stopped : Transfer::Failed;
}
}  // namespace

Transfer Stream(const std::string& url, std::uint64_t from, const std::function<bool(long, std::int64_t)>& onHead,
                const std::function<bool(const std::uint8_t*, std::size_t)>& onData) {
    return Run(url, from, false, {onHead, onData, nullptr});
}

evr_cdn::Remote AskAbout(const std::string& url) {
    evr_cdn::Remote r;
    const std::function<bool(long, std::int64_t)> head = [](long, std::int64_t) { return true; };
    const std::function<bool(const std::uint8_t*, std::size_t)> data = [](const std::uint8_t*, std::size_t) { return true; };
    Run(url, 0, true, {head, data, &r});
    return r;
}

std::string HashFile(const std::string& path) {
    std::uint8_t d[32];
    profiler::Scope timed(profiler::kHash);
    if (evr_sha256_file(path.c_str(), d) != 1) return {};
    std::string hex;
    for (std::uint8_t b : d) {
        hex += "0123456789abcdef"[b >> 4];
        hex += "0123456789abcdef"[b & 15];
    }
    return hex;
}

}  // namespace evr::quest::cdn
