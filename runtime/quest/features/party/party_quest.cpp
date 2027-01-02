// PARTIES on the Quest: pins, switches, stage-A observers, the stage-B glue and the names/invites worker
// (party_quest.h). The object and its logic: party_object.cpp.
#include "features/party/party_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "features/cdn/cdn_store_quest.h"
#include "evr/ui_text.h"
#include "features/party/party_object.h"
#include "features/party/party_pins.h"
#include "features/social/social_quest.h"
#include "features/veilnet/veilnet_pins.h"
#include "crash/guard.h"
#include "hook/hook.h"
#include "log/log.h"
#include "module/module.h"
#include "party/friend_requests.h"
#include "party/friend_service.h"
#include "login/held_loss.h"
#include "party/full_lobby.h"
#include "party/login_line.h"
#include "party/party_download.h"
#include "party/party_request.h"
#include "party/party_rules.h"
#include "social/social.h"

namespace evr::quest::party {
namespace {

using ull = unsigned long long;
namespace P = evr::quest::party::pins;

std::atomic<bool> g_active{false};
std::uint64_t g_bias = 0, g_textLo = 0, g_textHi = 0;
void* g_fn[P::kPartyPinCount] = {};
std::atomic<std::uint64_t> g_raiseSeen{0}, g_partySeen{0};

bool SafeRead(std::uint64_t address, void* out, std::size_t n) {
    if (address == 0) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(address), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}
bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

// ---- stage-A observers of the stock Social object (lane Y2's item 4, lines 1-3; lane B10) ----
// Reads only: the object's vptr, the 15 callback proxies, three fields, each at an offset confirmed in libpnsovr
// (party_pins.h) and only when the vptr IS the stock CNSOVRSocial's. Every read goes through SafeRead. Logged as
// module+offset, counts and yes/no; the room id only as nonzero yes|no. Off with the file evr-nohook-partyobs.
constexpr const char* kObsOffFile = "evr-nohook-partyobs";
std::atomic<bool> g_obsOn{false};
std::atomic<std::uint64_t> g_stock{0};  // set only when the vptr matched
std::uint64_t g_ovrBias = 0, g_ovrSpanLo = 0, g_ovrSpanHi = 0, g_ovrXLo = 0, g_ovrXHi = 0;
bool g_ovrFound = false;
std::uint64_t g_obsT0 = 0, g_obsNext = 0;
int g_obsSamples = 0;
bool g_cbDone = false;
int g_platState = 0;  // 0 not tried, 1 available, 2 not available
bool (*g_isPlatInit)() = nullptr;

std::uint64_t NowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000u + static_cast<std::uint64_t>(ts.tv_nsec) / 1000000u;
}

void FindPnsovr() {
    evr::quest::module::Module m;
    g_ovrFound = evr::quest::module::Find(P::kPnsovrModule, &m);
    if (!g_ovrFound) return;
    g_ovrBias = m.bias;
    g_ovrSpanLo = m.base;
    g_ovrSpanHi = m.base + m.size;
    g_ovrXLo = UINT64_MAX;
    for (const auto& s : m.exec) {
        g_ovrXLo = s.start < g_ovrXLo ? s.start : g_ovrXLo;
        g_ovrXHi = s.start + s.size > g_ovrXHi ? s.start + s.size : g_ovrXHi;
    }
    if (g_ovrXLo == UINT64_MAX) g_ovrXLo = 0;
}

// "libpnsovr+0x..", "libr15+0x..", "<module>+0x.." (dladdr: no load), or "no module".
std::string Where(std::uint64_t p) {
    char b[160];
    if (g_ovrFound && p >= g_ovrSpanLo && p < g_ovrSpanHi) {
        snprintf(b, sizeof b, "libpnsovr+0x%llx", static_cast<ull>(p - g_ovrBias));
        return b;
    }
    if (p >= g_textLo && p < g_textHi) {
        snprintf(b, sizeof b, "libr15+0x%llx", static_cast<ull>(p - g_bias));
        return b;
    }
    Dl_info info{};
    if (p != 0 && dladdr(reinterpret_cast<void*>(p), &info) != 0 && info.dli_fname && info.dli_fbase) {
        const char* base = std::strrchr(info.dli_fname, '/');
        snprintf(b, sizeof b, "%.64s+0x%llx", base ? base + 1 : info.dli_fname,
                 static_cast<ull>(p - reinterpret_cast<std::uint64_t>(info.dli_fbase)));
        return b;
    }
    return p == 0 ? "null" : "no module";
}

void ObserveAccessor(std::uint64_t stock) {
    if (!g_obsOn.load()) return;
    if (stock == 0) {
        log::Log("party observe: stock social object none; observers 2-3 not read");
        return;
    }
    std::uint64_t vptr = 0;
    const bool got = SafeRead(stock, &vptr, 8);
    const std::uint64_t want = g_ovrBias + P::kOvrSocialVptrOffset;
    const bool match = got && g_ovrFound && vptr == want;
    log::Log("party observe: stock social vptr = %s (match %s), object in a module %s, libpnsovr %s, object size "
             "0x%llx (InitGlobals)",
             got ? Where(vptr).c_str() : "unreadable", match ? "yes" : "no",
             Where(stock) == "no module" ? "no (heap)" : "yes", g_ovrFound ? "found" : "NOT loaded",
             static_cast<ull>(P::kOvrSocialSize));
    if (!match) {
        log::Log("party observe: callbacks not read, platform/room/count/host not read (not the stock class)");
        return;
    }
    g_obsT0 = NowMs();
    g_obsNext = g_obsT0;
    g_stock = stock;
}

void ObserveCallbacks(std::uint64_t obj) {
    int set = 0, game = 0, ovr = 0, other = 0;
    for (int i = 0; i < P::kCallbackCount; ++i) {
        std::uint64_t proxy = 0;
        if (!SafeRead(obj + P::kOffCallbacks + P::kCallbackStride * i + P::kCallbackProxy, &proxy, 8)) continue;
        if (proxy == 0) continue;
        ++set;
        if (proxy >= g_textLo && proxy < g_textHi) ++game;
        else if (proxy >= g_ovrXLo && proxy < g_ovrXHi) ++ovr;
        else ++other;
    }
    log::Log("party observe: stock social callbacks set %d/%d, in libr15 code %d, in libpnsovr code %d, elsewhere %d",
             set, P::kCallbackCount, game, ovr, other);
}

// The four readings of one sample, compared field by field after the first minute (only "changed" is logged then).
struct Reading {
    int plat = -1;   // 0 no, 1 yes, 2 not available
    int room = -1;   // 0 no, 1 yes (nonzero), 2 not read: never the id itself
    std::int64_t count = -1, host = -1;  // -1 = not read
    bool operator==(const Reading& o) const {
        return plat == o.plat && room == o.room && count == o.count && host == o.host;
    }
};
Reading g_last;
bool g_haveLast = false;

// force: the first minute's fixed samples (t+0, then every 10 s). Otherwise logged only when a field CHANGED.
void ObserveSample(std::uint64_t obj, std::uint64_t now, bool force = true) {
    if (g_platState == 0) {
        void* h = dlopen(P::kOvrPlatformModule, RTLD_NOW | RTLD_NOLOAD);
        void* s = h ? dlsym(h, P::kOvrIsPlatformInitialized) : nullptr;
        g_isPlatInit = reinterpret_cast<bool (*)()>(s);
        g_platState = s ? 1 : 2;
        if (!s) log::Log("party observe: meta platform query not available (%s)", h ? "no symbol" : "library not loaded");
    }
    const char* plat = g_platState == 1 ? (g_isPlatInit() ? "yes" : "no") : "not available";
    std::uint64_t room = 0;
    std::uint32_t count = 0, host = 0;
    const bool r = SafeRead(obj + P::kOffRoomId, &room, 8);
    const bool c = SafeRead(obj + P::kOffMemberCount, &count, 4);
    const bool h = SafeRead(obj + P::kOffHostIndex, &host, 4);
    Reading now_r;
    now_r.plat = g_platState == 1 ? (plat[0] == 'y' ? 1 : 0) : 2;
    now_r.room = r ? (room != 0 ? 1 : 0) : 2;
    now_r.count = c ? static_cast<std::int64_t>(count) : -1;
    now_r.host = h ? static_cast<std::int64_t>(host) : -1;
    const bool changed = !g_haveLast || !(now_r == g_last);
    g_last = now_r;
    g_haveLast = true;
    if (!force && !changed) return;
    char cs[24], hs[24];
    snprintf(cs, sizeof cs, "%u", count);
    snprintf(hs, sizeof hs, "%u", host);
    log::Log("party observe: t+%llus%s meta platform initialised %s, stock room id nonzero %s, member count field %s, "
             "host index %s",
             static_cast<ull>((now - g_obsT0) / 1000u), force ? "" : " (changed)", plat,
             r ? (room != 0 ? "yes" : "no") : "not read", c ? cs : "not read", h ? hs : "not read");
}

void ObserveFrame() {
    const std::uint64_t obj = g_stock.load();
    if (obj == 0 || !g_obsOn.load()) return;
    const std::uint64_t now = NowMs();
    if (!g_cbDone && now >= g_obsT0 + 1000) {
        g_cbDone = true;
        ObserveCallbacks(obj);
    }
    if (g_obsSamples < 7 && now >= g_obsNext) {
        ++g_obsSamples;
        g_obsNext += 10000;
        ObserveSample(obj, now);
    } else if (g_obsSamples >= 7 && now >= g_obsNext) {
        // After the first minute, for the whole session: read at most once a second, log only a CHANGE.
        g_obsNext = now + 1000;
        ObserveSample(obj, now, false);
    }
}

// ---- GameOps on the real game ----

std::atomic<std::uint64_t> g_r15game{0};  // the CR15Game of the last frame

std::uint32_t JsonDecode(void* json, const char* text, std::uint64_t n) {
    return reinterpret_cast<std::uint32_t (*)(void*, const char*, std::uint64_t)>(g_fn[P::kJsonDecode])(json, text, n);
}
void JsonReset(void* json) { reinterpret_cast<void (*)(void*)>(g_fn[P::kJsonReset])(json); }
std::uint32_t JsonEncode(const void* json, char* buf, std::uint64_t* size, std::uint32_t flags, const char* path) {
    return reinterpret_cast<std::uint32_t (*)(const void*, char*, std::uint64_t*, std::uint32_t, const char*)>(
        g_fn[P::kJsonEncodeCompact])(json, buf, size, flags, path);
}
bool SendToPeer(void* broadcaster, std::uint64_t peer, std::uint64_t symbol, const void* item, std::uint64_t n) {
    std::uint64_t vptr = 0, slot = 0;
    const std::uint64_t want = g_bias + P::kClientDataVtableVaddr + 0x10;
    if (!SafeRead(reinterpret_cast<std::uint64_t>(broadcaster), &vptr, 8) || vptr != want) return false;
    if (!SafeRead(vptr + 8 * P::kSendSlot, &slot, 8) || slot != reinterpret_cast<std::uint64_t>(g_fn[P::kClientSend]))
        return false;
    using SendFn = void (*)(void*, std::uint64_t, std::uint64_t, const void*, std::uint64_t, const void*, std::uint64_t);
    reinterpret_cast<SendFn>(slot)(broadcaster, peer, symbol, item, n, nullptr, 0);
    return true;
}
std::uint32_t (*g_loginConnected)() = nullptr;
std::uint64_t (*g_connectionPeer)(const void* broadcaster, std::uint64_t name) = nullptr;
std::uint64_t LoginPeer() {
    if (g_loginConnected == nullptr || g_connectionPeer == nullptr) return evr_party::LoginLine::kUnknown;
    const void* broadcaster = *reinterpret_cast<void* const*>(g_bias + P::kLoginBroadcasterVaddr);
    if (broadcaster == nullptr) return evr_party::LoginLine::kUnknown;
    if (g_loginConnected() == 0) return evr_party::LoginLine::kNone;
    return g_connectionPeer(broadcaster, *reinterpret_cast<const std::uint64_t*>(g_bias + P::kLoginNameVaddr));
}
bool IsGameCode(const void* fn) {
    const std::uint64_t a = reinterpret_cast<std::uint64_t>(fn);
    return a >= g_textLo && a < g_textHi;
}
std::uint64_t SelfId() { return evr::quest::social::AccountId(); }

bool ResolvePins(std::uint64_t bias) {
    void* h = dlopen("libr15.so", RTLD_NOW | RTLD_NOLOAD);
    if (!h) {
        log::Log("party: no handle on libr15; parties off");
        return false;
    }
    for (int i = 0; i < P::kPartyPinCount; ++i) {
        const auto& pin = P::kPins[i];
        void* p = dlsym(h, pin.mangled);
        std::uint32_t w = 0;
        if (!p || reinterpret_cast<std::uint64_t>(p) != bias + pin.vaddr || !SafeRead(bias + pin.vaddr, &w, 4) ||
            w != pin.first) {
            log::Log("party pin %s %s (want libr15+0x%llx): parties off", pin.label,
                     !p ? "NOT FOUND" : w != pin.first ? "first word differs" : "at another address",
                     static_cast<ull>(pin.vaddr));
            return false;
        }
        g_fn[i] = p;
    }
    void* vt = dlsym(h, P::kClientDataVtable);
    if (!vt || reinterpret_cast<std::uint64_t>(vt) != bias + P::kClientDataVtableVaddr) {
        log::Log("party: SClientData vtable not where expected: parties off");
        return false;
    }
    std::uint64_t slot = 0;
    if (!SafeRead(bias + P::kClientDataVtableVaddr + 0x10 + 8 * P::kSendSlot, &slot, 8) ||
        slot != reinterpret_cast<std::uint64_t>(g_fn[P::kClientSend])) {
        log::Log("party: SClientData vtable slot %zu is not Send: parties off", P::kSendSlot);
        return false;
    }
    return true;
}

// ---- members in a lobby, by game account (party_pins.h kIsPartyMember) ----
void* volatile g_isPartyMember = nullptr;
void* volatile g_partyMemberIndex = nullptr;

int ByUserId(const void* userId) {
    std::uint64_t id[2] = {};  // platform, account number
    return SafeRead(reinterpret_cast<std::uint64_t>(userId), id, sizeof id) ? MemberByAccount(id[1]) : -1;
}
std::uint32_t DIsPartyMember(const void* netGame, const void* userId) {
    const auto stock = reinterpret_cast<std::uint32_t (*)(const void*, const void*)>(g_isPartyMember)(netGame, userId);
    return (stock & 1) != 0 ? stock : ByUserId(userId) >= 0 ? 1 : 0;
}
int DPartyMemberIndex(const void* netGame, const void* userId) {
    const int stock = reinterpret_cast<int (*)(const void*, const void*)>(g_partyMemberIndex)(netGame, userId);
    return stock >= 0 ? stock : ByUserId(userId);
}

// The tablet's add friend button (party_pins.h kOpenFriend): stock gives up when the player's platform is not ours, but
// Atlas has one friend list for everyone.
void* volatile g_openFriend = nullptr;
void DOpenFriend(void*, std::uint64_t /*platform*/, std::uint64_t account) { AddFriend(account); }

// A party member's id with their own platform (kPartyMemberId), and where they are (kPartyMemberStatus).
struct UserId {
    std::uint64_t platform, account;
};
void* volatile g_memberId = nullptr;
UserId DPartyMemberId(const void* netGame, std::uint32_t index) {
    UserId id = reinterpret_cast<UserId (*)(const void*, std::uint32_t)>(g_memberId)(netGame, index);
    if (const std::uint64_t platform = MemberPlatform(index)) id.platform = platform;
    return id;
}
void* volatile g_memberStatus = nullptr;
const char* DPartyMemberStatus(const void* netGame, std::uint32_t index) {
    const char* const place = MemberPlace(index);
    return place != nullptr ? place : reinterpret_cast<const char* (*)(const void*, std::uint32_t)>(g_memberStatus)(netGame, index);
}

std::uint64_t NetGame() {
    static guard::Site site("PartyNetGame");
    const std::uint64_t game = g_r15game.load(std::memory_order_acquire);
    std::uint64_t net = 0;
    return game != 0 && guard::Read(site, game + evr::quest::veilnet::pins::kNetGameInGame, &net, 8) ? net : 0;
}
std::uint64_t OwnMatchType() {
    static guard::Site site("PartyMatchType");
    const std::uint64_t net = NetGame();
    std::uint64_t lobby = 0, type = 0;
    if (net == 0 || !guard::Read(site, net + P::kLobbyInNetGame, &lobby, 8) || lobby == 0 ||
        !guard::Read(site, lobby + P::kGameTypeInLobby, &type, 8))
        return 0;
    if (type == ~0ULL && !guard::Read(site, lobby + P::kGameTypeInLobby2, &type, 8)) return 0;
    return type;
}
void (*g_requestProfile)(void*, std::uint64_t, std::uint64_t) = nullptr;
bool RequestProfile(std::uint64_t platform, std::uint64_t account) {
    const std::uint64_t net = NetGame();
    if (net == 0) return false;
    if (g_requestProfile != nullptr && platform != 0) g_requestProfile(reinterpret_cast<void*>(net), platform, account);
    return true;
}

// The tablet's YES / NO dialog (kOpenDialog): its question skips SetText. The script built the data on its own stack.
void* volatile g_openDialog = nullptr;
void DOpenDialog(void* node, char* data) {
    char question[P::kDialogText] = {};
    if (FriendTextWanted() != evr_party::Ask::kNone && SafeRead(reinterpret_cast<std::uint64_t>(data) + P::kDialogQuestion, question, sizeof question)) {
        question[sizeof question - 1] = '\0';
        if (const char* ours = evr_party::FriendReword(question, FriendTextWanted())) std::strcpy(data + P::kDialogQuestion, ours);
    }
    reinterpret_cast<void (*)(void*, char*)>(g_openDialog)(node, data);
}

void* FindPin(const evr::quest::game::Pin& pin) {
    void* h = dlopen("libr15.so", RTLD_NOW | RTLD_NOLOAD);
    void* at = h ? dlsym(h, pin.mangled) : nullptr;
    std::uint32_t w = 0;
    if (at == nullptr || reinterpret_cast<std::uint64_t>(at) != g_bias + pin.vaddr || !SafeRead(g_bias + pin.vaddr, &w, 4) ||
        w != pin.first) {
        log::Log("party pin %s differs: not used", pin.label);
        return nullptr;
    }
    return at;
}
bool HookPin(const evr::quest::game::Pin& pin, void* detour, void* volatile* original) {
    void* const at = FindPin(pin);
    if (at == nullptr) return false;
    const hook::Result r = hook::Install(at, detour, const_cast<void**>(original));
    if (!r.ok) log::Log("party: hook %s refused: %s", pin.label, r.reason.c_str());
    return r.ok;
}

// party_pc.cpp Worker: invites and names through the community service (friends' evr_social::CallRpc + our token).
void Worker() {
    for (;;) {
        const Work w = WaitForWork(5000);
        for (const std::string& userId : w.invites) {
            const evr_social::RpcReply r = evr_social::InviteToParty(userId);
            log::Log("party invite %s%s%s", r.ok ? "sent" : "not sent", r.ok ? "" : ": ", r.error.c_str());
        }
        for (const evr_party::FriendAnswer& a : w.friendAnswers) {
            const bool party = a.kind == evr_party::Ask::kParty;
            const bool sent = party ? evr_party::SendPartyAnswer(a) : evr_party::SendFriendAnswer(a);
            log::Log("party %s answer %s", party ? "request" : "friend", sent ? "sent" : "not sent");
            if (!sent) FriendAnswerLost(a.key);
            else if (party && a.accept) InviteUser(a.userId);
            else evr_social::RefreshSoon();
        }
        static std::uint64_t friendsAt = 0;
        const std::uint64_t now = NowMs();
        if (w.fetchFriends || !w.friendAnswers.empty() || now >= friendsAt) {
            std::vector<evr_party::FriendRequest> waiting;
            const bool ok = evr_party::FetchFriendRequests(&waiting);
            if (ok) FriendsFetched(waiting, evr_party::Ask::kFriend);
            std::vector<evr_party::FriendRequest> asking;
            const bool ok2 = evr_party::FetchPartyRequests(&asking);
            if (ok2) FriendsFetched(asking, evr_party::Ask::kParty);
            friendsAt = now + (ok && ok2 ? 60000 : 15000);
        }
        static std::uint64_t retryAt = 0;
        static std::uint64_t tick = 0;
        tick += 5;
        if (!w.unnamed.empty() && tick >= retryAt) {
            nlohmann::json ids = nlohmann::json::array();
            for (const std::uint64_t id : w.unnamed) ids.push_back(std::to_string(id));
            nlohmann::json body = nlohmann::json::object();
            body["ids"] = ids;
            const evr_social::RpcReply r = evr_social::CallRpc("party/names", body.dump());
            if (r.ok) {
                ApplyNames(r.body);
                MarkAsked(w.unnamed);
            } else {
                retryAt = tick + 15;
                NamesFailed();
                log::Log("party names not fetched status=%ld error=%s", r.status, r.error.c_str());
            }
        }
    }
}

}  // namespace

