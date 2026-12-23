// The invite / join-code feature on Quest: the gate, the RPC workers, the join on the game-loop thread.
// Logic: invite_logic.cpp. The PC's OnMetric / Create / Regenerate / Resolve / JoinNow, minus what waits (README).
#include "features/invite/invite_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <optional>
#include <thread>

#include <nlohmann/json.hpp>

#include "evr/actors.h"
#include "evr/events.h"
#include "evr/symbol.h"
#include "evr/ui_text.h"
#include "features/actors/actors_quest.h"
#include "features/invite/invite_pins.h"
#include "log/log.h"
#include "game/switches.h"
#include "menu/invite_texts.h"
#include "menu/match_type.h"
#include "platform/platform.h"

namespace evr::quest::invite {
namespace {

using ull = unsigned long long;
namespace P = evr::quest::invite::pins;

// The menu's PLAY (invite_pc.cpp SendPlay): the home page gets evt_card_clicked with PLAY's page element as key; it shows
// the connecting page and asks the game to begin multiplayer, which takes a staged lobby id before it searches. Both ids
// READ in the Quest's own menu level (mnu_master_lowspec: CR15UIPage2CR, CR15UIPage2ElementCR, CScriptCR).
constexpr uint64_t kHomePage = 0x05ce113632359ce3ULL, kPlayElement = 0x35ec861316abbb34ULL;
constexpr uint64_t kCardClicked = evr::Symbol64("evt_card_clicked"), kCloseLink = evr::Symbol64("evt_close_link_clicked");
constexpr int kPlayFrames = 90;                                // then the direct begin
constexpr int kAfterCreate = 30, kAfterClose = 90, kEvery = 10;  // frames in which the pages' texts are written again

constexpr const char* kSwitchFile = "evr-off-invite";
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
    Click lastCreate;  // for REGENERATE
    std::string lastGuild;
    std::function<std::string()> baseSource;  // features/social ServiceBase (lane B14), when kAddressFile is absent
    std::function<std::string(const std::string&)> codeForLabel;  // features/regions CodeForLabel (0.10.4)
    std::function<std::string()> chosenGuild;                     // features/regions ChosenGuild (0.10.4)
    std::function<void()> created;                                // features/regions NoteCreated (0.10.6)
    std::string pendingJoin;  // a lobby id for the next frame; "" = none
    std::atomic<uint64_t> lines{0};
    std::atomic<int> requests{0};
    std::atomic<int> busy{0};
    std::atomic<bool> toldNoSend{false};
    std::atomic<int> repostFrames{0};
    int playFrames = 0;       // game loop only
    uint8_t staged[16] = {};  // game loop only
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

// "2026-11-17T21:31:36Z" -> "11-17 22:31" in the headset's time zone; "" when it does not read.
std::string LocalExpiry(const std::string& iso) {
    tm utc{}, local{};
    if (std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &utc.tm_year, &utc.tm_mon, &utc.tm_mday, &utc.tm_hour, &utc.tm_min,
                    &utc.tm_sec) != 6)
        return "";
    utc.tm_year -= 1900;
    utc.tm_mon -= 1;
    const time_t t = timegm(&utc);
    if (t == -1 || localtime_r(&t, &local) == nullptr) return "";
    char out[32];
    std::snprintf(out, sizeof out, "%02d-%02d %02d:%02d", local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
    return out;
}

// invite_pc.cpp ShowCode: the page asks for the code before Atlas has answered, so it is written when it arrives.
void ShowCreated(const evr_invite::Result& r) {
    for (const evr_invite::PageText& t : evr_invite::CreateTexts(r, LocalExpiry(r.expiresAt), false))
        evr::PostUiText(t.actor, t.item, t.text);
}

// 0.10.4 (invite_pc.cpp RegionCode/Create): a label the regions feature wrote is its code; else the invite/regions
// match as before, now for the picked guild; the create goes to that guild (group_id, "" = main).
void Create(Click want, std::string guild) {
    const std::string& region = want.region;
    std::function<std::string(const std::string&)> ours;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        S().lastCreate = want;
        S().lastGuild = guild;
        ours = S().codeForLabel;
    }
    const std::optional<evr_invite::MatchType> type = evr_invite::ReadMatchType(want.gameType);
    const long long seconds = ExpirySeconds(want.expires);
    std::string code = "default";
    const std::string known = (ours && RegionNeedsLookup(region)) ? ours(region) : std::string();
    if (!known.empty()) {
        code = known;
    } else if (type && RegionNeedsLookup(region)) {
        const Rpc rr = Call("invite/regions", RegionsBody(guild, type->experience));
        code = RegionCode(region, rr.ok, rr.body);
    }
    Rpc r;
    if (type) r = Call("invite/create", evr_invite::CreateBody(*type, code, seconds, guild));
    else r.error = evr_invite::kUnknownType;
    const evr_invite::Result out = ReadCreate(r.ok, r.body, r.error);
    Store(out);
    std::function<void()> created;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        created = S().created;
    }
    ShowCreated(out);
    S().repostFrames = kAfterCreate;
    if (created) created();  // 0.10.6: the share page opens for a refused create too
    log::Log("invite create type=%s%s%s%s%s guild=%s region=%s (%s) expires_s=%lld -> %s code_len=%zu lobby_len=%zu status=%ld",
             type ? type->experience.c_str() : "unreadable", type && !type->map.empty() ? "/" : "",
             type ? type->map.c_str() : "", type && !type->ai.empty() ? "/ai-" : "", type ? type->ai.c_str() : "",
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
    Click want;
    std::string guild;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        want = S().lastCreate;
        guild = S().lastGuild;
    }
    if (last.kind == evr_invite::Kind::Create && last.ok) {
        const Rpc r = Call("invite/revoke", nlohmann::json{{"code", last.code}}.dump());
        log::Log("invite revoke code_len=%zu -> %s status=%ld", last.code.size(), r.ok ? "ok" : r.error.c_str(), r.status);
    }
    Create(want, guild);
}

