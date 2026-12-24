// VeilNet stage A on Quest: install, the two pass-through detours, the netgame look (veilnet_quest.h).
#include "features/veilnet/veilnet_quest.h"

#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "crash/guard.h"
#include "features/veilnet/veilnet_core.h"
#include "features/veilnet/veilnet_pins.h"
#include "hook/hook.h"
#include "log/log.h"
#include "game/switches.h"

namespace evr::quest::veilnet {
namespace {

using ull = unsigned long long;
namespace P = evr::quest::veilnet::pins;

// Both hooked functions return void (VN1 sec. 1-2); returning x0/x1 as the original left them keeps any caller that
// looks at x0 exactly where it was. Deliver: six integer arguments (x0-x5; x6/x7 passed along untouched). Send: eight
// integer registers, two stack words ([sp], [sp+8]) and one float (s0): the detour declares exactly that, so the
// compiler hands each one to the original in the same place.
struct Ret {
    uint64_t x0, x1;
};
using DeliverFn = Ret (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
using SendFn = Ret (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                       uint64_t, float);
using GetFn = uint64_t (*)(const void*);

std::atomic<LineSink> g_sink{nullptr};
void Emit(const std::string& s) {
    if (LineSink k = g_sink.load()) k(s.c_str());
    else log::Log("%s", s.c_str());
}

void* volatile g_origDeliver = nullptr;
void* volatile g_origSend = nullptr;
std::atomic<bool> g_installed{false};  // pins matched: OnFrame looks; the detours only exist when hooked
std::atomic<bool> g_every{false};
std::atomic<bool> g_hooked[P::kHooked];
uint64_t g_bias = 0;
std::atomic<GetFn> g_gate[4];  // Server, MatchGameType, MatchLevelName, MatchIsCombat

// What OnFrame last saw (read by the detours, relaxed: a stale value only mislabels one line).
std::atomic<uint64_t> g_imp{0}, g_handle{0}, g_serverPeer{0};
std::atomic<bool> g_haveServer{false};

Distinct g_dTypes, g_sTypes;
std::atomic<uint64_t> g_dCalls{0}, g_dOurs{0}, g_dOther{0}, g_sCalls{0}, g_sOurs{0}, g_sOther{0};
Budget g_sendLines(kFirstSends), g_oursLines(kOursLines), g_netLines(kNetGameLines);
std::atomic<bool> g_hashDone{false};
std::atomic<uint64_t> g_lastLook{0}, g_lastSummary{0};
NetSnap g_last;  // OnFrame only (the game thread)
bool g_lastValid = false;

guard::Site s_ng("veilnet.netgame");
guard::Site s_dData("veilnet.deliver.data");
guard::Site s_sData("veilnet.send.data");
guard::Site s_hash("veilnet.hashcheck");
guard::Site s_pin("veilnet.pins");
guard::Site s_flush("veilnet.flush");

// Stage B: the bridge, the netgame the frame saw, and CBroadcaster::Send (called, not hooked, unless observing).
std::atomic<const Bridge*> g_bridge{nullptr};
std::atomic<uint64_t> g_ng{0};
std::atomic<SendFn> g_send{nullptr};
std::atomic<uint32_t> g_strangers{0};
bool g_observe = false;  // set before the hooks

// A VeilNet message: true when it is the bridge's (the game then never sees it, as on PC: it has no listener for it).
bool ToBridge(uint64_t imp, uint64_t sender, uint64_t data, uint64_t size) {
    const Bridge* b = g_bridge.load(std::memory_order_acquire);
    if (b == nullptr) return false;
    const uint64_t ours = g_imp.load(std::memory_order_relaxed);
    unsigned char p[16];
    if (ours != 0 && imp == ours && sender != kPeerSelf && g_haveServer.load(std::memory_order_relaxed) &&
        sender == g_serverPeer.load(std::memory_order_relaxed) && size == sizeof p &&
        guard::Read(s_dData, data, p, sizeof p)) {
        b->deliver(p);
    } else {
        const uint32_t n = g_strangers.fetch_add(1) + 1;
        if (n <= 5) {
            char line[200];
            std::snprintf(line, sizeof line, "veilnet message dropped: %s (%u so far)",
                          sender == kPeerSelf ? "our own" : imp != ours ? "another connection's"
                          : size != sizeof p ? "not 16 bytes" : "not from the server", n);
            Emit(line);
        }
    }
    return true;
}

uint64_t NowNs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

// Our type, either direction: size and the first 16 bytes (gear events, not personal data), at most kOursLines.
void Ours(const char* dir, uint64_t data, uint64_t size, guard::Site& site) {
    int n = 0;
    if (!g_oursLines.Take(&n)) return;
    unsigned char head[16] = {0};
    const int k = size < 16 ? static_cast<int>(size) : 16;
    const bool ok = k == 0 || guard::Read(site, data, head, static_cast<size_t>(k));
    Emit(OursLine(n, dir, size, ok ? head : nullptr, ok ? k : 0));
}

// SBroadcasterData::InvokeListeners(imp, type, user, sender, data, size).
Ret DDeliver(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    g_dCalls.fetch_add(1, std::memory_order_relaxed);
    const uint64_t imp = g_imp.load(std::memory_order_relaxed);
    if (!g_observe) {
    } else if (imp != 0 && a0 == imp) {
        const int k = g_dTypes.Add(a1);
        if (k >= 0 && k < kFirstDistinctDelivered) {
            const bool fromServer = g_haveServer.load(std::memory_order_relaxed) &&
                                    a3 == g_serverPeer.load(std::memory_order_relaxed);
            Emit(DeliverTypeLine(k + 1, a1, a5, fromServer, a3 == kPeerSelf));
        }
    } else {
        g_dOther.fetch_add(1, std::memory_order_relaxed);
    }
    if (a1 == kVeilNetType) {
        g_dOurs.fetch_add(1, std::memory_order_relaxed);
        if (g_observe) Ours("deliver", a4, a5, s_dData);
        if (ToBridge(a0, a3, a4, a5)) return Ret{0, 0};
    }
    void* f;
    while ((f = g_origDeliver) == nullptr) {
    }
    const Ret r = reinterpret_cast<DeliverFn>(f)(a0, a1, a2, a3, a4, a5, a6, a7);
    if (imp != 0 && a0 == imp) Flush();
    return r;
}

// CBroadcaster::Send(handle, type, mode, data, size, extra, extra_len, dest, channel, key, weight).
Ret DSend(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
          uint64_t channel, uint64_t key, float weight) {
    g_sCalls.fetch_add(1, std::memory_order_relaxed);
    const uint64_t h = g_handle.load(std::memory_order_relaxed);
    if (h != 0 && a0 == h) {
        g_sTypes.Add(a1);
        int n = 0;
        if (g_sendLines.Take(&n)) {
            const uint64_t server = g_haveServer.load(std::memory_order_relaxed)
                                        ? g_serverPeer.load(std::memory_order_relaxed)
                                        : ~0ull - 7;  // no Server() value yet: never equal to a real SPeer sentinel
            Emit(SendLine(n, a1, static_cast<uint32_t>(a2), a4, DestClass(a7, server), channel, key, weight));
        }
    } else {
        g_sOther.fetch_add(1, std::memory_order_relaxed);
    }
    if (a1 == kVeilNetType) {
        g_sOurs.fetch_add(1, std::memory_order_relaxed);
        Ours("send", a3, a4, s_sData);
    }
    void* f;
    while ((f = g_origSend) == nullptr) {
    }
    return reinterpret_cast<SendFn>(f)(a0, a1, a2, a3, a4, a5, a6, a7, channel, key, weight);
}

// The gates' own first loads must be readable before they are called: Server() loads [[ng+0x2da0]]; the three
// Match* load [ng+0x40] and, when non-null, call through the lobby's vtable (+0x28 type, +0x48 level).
bool GatesReadable(uint64_t ng) {
    uint64_t flags = 0, word = 0, lobby = 0, vt = 0, slot = 0;
    if (!guard::Read(s_ng, ng + P::kFlagsPtrInNetGame, &flags, 8) || !guard::Read(s_ng, flags, &word, 8)) return false;
    if (!guard::Read(s_ng, ng + P::kLobbyInNetGame, &lobby, 8)) return false;
    if (lobby == 0) return true;  // each Match* returns -1 / false itself with no lobby (VN1 sec. 5)
    return guard::Read(s_ng, lobby, &vt, 8) && guard::Read(s_ng, vt + P::kLobbyTypeSlot, &slot, 8) && slot != 0 &&
           guard::Read(s_ng, vt + P::kLobbyLevelSlot, &slot, 8) && slot != 0;
}

void Summaries(uint64_t now) {
    if (!g_observe) return;
    const bool every = g_every.load();
    uint64_t last = g_lastSummary.load();
    if (last == 0) return g_lastSummary.store(now);
    if (!every && now - last < kSummaryEveryNs) return;
    g_lastSummary.store(now);
    if (g_hooked[P::kBcastDeliver].load())
        Emit(SummaryLine("deliver", g_dCalls.load(), g_dTypes.Count(), g_dTypes.Full(), g_dOurs.load(), g_dOther.load()));
    if (g_hooked[P::kBcastSend].load())
        Emit(SummaryLine("send", g_sCalls.load(), g_sTypes.Count(), g_sTypes.Full(), g_sOurs.load(), g_sOther.load()));
}

}  // namespace

void SetBridge(const Bridge* b) { g_bridge.store(b, std::memory_order_release); }

bool Current(uint64_t* imp, uint64_t* type, uint64_t* level) {
    if (!g_lastValid) return false;
    *imp = g_last.imp ? g_imp.load(std::memory_order_relaxed) : 0;
    *type = g_last.gatesCalled ? g_last.type : 0;
    *level = g_last.gatesCalled ? g_last.level : 0;
    return true;
}

// PC FlushOverGame: under the game's own lock (a u32, 0 -> 1, released with a store: CR15NetGame::Broadcast<T>
// 0x012650c8), which is only tried. Held elsewhere, the packets wait. To Server(ng), as the game's own sends go.
void Flush() {
    const Bridge* b = g_bridge.load(std::memory_order_acquire);
    const SendFn send = g_send.load(std::memory_order_acquire);
    if (b == nullptr || send == nullptr || !b->waiting()) return;
    const uint64_t ng = g_ng.load(std::memory_order_relaxed), want = g_handle.load(std::memory_order_relaxed);
    if (ng == 0 || want == 0 || !g_haveServer.load(std::memory_order_relaxed)) return;
    // Read again: the frame's look is up to a second old and the connection may be gone.
    uint64_t handle = 0, imp = 0, lockAt = 0;
    uint32_t word = 0;
    if (!guard::Read(s_flush, ng + P::kHandleInNetGame, &handle, 8) || handle != want ||
        !guard::Read(s_flush, handle, &imp, 8) || imp != g_imp.load(std::memory_order_relaxed) ||
        !guard::Read(s_flush, ng + P::kLockInNetGame, &lockAt, 8) || lockAt == 0 || (lockAt & 3) != 0 ||
        !guard::Read(s_flush, lockAt, &word, 4))
        return;
    uint32_t* const lock = reinterpret_cast<uint32_t*>(lockAt);
    bool got = false;
    for (int i = 0; i < 2000 && !got; ++i) {
        uint32_t zero = 0;
        got = __atomic_compare_exchange_n(lock, &zero, 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
    }
    if (!got) return;
    unsigned char p[32][16];
    const int n = b->take(p, 32);
    const uint64_t dest = g_serverPeer.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i)
        send(handle, kVeilNetType, 0, reinterpret_cast<uint64_t>(p[i]), sizeof p[i], 0, 0, dest, ~0ull, ~0ull, 1.0f);
    __atomic_store_n(lock, 0u, __ATOMIC_RELEASE);
}

void OnFrame(void* r15game) {
    if (!g_installed.load(std::memory_order_acquire)) return;
    const bool every = g_every.load(std::memory_order_relaxed);
    const uint64_t now = every ? g_lastLook.load() + kSummaryEveryNs : NowNs();
    if (!every && now - g_lastLook.load() < 1000000000ull) return;
    g_lastLook.store(now);

    NetSnap s;
    uint64_t ng = 0, h = 0, imp = 0, lock = 0;
    const uint64_t game = reinterpret_cast<uint64_t>(r15game);
    if (game != 0 && guard::Read(s_ng, game + P::kNetGameInGame, &ng, 8) && ng != 0) {
        s.ng = true;
        // An unreadable netgame costs ONE counted fault per look (the guard stops a site after N): stop at the first.
        const bool ngReadable = guard::Read(s_ng, ng + P::kHandleInNetGame, &h, 8);
        if (ngReadable && h != 0) {
            s.handle = true;
            s.imp = guard::Read(s_ng, h, &imp, 8) && imp != 0;
        }
        s.lock = ngReadable && guard::Read(s_ng, ng + P::kLockInNetGame, &lock, 8) && lock != 0;
        GetFn server = g_gate[0].load(), type = g_gate[1].load(), level = g_gate[2].load(), combat = g_gate[3].load();
        if (ngReadable && server && type && level && combat && GatesReadable(ng)) {
            const void* p = reinterpret_cast<const void*>(ng);
            s.gatesCalled = true;
            s.server = server(p);
            s.type = type(p);
            s.level = level(p);
            s.isCombat = static_cast<int>(combat(p) & 1);
        }
    }
    g_handle.store(s.handle ? h : 0, std::memory_order_relaxed);
    g_ng.store(s.ng ? ng : 0, std::memory_order_relaxed);
    g_imp.store(s.imp ? imp : 0, std::memory_order_relaxed);
    g_serverPeer.store(s.server, std::memory_order_relaxed);
    g_haveServer.store(s.gatesCalled, std::memory_order_relaxed);
    if (!g_lastValid || s != g_last) {
        g_last = s;
        g_lastValid = true;
        int n = 0;
        if (g_netLines.Take(&n)) Emit(NetGameLine(n, s));
    }
    if (!g_hashDone.load()) {
        uint64_t v = 0;
        if (guard::Read(s_hash, g_bias + P::kBotRpcTypeIdVaddr, &v, 8) && v != 0) {
            g_hashDone.store(true);
            Emit(HashCheckLine(v));
        }
    }
    Summaries(now);
}

InstallResult InstallAt(const Targets& t, const uint32_t want[6][4], uint64_t bias, const std::string& root) {
    InstallResult r;
    r.on = true;
    char b[300];
    for (int i = 0; i < P::kCount; ++i) {
        uint32_t got[4] = {0, 0, 0, 0};
        const uint64_t at = reinterpret_cast<uint64_t>(t.fn[i]);
        if (at == 0 || !guard::Read(s_pin, at, got, sizeof got)) {
            std::snprintf(b, sizeof b, "veilnet pin %s %s: installing nothing", P::kPins[i].label,
                          at == 0 ? "not resolved" : "unreadable");
            Emit(b);
            return r;
        }
        if (std::memcmp(got, want[i], sizeof got) != 0) {
            std::snprintf(b, sizeof b,
                          "veilnet pin %s at libr15+0x%llx: first 16 bytes %08x %08x %08x %08x, want %08x %08x %08x "
                          "%08x: installing nothing",
                          P::kPins[i].label, static_cast<ull>(at - bias), got[0], got[1], got[2], got[3], want[i][0],
                          want[i][1], want[i][2], want[i][3]);
            Emit(b);
            return r;
        }
    }
    r.pinsOk = true;
    const Bridge* const bridge = g_bridge.load(std::memory_order_acquire);
    g_observe = bridge == nullptr || evr::quest::switches::Decide(root, "veilnet").stageB;
    if (bridge) g_send.store(reinterpret_cast<SendFn>(t.fn[P::kBcastSend]), std::memory_order_release);
    g_bias = bias;
    for (int i = 0; i < 4; ++i) g_gate[i].store(reinterpret_cast<GetFn>(t.fn[P::kNetGameServer + i]));
    Emit("veilnet pins 6/6 ok (dlsym = bias + vaddr, first 16 bytes = VN1's)");
    void* const detours[P::kHooked] = {reinterpret_cast<void*>(&DDeliver), reinterpret_cast<void*>(&DSend)};
    void* volatile* const origs[P::kHooked] = {&g_origDeliver, &g_origSend};
    for (int i = 0; i < P::kHooked; ++i) {
        const char* label = P::kPins[i].label;
        if (i == P::kBcastSend && !g_observe) continue;  // the bridge calls it; nothing to watch
        if (FileExists(root + "/evr-nohook-" + label)) {
            std::snprintf(b, sizeof b, "veilnet hook %s skipped (evr-nohook-%s present)", label, label);
            Emit(b);
            continue;
        }
        const hook::Result hr = hook::Install(t.fn[i], detours[i], const_cast<void**>(origs[i]));
        if (!hr.ok) {
            std::snprintf(b, sizeof b, "veilnet hook %s refused: %s", label, hr.reason.c_str());
            Emit(b);
            continue;
        }
        hook::Info inf;
        hook::GetInfo(t.fn[i], &inf);
        std::snprintf(b, sizeof b, "veilnet hook %s ok at libr15+0x%llx (%s%s)", label,
                      static_cast<ull>(reinterpret_cast<uint64_t>(t.fn[i]) - bias), inf.near ? "near" : "far",
                      inf.used_proc_mem ? ", via /proc/self/mem" : "");
        Emit(b);
        g_hooked[i].store(true);
        ++r.hooks;
    }
    g_installed.store(true, std::memory_order_release);
    if (bridge)
        std::snprintf(b, sizeof b, "veilnet installed stage=B hooks=%d: VeilNet over the game's own connection (evr-on-combat)",
                      r.hooks);
    else
        std::snprintf(b, sizeof b,
                      "veilnet installed stage=A hooks=%d/2: observe only (sends nothing, registers no listener, takes no "
                      "lock); the netgame look needs the R15GameUpdate hook",
                      r.hooks);
    Emit(b);
    return r;
}

InstallResult Install(void* libr15, uint64_t bias, const std::string& root) {
    if (g_bridge.load(std::memory_order_acquire) == nullptr && !evr::quest::switches::Decide(root, "veilnet").stageB) {  // evr-observe-veilnet, default off (game/switches.h)
        Emit("veilnet off (no evr-observe-veilnet in the EVR folder): no pin read, no hook");
        return InstallResult{};
    }
    Targets t;
    uint32_t want[P::kCount][4];
    for (int i = 0; i < P::kCount; ++i) {
        const P::Pin& pin = P::kPins[i];
        std::memcpy(want[i], pin.code, sizeof want[i]);
        void* p = libr15 ? dlsym(libr15, pin.mangled) : nullptr;
        if (p == nullptr || reinterpret_cast<uint64_t>(p) != bias + pin.vaddr) {
            char b[200];
            std::snprintf(b, sizeof b, "veilnet pin %s %s (want libr15+0x%llx): installing nothing", pin.label,
                          p ? "at another address" : "NOT FOUND", static_cast<ull>(pin.vaddr));
            Emit(b);
            InstallResult r;
            r.on = true;
            return r;
        }
        t.fn[i] = p;
    }
    return InstallAt(t, want, bias, root);
}

void SetLineSinkForTest(LineSink s) { g_sink.store(s); }
void SetEveryCallForTest(bool on) { g_every.store(on); }
void ResetForTest() {
    g_dTypes.ResetForTest();
    g_sTypes.ResetForTest();
    for (auto* c : {&g_dCalls, &g_dOurs, &g_dOther, &g_sCalls, &g_sOurs, &g_sOther}) c->store(0);
    g_sendLines.ResetForTest();
    g_oursLines.ResetForTest();
    g_netLines.ResetForTest();
    g_hashDone.store(false);
    g_lastLook.store(0);
    g_lastSummary.store(0);
    g_imp.store(0);
    g_handle.store(0);
    g_haveServer.store(false);
    g_lastValid = false;
    g_strangers.store(0);
}

}  // namespace evr::quest::veilnet
