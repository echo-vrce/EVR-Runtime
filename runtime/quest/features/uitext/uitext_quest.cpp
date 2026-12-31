#include "features/uitext/uitext_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>

#include "evr/ui_text.h"
#include "features/uitext/canvas_place.h"
#include "log/log.h"

namespace evr::quest::uitext {
namespace {

using ull = unsigned long long;

struct Pin {
    const char* mangled;
    std::uint64_t vaddr;
    std::uint32_t first[2];
};
// libr15.so, READ from its disassembly 2026-12-21.
constexpr Pin kSpace{"_ZNK10NRadEngine8CncaGame11GameSpaceMTEy", 0x17f9370, {0xf94fbc08, 0xeb01011f}};
constexpr Pin kFind{"_ZN10NRadEngine16CComponentHandleINS_11CCanvasUICSEE4FindEPNS_15CncaGameSpaceMTENS_9CSymbol64ES5_",
                    0x16fe628, {0xd10103ff, 0xa90253f5}};
// SetText's first word is not checked: features/wording hooks it, and our writes go through that hook like the game's.
constexpr Pin kSetText{"_ZN10NRadEngine11CCanvasUICS7SetTextENS_18SCompactPoolHandleENS_9CSymbol64EPKc", 0x139111c, {}};
// CCanvasUICS::SetElementPosition: the element's pivot, in the canvas's own units (space 2 would be normalized).
constexpr Pin kSetPosition{"_ZN10NRadEngine11CCanvasUICS18SetElementPositionENS_18SCompactPoolHandleENS_9CSymbol64ERKNS_8C2VectorENS_18EUICoordinateSpaceE",
                           0x13912dc, {0xd100c3ff, 0xf9000bf4}};
constexpr std::size_t kSpaceCount = 0x1f78;  // CncaGame: how many game spaces (GameSpaceMT's own bound)
constexpr std::uint64_t kAnyComponent = ~0ULL;

// CComponentHandle<CCanvasUICS>, as CSetText2Node::Enter prepares it: Find fills it or leaves it empty.
struct alignas(8) Handle {
    void* game = nullptr;               // +0x00, null = nothing found
    std::uint64_t space = ~0ULL;        // +0x08
    std::uint64_t component = ~0ULL;    // +0x10
    std::uint64_t actor = 0x0000ffffffffffffULL;  // +0x18
    std::uint64_t index = 0xffff;       // +0x20, flags at +0x24
    std::uint64_t more[3] = {~0ULL, ~0ULL, ~0ULL};  // +0x28
    void* canvas = nullptr;             // +0x40
    std::uint64_t pool = 0xffff;        // +0x48 the compact handle, +0x4c a lock word
};
static_assert(sizeof(Handle) == 0x50 && offsetof(Handle, canvas) == 0x40);

constexpr std::size_t kMaxText = 127;
constexpr std::uint64_t kRetryMs = 500, kGiveUpMs = 10 * 60 * 1000;

struct Waiting {
    std::string text;
    std::uint64_t since;
};
using Target = std::pair<std::uint64_t, std::uint64_t>;  // actor, item

Targets g_game;
std::atomic<bool> g_ready{false}, g_hasPending{false};
std::mutex g_mutex;
std::map<Target, Waiting>& Pending() {  // never destroyed: posted from detached threads
    static auto* m = new std::map<Target, Waiting>;
    return *m;
}
struct Move {
    float xy[2];
    std::uint64_t since;
};
std::map<Target, Move>& Moves() {
    static auto* m = new std::map<Target, Move>;
    return *m;
}
std::uint64_t g_nextTry = 0;  // game loop only
void* g_gameNow = nullptr;    // game loop only: CR15Game, from OnFrame

std::uint64_t NowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000 + static_cast<std::uint64_t>(ts.tv_nsec) / 1000000;
}

bool SafeRead(std::uint64_t address, void* out, std::size_t n) {
    if (address == 0) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(address), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

Handle Canvas(void* game, std::uint64_t actor) {
    std::uint64_t spaces = 0;
    if (SafeRead(reinterpret_cast<std::uint64_t>(game) + kSpaceCount, &spaces, 8) && spaces <= 64) {
        for (std::uint64_t i = 0; i < spaces; ++i) {
            void* space = g_game.space(game, i);
            if (space == nullptr) continue;
            Handle h;
            g_game.find(&h, space, actor, kAnyComponent);
            if (h.game != nullptr && h.canvas != nullptr) return h;
        }
    }
    return Handle{};
}

void* Resolve(void* libr15, std::uint64_t bias, const Pin& pin) {
    void* p = dlsym(libr15, pin.mangled);
    std::uint32_t w[2] = {};
    const bool ok = p != nullptr && reinterpret_cast<std::uint64_t>(p) == bias + pin.vaddr &&
                    SafeRead(bias + pin.vaddr, w, sizeof w) &&
                    (pin.first[0] == 0 || std::memcmp(w, pin.first, sizeof w) == 0);
    if (!ok) log::Log("menu text: libr15+0x%llx is not what it should be; no texts are written", static_cast<ull>(pin.vaddr));
    return ok ? p : nullptr;
}

bool (*g_follows)(const char*) = nullptr;
std::atomic<bool> g_following{false};
std::mutex g_followMutex;
std::map<std::pair<CanvasPlace, std::uint64_t>, bool> g_followed;  // place, item

}  // namespace

void SawText(std::uint64_t system, std::uint64_t handle, std::uint64_t item, const char* text) {
    const bool ours = g_follows != nullptr && g_follows(text);
    if (!ours && !g_following.load(std::memory_order_relaxed)) return;
    CanvasPlace place;
    place.system = system, place.handle = handle & 0xffffffffu;
    std::lock_guard<std::mutex> lock(g_followMutex);
    if (ours && LookAt(system, place.handle, &place)) g_followed[{place, item}] = true;
    if (!ours) g_followed.erase({place, item});
    g_following.store(!g_followed.empty(), std::memory_order_relaxed);
}

void InstallAt(const Targets& t) {
    g_game = t;
    g_ready = t.space != nullptr && t.find != nullptr && t.setText != nullptr;
}

bool Install(void* libr15, std::uint64_t bias) {
    Targets t;
    t.space = reinterpret_cast<decltype(t.space)>(Resolve(libr15, bias, kSpace));
    t.find = reinterpret_cast<decltype(t.find)>(Resolve(libr15, bias, kFind));
    t.setText = reinterpret_cast<decltype(t.setText)>(Resolve(libr15, bias, kSetText));
    t.setPosition = reinterpret_cast<decltype(t.setPosition)>(Resolve(libr15, bias, kSetPosition));
    InstallAt(t);
    if (g_ready) log::Log("menu text: writer ready");
    return g_ready;
}

CanvasRef FindCanvas(std::uint64_t actor) {
    if (!g_ready.load() || g_gameNow == nullptr) return {};
    const Handle h = Canvas(g_gameNow, actor);
    return {h.canvas, static_cast<std::uint32_t>(h.pool)};
}

CanvasRef FindCanvasIn(void* space, std::uint64_t actor) {
    if (!g_ready.load() || space == nullptr) return {};
    Handle h;
    g_game.find(&h, space, actor, kAnyComponent);
    return h.game != nullptr ? CanvasRef{h.canvas, static_cast<std::uint32_t>(h.pool)} : CanvasRef{};
}
void SetCanvasText(const CanvasRef& at, std::uint64_t item, const char* text) {
    if (g_ready.load() && at.canvas != nullptr) g_game.setText(at.canvas, at.pool, item, text);
}

void OnFrame(void* game) {
    g_gameNow = game;
    if (!g_hasPending.load(std::memory_order_acquire) || game == nullptr) return;
    const std::uint64_t now = NowMs();
    if (now < g_nextTry) return;
    std::map<Target, Waiting> work;
    std::map<Target, Move> moves, moveRetry;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        work.swap(Pending());
        moves.swap(Moves());
        g_hasPending = false;
    }
    std::map<std::uint64_t, Handle> canvases;
    std::map<Target, Waiting> retry;
    for (auto& [target, w] : work) {
        auto it = canvases.find(target.first);
        if (it == canvases.end()) it = canvases.emplace(target.first, Canvas(game, target.first)).first;
        const Handle& h = it->second;
        if (h.canvas == nullptr) {
            if (now - w.since < kGiveUpMs) retry.emplace(target, std::move(w));
            continue;
        }
        const std::uint32_t ok = g_game.setText(h.canvas, h.pool & 0xffffffffu, target.second, w.text.c_str());
        log::Log("menu text: item %016llx of actor %016llx %s (%zu characters)", static_cast<ull>(target.second),
                 static_cast<ull>(target.first), ok != 0 ? "written" : "REFUSED", w.text.size());
    }
    for (const auto& [target, m] : moves) {
        auto it = canvases.find(target.first);
        if (it == canvases.end()) it = canvases.emplace(target.first, Canvas(game, target.first)).first;
        const Handle& h = it->second;
        if (h.canvas == nullptr) {
            if (now - m.since < kGiveUpMs) moveRetry.emplace(target, m);
        } else if (g_game.setPosition(h.canvas, h.pool & 0xffffffffu, target.second, m.xy, 0) == 0) {
            log::Log("menu text: item %016llx of actor %016llx not moved", static_cast<ull>(target.second), static_cast<ull>(target.first));
        }
    }
    if (!retry.empty() || !moveRetry.empty()) {
        g_nextTry = now + kRetryMs;
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto& [target, w] : retry) Pending().emplace(target, std::move(w));  // a newer post wins
        for (const auto& [target, m] : moveRetry) Moves().emplace(target, m);
        g_hasPending = true;
    }
}

}  // namespace evr::quest::uitext

