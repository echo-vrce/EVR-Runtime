// Stage A of the CDN feature: pass-through observers on the two functions through which resource bytes reach the
// game (cdn_pins.h). Each detour logs its first 20 calls (pointers and first words, read without faulting), calls the
// original with the same registers and returns its result unchanged. Nothing is replaced.
#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

#include "features/cdn/cdn_pins.h"
#include "features/cdn/cdn_quest.h"
#include "hook/hook.h"
#include "platform/platform.h"

namespace evr::quest::cdn {
namespace {

using evr::Log;
using evr::LogLevel;
using ull = unsigned long long;

// As game.cpp: at most 8 integer arguments in, x0/x1 out (both functions take one or two pointers and return void or
// an int; none returns through x8).
struct Ret {
    std::uint64_t x0, x1;
};
using Fn = Ret (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
                   std::uint64_t, std::uint64_t);
#define EVR_ARGS                                                                                                  \
    std::uint64_t a0, std::uint64_t a1, std::uint64_t a2, std::uint64_t a3, std::uint64_t a4, std::uint64_t a5, \
        std::uint64_t a6, std::uint64_t a7
#define EVR_PASS a0, a1, a2, a3, a4, a5, a6, a7

constexpr std::uint64_t kLogFirst = 20;
void* volatile g_orig[kCdnPinCount] = {};
std::atomic<std::uint64_t> g_calls[kCdnPinCount];

inline Ret Orig(int id, EVR_ARGS) {
    void* f;
    while ((f = g_orig[id]) == nullptr) {  // Install publishes the trampoline before the patch; a second guard
    }
    return reinterpret_cast<Fn>(f)(EVR_PASS);
}

// `n` 64-bit words at `p`, as hex, copied with process_vm_readv on our own process (an unmapped address gives "?").
std::string Words(std::uint64_t p, int n) {
    std::uint64_t w[8] = {};
    if (n > 8) n = 8;
    std::string out;
    if (!p) return "null";
    iovec l{w, static_cast<size_t>(n) * 8}, r{reinterpret_cast<void*>(p), static_cast<size_t>(n) * 8};
    const ssize_t got = process_vm_readv(getpid(), &l, 1, &r, 1, 0);
    for (int i = 0; i < n; ++i) {
        char b[24];
        if (got >= static_cast<ssize_t>((i + 1) * 8)) std::snprintf(b, sizeof b, "%s%llx", i ? " " : "", (ull)w[i]);
        else std::snprintf(b, sizeof b, "%s?", i ? " " : "");
        out += b;
    }
    return out;
}

// The resource's 64-bit name at +0x38 (lane B6's TextureAttach observer, moved here: F1, PC hint "name").
std::uint64_t NameOf(std::uint64_t res) {
    std::uint64_t v = 0;
    iovec l{&v, 8}, r{reinterpret_cast<void*>(res + 0x38), 8};
    if (!res || process_vm_readv(getpid(), &l, 1, &r, 1, 0) != 8) return 0;
    return v;
}
// Textures whose every Attach is logged (the first 4 times each): common_white (lane B7's same-bytes test) and
// evr_lobby_poster (its poster), names from echo-symbols / lane C2; ui_mnu_news_latest (lane B9's replaced menu
// news texture, name from lane F3).
constexpr std::uint64_t kWatched[] = {0x4ae6b4f073d88ae9ULL, 0x85c8a8ec5d6c774aULL, 0x4bc2590a55dc5b9eULL};
constexpr int kWatchedCount = static_cast<int>(sizeof(kWatched) / sizeof(kWatched[0]));
std::atomic<std::uint32_t> g_watchedSeen[kWatchedCount];

// CGTextureResource::Attach(SResourceAttachContext& ctx): x0 = this, x1 = ctx. this+0x70..+0x78 (README: +0x70 the
// descriptor pointer it stores, +0x78 a record whose +0x28 set means "already attached"), ctx's first 4 words
// (+0x00 its vtable: Attach calls ctx->vtable[+0x58] and [+0x48]), the name at +0x38. The result after the original.
Ret DAttach(EVR_ARGS) {
    const std::uint64_t n = ++g_calls[kTextureAttach];
    const std::uint64_t name = NameOf(a0);
    bool show = n <= kLogFirst;
    for (int i = 0; i < kWatchedCount; ++i)
        if (name == kWatched[i] && g_watchedSeen[i].fetch_add(1) < 4) show = true;
    std::string pre;
    if (show) pre = "this+0x70[0..1]=" + Words(a0 + 0x70, 2) + " ctx[0..3]=" + Words(a1, 4);
    const Ret r = Orig(kTextureAttach, EVR_PASS);
    if (show)
        Log(LogLevel::Info,
            "[EVR.CDN] obs Attach #%llu this=0x%llx ctx=0x%llx name(+0x38)=0x%016llx %s result=%u after:this+0x70=%s",
            (ull)n, (ull)a0, (ull)a1, (ull)name, pre.c_str(), static_cast<unsigned>(r.x0), Words(a0 + 0x70, 1).c_str());
    if (n % 200 == 0) Log(LogLevel::Info, "[EVR.CDN] obs Attach calls=%llu", (ull)n);
    return r;
}

constexpr Fn kDetours[kCdnPinCount] = {DAttach};

}  // namespace

void InstallObservers(const std::string& root, void* libr15, std::uint64_t bias) {
    int installed = 0;
    for (int i = 0; i < kCdnPinCount; ++i) {
        const game::Pin& p = kCdnPins[i];
        if (access((root + "/evr-nohook-" + p.label).c_str(), F_OK) == 0) {
            Log(LogLevel::Info, "[EVR.CDN] hook %s skipped (evr-nohook-%s present)", p.label, p.label);
            continue;
        }
        dlerror();
        void* a = libr15 ? dlsym(libr15, p.mangled) : nullptr;
        const std::uint64_t want = bias + p.vaddr;
        if (!a || reinterpret_cast<std::uint64_t>(a) != want) {
            Log(LogLevel::Warning, "[EVR.CDN] hook %s: symbol at 0x%llx, map says 0x%llx (libr15+0x%llx): not used",
                p.label, (ull)reinterpret_cast<std::uint64_t>(a), (ull)want, (ull)p.vaddr);
            continue;
        }
        const hook::Result r = hook::Install(a, reinterpret_cast<void*>(kDetours[i]), const_cast<void**>(&g_orig[i]));
        if (!r.ok) {
            Log(LogLevel::Warning, "[EVR.CDN] hook %s refused: %s", p.label, r.reason.c_str());
            continue;
        }
        hook::Info inf;
        hook::GetInfo(a, &inf);
        Log(LogLevel::Info, "[EVR.CDN] hook %s ok at libr15+0x%llx (%s%s)", p.label, (ull)p.vaddr,
            inf.near ? "near" : "far", inf.used_proc_mem ? ", via /proc/self/mem" : "");
        ++installed;
    }
    Log(LogLevel::Info, "[EVR.CDN] observers %d/%d installed", installed, static_cast<int>(kCdnPinCount));
}

}  // namespace evr::quest::cdn