int GameState() {
    static guard::Site site("PartyGameState");
    std::int32_t state = 0;
    const std::uint64_t net = NetGame();
    return net != 0 && guard::Read(site, net, &state, 4) ? state : evr_party::PopupPlace::kUnknown;
}

// The leader's match is full (party/full_lobby.h).
namespace {
evr_party::FullLobby g_fullLobby;
void* volatile g_joinLobby = nullptr;
void DJoinLobby(void* lobby, std::uint64_t type, const void* id, std::uint16_t team) {
    if (id != nullptr) g_fullLobby.Asked(id);
    reinterpret_cast<void (*)(void*, std::uint64_t, const void*, std::uint16_t)>(g_joinLobby)(lobby, type, id, team);
}
int LobbyState() {
    static guard::Site site("PartyLobbyState");
    const std::uint64_t net = NetGame();
    std::uint64_t lobby = 0;
    std::int32_t state = -1;
    return net != 0 && guard::Read(site, net + P::kLobbyInNetGame, &lobby, 8) && lobby != 0 &&
                   guard::Read(site, lobby + P::kStateInLobby, &state, 4)
               ? state
               : -1;
}
}  // namespace

std::uint64_t ForTheGame(std::uint64_t symbol, std::uint64_t data, std::uint64_t size) {
    using evr_party::FullLobby;
    if (symbol != FullLobby::kFailure || !g_active.load()) return data;
    static thread_local FullLobby::Message told;  // the game reads it after we return
    if (!g_fullLobby.Refused(symbol, reinterpret_cast<const void*>(data), size, LobbyState(), &told)) return data;
    log::Log("party: the lobby we asked for is %s: not asked again while the leader stays there",
             told[FullLobby::kReasonAt] == FullLobby::kFull ? "full" : "closed");
    return reinterpret_cast<std::uint64_t>(told.data());
}

