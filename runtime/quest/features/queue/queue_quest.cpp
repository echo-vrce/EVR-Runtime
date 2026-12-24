#include "features/queue/queue_quest.h"

#include <dlfcn.h>

#include <atomic>
#include <cstring>

#include "crash/guard.h"
#include "features/earlyquit/earlyquit_core.h"
#include "features/earlyquit/earlyquit_quest.h"
#include "game/switches.h"
#include "hook/hook.h"
#include "log/log.h"
#include "menu/queue_again.h"

namespace evr::quest::queue {
namespace {

struct Pin {
    const char* mangled;
    std::uint32_t vaddr, first;
};
constexpr Pin kPosition = {"_ZNK10NRadEngine8NRadGame11CR15NetGame23MatchmakerQueuePositionEv", 0x128fbe4, 0xf940200a};
constexpr Pin kEstimate = {"_ZNK10NRadEngine8NRadGame11CR15NetGame32MatchmakerQueueEstimatedWaitTimeEv", 0x128fc54, 0xf940200a};
constexpr Pin kAverage = {"_ZNK10NRadEngine8NRadGame11CR15NetGame28MatchmakerAverageElapsedTimeEv", 0x128fcc4, 0xf9402008};
constexpr Pin kPartyInt = {"_ZNK10NRadEngine8NRadGame25CR15NetPartyIntExpressionclERNS1_7SOutputERNS_13SScriptThreadE", 0x232b940, 0xa9be53f5};
constexpr Pin kSwitch = {"_ZN10NRadEngine8NRadGame23CR15NetMatchmakerQueues25SwitchToQueueForMatchTypeENS_9CSymbol64E", 0x123e04c, 0xf81d0ff6};
constexpr std::uint32_t kStateTestAt = 0x1c;       // b.ne, after the word below
constexpr std::uint32_t kStateCompare = 0x71000d1f;  // cmp w8, #3: only in the menu's lobby
constexpr std::uint32_t kStateBranch = 0x54000261, kNop = 0xd503201f;
constexpr std::uint32_t kUrlVaddr = 0x2bad5a5;  // the queue's own copy, passed by CR15NetMatchmakerQueues::Initialize
constexpr char kStartKey[] = "mm|starttime";
constexpr std::size_t kLobby = 0x40, kLobbyStart = 0x8e8, kPartyIntOut = 4;

std::atomic<bool> g_on{false};
std::string g_host;
const char* g_url = nullptr;
int (*g_estimate)(void*) = nullptr;
void* volatile g_average = nullptr;
void* volatile g_partyInt = nullptr;
void* volatile g_switch = nullptr;
std::atomic<void*> g_netGame{nullptr};
std::atomic<bool> g_saidEstimate{false}, g_saidStart{false};
alignas(16) std::uint8_t g_noToken[0x100] = {};

// The bar's "Estimated": the stored average, which nothing sets for our players, else the queue's own estimate.
float DAverage(void* netGame) {
    const float stored = reinterpret_cast<float (*)(void*)>(g_average)(netGame);
    g_netGame = netGame;
    if (stored > 0.0f || netGame == nullptr || g_estimate == nullptr) return stored;
    const int seconds = g_estimate(netGame);
    if (seconds <= 0) return stored;
    if (!g_saidEstimate.exchange(true)) log::Log("queue: the bar shows the queue's estimate (%d s)", seconds);
    return static_cast<float>(seconds);
}

// The bar's timer counts from the party's "mm|starttime"; without one, from the game's own start of the search.
void DPartyInt(const char* key, void* out, void* thread) {
    reinterpret_cast<void (*)(const char*, void*, void*)>(g_partyInt)(key, out, thread);
    static guard::Site site("PartyIntExpression");
    char name[sizeof kStartKey] = {};
    std::int32_t value = 0;
    if (!guard::Read(site, reinterpret_cast<std::uint64_t>(key), name, sizeof name) ||
        std::memcmp(name, kStartKey, sizeof name) != 0 ||
        !guard::Read(site, reinterpret_cast<std::uint64_t>(out) + kPartyIntOut, &value, 4) || value != 0)
        return;
    void* netGame = earlyquit::NetGame();
    if (netGame == nullptr) netGame = g_netGame;
    std::uint64_t lobby = 0;
    std::int64_t start = 0;
    if (netGame == nullptr || !guard::Read(site, reinterpret_cast<std::uint64_t>(netGame) + kLobby, &lobby, 8) || lobby == 0 ||
        !guard::Read(site, lobby + kLobbyStart, &start, 8) || start <= 0 || start >= 0x7fffffff)
        return;
    value = static_cast<std::int32_t>(start);
    std::memcpy(static_cast<std::uint8_t*>(out) + kPartyIntOut, &value, 4);
    if (!g_saidStart.exchange(true)) log::Log("queue: the bar's timer counts from the game's own start time");
}

// A new search: the pop-up with the place in line opens again when the queue is still the last search's (queue_again.h).
void* DSwitch(void* queues, std::uint64_t type) {
    static guard::Site site("SwitchToQueueForMatchType");
    const auto read = [](std::uint64_t at, void* out, std::size_t n) { return guard::Read(site, at, out, n); };
    const evr_queue::Again a = evr_queue::SearchAgain(reinterpret_cast<std::uint64_t>(queues), type, read);
    if (a != evr_queue::Again::No)
        log::Log("queue: the same queue as the last search: %s", a == evr_queue::Again::JoinsAnew ? "joined again" : "its place is said again");
    return reinterpret_cast<void* (*)(void*, std::uint64_t)>(g_switch)(queues, type);
}

bool Hook(void* at, void* detour, void* volatile* original, const char* what) {
    if (at == nullptr) return false;
    const hook::Result r = hook::Install(at, detour, const_cast<void**>(original));
    if (!r.ok) log::Log("queue: hook %s refused: %s", what, r.reason.c_str());
    return r.ok;
}

void* Resolve(void* libr15, std::uint64_t bias, const Pin& p) {
    void* at = libr15 ? dlsym(libr15, p.mangled) : nullptr;
    std::uint32_t w = 0;
    if (at == nullptr || reinterpret_cast<std::uint64_t>(at) != bias + p.vaddr || !guard::TryRead(bias + p.vaddr, &w, 4) ||
        w != p.first)
        return log::Log("queue: pin +0x%x differs: not used", p.vaddr), nullptr;
    return at;
}

}  // namespace

int InstallAt(const Targets& t, const std::string& apiHost) {
    g_host = apiHost;
    g_url = t.url;
    g_estimate = t.estimate;
    int on = t.url != nullptr ? 1 : 0;
    for (std::uint32_t* at : t.stateTests) {
        std::uint32_t w[2] = {};
        if (at == nullptr || !guard::TryRead(reinterpret_cast<std::uint64_t>(at - 1), w, 8) || w[0] != kStateCompare) continue;
        if (w[1] == kNop || (w[1] == kStateBranch && earlyquit::WriteCodeWord(at, kNop))) ++on;
    }
    on += Hook(t.average, reinterpret_cast<void*>(&DAverage), &g_average, "MatchmakerAverageElapsedTime");
    on += Hook(t.partyInt, reinterpret_cast<void*>(&DPartyInt), &g_partyInt, "PartyIntExpression");
    on += Hook(t.switchTo, reinterpret_cast<void*>(&DSwitch), &g_switch, "SwitchToQueueForMatchType");
    g_on = true;
    log::Log("queue: %d of 6 parts on; it asks the config's server", on);
    return on;
}

void Install(void* libr15, std::uint64_t bias, const std::string& root, const std::string& apiHost) {
    const switches::Decision sw = switches::Decide(root, "queue");
    log::Log("queue: stage %s%s", switches::StageText("queue", sw).c_str(), sw.stageB && apiHost.empty() ? "; no server in the config: off" : "");
    if (!sw.stageB || apiHost.empty()) return;
    Targets t;
    t.average = Resolve(libr15, bias, kAverage);
    t.partyInt = Resolve(libr15, bias, kPartyInt);
    t.switchTo = Resolve(libr15, bias, kSwitch);
    const auto word = [&](const Pin& p) {
        auto* at = static_cast<std::uint8_t*>(Resolve(libr15, bias, p));
        return at ? reinterpret_cast<std::uint32_t*>(at + kStateTestAt) : nullptr;
    };
    t.stateTests[0] = word(kEstimate);
    t.stateTests[1] = word(kPosition);
    if (t.stateTests[0]) t.estimate = reinterpret_cast<int (*)(void*)>(bias + kEstimate.vaddr);
    char url[8] = {};
    if (guard::TryRead(bias + kUrlVaddr, url, sizeof url) && std::memcmp(url, "https://", sizeof url) == 0)
        t.url = reinterpret_cast<const char*>(bias + kUrlVaddr);
    InstallAt(t, apiHost);
}

const char* Address(const char* url) {
    if (!g_on || url == nullptr || url != g_url) return nullptr;
    log::Log("queue: the queue's address is the config's server");
    return g_host.c_str();
}

std::uint64_t TokenStandIn() { return g_on ? reinterpret_cast<std::uint64_t>(g_noToken) : 0; }

}  // namespace evr::quest::queue
