// Stage 2 of the Quest runtime: M2 (libr15 found and identified), M3 (pins resolved by name), M4-M7 (pass-through
// hooks). Every detour logs (rate-limited), calls the original with the same registers and returns its result
// unchanged. Nothing of the game's behaviour changes.
#include "game/game.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "evr/core.h"
#include "logs/logs.h"
#include "platform/platform.h"
#include "features/actors/actors_quest.h"
#include "features/cdn/cdn_net.h"
#include "features/cdn/cdn_quest.h"
#include "features/cdn/cdn_redirect.h"
#include "features/configswitch/configswitch_quest.h"
#include "features/cosmetics/cosmetics_quest.h"
#include "features/createjoin/createjoin_quest.h"
#include "features/earlyquit/earlyquit_quest.h"
#include "features/arena/arena_quest.h"
#include "features/effects/effects_quest.h"
#include "features/gunvent/gunvent_quest.h"
#include "features/tablet/volume_quest.h"
#include "features/voice/voice_quest.h"
#include "features/foveation/foveation_quest.h"
#include "features/friends/friends.h"
#include "features/friends/panel_quest.h"
#include "features/invite/invite_quest.h"
#include "features/login/login_quest.h"
#include "features/login/sign_in_quest.h"
#include "features/party/party_quest.h"
#include "features/permissions/permissions_quest.h"
#include "features/regions/guild_row_quest.h"
#include "features/regions/regions_quest.h"
#include "features/resources/packages_quest.h"
#include "features/resources/resources_quest.h"
#include "features/social/social_quest.h"
#include "features/updates/updates_quest.h"
#include "features/veilnet/veilnet_quest.h"
#include "features/queue/queue_quest.h"
#include "features/quit/quit_quest.h"
#include "features/scripts/script_patches.h"
#include "features/scripts/scripts_quest.h"
#include "features/station/station_quest.h"
#include "features/uitext/uitext_quest.h"
#include "features/wording/wording_quest.h"
#include "features/combat/combat_quest.h"
#include "features/drawset/drawset_quest.h"
#include "features/leandraw/leandraw_quest.h"
#include "features/fencepool/fencepool_quest.h"
#include "features/uploadpools/uploadpools_quest.h"
#include "features/framerate/lobby_rate.h"
#include "features/arena/in_arena.h"
#include "features/fullview/fullview_quest.h"
#include "features/gameheap/gameheap_quest.h"
#include "features/vkheap/vkheap_quest.h"
#include "features/nullbuffers/nullbuffers_quest.h"
#include "features/pipelines/pipelines_quest.h"
#include "features/profiler/profiler_quest.h"
#include "features/profiler/stopwatch.h"
#include "features/maps/maps_quest.h"
#include "features/settingspage/settingspage_quest.h"
#include "features/sharpmenu/sharpmenu_quest.h"
#include "crash/crash.h"
#include "crash/freeze.h"
#include "crash/guard.h"
#include "game/event_write.h"
#include "game/libr15_builds.h"
#include "game/pins.h"
#include "hook/hook.h"
#include "evr/ui_text.h"
#include "log/log.h"
#include "maps/combat_terminal_install.h"
#include "party/party_rules.h"
#include "game/switches.h"
#include "module/module.h"

