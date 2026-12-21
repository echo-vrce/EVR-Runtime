// The invite / join-code feature on Quest: the gate, the RPC workers, the join on the game-loop thread.
// Logic: invite_logic.cpp. The PC's OnMetric / Create / Regenerate / Resolve / JoinNow, minus what waits (README).
#include "features/invite/invite_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

#include "features/invite/invite_pins.h"
#include "log/log.h"
#include "game/switches.h"
#include "platform/platform.h"

namespace evr::quest::invite {
namespace {

using ull = unsigned long long;
namespace P = evr::quest::invite::pins;

constexpr const char* kSwitchFile = "evr-on-invite";
constexpr const char* kAddressFile = "evr-invite-service";

struct State {
    std::mutex mutex;
    bool stageB = false;
    std::string base;
    HttpFn http;
    std::function<std::string()> token;
    void* begin = nullptr;
    uint8_t nil[16] = {};
    bool joinReady = false;
    evr_invite::Result last;
    std::string lastRegion, lastExpires, lastGuild;
    std::function<std::string()> baseSource;  // features/social ServiceBase (lane B14), when kAddressFile is absent
    std::function<std::string(const std::string&)> codeForLabel;  // features/regions CodeForLabel (0.10.4)
    std::function<std::string()> chosenGuild;                     // features/regions ChosenGuild (0.10.4)
    std::function<void()> created;                                // features/regions NoteCreated (0.10.6)
    std::string pendingJoin;  // a lobby id for the next frame; "" = none
    std::atomic<uint64_t> lines{0};
    std::atomic<int> requests{0};
    std::atomic<int> busy{0};
    std::atomic<bool> toldNoSend{false};
};
State& S() {  // never destroyed: a detached worker may outlive static destruction
    static State* s = new State;
    return *s;
}

bool SafeRead(uint64_t address, void* out, size_t n) {
    if (address == 0) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(address), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

Rpc Call(const std::string& id, const std::string& json) {
    std::string base, token;
    HttpFn http;
    std::function<std::string()> source;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        base = S().base;
        http = S().http;
        source = S().token;
    }
    if (source) token = source();
    const Rpc r = CallRpc(base, token, id, json, http);
    if (r.sent) {
        ++S().requests;
    } else if (!S().toldNoSend.exchange(true)) {
        log::Log("invite stage B: no request sent (%s); this is logged once", r.error.c_str());
    }
    return r;
}

void Store(const evr_invite::Result& r) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().last = r;
}

void QueueJoin(const std::string& lobby) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().pendingJoin = lobby;
}

// 0.10.4 (invite_pc.cpp RegionCode/Create): a label the regions feature wrote is its code; else the invite/regions
// match as before, now for the picked guild; the create goes to that guild (group_id, "" = main).
void Create(std::string region, std::string expires, std::string guild) {
    std::function<std::string(const std::string&)> ours;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        S().lastRegion = region;
        S().lastExpires = expires;
        S().lastGuild = guild;
        ours = S().codeForLabel;
    }
    const long long seconds = ExpirySeconds(expires);
    std::string code = "default";
    const std::string known = (ours && RegionNeedsLookup(region)) ? ours(region) : std::string();
    if (!known.empty()) {
        code = known;
    } else if (RegionNeedsLookup(region)) {
        const Rpc rr = Call("invite/regions", RegionsBody(guild));
        code = RegionCode(region, rr.ok, rr.body);
    }
    const Rpc r = Call("invite/create", CreateBody(code, seconds, guild));
    const evr_invite::Result out = ReadCreate(r.ok, r.body, r.error);
    Store(out);
    std::function<void()> created;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        created = S().created;
    }
    if (created) created();  // 0.10.6: the share page opens for a refused create too
    log::Log("invite create guild=%s region=%s (%s) expires_s=%lld -> %s code_len=%zu lobby_len=%zu status=%ld",
             guild.empty() ? "main" : "picked", code.c_str(), known.empty() ? "matched" : "regions feature", seconds,
             out.ok ? "ok" : out.error.c_str(), out.code.size(), out.matchId.size(), r.status);
}

std::string PickedGuild() {
    std::function<std::string()> source;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        source = S().chosenGuild;
    }
    return source ? source() : std::string();
}

