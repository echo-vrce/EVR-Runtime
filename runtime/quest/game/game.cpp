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

#include "features/cdn/cdn_quest.h"
#include "features/cosmetics/cosmetics_quest.h"
#include "features/createjoin/createjoin_quest.h"
#include "features/earlyquit/earlyquit_quest.h"
#include "features/friends/friends.h"
#include "features/invite/invite_quest.h"
#include "features/party/party_quest.h"
#include "features/regions/guild_row_quest.h"
#include "features/regions/regions_quest.h"
#include "features/resources/packages_quest.h"
#include "features/resources/resources_quest.h"
#include "features/social/social_quest.h"
#include "features/updates/updates_quest.h"
#include "features/veilnet/veilnet_quest.h"
#include "features/station/station_quest.h"
#include "features/wording/wording_quest.h"
#include "crash/crash.h"
#include "crash/guard.h"
#include "game/pins.h"
#include "hook/hook.h"
#include "log/log.h"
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
        g_passes.fetch_add(1, std::memory_order_relaxed);
        evr::quest::friends::OnFrame();   // the friends roster adopt
        evr::quest::party::OnFrame();     // party (after friends, party README)
        evr::quest::updates::OnFrame();   // the loader poll, card show/hide
        evr::quest::earlyquit::OnFrame(); // the warning bit (stage B)
        evr::quest::invite::OnFrame(reinterpret_cast<void*>(a0));  // a staged join (stage B); x0 is the CR15Game
        evr::quest::regions::OnRowFrame();  // the GUILD row's texts (stage B only; lane U3)
        evr::quest::veilnet::OnFrame(reinterpret_cast<void*>(a0));  // netgame look (only with evr-observe-veilnet)
        evr::quest::station::OnFrame();   // equipment-station look (only with evr-observe-station; lane ST1)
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

