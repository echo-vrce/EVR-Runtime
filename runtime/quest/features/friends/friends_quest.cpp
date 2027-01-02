// The FRIENDS panel on the Quest: install, the two stage-A observers, the stage-B roster worker, and the Quest
// definitions of runtime/src/social/social.h (the panel's data model and service calls; social_pc.cpp on PC).
#include "friends.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "features/friends/friends_pins.h"
#include "features/friends/friends_roster.h"
#include "hook/hook.h"
#include "log/log.h"
#include "game/switches.h"
#include "platform/platform.h"
#include "social/login_key.h"
#include "social/friend_accounts.h"
#include "social/presence.h"
#include "social/roster_cell.h"
#include "social/social.h"
#include "updates/channel_after_login.h"

namespace evr::quest::friends {
namespace {

using ull = unsigned long long;
namespace P = evr::quest::friends::pins;

constexpr const char* kAddressFile = "evr-friends-service";
constexpr int kRosterEveryMs = 20000;  // social_pc.cpp kRosterEveryMs
// Without a token yet (the login is still under way) the list is asked for sooner, as on PC: it stood empty for up to 20 s.
constexpr int kRosterNoTokenMs = static_cast<int>(evr_social::login_key::kPendingRetryMs) + 500;

// ---- safe reads of game memory (no fault on an unmapped address) ----

bool SafeRead(uint64_t address, void* out, size_t n) {
    if (address == 0) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(address), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}
uint64_t Word(uint64_t address) {
    uint64_t v = 0;
    return SafeRead(address, &v, sizeof(v)) ? v : ~0ULL;
}

// ---- stage A: observers ----

struct Ret {
    uint64_t x0, x1;
};
using Fn = Ret (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
#define EVR_F_ARGS uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7
#define EVR_F_PASS a0, a1, a2, a3, a4, a5, a6, a7

void* volatile g_orig[P::kFriendsPinCount] = {};
bool (*g_havePoster)() = nullptr;
uint64_t (*g_pictureFor)(uint64_t, uint64_t) = nullptr;
std::atomic<uint64_t> g_calls[P::kFriendsPinCount];

inline Ret Orig(int id, EVR_F_ARGS) {
    void* f;
    while ((f = g_orig[id]) == nullptr) {
    }
    return reinterpret_cast<Fn>(f)(EVR_F_PASS);
}

// Initialize(this, SCompactPoolHandle, u16, CUICanvasInstance*, SUI2Primitive*) -> w0 (0 = success on PC).
// Logs what the PC capture relies on: the element name in the primitive's first word, the customization at +0x60.
Ret DDynLoadInit(EVR_F_ARGS) {
    const uint64_t n = ++g_calls[P::kDynLoadInit];
    const Ret r = Orig(P::kDynLoadInit, EVR_F_PASS);
    if (n <= 64 || n % 500 == 0) {
        log::Log("friends DynLoadInit #%llu behaviour=0x%llx handle=0x%x u16=%u canvas=0x%llx prim=0x%llx "
                 "prim.word0=0x%016llx custom=0x%llx tex=0x%016llx result=%u",
                 static_cast<ull>(n), static_cast<ull>(a0), static_cast<unsigned>(a1), static_cast<unsigned>(a2 & 0xffff),
                 static_cast<ull>(a3), static_cast<ull>(a4), static_cast<ull>(Word(a4)),
                 static_cast<ull>(Word(a0 + P::kBehaviourCustomization)), static_cast<ull>(Word(a0 + P::kBehaviourTexture)),
                 static_cast<unsigned>(r.x0));
    }
    return r;
}

// LoadAndApplyTexture(this, CSymbol64 texture): the PC's SetTexture.
Ret DDynLoadApply(EVR_F_ARGS) {
    const uint64_t n = ++g_calls[P::kLoadAndApplyTexture];
    const uint64_t prim = Word(a0 + P::kBehaviourPrimitive);
    if (a1 == P::kNewsTexture && prim != ~0ULL && P::TextureFor(Word(prim), a1, g_havePoster != nullptr && g_havePoster()) != a1) {
        a1 = P::kLobbyPoster;
        log::Log("friends: the lobby's news board shows evr_lobby_poster");
    }
    if (const uint64_t element = prim != ~0ULL ? Word(prim) : ~0ULL; g_pictureFor != nullptr && element != ~0ULL) {
        const uint64_t instead = g_pictureFor(element, a1);
        if (instead != a1)
            log::Log("updates: picture 0x%016llx: 0x%016llx instead of 0x%016llx", static_cast<ull>(element),
                     static_cast<ull>(instead), static_cast<ull>(a1));
        a1 = instead;
    }
    if (n <= 64 || n % 500 == 0) {
        log::Log("friends DynLoadApply #%llu behaviour=0x%llx texture=0x%016llx prim.word0=0x%016llx custom=0x%llx",
                 static_cast<ull>(n), static_cast<ull>(a0), static_cast<ull>(a1),
                 static_cast<ull>(prim == ~0ULL ? ~0ULL : Word(prim)),
                 static_cast<ull>(Word(a0 + P::kBehaviourCustomization)));
    }
    return Orig(P::kLoadAndApplyTexture, EVR_F_PASS);
}

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

int InstallObservers(const std::string& root, uint64_t bias) {
    void* h = dlopen("libr15.so", RTLD_NOW | RTLD_NOLOAD);
    if (!h) {
        log::Log("friends observers: no handle on libr15; none installed");
        return 0;
    }
    struct Obs {
        int id;
        Fn detour;
    };
    const Obs obs[] = {{P::kDynLoadInit, DDynLoadInit}, {P::kLoadAndApplyTexture, DDynLoadApply}};
    int installed = 0;
    for (const Obs& o : obs) {
        const auto& pin = P::kPins[o.id];
        void* p = dlsym(h, pin.mangled);
        const uint64_t want = bias + pin.vaddr;
        if (!p || reinterpret_cast<uint64_t>(p) != want) {
            log::Log("friends pin %s %s (want libr15+0x%llx): not used", pin.label, p ? "at another address" : "NOT FOUND",
                     static_cast<ull>(pin.vaddr));
            continue;
        }
        uint32_t words[4] = {};
        if (!SafeRead(want, words, sizeof(words)) || std::memcmp(words, P::kFirstWords[o.id], sizeof(words)) != 0) {
            log::Log("friends pin %s first words differ: not used", pin.label);
            continue;
        }
        if (FileExists(root + "/evr-nohook-" + pin.label)) {
            log::Log("friends hook %s skipped (evr-nohook-%s present)", pin.label, pin.label);
            continue;
        }
        const hook::Result r = hook::Install(p, reinterpret_cast<void*>(o.detour), const_cast<void**>(&g_orig[o.id]));
        if (!r.ok) {
            log::Log("friends hook %s refused: %s", pin.label, r.reason.c_str());
            continue;
        }
        log::Log("friends hook %s ok at libr15+0x%llx (observer)", pin.label, static_cast<ull>(pin.vaddr));
        ++installed;
    }
    return installed;
}

// ---- stage B: the roster worker (social.h's Quest side) ----

struct State {
    std::mutex mutex;
    std::condition_variable wake;
    bool wakeSoon = false;
    std::atomic<bool> started{false};
    evr_social::RosterCell roster;  // has its own lock
    std::string base;  // "" = no address: no request
    std::function<std::string()> token;
    std::function<std::string()> baseSource;  // features/social ServiceBase (lane B14), used when kAddressFile is absent
};
// Never destroyed: the detached worker may still run while the process exits (MEASURED in the first stand-in run: a
// fetch after static destruction read a freed address string, "argument is not UTF-8").
State& S() {
    static State* s = new State;
    return *s;
}

evr::HttpReply QuestHttp(const char* method, const std::string& url, const std::string& bearer,
                         const std::string& payload, std::size_t maxBytes) {
    return evr::Http(method, url, bearer, payload, maxBytes);
}

// /beta for players without a password in the config (updates/channel_after_login.h). The loader's file is in the app's
// private folder, one above the runtime's data (evr-loader-quest `kept`, `private()/channel.json`).
void AskChannel() {
    static evr_updates::ChannelAfterLogin channel;
    const std::string data = evr::DataDir();
    const std::size_t cut = data.rfind('/');
    if (cut == std::string::npos || cut == 0) return;
    const std::string file = data.substr(0, cut) + "/channel.json";
    const evr_updates::ChannelAfterLogin::Io io{
        [](const std::string& url, const std::string& token) {
            const evr::HttpReply r = evr::Http("GET", url, token, "", 64u * 1024u);
            return evr_updates::ChannelAfterLogin::Reply{r.ok, r.status, r.body};
        },
        &evr::Sha256Hex, [&] { return evr::ReadFile(file); },
        [&](const std::string& text) { return evr::WriteFileAtomic(file, text); }};
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch());
    const std::string line = channel.Step(static_cast<std::uint64_t>(now.count()), evr_social::ServiceBase(), evr_social::Token(), io);
    if (!line.empty()) log::Log("%s", line.c_str());
}

void Worker() {
    FetchStatus last = FetchStatus::kOk;
    std::size_t lastCount = static_cast<std::size_t>(-1);
    bool first = true;
    for (;;) {
        auto roster = std::make_shared<evr_social::Roster>();
        const FetchResult r = FetchRoster(evr_social::ServiceBase(), evr_social::Token(), QuestHttp, roster.get());
        if (r.status == FetchStatus::kOk) {
            evr_social::FetchPresence(roster.get());
            if (const int known = evr_social::FetchAccounts(roster.get()); known >= 0)
                log::Log("friends the game can ask about: %d of %u", known, roster->Count());
        }
        if (first || r.status != last || (r.status == FetchStatus::kOk && roster->friends_.size() != lastCount)) {
            log::Log("friends roster %s requests=%d status=%ld bytes=%zu friends=%zu online=%u skipped=%zu",
                     FetchStatusName(r.status), r.requests, r.httpStatus, r.bytes, roster->friends_.size(),
                     roster->Online(), r.skipped);
            first = false;
            last = r.status;
            if (r.status == FetchStatus::kOk) lastCount = roster->friends_.size();
        }
        AskChannel();
        State& s = S();
        std::unique_lock<std::mutex> lock(s.mutex);
        if (r.status == FetchStatus::kOk) s.roster.Fetched(std::move(roster));
        s.wake.wait_for(lock, std::chrono::milliseconds(r.status == FetchStatus::kNoToken ? kRosterNoTokenMs : kRosterEveryMs), [&] { return s.wakeSoon; });
        s.wakeSoon = false;
    }
}

}  // namespace

void SetPosterSource(bool (*has)()) { g_havePoster = has; }
void SetPictureSource(uint64_t (*pictureFor)(uint64_t, uint64_t)) { g_pictureFor = pictureFor; }

InstallResult Install(const std::string& root, uint64_t libr15Bias) {
    InstallResult out;
    out.observers = InstallObservers(root, libr15Bias);
    log::Log("friends observers %d/2", out.observers);
    const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "friends");  // default B (game/switches.h)
    out.stageB = sw.stageB;
    if (!out.stageB) {
        log::Log("friends stage B off (%s): no request will be made", evr::quest::switches::StageText("friends", sw).c_str());
        return out;
    }
    // The address as on PC (friends_panel_pc.cpp:175 = evr_social::ServiceBase): features/social's base, unless the
    // override file kAddressFile exists.
    const bool ownFile = access((root + "/" + kAddressFile).c_str(), F_OK) == 0;
    std::function<std::string()> social;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        social = S().baseSource;
    }
    const std::string base = ownFile ? ParseServiceAddress(evr::ReadFile(root + "/" + kAddressFile))
                                     : (social ? social() : std::string());
    const char* from = ownFile ? kAddressFile : "social";
    if (base.empty()) {
        log::Log("friends stage B (%s) but no valid service address (from %s): no request will be made",
                 evr::quest::switches::StageText("friends", sw).c_str(),
                 from);
        return out;
    }
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        S().base = base;
    }
    log::Log("friends stage B on: roster worker started (address from %s, %zu chars)", from, base.size());
    evr_social::Start();
    out.worker = true;
    return out;
}