namespace evr::quest::game {
namespace {

using ull = unsigned long long;

// Every hooked function takes at most 4 integer arguments and none in a float register (pins.h). The detours take
// x0-x7 and return x0-x1 (a 16-byte struct of two integers is returned in x0/x1 under AAPCS64), so whatever the
// original leaves in those registers comes back unchanged. Not covered: a function returning through x8 (none of
// these: AddPackage, SetText, the events and actors return void or an integer).
struct Ret {
    uint64_t x0, x1;
};
using Fn = Ret (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
#define EVR_ARGS uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7
#define EVR_PASS a0, a1, a2, a3, a4, a5, a6, a7

void* volatile g_orig[kPinCount] = {};
std::atomic<uint64_t> g_calls[kPinCount];

inline Ret Orig(int id, EVR_ARGS) {
    void* f;
    while ((f = g_orig[id]) == nullptr) {  // Install publishes it before the patch; this is a second guard
    }
    return reinterpret_cast<Fn>(f)(EVR_PASS);
}

inline bool RateOk(uint64_t n, uint64_t first, uint64_t every) { return n <= first || n % every == 0; }

// A C string from memory that may not be mapped: copied with process_vm_readv on our own process (no fault),
// at most `max` bytes, non-printable bytes shown as '.'.
std::string SafeStr(uint64_t p, size_t max) {
    if (!p) return "(null)";
    char buf[129];
    if (max > 128) max = 128;
    size_t got = 0;
    while (got < max) {
        const uint64_t a = p + got;
        size_t chunk = 4096 - (a & 4095);
        if (chunk > max - got) chunk = max - got;
        iovec l{buf + got, chunk}, r{reinterpret_cast<void*>(a), chunk};
        const ssize_t k = process_vm_readv(getpid(), &l, 1, &r, 1, 0);
        if (k <= 0) break;
        got += static_cast<size_t>(k);
        if (std::memchr(buf + got - k, 0, static_cast<size_t>(k))) break;
    }
    if (got == 0) return "(unreadable)";
    std::string s;
    for (size_t i = 0; i < got && buf[i]; ++i) {
        const unsigned char c = static_cast<unsigned char>(buf[i]);
        s += (c >= 0x20 && c < 0x7f && c != '"') ? static_cast<char>(c) : '.';
    }
    return s;
}

// The first kDistinct distinct values seen per pin.
constexpr int kDistinct = 24;
std::mutex g_dmu;
uint64_t g_dval[kPinCount][kDistinct];
int g_dn[kPinCount];
std::atomic<bool> g_dfull[kPinCount];
int AddDistinct(int id, uint64_t v) {  // index of a new value, -1 if seen before or the table is full
    if (g_dfull[id].load(std::memory_order_relaxed)) return -1;
    std::lock_guard<std::mutex> lk(g_dmu);
    for (int i = 0; i < g_dn[id]; ++i)
        if (g_dval[id][i] == v) return -1;
    if (g_dn[id] >= kDistinct) return g_dfull[id] = true, -1;
    g_dval[id][g_dn[id]] = v;
    return g_dn[id]++;
}

// ---- detours ----

Ret DAddPackage(EVR_ARGS) {  // (this, CSymbol64 set, const char* root)
    const uint64_t n = ++g_calls[kAddPackage];
    if (RateOk(n, 64, 100))
        log::Log("AddPackage #%llu set=0x%016llx root=\"%s\"", static_cast<ull>(n), static_cast<ull>(a1),
                 SafeStr(a2, 96).c_str());
    // The resources feature's package side (observer by default): before/after the stock call (lane R1's lines).
    evr::quest::resources::packages::Before(reinterpret_cast<void*>(a0), a1, reinterpret_cast<const char*>(a2));
    const Ret r = Orig(kAddPackage, EVR_PASS);
    evr::quest::resources::packages::After(reinterpret_cast<void*>(a0), a1, reinterpret_cast<const char*>(a2),
                                           reinterpret_cast<uint64_t>(__builtin_return_address(0)),
                                           static_cast<uint32_t>(r.x0));
    return r;
}

// This many RunLoop passes (about 8 s) and the start counts as good: the loader keeps the installed version. Not in
// features/updates: a player who turned that off must not be rolled back for it.
constexpr uint64_t kGoodStartPasses = 600;
void StartIsGood() {
    evr::quest::pipelines::StartIsGood();
    evr::quest::nullbuffers::StartIsGood();
    evr::quest::settingspage::StartIsGood();
    void* h = dlopen("libevr_loader.so", RTLD_NOW | RTLD_NOLOAD);
    const auto ok = reinterpret_cast<int (*)()>(dlsym(h ? h : RTLD_DEFAULT, "EvrUpdateBootOk"));
    if (!ok) return log::Log("start good after %llu passes; no loader to tell", static_cast<ull>(kGoodStartPasses));
    std::thread([ok] { log::Log("start good after %llu passes: loader says %d", static_cast<ull>(kGoodStartPasses), ok()); }).detach();
}

// One line a minute in the lobby, so that a player's log says how it runs there and whether the CPU is what holds it.
void LobbyRate() {
    static framerate::LobbyRate rate;  // the game thread's
    const auto ns = [](clockid_t c) {
        timespec t{};
        clock_gettime(c, &t);
        return static_cast<uint64_t>(t.tv_sec) * 1000000000 + static_cast<uint64_t>(t.tv_nsec);
    };
    const bool lobby = evr::quest::arena::InLobby();
    static bool was = false;
    if (!lobby && !was) return;  // elsewhere it costs nothing
    was = lobby;
    static bool christmas = false;
    framerate::Minute m;
    if (rate.Frame(lobby, ns(CLOCK_MONOTONIC), ns(CLOCK_THREAD_CPUTIME_ID), &m))
        log::Log("lobby: %s, %u s: %.0f FPS, slowest second %u, the game thread works %.1f ms a frame", christmas ? "Christmas" : "ordinary",
                 m.seconds, m.fps, m.slowest, m.workMs);
    if (lobby) christmas = evr::quest::maps::ChristmasLobby();
}

std::atomic<uint64_t> g_passes{0};  // CR15Game::Update calls with x1 == 0 = RunLoop passes (F1 7a)

Ret DR15GameUpdate(EVR_ARGS) {  // (this, u64)
    const uint64_t n = ++g_calls[kR15GameUpdate];
    if (n == 1 || n % 600 == 0) {
        log::Log("frame %llu (CR15Game::Update arg=%llu)", static_cast<ull>(n), static_cast<ull>(a1));
        crash::Reassert();  // the game's breakpad takes SIGSEGV after our start: ours back in front, once (lane B16)
    }
    // One RunLoop pass (x1 == 0): every feature's frame callback, in the order the READMEs give (lane B8). Each one
    // returns at once while its stage B is off; each is safe before its Install (atomics / mutex, READ).
    if (a1 == 0) {
        namespace prof = evr::quest::profiler;
        prof::BeginPass(reinterpret_cast<void*>(a0));  // first: it closes the last frame's record (evr-on-profiler)
        evr::quest::freeze::Beat();
        const uint64_t pass = g_passes.fetch_add(1, std::memory_order_relaxed) + 1;
        if (pass == 1) evr::quest::social::GameThread();
        if (pass == kGoodStartPasses) StartIsGood();
        evr::quest::actors::OnFrame(reinterpret_cast<const void*>(a0)); prof::Lap(prof::kActors);  // where the loaded spaces are listed
        evr::quest::effects::InArena(evr::quest::arena::OnFrame(reinterpret_cast<const void*>(a0)));  // looks twice a second
        LobbyRate();
        evr::quest::friends::OnFrame(); prof::Lap(prof::kFriends);   // the friends roster adopt
        evr::quest::party::OnFrame(reinterpret_cast<void*>(a0)); prof::Lap(prof::kParty);     // party (after friends, party README)
        evr::quest::updates::OnFrame(); prof::Lap(prof::kUpdates);   // the loader poll, card show/hide
        evr::quest::earlyquit::OnFrame(); prof::Lap(prof::kEarlyquit); // the warning bit (stage B)
        evr::quest::invite::OnFrame(reinterpret_cast<void*>(a0)); prof::Lap(prof::kInvite);  // a staged join (stage B); x0 is the CR15Game
        evr::quest::uitext::OnFrame(reinterpret_cast<void*>(a0)); prof::Lap(prof::kUiText);  // posted menu texts
        evr::quest::friends::OnPanelFrame(); prof::Lap(prof::kFriendsPanel);  // the friends panel (evr-off-friendspanel: off)
        evr::quest::configswitch::OnFrame(); prof::Lap(prof::kChangeConfig);  // CHANGE CONFIG (evr-off-changeconfig: off)
        evr::quest::regions::OnRowFrame(); prof::Lap(prof::kRegions);  // the GUILD row's texts (stage B only; lane U3)
        evr::quest::veilnet::OnFrame(reinterpret_cast<void*>(a0)); prof::Lap(prof::kVeilnet);  // netgame look (only with evr-observe-veilnet)
        evr::quest::pipelines::OnFrame();
        evr::quest::cdn::OnFrame(); prof::Lap(prof::kCdn);       // the terminals while content downloads (evr-off-cdn: off)
        evr::quest::station::OnFrame(); prof::Lap(prof::kStation);   // equipment-station look (only with evr-observe-station; lane ST1)
        evr::quest::maps::OnFrame(); prof::Lap(prof::kMaps);      // the Christmas lobby (evr-off-maps: off)
        evr::quest::combat::OnFrame(); prof::Lap(prof::kCombat);    // VeilNet over the game (evr-off-combat: off); after veilnet
        evr::quest::login::OnFrame(); prof::Lap(prof::kLogin);     // the login-failed page's sign-in code
        evr::quest::sharpmenu::OnFrame(reinterpret_cast<void*>(a0)); prof::Lap(prof::kSharpmenu);  // is it the menu?
        prof::EndFeatures();
    }
    return Orig(kR15GameUpdate, EVR_PASS);
}

Ret DExclusiveUpdateGame(EVR_ARGS) {  // (this)
    const uint64_t n = ++g_calls[kExclusiveUpdateGame];
    if (n == 1 || n % 600 == 0) log::Log("tick %llu (CncaGame::ExclusiveUpdateGame)", static_cast<ull>(n));
    return Orig(kExclusiveUpdateGame, EVR_PASS);
}

// One guard site per event hook (crash/guard.h): after N bad reads that hook stops reading for the session.
guard::Site g_evSite[3] = {guard::Site("SendComponentEvent"), guard::Site("SendComponentEventGlobal"),
                           guard::Site("SendComponentEventAllLoaded")};

// (this, SComponentEvent const& ev, u32 flags). Guarded (lane CS1): ev is copied once (words 1-4 "no sender, no key" when
// not readable); an unreadable word 0 passes the call through. All three senders reach the listeners of evr/events.h.
Ret EventCommon(int id, EVR_ARGS) {
    evr::quest::profiler::Scope timed(evr::quest::profiler::kEvents);  // to the game's own function
    const uint64_t n = ++g_calls[id];
    uint64_t ev[5] = {0, 0, ~0ull, 0, ~0ull};
    uint64_t evp = a1;  // what this body reads: the game's pointer (guard off, as at fd32378) or the guarded copy
    if (a1 && guard::On()) {
        if (guard::ReadPrefer(g_evSite[id - kSendComponentEvent], a1, ev, sizeof ev, 8) == 0) return timed.Stop(), Orig(id, EVR_PASS);
        evp = reinterpret_cast<uint64_t>(ev);
    }
    if (evp) {
        const uint64_t w = *reinterpret_cast<const uint64_t*>(evp);
        const int k = AddDistinct(id, w);
        if (k >= 0)
            log::Log("event %s distinct #%d first-word=0x%016llx flags=0x%x (call %llu)", kPins[id].label, k + 1,
                     static_cast<ull>(w), static_cast<unsigned>(a2), static_cast<ull>(n));
    }
    if (n % 20000 == 0) log::Log("event %s calls=%llu", kPins[id].label, static_cast<ull>(n));
    if (id == kSendComponentEvent && evp && !evr::quest::cdn::AllowEvent(a0, evp)) return Ret{0, 0};  // terminal presses
    const evr::quest::actors::EventScope scope;  // sends inside this one (Orig) are the same event
    if (evp) {
        // A listener may turn the event into another one's: its symbol (word 0), its actor (words 1 and 2)
        // and its component (word 3).
        const auto* e = reinterpret_cast<const uint64_t*>(evp);
        const uint64_t symbol = e[0], space = e[1], actor = e[2], component = e[3];
        if (!scope.Dispatch(a0, evp)) return Ret{0, 0};
        // Not writable: never the stock action.
        if (evp != a1 && !(WriteEventWord(a1, symbol, e[0]) && WriteEventWord(a1 + 0x08, space, e[1]) &&
                           WriteEventWord(a1 + 0x10, actor, e[2]) && WriteEventWord(a1 + 0x18, component, e[3])))
            return Ret{0, 0};
    }
    timed.Stop();
    return Orig(id, EVR_PASS);
}
Ret DSendComponentEvent(EVR_ARGS) { return EventCommon(kSendComponentEvent, EVR_PASS); }
Ret DSendComponentEventGlobal(EVR_ARGS) { return EventCommon(kSendComponentEventGlobal, EVR_PASS); }
Ret DSendComponentEventAllLoaded(EVR_ARGS) { return EventCommon(kSendComponentEventAllLoaded, EVR_PASS); }

Ret ActorCommon(int id, EVR_ARGS) {  // (this, SActor, EActorEnableCategory)
    const uint64_t n = ++g_calls[id];
    if (RateOk(n, 16, 2000))
        log::Log("actor %s #%llu actor=0x%llx category=%u", kPins[id].label, static_cast<ull>(n),
                 static_cast<ull>(a1), static_cast<unsigned>(a2));
    const Ret r = Orig(id, EVR_PASS);
    evr::quest::actors::AfterActor(a0, a1, id == kEnableActor);
    return r;
}
Ret DEnableActor(EVR_ARGS) { return ActorCommon(kEnableActor, EVR_PASS); }
Ret DDisableActor(EVR_ARGS) { return ActorCommon(kDisableActor, EVR_PASS); }

// Reads n bytes from memory that may not be mapped (process_vm_readv on our own process). False on a short read.
bool SafeRead(uint64_t p, void* out, size_t n) {
    iovec l{out, n}, r{reinterpret_cast<void*>(p), n};
    return p && process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

// ---- lane F1's functions: first 10 calls each, and ONLY what lane B6's brief allows per function ----
uint64_t g_bias = 0;  // libr15's load bias, set before any hook goes in
constexpr uint64_t kF1First = 10;

// CR15NetGame::SendComponentEventGlobal(this, CSymbol64): the 64-bit hash only.
Ret DNetEventGlobal(EVR_ARGS) {
    const uint64_t n = ++g_calls[kNetEventGlobal];
    if (n <= kF1First) log::Log("f1 NetEventGlobal #%llu hash=0x%016llx", static_cast<ull>(n), static_cast<ull>(a1));
    return Orig(kNetEventGlobal, EVR_PASS);
}

// CNSProvider::Social(u64 handle): that it was called, and from where (the patch is a B, so x30 is still the caller's).
Ret DSocial(EVR_ARGS) {
    const uint64_t n = ++g_calls[kSocial];
    if (n <= kF1First) {
        const uint64_t ra = reinterpret_cast<uint64_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
        log::Log("f1 Social #%llu called from libr15+0x%llx", static_cast<ull>(n), static_cast<ull>(ra - g_bias));
    }
    Ret r = Orig(kSocial, EVR_PASS);
    r.x0 = evr::quest::party::OnSocialAccessor(r.x0);  // lane Y1: logs none|an object; stock unless party stage B
    return r;
}

// NR15Logger::MetricLog(const char* line, u64 len): the length only, never the text.
Ret DMetricLog(EVR_ARGS) {
    const uint64_t n = ++g_calls[kMetricLog];
    if (n <= kF1First) log::Log("f1 MetricLog #%llu len=%llu", static_cast<ull>(n), static_cast<ull>(a1));
    evr::quest::invite::OnMetricLog(a0, a1);  // lane E1: lengths only in stage A; the text is not read
    return Orig(kMetricLog, EVR_PASS);
}

// CSysHttp::CreateConnection(u64& conn, const char* base): the string's length and whether it begins with
// https://127.0.0.1. The bytes are read into a stack buffer, measured, compared and wiped; never logged.
Ret DCreateConnection(EVR_ARGS) {
    const uint64_t n = ++g_calls[kCreateConnection];
    if (n <= kF1First) {
        static constexpr char kLocal[] = "https://127.0.0.1";
        char buf[257] = {};
        size_t len = 0;
        bool terminated = false;
        if (a1) {
            iovec l{buf, 256}, r{reinterpret_cast<void*>(a1), 256};
            ssize_t k = process_vm_readv(getpid(), &l, 1, &r, 1, 0);
            if (k <= 0) {  // the 256 bytes may cross into an unmapped page: retry up to the page end
                const size_t room = 4096 - (a1 & 4095);
                l.iov_len = r.iov_len = room < 256 ? room : 256;
                k = process_vm_readv(getpid(), &l, 1, &r, 1, 0);
            }
            if (k > 0) {
                const void* z = std::memchr(buf, 0, static_cast<size_t>(k));
                terminated = z != nullptr;
                len = terminated ? static_cast<size_t>(static_cast<const char*>(z) - buf) : static_cast<size_t>(k);
            }
        }
        const bool local = len >= sizeof kLocal - 1 && std::memcmp(buf, kLocal, sizeof kLocal - 1) == 0;
        std::memset(buf, 0, sizeof buf);
        log::Log("f1 CreateConnection #%llu len=%s%zu begins-https://127.0.0.1=%s", static_cast<ull>(n),
                 a1 == 0 ? "(null)" : (terminated ? "" : ">="), len, local ? "yes" : "no");
    }
    if (const char* host = evr::quest::queue::Address(reinterpret_cast<const char*>(a1)))
        a1 = reinterpret_cast<uint64_t>(host);
    else if (const char* api = evr::quest::login::ApiAddress(reinterpret_cast<const char*>(a1)))  // a dead built-in address
        a1 = reinterpret_cast<uint64_t>(api);
    return Orig(kCreateConnection, EVR_PASS);
}

// CEnvironment::GetGlobal(this, CSymbol64, u64): HOT. The symbol filter is the first thing done; other symbols pass
// straight through. For the token global: only whether the result is non-null.
Ret DGetGlobal(EVR_ARGS) {
    if (a1 != kTokenGlobalSymbol) return Orig(kGetGlobal, EVR_PASS);
    Ret r = Orig(kGetGlobal, EVR_PASS);
    const uint64_t n = ++g_calls[kGetGlobal];
    if (n <= kF1First) log::Log("f1 GetGlobal #%llu token-global ptr-nonnull=%d", static_cast<ull>(n), r.x0 != 0);
    if (r.x0 == 0) r.x0 = evr::quest::queue::TokenStandIn();
    return r;
}

// STcpBroadcasterData::Raise(this, CSymbol64, STcpPeer, const void* data, u64 size): symbol and size, no payload.
Ret DTcpRaise(EVR_ARGS) {
    const uint64_t n = ++g_calls[kTcpRaise];
    if (n <= kF1First)
        log::Log("f1 TcpRaise #%llu sym=0x%016llx size=%llu", static_cast<ull>(n), static_cast<ull>(a1),
                 static_cast<ull>(a4));
    if (a1 == evr_party::kLoginSuccess) evr::quest::login::OnLoginSuccess();
    if (evr::quest::party::OnTcpRaise(a0, a1, a2, a3, a4)) return Ret{0, 0};  // lane Y1: eats only in party stage B
    a3 = evr::quest::party::ForTheGame(a1, a3, a4);
    return Orig(kTcpRaise, EVR_PASS);
}

// CNSProvider::Create(u64& slot, const char* name, const void* cfg, callbacks&): the name if it is printable ASCII and
// under 32 bytes, else its length.
Ret DProviderCreate(EVR_ARGS) {
    const uint64_t n = ++g_calls[kProviderCreate];
    if (n <= kF1First) {
        char buf[64] = {};
        size_t got = 0;
        if (a1) {
            for (size_t want : {size_t{64}, 4096 - (a1 & 4095) < 64 ? 4096 - (a1 & 4095) : size_t{64}}) {
                iovec l{buf, want}, r{reinterpret_cast<void*>(a1), want};
                const ssize_t k = process_vm_readv(getpid(), &l, 1, &r, 1, 0);
                if (k > 0) { got = static_cast<size_t>(k); break; }
            }
        }
        const void* z = std::memchr(buf, 0, got);
        const size_t len = z ? static_cast<size_t>(static_cast<const char*>(z) - buf) : got;
        bool printable = z != nullptr && len > 0 && len < 32;
        for (size_t i = 0; printable && i < len; ++i) printable = buf[i] >= 0x20 && buf[i] < 0x7f && buf[i] != '"';
        if (printable)
            log::Log("f1 ProviderCreate #%llu name=\"%s\"", static_cast<ull>(n), buf);
        else
            log::Log("f1 ProviderCreate #%llu name-len=%s%zu (not shown)", static_cast<ull>(n), z ? "" : ">=", len);
        std::memset(buf, 0, sizeof buf);
    }
    const Ret r = Orig(kProviderCreate, EVR_PASS);
    evr::quest::login::OnProviderCreated();  // libpnsovr is loaded now: the login declaration's hook
    return r;
}

// (DynTexInit and TextureAttach moved to features/friends and features/cdn: pins.h, lane B7.)

// CR15NetGame::BeginMultiplayerWithLobbyId(this, SUuid const&, u16): that it was called, never the id.
Ret DBeginLobbyId(EVR_ARGS) {
    const uint64_t n = ++g_calls[kBeginLobbyId];
    if (n <= kF1First) log::Log("f1 BeginLobbyId #%llu called", static_cast<ull>(n));
    return Orig(kBeginLobbyId, EVR_PASS);
}

// M8: the friends panel's pins, check only: dlsym equals bias + vaddr, and the first four words in memory equal the
// table's; plus the behaviour-type word in read-only data.
void CheckFriendsPins(void* h, uint64_t bias) {
    constexpr int kN = static_cast<int>(sizeof kFriendsPins / sizeof kFriendsPins[0]);
    int ok = 0;
    for (const CheckPin& c : kFriendsPins) {
        const uint64_t at = bias + c.vaddr;
        void* p = dlsym(h, c.mangled);
        uint32_t w[4] = {};
        const bool readable = SafeRead(at, w, sizeof w);
        const bool same = readable && std::memcmp(w, c.code, sizeof w) == 0;
        if (p == reinterpret_cast<void*>(at) && same) {
            ++ok;
        } else {
            log::Log("friends pin %s at libr15+0x%llx: dlsym %s, %s (%08x %08x %08x %08x)", c.label,
                     static_cast<ull>(c.vaddr), p == reinterpret_cast<void*>(at) ? "agrees" : "DIFFERS",
                     readable ? (same ? "words equal" : "words DIFFER") : "unreadable", w[0], w[1], w[2], w[3]);
        }
    }
    uint64_t type = 0;
    const bool tok = SafeRead(bias + kFriendsBehaviourTypeVaddr, &type, sizeof type) && type == kFriendsBehaviourType;
    log::Log("friends pins %d/%d %s; behaviour type at libr15+0x%llx = 0x%016llx %s", ok, kN, ok == kN ? "ok" : "FAILED",
             static_cast<ull>(kFriendsBehaviourTypeVaddr), static_cast<ull>(type), tok ? "ok" : "DIFFERS");
}

// The frame counter: passes of CncaGame::RunLoop = CR15Game::Update calls with x1 == 0 (F1: Update runs four times per
// pass, x1 = 0,1,2,3). Passes per second for 10 s, with Update and ExclusiveUpdateGame beside it; then the F1 counts.
void SampleRates() {
    uint64_t p0 = g_passes, u0 = g_calls[kR15GameUpdate], e0 = g_calls[kExclusiveUpdateGame];
    for (int s = 1; s <= 10; ++s) {
        sleep(1);
        const uint64_t p1 = g_passes, u1 = g_calls[kR15GameUpdate], e1 = g_calls[kExclusiveUpdateGame];
        log::Log("frames s=%d passes=%llu/s (CR15Game::Update=%llu/s, ExclusiveUpdateGame=%llu/s)", s,
                 static_cast<ull>(p1 - p0), static_cast<ull>(u1 - u0), static_cast<ull>(e1 - e0));
        p0 = p1, u0 = u1, e0 = e1;
    }
    std::string c;
    for (int i = kNetEventGlobal; i <= kBeginLobbyId; ++i)
        c += std::string(" ") + kPins[i].label + "=" + std::to_string(g_calls[i].load());
    log::Log("f1 calls after the sample:%s", c.c_str());
}

constexpr Fn kDetours[kPinCount] = {DAddPackage,
                                    DR15GameUpdate,
                                    DExclusiveUpdateGame,
                                    DSendComponentEvent,
                                    DSendComponentEventGlobal,
                                    DSendComponentEventAllLoaded,
                                    DEnableActor,
                                    DDisableActor,
                                    DNetEventGlobal,
                                    DSocial,
                                    DMetricLog,
                                    DCreateConnection,
                                    DGetGlobal,
                                    DTcpRaise,
                                    DProviderCreate,
                                    DBeginLobbyId};

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

std::string g_root;  // written by Start, before the loader calls LibraryReady
std::atomic<bool> g_opensTaken{false}, g_opensIn{false};
bool g_setUp = false;  // Work's thread only

/// libr15's file and script opens, once. The second caller waits a moment for the first, never for long: the loader's
/// thread may hold the linker's lock.
void HookOpens() {
    if (g_opensTaken.exchange(true)) {
        for (int k = 0; k < 250 && !g_opensIn.load(); ++k) usleep(2000);
        return;
    }
    evr::quest::cdn::HookGame();  // first: the game opens its data at once (nothing without evr-on-cdn)
    evr::quest::scriptpatches::Install(g_root);
    evr::quest::scripts::HookGame();  // before the game loads its first script
    g_opensIn.store(true);
}

/// The game may read its data: on every way out of Work.
struct SetupEnds {
    ~SetupEnds() { evr::quest::cdn::SetupDone(); }
};

void SetUp(const std::string& root) {
    const SetupEnds ends;
    // M2: libr15 is not linked yet when the loader's constructor runs; poll every 2 ms (60 s at most).
    module::Module m;
    bool have = false;
    for (int k = 0; k < 30000 && !(have = module::Find("libr15.so", &m)); ++k) usleep(2000);
    if (!have) return log::Log("libr15.so did not load within 60 s; installing nothing");
    HookOpens();
    module::Identity id;
    std::string why;
    if (!module::Identify(m, &id, &why))
        return log::Log("libr15 base=0x%llx size=%llu identity unreadable (%s); installing nothing",
                        static_cast<ull>(m.base), static_cast<ull>(m.size), why.c_str());
    log::Log("libr15 base=0x%llx size=%llu md5=%s build-id=%s path=%s", static_cast<ull>(m.base),
             static_cast<ull>(m.size), id.md5.c_str(), id.build_id.c_str(), m.path.c_str());
    const Libr15Build* const known = id.build_id == kLibr15BuildId ? FindLibr15(id.md5) : nullptr;
    if (!known) {
        evr::quest::cdn::Refuse();
        evr::quest::scripts::Refuse();
        return log::Log("libr15 is not the known build (want build-id=%s and an md5 of game/libr15_builds.h); installing "
                        "nothing", kLibr15BuildId);
    }
    log::Log("libr15 is %s", known->what);

    // M3: every pin by name, cross-checked against the map's address.
    void* h = dlopen("libr15.so", RTLD_NOW | RTLD_NOLOAD);
    if (!h) {
        const char* e = dlerror();
        log::Log("dlopen(libr15.so, NOLOAD) failed: %s; trying the mapped path", e ? e : "?");
        h = dlopen(m.path.c_str(), RTLD_NOW | RTLD_NOLOAD);
    }
    if (!h) {
        const char* e = dlerror();
        return log::Log("cannot get a handle on libr15 (%s); installing nothing", e ? e : "?");
    }
    void* addr[kPinCount] = {};
    int found = 0;
    for (int i = 0; i < kPinCount; ++i) {
        dlerror();
        void* p = dlsym(h, kPins[i].mangled);
        const uint64_t want = m.bias + kPins[i].vaddr;
        if (!p) {
            const char* e = dlerror();
            log::Log("symbol %s NOT FOUND (%s)", kPins[i].label, e ? e : "?");
        } else if (reinterpret_cast<uint64_t>(p) != want) {
            log::Log("symbol %s at 0x%llx but the map says 0x%llx (libr15+0x%llx): pin not used", kPins[i].label,
                     static_cast<ull>(reinterpret_cast<uint64_t>(p)), static_cast<ull>(want),
                     static_cast<ull>(kPins[i].vaddr));
        } else {
            addr[i] = p;
            ++found;
        }
    }
    log::Log("symbols %d/%d", found, static_cast<int>(kPinCount));
    CheckFriendsPins(h, m.bias);  // M8, check only
    g_bias = m.bias;

    // Before the hooks: the game asks for its social object once, early. Asked before parties were ready, it kept Meta's
    // for the whole run and no invite went out (seen on a headset, 2026-12-22).
    {
        uint64_t lo = ~0ull, hi = 0;  // libr15's executable range, for party's "callback is game code" check
        for (const module::Segment& s : m.exec) {
            if (s.start < lo) lo = s.start;
            if (s.start + s.size > hi) hi = s.start + s.size;
        }
        if (hi == 0) lo = 0;
        evr::quest::party::Install(root, m.bias, lo, hi);  // stage A: observes through DSocial / DTcpRaise
    }

    // M4-M7: pass-through hooks, each one switchable off with a file evr-nohook-<label> in the loader's folder.
    int installed = 0;
    for (int i = 0; i < kPinCount; ++i) {
        if (!addr[i]) continue;
        if (FileExists(root + "/evr-nohook-" + kPins[i].label)) {
            log::Log("hook %s skipped (evr-nohook-%s present)", kPins[i].label, kPins[i].label);
            continue;
        }
        // Lane B13: an inline patch on AddPackage makes Ducky's season verdict (it checks that function's first code
        // word) refuse the Christmas lobby. Its only consumer is the package side, which needs evr-on-packages anyway.
        if (i == kAddPackage && !evr::quest::switches::Decide(root, "packages").stageB) {
            log::Log("hook %s not installed (no evr-on-packages: its only consumer; keeps the season mount's code "
                     "check intact)", kPins[i].label);
            continue;
        }
        if (kPins[i].first) {
            uint32_t w = 0;
            if (!SafeRead(reinterpret_cast<uint64_t>(addr[i]), &w, sizeof w) || w != kPins[i].first) {
                log::Log("hook %s not installed: first word 0x%08x, want 0x%08x", kPins[i].label, w, kPins[i].first);
                continue;
            }
        }
        // Install writes the trampoline into the slot before the patch goes live, so pass the global slot itself.
        const hook::Result r = hook::Install(addr[i], reinterpret_cast<void*>(kDetours[i]),
                                             const_cast<void**>(&g_orig[i]));
        if (!r.ok) {
            log::Log("hook %s refused: %s", kPins[i].label, r.reason.c_str());
            continue;
        }
        hook::Info inf;
        hook::GetInfo(addr[i], &inf);
        if (kPins[i].near_only && !inf.near) {
            const hook::Result rr = hook::Remove(addr[i]);
            log::Log("hook %s removed again: not the near patch (remove %s)", kPins[i].label,
                     rr.ok ? "ok" : rr.reason.c_str());
            continue;
        }
        log::Log("hook %s ok at libr15+0x%llx (%s%s)", kPins[i].label, static_cast<ull>(kPins[i].vaddr),
                 inf.near ? "near" : "far", inf.used_proc_mem ? ", via /proc/self/mem" : "");
        ++installed;
    }
    log::Log("hooks %d/%d installed", installed, found);
    // Which features run at stage B, said once (game/switches.h is the one place that decides it).
    log::Log("features %s", evr::quest::switches::Summary(root).c_str());
    // Features (runtime/quest/features/<name>/): each resolves and hooks its own table after the identity check.
    evr::quest::fencepool::Install(m.bias, root);     // before the game starts Vulkan
    evr::quest::uploadpools::Install(m.bias, root);   // before the game starts Vulkan
    evr::quest::pipelines::Install(h, m.bias, root);  // before the game starts Vulkan (evr-on-pipelines)
    evr::quest::nullbuffers::Install(h, m.bias, root);
    evr::quest::fullview::SetSightSource([] { return evr::quest::cdn::SideBytes("evr_sight.bin"); });
    evr::quest::fullview::SetCombatSource([] { return evr::quest::cdn::SideBytes("evr_sight_pieces.bin"); });
    evr::quest::fullview::SetMoversSource([] { return evr::quest::cdn::SideBytes("evr_sight_movers.bin"); });
    evr::quest::fullview::SetBlocksSource([] { return evr::quest::cdn::SideBytes("evr_sight_blocks.bin"); });
    evr::quest::fullview::SetPlainSources([] { return evr::quest::cdn::SideBytes("evr_sight_plain_movers.bin"); },
                                          [] { return evr::quest::cdn::SideBytes("evr_sight_plain_blocks.bin"); }, &evr::quest::maps::ChristmasLobby);
    evr::quest::leandraw::Install(h, m.bias, root);  // first, so that fullview's hook on the same function runs before it
    evr::quest::fullview::Install(h, m.bias, root);
    evr::quest::drawset::Install(h, m.bias, root);
    evr::quest::vkheap::Install(m.bias, root);
    evr::quest::settingspage::Install(h, m.bias);     // before VR starts and the menu loads (evr-on-settingspage)
    evr::quest::foveation::Install(h);                // Echo's own, in Echo Arena; before VR starts
    evr::quest::quit::Install(h, m.bias, root);       // the menu's QUIT closes the game
    evr::quest::effects::Install(h, m.bias, root);    // no particle effect plays on at 0,0,0 without its actor
    evr::quest::gunvent::Install(h, m.bias);          // the player's gun hears its own vent
    // Other players' voices at lost packets and slow frames, and on the tablet how loud each is.
    evr::quest::tablet::InstallVolume(h, m.bias, root, evr::quest::voice::Install(h, m.bias));
    evr::quest::profiler::SetViewSource(&evr::quest::fullview::View);
    evr::quest::profiler::SetPoolSource(&evr::quest::gameheap::Free);
    evr::quest::profiler::Install(h, m.bias, root);   // evr-on-profiler
    evr::quest::actors::Install(h, m.bias);  // the game calls behind evr/actors.h and evr/events.h
    evr::quest::login::Install(h, m.bias);  // first: the login comes early
    evr::quest::queue::Install(h, m.bias, root, evr::quest::login::ApiHost());
    evr::quest::social::SetSessionSource(&evr::quest::login::Token, &evr::quest::login::Account);
    evr::quest::cosmetics::Install(h, m.bias, root);
    evr::quest::wording::Install(h, m.bias, root);
    if (evr::quest::uitext::Install(h, m.bias))  // writes only what another feature posts (invite, updates)
        evr::quest::updates::UseTextWriter([](std::uint64_t actor, std::uint64_t item, const std::string& text) {
            return evr::PostUiText(actor, item, text) == evr::UiTextResult::Queued;
        });
    evr::quest::earlyquit::Install(h, m.bias, root);  // its own 3 hooks (no other owner); stage B evr-on-earlyquit
    // The player's token: features/social is the one source (empty unless evr-on-social + a source file). Friends and
    // invite take it from there; set before their Install so no stage B ever sees an unset source.
    evr::quest::social::Install(root, m.bias);
    evr::quest::friends::SetTokenSource(&evr::quest::social::Token);
    evr::quest::invite::SetTokenSource(&evr::quest::social::Token);
    // One address for every feature, as on PC (lane B14): social's base unless the feature's own file exists.
    evr::quest::friends::SetBaseSource(&evr::quest::social::ServiceBase);
    evr::quest::invite::SetBaseSource(&evr::quest::social::ServiceBase);
    evr::quest::regions::SetBaseSource(&evr::quest::social::ServiceBase);
    {  // SEND LOGS: before the friends panel, which has its button
        evr_logs::Settings s;
        const std::string line = evr::ReadFile(root + "/evr-logs-service"), test = evr::ReadFile(root + "/evr-logs-test");
        s.address = line.substr(0, line.find_first_of(" \r\n"));
        s.test = test.substr(0, test.find_first_of(" \r\n"));
        s.runtimeLog = evr::LogPath();
        s.loaderLog = root + "/evr-loader.log";
        s.platform = "quest";
        s.version = EVR_QUEST_VERSION;
        evr_logs::Install(s);
    }
    evr::quest::friends::InstallPanel(root, h, m.bias, &evr::quest::cdn::FriendsPicturesMounted);  // before both below
    evr::quest::friends::SetPosterSource(&evr::quest::cdn::HasLobbyPoster);
    evr::quest::friends::SetPictureSource(&evr::quest::updates::PictureFor);
    evr::quest::friends::Install(root, m.bias);  // stage A observers; stage B needs evr-on-friends (never on in tests)
    evr::quest::cdn::Install(root, h, m.bias);    // the observer on Attach; downloads and terminals need evr-on-cdn
    evr::quest::invite::Install(h, m.bias, root);  // stage A: metric lengths; stage B on by default
    evr::quest::resources::packages::Init(h, m.bias, root);
    evr::quest::resources::Install(h, m.bias, root, id.md5);  // level by file: 0 checks, 1 observe, 2 serve
    evr::quest::updates::UseDownloader([](const std::string& url, std::size_t most) {
        std::string body;
        const auto done = evr::quest::cdn::Stream(
            url, 0, [](long status, std::int64_t) { return status == 200; },
            [&](const std::uint8_t* p, std::size_t n) {
                body.append(reinterpret_cast<const char*>(p), n);
                return body.size() <= most;
            });
        return done == evr::quest::cdn::Transfer::Done ? body : std::string();
    });
    evr::quest::updates::Install(root);     // menu-level edits (dry run in stage A); needs the registry above
    evr::quest::login::InstallSignIn(h, m.bias);  // after the friends panel's and the updates card's menu edits
    evr::quest::createjoin::Install(root);  // the CREATE / JOIN cards (dry run in stage A)
    evr_combat_terminal::Install(true, [](const char* s) { evr::quest::log::Log("%s", s); }, [](unsigned first, unsigned count) { evr::quest::fullview::SetAddedToCombat({first, count}); });  // a lobby terminal in the Combat section
    // SERVER REGION (lane U2): after resources (its transform registry) and invite; the same token source as invite,
    // set before its Install. Stage B needs evr-on-regions + an address (never on in tests).
    evr::quest::regions::SetTokenSource(&evr::quest::social::Token);
    evr::quest::regions::SetTokenNow(&evr::quest::social::TokenNow);
    evr::quest::regions::Install(root);
    evr::quest::regions::InstallRow(h, m.bias, root);  // GUILD row (lane U3): LocLookup observer; Enable via cosmetics
    evr::quest::configswitch::Install(root, h, m.bias);  // after InstallRow: its text setter
    evr::quest::invite::SetRegionSource(&evr::quest::regions::CodeForLabel, &evr::quest::regions::ChosenGuild);
    evr::quest::invite::SetCreatedSink(&evr::quest::regions::NoteCreated);
    // The Christmas lobby and EchoCombat's PC half (evr-on-maps, evr-on-combat; one line each without them). combat
    // before veilnet: it hands veilnet the bridge.
    evr::quest::maps::Install(h, m.bias, root);
    evr::quest::combat::Install(root);
    // VeilNet stage A (lane VS1): LAST, so every hook above keeps its count and order; without evr-observe-veilnet it
    // reads no pin, hooks nothing and logs one line.
    evr::quest::veilnet::Install(h, m.bias, root);
    // Equipment-station stage A (lane ST1): after VeilNet; installs no hook at all; without evr-observe-station it logs
    // one line and OnFrame returns at once.
    evr::quest::station::Install(root);
    if (crash::Installed()) crash::RefreshModules();  // libr15 is mapped now: a crash line names it (no log line)
    g_setUp = true;
}

void Work(const std::string& root) {
    SetUp(root);
    if (g_setUp) SampleRates();
}

}  // namespace

void Start(const std::string& root) {
    g_root = root;
    evr::quest::cdn::ExpectSetup();
    evr::quest::cdn::Start(root);
    std::thread([root] { Work(root); }).detach();
}

void LibraryReady() {
    module::Module m;
    if (!module::Find("libr15.so", &m)) return;
    permissions::Hook(g_root, m.bias);  // before Android calls the game's start
    if (!g_opensIn.load()) HookOpens();  // or waits for the thread that is at it
}

}  // namespace evr::quest::game