// (this, SComponentEvent const& ev, u32 flags): the first 8 bytes of ev. Guarded (lane CS1): ev's words 0-3 are copied
// once (words 1-3 for updates' callback, zero when not readable); an unreadable word 0 passes the call through.
Ret EventCommon(int id, EVR_ARGS) {
    const uint64_t n = ++g_calls[id];
    uint64_t ev[4] = {0, 0, 0, 0};
    uint64_t evp = a1;  // what this body reads: the game's pointer (guard off, as at fd32378) or the guarded copy
    if (a1 && guard::On()) {
        if (guard::ReadPrefer(g_evSite[id - kSendComponentEvent], a1, ev, sizeof ev, 8) == 0) return Orig(id, EVR_PASS);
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
    if (id == kSendComponentEvent && evp) evr::quest::updates::OnComponentEvent(a0, evp);  // lane U1's callback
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
    return Orig(id, EVR_PASS);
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
    return Orig(kCreateConnection, EVR_PASS);
}

// CEnvironment::GetGlobal(this, CSymbol64, u64): HOT. The symbol filter is the first thing done; other symbols pass
// straight through. For the token global: only whether the result is non-null.
Ret DGetGlobal(EVR_ARGS) {
    if (a1 != kTokenGlobalSymbol) return Orig(kGetGlobal, EVR_PASS);
    const Ret r = Orig(kGetGlobal, EVR_PASS);
    const uint64_t n = ++g_calls[kGetGlobal];
    if (n <= kF1First) log::Log("f1 GetGlobal #%llu token-global ptr-nonnull=%d", static_cast<ull>(n), r.x0 != 0);
    return r;
}

// STcpBroadcasterData::Raise(this, CSymbol64, STcpPeer, const void* data, u64 size): symbol and size, no payload.
Ret DTcpRaise(EVR_ARGS) {
    const uint64_t n = ++g_calls[kTcpRaise];
    if (n <= kF1First)
        log::Log("f1 TcpRaise #%llu sym=0x%016llx size=%llu", static_cast<ull>(n), static_cast<ull>(a1),
                 static_cast<ull>(a4));
    if (evr::quest::party::OnTcpRaise(a0, a1, a2, a3, a4)) return Ret{0, 0};  // lane Y1: eats only in party stage B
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
    return Orig(kProviderCreate, EVR_PASS);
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

void Work(const std::string& root) {
    // M2: libr15 is not linked yet when the loader's constructor runs; poll every 2 ms (60 s at most).
    module::Module m;
    bool have = false;
    for (int k = 0; k < 30000 && !(have = module::Find("libr15.so", &m)); ++k) usleep(2000);
    if (!have) return log::Log("libr15.so did not load within 60 s; installing nothing");
    module::Identity id;
    std::string why;
    if (!module::Identify(m, &id, &why))
        return log::Log("libr15 base=0x%llx size=%llu identity unreadable (%s); installing nothing",
                        static_cast<ull>(m.base), static_cast<ull>(m.size), why.c_str());
    log::Log("libr15 base=0x%llx size=%llu md5=%s build-id=%s path=%s", static_cast<ull>(m.base),
             static_cast<ull>(m.size), id.md5.c_str(), id.build_id.c_str(), m.path.c_str());
    if (id.md5 != kLibr15Md5 || id.build_id != kLibr15BuildId)
        return log::Log("libr15 is not the known build (want md5=%s build-id=%s); installing nothing", kLibr15Md5,
                        kLibr15BuildId);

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
    evr::quest::cosmetics::Install(h, m.bias, root);
    evr::quest::wording::Install(h, m.bias, root);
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
    evr::quest::cdn::SetBaseSource(&evr::quest::social::ServiceBase);
    evr::quest::cdn::SetTokenSource(&evr::quest::social::Token);
    evr::quest::friends::Install(root, m.bias);  // stage A observers; stage B needs evr-on-friends (never on in tests)
    evr::quest::cdn::Install(root, h, m.bias);    // stage A observer on Attach; stage B needs evr-on-cdn (never)
    {
        uint64_t lo = ~0ull, hi = 0;  // libr15's executable range, for party's "callback is game code" check
        for (const module::Segment& s : m.exec) {
            if (s.start < lo) lo = s.start;
            if (s.start + s.size > hi) hi = s.start + s.size;
        }
        if (hi == 0) lo = 0;
        evr::quest::party::Install(root, m.bias, lo, hi);  // stage A: observes through DSocial / DTcpRaise
    }
    evr::quest::invite::Install(h, m.bias, root);  // stage A: metric lengths; stage B needs evr-on-invite (never)
    evr::quest::resources::packages::Init(h, m.bias, root);
    evr::quest::resources::Install(h, m.bias, root, id.md5);  // level by file: 0 checks, 1 observe, 2 serve
    evr::quest::updates::Install(root);     // menu-level edits (dry run in stage A); needs the registry above
    evr::quest::createjoin::Install(root);  // the CREATE / JOIN cards (dry run in stage A)
    // SERVER REGION (lane U2): after resources (its transform registry) and invite; the same token source as invite,
    // set before its Install. Stage B needs evr-on-regions + an address (never on in tests).
    evr::quest::regions::SetTokenSource(&evr::quest::social::Token);
    evr::quest::regions::Install(root);
    evr::quest::regions::InstallRow(h, m.bias, root);  // GUILD row (lane U3): LocLookup observer; Enable via cosmetics
    evr::quest::invite::SetRegionSource(&evr::quest::regions::CodeForLabel, &evr::quest::regions::ChosenGuild);
    evr::quest::invite::SetCreatedSink(&evr::quest::regions::NoteCreated);
    // VeilNet stage A (lane VS1): LAST, so every hook above keeps its count and order; without evr-observe-veilnet it
    // reads no pin, hooks nothing and logs one line.
    evr::quest::veilnet::Install(h, m.bias, root);
    // Equipment-station stage A (lane ST1): after VeilNet; installs no hook at all; without evr-observe-station it logs
    // one line and OnFrame returns at once.
    evr::quest::station::Install(root);
    if (crash::Installed()) crash::RefreshModules();  // libr15 is mapped now: a crash line names it (no log line)
    SampleRates();
}

}  // namespace

void Start(const std::string& root) {
    std::thread([root] { Work(root); }).detach();
}

}  // namespace evr::quest::game