// Short drops of the login and matchmaker connection (login/held_loss.h).
namespace {
using RaiseFn = std::uint64_t (*)(void*, std::uint64_t, std::uint64_t, const void*, std::uint64_t);
RaiseFn g_raise = nullptr;  // the game's, with game.cpp's hook on it; nullptr: nothing is held
std::mutex g_lossMutex;
evr_login::HeldLosses g_losses;
thread_local bool t_telling = false;

bool HoldsLoss(std::uint64_t self, std::uint64_t symbol, std::uint64_t peer, std::uint64_t data, std::uint64_t size) {
    using namespace evr_login;
    if ((symbol != tcp_event::kLost && symbol != tcp_event::kFailed && symbol != tcp_event::kRestored) || g_raise == nullptr || t_telling ||
        data == 0 || size < 8)
        return false;
    std::uint64_t name = 0;
    std::memcpy(&name, reinterpret_cast<const void*>(data), 8);
    const auto is = [name](std::uint64_t vaddr) { return *reinterpret_cast<const std::uint64_t*>(g_bias + vaddr) == name; };
    const HeldLosses::Which which = is(P::kLoginServiceVaddr)   ? HeldLosses::kLogin
                                    : is(P::kMatchServiceVaddr) ? HeldLosses::kMatchmaker
                                                                : HeldLosses::kNeither;
    const int state = GameState();
    HeldLosses::Do what;
    {
        std::lock_guard<std::mutex> lock(g_lossMutex);
        what = g_losses.On(symbol, which, state, {reinterpret_cast<void*>(self), peer, name}, NowMs());
    }
    const char* const service = which == HeldLosses::kLogin ? "login" : "matchmaker";
    if (what == HeldLosses::Do::kHold) log::Log("login: %s connection lost (game state %d): waiting for the next one", service, state);
    if (what == HeldLosses::Do::kBack) log::Log("login: %s connection is back; the game goes on", service);
    return what == HeldLosses::Do::kHold || what == HeldLosses::Do::kSwallow;
}

void TellHeldLoss() {
    std::optional<evr_login::HeldLosses::Loss> loss;
    {
        std::lock_guard<std::mutex> lock(g_lossMutex);
        loss = g_losses.Due(NowMs());
    }
    if (!loss) return;
    log::Log("login: no new connection in time: the game is told");
    t_telling = true;
    g_raise(loss->self, evr_login::tcp_event::kLost, loss->peer, &loss->name, sizeof loss->name);
    t_telling = false;
}
}  // namespace