namespace evr {

void FollowUiText(bool (*is)(const char*)) { evr::quest::uitext::g_follows = is; }

int BlankFollowedUiText() {
    using namespace evr::quest::uitext;
    decltype(g_followed) places;
    {
        std::lock_guard<std::mutex> lock(g_followMutex);
        places.swap(g_followed);
        g_following.store(false, std::memory_order_relaxed);
    }
    if (g_game.setText == nullptr) return 0;
    int blanked = 0;
    for (const auto& [at, _] : places)
        if (StillThere(at.first)) blanked += g_game.setText(reinterpret_cast<void*>(at.first.system), at.first.handle, at.second, "") != 0;
    return blanked;
}

UiTextResult PostUiText(std::uint64_t actor, std::uint64_t item, const std::string& text) {
    using namespace evr::quest::uitext;
    if (!g_ready.load() || text.size() > kMaxText) return UiTextResult::Refused;
    for (unsigned char c : text)
        if (c < 0x20 || c > 0x7E) return UiTextResult::Refused;
    std::lock_guard<std::mutex> lock(g_mutex);
    Pending()[{actor, item}] = {text, NowMs()};
    g_hasPending.store(true, std::memory_order_release);
    return UiTextResult::Queued;
}

UiTextResult PostUiMove(std::uint64_t actor, std::uint64_t item, float x, float y) {
    using namespace evr::quest::uitext;
    if (!g_ready.load() || g_game.setPosition == nullptr) return UiTextResult::Refused;
    std::lock_guard<std::mutex> lock(g_mutex);
    Moves()[{actor, item}] = {{x, y}, NowMs()};
    g_hasPending.store(true, std::memory_order_release);
    return UiTextResult::Queued;
}

}  // namespace evr