void Regenerate() {
    const evr_invite::Result last = evr_invite::Last();
    std::string region, expires, guild;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        region = S().lastRegion;
        expires = S().lastExpires;
        guild = S().lastGuild;
    }
    if (last.kind == evr_invite::Kind::Create && last.ok) {
        const Rpc r = Call("invite/revoke", nlohmann::json{{"code", last.code}}.dump());
        log::Log("invite revoke code_len=%zu -> %s status=%ld", last.code.size(), r.ok ? "ok" : r.error.c_str(), r.status);
    }
    Create(region, expires, guild);
}

void Resolve(std::string code) {
    const Rpc r = Call("invite/resolve", nlohmann::json{{"code", code}}.dump());
    const evr_invite::Result out = ReadResolve(code, r.ok, r.body, r.error);
    Store(out);
    if (out.ok) QueueJoin(out.matchId);
    log::Log("invite join code_len=%zu -> %s lobby_len=%zu status=%ld", code.size(), out.ok ? "ok" : out.error.c_str(),
             out.matchId.size(), r.status);
}

template <class F, class... A>
void Spawn(F f, A... a) {
    ++S().busy;
    std::thread([f, a...] {
        f(a...);
        --S().busy;
    }).detach();
}

}  // namespace

InstallResult InstallAt(const Targets& t, bool stageB, const std::string& address, HttpFn http) {
    InstallResult out;
    std::lock_guard<std::mutex> lock(S().mutex);
    S().stageB = out.stageB = stageB;
    S().base = stageB ? address : "";
    S().http = std::move(http);
    out.address = !S().base.empty();
    S().begin = t.begin;
    S().joinReady = out.joinReady = t.begin != nullptr && t.nil != nullptr && SafeRead(reinterpret_cast<uint64_t>(t.nil), S().nil, 16);
    log::Log("invite installed stage=%s address=%s join=%s", stageB ? "B" : "A", out.address ? "set" : "none",
             out.joinReady ? "ready" : "unavailable");
    return out;
}

InstallResult Install(void* libr15, uint64_t bias, const std::string& root) {
    Targets t;
    void* begin = libr15 ? dlsym(libr15, P::kBeginMangled) : nullptr;
    void* routeFn = libr15 ? dlsym(libr15, P::kRouteMangled) : nullptr;
    uint32_t w = 0;
    bool ok = begin && reinterpret_cast<uint64_t>(begin) == bias + P::kBeginVaddr && SafeRead(bias + P::kBeginVaddr, &w, 4) &&
              w == P::kBeginFirst && routeFn && reinterpret_cast<uint64_t>(routeFn) == bias + P::kRouteVaddr;
    int words = 0;
    for (const P::Word& rw : P::kRouteWords) words += (SafeRead(bias + rw.vaddr, &w, 4) && w == rw.value) ? 1 : 0;
    const int nWords = static_cast<int>(sizeof P::kRouteWords / sizeof P::kRouteWords[0]);
    ok = ok && words == nWords;
    uint64_t nilAt = 0;
    if (ok && SafeRead(bias + P::kNilUuidSlotVaddr, &nilAt, 8) && nilAt != 0) {
        t.begin = begin;
        t.nil = reinterpret_cast<const uint8_t*>(nilAt);
    }
    log::Log("invite check BeginMultiplayer %s, routing words %d/%d, empty SUuid %s", begin ? "found" : "NOT FOUND", words,
             nWords, t.nil ? "found" : "not found");
    const bool stageB = evr::quest::switches::Decide(root, "invite").stageB;  // default A (game/switches.h)
    std::string address;
    if (!stageB) {
        log::Log("invite stage B off (no %s): MetricLog lengths only, no request", kSwitchFile);
    } else {
        const char* from = "";
        address = StageBAddress(root, &from);
        if (address.empty())
            log::Log("invite stage B: no valid address (from %s): no request will be made", from);
        else
            log::Log("invite stage B: address from %s", from);
    }
    HttpFn http = [](const char* m, const std::string& u, const std::string& b, const std::string& p, std::size_t mx) {
        return evr::Http(m, u, b, p, mx);
    };
    return InstallAt(t, stageB, address, std::move(http));
}