InstallResult Install(const std::string& root, std::uint64_t libr15Bias, std::uint64_t textLo, std::uint64_t textHi) {
    InstallResult out;
    g_bias = libr15Bias;
    g_textLo = textLo;
    g_textHi = textHi;
    out.pins = ResolvePins(libr15Bias);
    out.account = evr::quest::social::AccountId() != 0;
    log::Log("party: observers through game.cpp's Social and TcpRaise detours; pins %s",
             out.pins ? "ok 4/4" : "missing");
    g_obsOn = !FileExists(root + "/" + kObsOffFile);
    log::Log("party stock-social observers %s", g_obsOn.load() ? "on (vptr, callbacks, platform/room/count/host)"
                                                                : "off (evr-nohook-partyobs present)");
    if (!out.pins) {
        log::Log("party off: the game's functions are not where expected; nothing handed to the game, nothing sent");
        return out;
    }
    GameOps ops;
    ops.jsonDecode = JsonDecode;
    ops.jsonReset = JsonReset;
    ops.jsonEncode = JsonEncode;
    ops.sendToPeer = SendToPeer;
    g_loginConnected = reinterpret_cast<decltype(g_loginConnected)>(FindPin(P::kLoginConnected));
    g_connectionPeer = reinterpret_cast<decltype(g_connectionPeer)>(FindPin(P::kConnectionPeer));
    ops.loginPeer = LoginPeer;
    // Before game.cpp hooks it: its first word is still the game's.
    void* const raise = FindPin(evr::quest::game::kPins[evr::quest::game::kTcpRaise]);
    if (FindPin(P::kServiceLost) != nullptr) g_raise = reinterpret_cast<RaiseFn>(raise);
    log::Log("login: a short network drop is %s", g_raise != nullptr ? "kept from the game" : "told to the game at once");
    log::Log("party: a new login connection is %s", g_loginConnected && g_connectionPeer ? "followed" : "NOT followed");
    ops.isGameCode = IsGameCode;
    ops.selfId = SelfId;
    ops.download = [] { return evr_party::DownloadPercent(evr::quest::cdn::CurrentProgress()); };
    ops.gameState = GameState;
    ops.matchType = OwnMatchType;
    g_requestProfile = reinterpret_cast<void (*)(void*, std::uint64_t, std::uint64_t)>(FindPin(P::kRequestProfile));
    ops.requestProfile = RequestProfile;
    Build(ops);
    const bool ids = HookPin(P::kPartyMemberId, reinterpret_cast<void*>(&DPartyMemberId), &g_memberId);
    const bool places = HookPin(P::kPartyMemberStatus, reinterpret_cast<void*>(&DPartyMemberStatus), &g_memberStatus);
    log::Log("party: member platforms %s, places %s, profiles %s", ids ? "on" : "off", places ? "on" : "off",
             g_requestProfile != nullptr ? "on" : "off");
    const bool waits = HookPin(P::kJoinLobby, reinterpret_cast<void*>(&DJoinLobby), &g_joinLobby);
    log::Log("party: a full match of the leader is %s", waits ? "asked for once" : "asked for again and again");
    const bool marks = HookPin(P::kIsPartyMember, reinterpret_cast<void*>(&DIsPartyMember), &g_isPartyMember);
    const bool index = HookPin(P::kPartyMemberIndex, reinterpret_cast<void*>(&DPartyMemberIndex), &g_partyMemberIndex);
    log::Log("party: members in a lobby are %s", marks && index ? "recognised by game account" : "NOT all recognised (staging area)");
    const bool ask = HookPin(P::kOpenFriend, reinterpret_cast<void*>(&DOpenFriend), &g_openFriend);
    const bool popup = HookPin(P::kOpenDialog, reinterpret_cast<void*>(&DOpenDialog), &g_openDialog);
    log::Log("party: add friend %s; its tablet popup %s", ask ? "on" : "for our own platform only",
             popup ? "asks about a friend" : "keeps the party text");
    std::thread(Worker).detach();
    out.active = true;
    g_active = true;
    log::Log("party on: social object ready, up to %zu members, account id %s", evr_party::kMaxMembers,
             out.account ? "known" : "not known yet (read again at each use)");
    return out;
}