void SetTokenSource(std::function<std::string()> source) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().token = std::move(source);
}

void SetBaseSource(std::function<std::string()> source) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().baseSource = std::move(source);
}

void OnFrame() { evr_social::Adopt(); }

}  // namespace evr::quest::friends

// ---- runtime/src/social/social.h on the Quest ----
namespace evr_social {

using evr::quest::friends::S;

void Start() {
    if (S().started.exchange(true)) return;
    std::thread(evr::quest::friends::Worker).detach();
}

void Adopt() { S().roster.Adopt(); }

std::shared_ptr<const Roster> Friends() { return S().roster.Get(); }

void Remove(std::uint64_t id) {
    S().roster.Remove(id);
    RefreshSoon();
}

void RefreshSoon() {
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        S().wakeSoon = true;
    }
    S().wake.notify_all();
}

std::string ServiceBase() {
    std::lock_guard<std::mutex> lock(S().mutex);
    return S().base;
}

std::string Token() {
    std::function<std::string()> source;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        source = S().token;
    }
    return source ? source() : std::string();
}

std::uint64_t AccountId() { return 0; }  // the PC reads it from the game's login config; never read on Quest

RpcReply CallRpc(const std::string& id, const std::string& json) {
    RpcReply r;
    const std::string base = ServiceBase();
    const std::string token = Token();
    if (base.empty() || token.empty()) {
        r.error = base.empty() ? "no_address" : "no_token";
        return r;
    }
    const evr::HttpReply reply = evr::Http("POST", base + "/v2/rpc/" + id + "?unwrap", token, json, 64u * 1024u);
    r.status = reply.status;
    r.body = reply.body;
    r.ok = reply.ok && reply.status == 200;
    if (!r.ok) {
        const nlohmann::json e = nlohmann::json::parse(reply.body, nullptr, false);
        if (e.is_object() && e.contains("message") && e["message"].is_string()) r.error = e["message"].get<std::string>();
        if (r.error.empty()) r.error = reply.ok ? "status" : "unreachable";
    }
    return r;
}

RpcReply InviteToParty(const std::string& userId) {
    if (userId.empty()) {
        RpcReply r;
        r.error = "invalid";
        return r;
    }
    nlohmann::json body = nlohmann::json::object();
    body["user_id"] = userId;
    RpcReply r = CallRpc("party/invite", body.dump());
    if (!r.ok)
        evr::quest::log::Log("friends party invite not sent status=%ld error=%s", r.status, r.error.c_str());
    return r;
}

const char* PartyInviteLabel(const RpcReply& r) {  // social_pc.cpp, platform-free
    if (r.ok) return "INVITED";
    if (r.error == "not_in_game") return "NOT IN GAME";
    if (r.error == "not_in_party") return "NO PARTY";
    if (r.error == "target_offline") return "OFFLINE";
    if (r.status == 404) return "INVITES SOON";
    return "TRY AGAIN";
}

}  // namespace evr_social