void SetTokenSource(std::function<std::string()> source) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().token = std::move(source);
}

void SetBaseSource(std::function<std::string()> source) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().baseSource = std::move(source);
}

// As on PC (invite_pc.cpp calls evr_social::CallRpc = the social base): features/social's base, unless the override
// file kAddressFile exists (lane B14).
std::string StageBAddress(const std::string& root, const char** from) {
    const bool ownFile = FileExists(root + "/" + kAddressFile);
    std::function<std::string()> social;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        social = S().baseSource;
    }
    if (from) *from = ownFile ? kAddressFile : "social";
    return ownFile ? ParseServiceAddress(evr::ReadFile(root + "/" + kAddressFile)) : (social ? social() : std::string());
}

void SetRegionSource(std::function<std::string(const std::string&)> codeForLabel,
                     std::function<std::string()> chosenGuild) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().codeForLabel = std::move(codeForLabel);
    S().chosenGuild = std::move(chosenGuild);
}

void SetCreatedSink(std::function<void()> sink) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().created = std::move(sink);
}

void OnMetricLog(uint64_t line, uint64_t length) {
    State& s = S();
    const uint64_t n = ++s.lines;
    bool stageB;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        stageB = s.stageB;
    }
    if (!stageB) {
        if (n <= 16) log::Log("invite metric #%llu len=%llu", static_cast<ull>(n), static_cast<ull>(length));
        return;
    }
    if (line == 0 || length == 0 || length > kMaxLine) return;
    std::string text(static_cast<std::size_t>(length), '\0');
    if (!SafeRead(line, &text[0], text.size())) return;
    if (text.find("deep_linking") == std::string::npos) return;
    const Click c = ParseClick(text);
    log::Log("invite wizard click %s", ClickName(c.kind));
    switch (c.kind) {
        case Click::kCreate:
            Spawn(Create, c.region, c.expires, PickedGuild());
            break;
        case Click::kJoinCreated: {
            const evr_invite::Result last = evr_invite::Last();
            if (last.kind == evr_invite::Kind::Create && last.ok) QueueJoin(last.matchId);
            else log::Log("invite join click but no invite was created (%s)", last.error.c_str());
            break;
        }
        case Click::kRegenerate:
            Spawn(Regenerate);
            break;
        case Click::kJoinCode:
            Spawn(Resolve, c.code);
            break;
        case Click::kJoinNoCode:
            log::Log("invite join click without a code");
            break;
        case Click::kNone:
            break;
    }
}

void OnFrame(void* cr15Game) {
    State& s = S();
    std::string lobby;
    void* begin;
    uint8_t nil[16];
    bool ready;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.pendingJoin.empty()) return;
        lobby.swap(s.pendingJoin);
        begin = s.begin;
        ready = s.joinReady && s.stageB;
        std::memcpy(nil, s.nil, 16);
    }
    uint8_t guid[16];
    if (!ParseGuid(lobby, guid)) return log::Log("invite join not started: the lobby id is not a uuid (len=%zu)", lobby.size());
    if (!ready || cr15Game == nullptr) return log::Log("invite join not started: %s", cr15Game ? "join unavailable" : "no game object");
    uint8_t probe[route::kEnd - route::kUserFlags];
    auto* game = static_cast<uint8_t*>(cr15Game);
    if (!SafeRead(reinterpret_cast<uint64_t>(game + route::kUserFlags), probe, sizeof probe))
        return log::Log("invite join not started: game object unreadable");
    const Stage st = StageLobby(game, nil, guid);
    if (st != Stage::kStaged) return log::Log("invite join not started: %s", StageName(st));
    log::Log("invite joining: lobby id staged, CR15Game::BeginMultiplayer()");
    reinterpret_cast<void (*)(void*)>(begin)(game);
}

int RequestsForTest() { return S().requests.load(); }

void WaitIdleForTest() {
    for (int i = 0; i < 1000 && S().busy.load() > 0; ++i) usleep(5000);
}

}  // namespace evr::quest::invite

namespace evr_invite {
Result Last() {
    std::lock_guard<std::mutex> lock(evr::quest::invite::S().mutex);
    return evr::quest::invite::S().last;
}
}  // namespace evr_invite