std::uint64_t OnSocialAccessor(std::uint64_t stock) {
    static std::atomic<int> n{0};
    const int k = n.fetch_add(1);
    if (k < 4)
        log::Log("party observe: Social accessor returned %s", stock != 0 ? "an object (the platform has one)" : "none");
    if (k == 0) {
        FindPnsovr();  // dl_iterate_phdr: the loader's own list; nothing is loaded
        SetStockSocialVptr(g_ovrFound ? g_ovrBias + P::kOvrSocialVptrOffset : 0);
        ObserveAccessor(stock);
    }
    if (!g_active.load()) return stock;
    return reinterpret_cast<std::uint64_t>(Accessor(reinterpret_cast<void*>(stock)));
}

bool OnTcpRaise(std::uint64_t self, std::uint64_t symbol, std::uint64_t peer, std::uint64_t data, std::uint64_t size) {
    const bool login = symbol == evr_party::kLoginSuccess;
    const bool party = evr_party::IsPartyReply(symbol);
    if (login || party) {
        const std::uint64_t n = login ? ++g_raiseSeen : ++g_partySeen;
        if (n <= 32)
            log::Log("party observe: %s sym=0x%016llx size=%llu #%llu", login ? "LoginSuccess" : "party reply",
                     static_cast<ull>(symbol), static_cast<ull>(size), static_cast<ull>(n));
    }
    if (!g_active.load()) return false;
    if (HoldsLoss(self, symbol, peer, data, size)) return true;
    return Dispatch(reinterpret_cast<void*>(self), symbol, peer, reinterpret_cast<const void*>(data), size);
}

void OnFrame(void* r15game) {
    g_r15game.store(reinterpret_cast<std::uint64_t>(r15game), std::memory_order_release);
    ObserveFrame();
    if (!g_active.load()) return;
    TellHeldLoss();
    Frame();
}

}  // namespace evr::quest::party