void Resolve(std::string code) {
    const Rpc r = Call("invite/resolve", nlohmann::json{{"code", code}}.dump());
    const evr_invite::Result out = ReadResolve(code, r.ok, r.body, r.error);
    Store(out);
    if (out.ok) QueueJoin(out.matchId);
    log::Log("invite join code_len=%zu -> %s mode=%s level=%s lobby_len=%zu status=%ld", code.size(),
             out.ok ? "ok" : out.error.c_str(), out.mode.c_str(), out.level.c_str(), out.matchId.size(), r.status);
}

template <class F, class... A>
void Spawn(F f, A... a) {
    ++S().busy;
    std::thread([f, a...] {
        f(a...);
        --S().busy;
    }).detach();
}

bool SendPlay() {
    const uint64_t space = actors::FindSpace(kHomePage);  // a loaded one, asked now
    const int index = space != 0 ? evr::ActorIndex(space, kHomePage) : -1;
    uint64_t id = 0;
    if (index < 0 || !SafeRead(space + actors::kSpaceId, &id, 8)) return false;
    const uint64_t event[5] = {kCardClicked, id, evr::SenderWord(static_cast<uint16_t>(index)),
                               kPlayElement, ~0ull};
    static_assert(sizeof event == evr::event_layout::kEventBytes);
    return evr::SendComponentEvent(space, event);
}

// After PLAY: the game took the stage (joined), or it did not and we begin directly.
void CheckStage(uint8_t* game, void* begin) {
    State& s = S();
    if (s.playFrames <= 0 || --s.playFrames > 0) return;
    uint8_t now[16];
    if (game == nullptr || begin == nullptr || !SafeRead(reinterpret_cast<uint64_t>(game + route::kLobbyId), now, 16)) return;
    if (std::memcmp(now, s.staged, 16) != 0) return log::Log("invite join: the menu's PLAY took the staged lobby");
    log::Log("invite join: the staged lobby is still there after PLAY; CR15Game::BeginMultiplayer()");
    reinterpret_cast<void (*)(void*)>(begin)(game);
}

// After CLOSE on the share page the summary comes back with its stock texts: the code is written again for a while.
void OnEvent(uint64_t, uint64_t event) {
    if (*reinterpret_cast<const uint64_t*>(event) == kCloseLink) S().repostFrames = kAfterClose;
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
    const bool stageB = evr::quest::switches::Decide(root, "invite").stageB;  // default B (game/switches.h)
    std::string address;
    if (!stageB) {
        log::Log("invite stage B off (%s or evr-look-invite): MetricLog lengths only, no request", kSwitchFile);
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
    if (stageB) evr::OnComponentEvent(&OnEvent);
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
            Spawn(Create, c, PickedGuild());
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
    if (int left = s.repostFrames.load(); left > 0) {
        s.repostFrames.compare_exchange_strong(left, left - 1);  // a new window set meanwhile stays
        if (left % kEvery == 0) ShowCreated(evr_invite::Last());
    }
    std::string lobby;
    void* begin;
    uint8_t nil[16];
    bool ready;
    if (s.playFrames > 0) {
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            begin = s.begin;
        }
        CheckStage(static_cast<uint8_t*>(cr15Game), begin);
    }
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
    std::memcpy(s.staged, guid, 16);
    if (SendPlay()) {
        s.playFrames = kPlayFrames;
        return log::Log("invite joining: lobby id staged, through the menu's PLAY");
    }
    log::Log("invite joining: lobby id staged, no home page: CR15Game::BeginMultiplayer()");
    reinterpret_cast<void (*)(void*)>(begin)(game);
}

const char* FilterText(uint64_t item, const char* text) {
    if (item != evr_invite::kCodeItem || text == nullptr || std::strcmp(text, "<notset>") != 0) return nullptr;
    static thread_local std::string code;
    const evr_invite::Result last = evr_invite::Last();
    if (last.kind != evr_invite::Kind::Create || !last.ok) return nullptr;
    code = last.code;
    return code.c_str();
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
