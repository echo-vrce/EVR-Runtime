#include "features/actors/actors_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

#include "log/log.h"

namespace evr::quest::actors {
namespace {

using ull = unsigned long long;

struct Pin {
    const char* mangled;
    std::uint64_t vaddr;
    std::uint32_t first[2];
};
// libr15.so, READ 2026-12-21. The two thunks set the reason to 1 (scripts' own) and go on to the entries game.cpp hooks.
constexpr Pin kEnable{"_ZN10NRadEngine13CncaGameSpace11EnableActorENS_6SActorE", 0x1809720, {0x52800022, 0x17dce287}};
constexpr Pin kDisable{"_ZN10NRadEngine13CncaGameSpace12DisableActorENS_6SActorE", 0x1809c04, {0x52800022, 0x17dc998e}};
// Its first word is not checked: game.cpp hooks it (4 or 16 bytes), and what we send goes through that hook.
constexpr Pin kSend{"_ZN10NRadEngine13CncaGameSpace18SendComponentEventERKNS_15SComponentEventEj", 0x1807264, {}};

constexpr std::uint64_t kMaxActors = 0xFFFE, kMaxSpaces = 64;

// Added at start while the hooks may already run: a slot is filled before the count says so. Never removed.
template <typename Fn, int kMax>
struct List {
    Fn items[kMax] = {};
    std::atomic<int> count{0};
    std::mutex mutex;
    void Add(Fn fn) {
        std::lock_guard<std::mutex> lock(mutex);
        const int n = count.load();
        if (fn == nullptr) return;
        if (n == kMax) return log::Log("actors: too many listeners, one is left out");
        items[n] = fn;
        count.store(n + 1, std::memory_order_release);
    }
    int size() const { return count.load(std::memory_order_acquire); }
};
List<ActorListener, 16> g_actorListeners;
List<EventListener, 16> g_eventListeners;
List<EventGate, 8> g_gates;

Targets g_game;
std::atomic<bool> g_ready{false};
std::atomic<const void*> g_cr15{nullptr};
thread_local int t_depth = 0;

bool Read(std::uint64_t at, void* out, std::size_t n) {
    at &= ~0ULL >> 8;  // Android marks heap addresses in the top byte
    if (at < 0x1000) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(at), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

bool Names(std::uint64_t space, std::uint64_t* names, std::uint64_t* count) {
    std::uint64_t table = 0;
    return space != 0 && Read(space + kActorTable, &table, 8) && table != 0 && Read(table + kNames, names, 8) &&
           Read(table + kCount, count, 8) && *count > 0 && *count <= kMaxActors;
}

struct Entry {
    std::uint64_t id, space;
};
std::vector<Entry> Spaces() {
    const auto game = reinterpret_cast<std::uint64_t>(g_cr15.load(std::memory_order_acquire));
    std::uint64_t list = 0, n = 0;
    if (game == 0 || !Read(game + kSpaces, &list, 8) || !Read(game + kSpaceCount, &n, 8) || n == 0 || n > kMaxSpaces) return {};
    std::vector<Entry> all(n);
    if (!Read(list, all.data(), n * sizeof(Entry))) return {};
    return all;
}

void* Resolve(void* libr15, std::uint64_t bias, const Pin& pin) {
    void* p = dlsym(libr15, pin.mangled);
    std::uint32_t w[2] = {};
    const bool ok = p != nullptr && reinterpret_cast<std::uint64_t>(p) == bias + pin.vaddr && Read(bias + pin.vaddr, w, sizeof w) &&
                    (pin.first[0] == 0 || std::memcmp(w, pin.first, sizeof w) == 0);
    if (!ok) log::Log("actors: libr15+0x%llx is not what it should be; no actor is switched, no event sent", static_cast<ull>(pin.vaddr));
    return ok ? p : nullptr;
}

}  // namespace

void InstallAt(const Targets& t) {
    g_game = t;
    g_ready = t.enable != nullptr && t.disable != nullptr && t.send != nullptr;
}

bool Install(void* libr15, std::uint64_t bias) {
    Targets t;
    t.enable = reinterpret_cast<decltype(t.enable)>(Resolve(libr15, bias, kEnable));
    t.disable = reinterpret_cast<decltype(t.disable)>(Resolve(libr15, bias, kDisable));
    t.send = reinterpret_cast<decltype(t.send)>(Resolve(libr15, bias, kSend));
    InstallAt(t);
    if (g_ready) log::Log("actors: ready");
    return g_ready;
}

void OnFrame(const void* game) { g_cr15.store(game, std::memory_order_release); }

std::uint64_t FindSpace(std::uint64_t actor) {
    for (const Entry& e : Spaces())
        if (ActorIndex(e.space, actor) >= 0) return e.space;
    return 0;
}

bool SpaceLoaded(std::uint64_t space) {
    if (space == 0) return false;
    for (const Entry& e : Spaces())
        if (e.space == space) return true;
    return false;
}

std::uint64_t SpaceId(std::uint64_t space) {
    std::uint64_t id = 0;
    return space != 0 && Read(space + kSpaceId, &id, 8) ? id : 0;
}

EventScope::EventScope() : outer_(t_depth++ == 0) {}
EventScope::~EventScope() { --t_depth; }

bool EventScope::Dispatch(std::uint64_t space, std::uint64_t event) const {
    if (!outer_ || event == 0) return true;
    for (int i = 0, n = g_gates.size(); i < n; ++i)
        if (!g_gates.items[i](space, event)) return false;
    for (int i = 0, n = g_eventListeners.size(); i < n; ++i) g_eventListeners.items[i](space, event);
    return true;
}

void AfterActor(std::uint64_t space, std::uint64_t ident, bool on) {
    const int n = g_actorListeners.size();
    if (n == 0) return;
    std::uint64_t names = 0, count = 0, name = 0;
    const std::uint64_t index = ident & 0xFFFF;
    if (!Names(space, &names, &count) || index >= count || !Read(names + index * 8, &name, 8)) name = 0;
    for (int i = 0; i < n; ++i) g_actorListeners.items[i](space, name, on);
}

void ResetForTests() {
    g_actorListeners.count = 0;
    g_eventListeners.count = 0;
    g_gates.count = 0;
    g_cr15 = nullptr;
    InstallAt({});
}

}  // namespace evr::quest::actors

namespace evr {

using namespace evr::quest::actors;

void OnActorEnabled(ActorListener fn) { g_actorListeners.Add(fn); }
void OnComponentEvent(EventListener fn) { g_eventListeners.Add(fn); }
void GateComponentEvents(EventGate fn) { g_gates.Add(fn); }
bool InstallActorHooks(int) { return g_ready; }
bool InstallEventHook() { return g_ready; }
void LogDistinctEvents(int) {}

int ActorIndex(std::uint64_t space, std::uint64_t actor) {
    std::uint64_t names = 0, count = 0;
    if (!Names(space, &names, &count)) return -1;
    std::uint64_t part[256];
    for (std::uint64_t i = 0; i < count; i += 256) {
        const std::uint64_t n = count - i < 256 ? count - i : 256;
        if (!Read(names + i * 8, part, n * 8)) return -1;
        for (std::uint64_t k = 0; k < n; ++k)
            if (part[k] == actor) return static_cast<int>(i + k);
    }
    return -1;
}

bool SetActorEnabled(std::uint64_t space, std::uint64_t actor, bool on) {
    if (!g_ready.load()) return false;
    const int index = ActorIndex(space, actor);  // also proves that `space` still is a space with this actor
    if (index < 0) return false;
    (on ? g_game.enable : g_game.disable)(reinterpret_cast<void*>(space), SenderWord(static_cast<std::uint16_t>(index)));
    return true;
}

std::uint64_t EventSender(std::uint64_t space, std::uint64_t event) {
    std::uint64_t word = 0, names = 0, count = 0, name = 0;
    if (!Read(event + event_layout::kSenderOffset, &word, 8)) return 0;
    const std::uint64_t index = word & 0xFFFF;
    if (index == event_layout::kNoSender || !Names(space, &names, &count) || index >= count) return 0;
    return Read(names + index * 8, &name, 8) ? name : 0;
}

bool SendComponentEvent(std::uint64_t space, const void* event) {
    std::uint64_t names = 0, count = 0;
    if (!g_ready.load() || event == nullptr || !Names(space, &names, &count)) return false;
    g_game.send(reinterpret_cast<void*>(space), event, 1);
    return true;
}

}  // namespace evr
