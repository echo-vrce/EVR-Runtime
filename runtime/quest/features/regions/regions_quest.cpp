// SERVER REGION from Atlas on Quest (regions_quest.h). Port of runtime/src/menu/regions_pc.cpp (0.10.4): the worker,
// CodeForLabel / ChosenGuild; the table is edited as the game loads it (a resources transform), not found in the heap.
#include "features/regions/regions_quest.h"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include "evr/resources.h"
#include "features/regions/regions_logic.h"
#include "features/regions/regions_pins.h"
#include "log/log.h"
#include "game/switches.h"
#include "platform/platform.h"

namespace evr::quest::regions {
namespace {

using evr::quest::log::Log;
using ull = unsigned long long;
namespace iv = evr::quest::invite;
namespace gr = evr_guild_row;

constexpr const char* kOffFile = "evr-off-regions";
constexpr const char* kAddressFile = "evr-invite-service";  // the same Atlas service as features/invite

struct State {
    std::mutex mutex;
    int stage = 0;
    std::string base;
    iv::HttpFn http;
    std::function<std::string()> token;
    std::function<std::string()> tokenNow;  // never waits: what the game's threads ask
    std::function<std::string()> baseSource;  // features/social ServiceBase (lane B14), when kAddressFile is absent
    const char* addressFrom = "none";         // a name only: kAddressFile or "social"
    Live live;                                   // Atlas's last answer (empty labels = none yet)
    std::vector<gr::Guild> guilds;               // main first (guild_row.h ParseGuilds)
    std::map<std::string, std::string> codes;    // squashed label as written -> code
    std::vector<std::unique_ptr<std::vector<std::uint8_t>>> served;  // tables handed to the game: kept alive
    std::vector<std::string> written;            // the labels of the last served table (CodeForShownRegion)
    std::atomic<bool> wake{false};               // the GUILD row's pick changed: next round now
    std::atomic<int> requests{0};
    std::atomic<long> refused{0};  // the status of the last answer without a list
    std::atomic<int> logged{0};  // bits: 1 seen ok, 2 seen refused, 4 served, 8 none yet, 16 no-send, 32 not stock
    std::atomic<bool> registered{false};
};
State& S() {  // never destroyed: the worker is detached
    static State* s = new State;
    return *s;
}
bool Once(int bit) { return (S().logged.fetch_or(bit) & bit) == 0; }

iv::Rpc Call(const char* id, const std::string& json) {
    std::string base, token;
    iv::HttpFn http;
    std::function<std::string()> source;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        if (S().stage < 2) return iv::Rpc{false, 0, "", "stage_a", false};
        base = S().base;
        http = S().http;
        source = S().token;
    }
    if (source) token = source();
    const iv::Rpc r = iv::CallRpc(base, token, id, json, http);
    if (r.sent)
        ++S().requests;
    else if (Once(16))
        Log("regions: no request sent (%s); this is logged once", r.error.c_str());
    return r;
}

// The resources transform on the wizard's language table: stage A looks, stage B serves Atlas's labels.
bool EditWizard(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
    const auto* t = static_cast<const std::uint8_t*>(original);
    const evr_regions::Layout l = evr_regions::Parse(t, size);
    const std::size_t slots = l.ok ? evr_regions::StockSlots(t, l).size() : 0;
    if (!l.ok || l.size != size || slots != evr_regions::kRegionCount) {
        if (Once(2))
            Log("regions: wizard table NOT accepted (bytes=%llu layout=%s stock slots=%zu): left as it is", (ull)size,
                l.ok ? "ok" : "other", slots);
        return false;
    }
    std::lock_guard<std::mutex> lock(S().mutex);
    if (S().stage < 2) {
        if (Once(1)) Log("regions: wizard table accepted (bytes=%llu, 11 stock slots); stage A: not served", (ull)size);
        return false;
    }
    if (S().live.labels.empty()) {
        if (Once(8)) Log("regions: wizard table loaded before Atlas answered: stock labels this time");
        return false;
    }
    auto next = std::make_unique<std::vector<std::uint8_t>>();
    std::vector<std::string> written;
    std::map<std::string, std::string> codes;
    if (!EditTable(t, size, S().live, next.get(), &written, &codes)) {
        if (Once(32)) Log("regions: the wizard table could not be edited: left as it is");
        return false;
    }
    S().codes = std::move(codes);
    S().written = written;
    *out = next->data();
    *outSize = next->size();
    S().served.push_back(std::move(next));
    Log("regions: server region picker served: %zu labels (Atlas regions + AUTO), bytes=%llu", written.size(), (ull)size);
    return true;
}

void Worker() {
    for (;;) {
        const bool ok = RefreshOnce();
        // regions_pc.cpp Rest: 30 s / 5 s, or less when the GUILD row's pick changes.
        for (int s = 0; s < (ok ? kRefreshSeconds : kRetrySeconds) && !S().wake.exchange(false); ++s)
            std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

// The off / stage line names every missing piece of stage B (lane B11: the token was not named).
std::string Missing(bool stageB, const std::string& address, bool token) {
    std::string m;
    if (!stageB) m += "switch evr-on-regions";
    if (address.empty()) m += std::string(m.empty() ? "" : ", ") + "address (" + kAddressFile + " or social)";
    if (!token) m += std::string(m.empty() ? "" : ", ") + "token (features/social)";
    return m;
}

}  // namespace

int InstallWith(const std::string& root, iv::HttpFn http, bool startWorker) {
    if (access((root + "/" + kOffFile).c_str(), F_OK) == 0) {
        Log("regions: off by file (%s)", kOffFile);
        return 0;
    }
    const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "regions");  // default B (game/switches.h)
    const bool stageB = sw.stageB;
    // As on PC (regions_pc.cpp calls evr_social::CallRpc = the social base): features/social's base, unless the
    // override file kAddressFile exists (lane B14). Read, not used in stage A.
    const bool ownFile = access((root + "/" + kAddressFile).c_str(), F_OK) == 0;
    std::function<std::string()> source, social;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        source = S().token;
        social = S().baseSource;
    }
    const std::string address = ownFile ? iv::ParseServiceAddress(evr::ReadFile(root + "/" + kAddressFile))
                                        : (social ? social() : std::string());
    S().addressFrom = ownFile ? kAddressFile : "social";
    const bool token = source && !source().empty();
    const std::string missing = Missing(stageB, address, token);
    if (!missing.empty())
        Log("regions: %s: nothing is sent and the GUILD row only looks; missing: %s", stageB ? "stage B" : "stage A",
            missing.c_str());
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        S().stage = stageB ? 2 : 1;
        S().base = stageB ? address : std::string();
        S().http = std::move(http);
    }
    if (!S().registered.exchange(true) &&
        !evr::RegisterResourceTransform(kTableType, kWizardTable, &EditWizard, nullptr, "server region labels"))
        Log("regions: transform not registered");
    Log("regions: ready, stage %s, address %s (from %s), token %s; transform for the wizard table 0x%016llx (type 0x%016llx)",
        evr::quest::switches::StageText("regions", sw).c_str(), address.empty() ? "none" : "set",
        S().addressFrom,
        token ? "present" : "none", (ull)kWizardTable, (ull)kTableType);
    if (stageB && !address.empty() && startWorker) std::thread(Worker).detach();
    return stageB ? 2 : 1;
}

int Install(const std::string& root) {
    return InstallWith(
        root,
        [](const char* m, const std::string& u, const std::string& b, const std::string& p, std::size_t mx) {
            return evr::Http(m, u, b, p, mx);
        },
        true);
}

void SetTokenSource(std::function<std::string()> source) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().token = std::move(source);
}

void SetTokenNow(std::function<std::string()> source) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().tokenNow = std::move(source);
}

void SetBaseSource(std::function<std::string()> source) {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().baseSource = std::move(source);
}

bool RefreshOnce() {
    const iv::Rpc g = Call("invite/guilds", "{}");
    if (g.ok) {
        std::vector<gr::Guild> guilds = gr::ParseGuilds(g.body);
        if (!guilds.empty()) {  // keeps the last list when Atlas does not answer (regions_pc.cpp AskGuilds)
            std::lock_guard<std::mutex> lock(S().mutex);
            S().guilds = std::move(guilds);
        }
    }
    const iv::Rpc r = Call("invite/regions", RegionsRequest(ChosenGuild()));
    Live live;
    if (!r.ok || !ReadRegions(r.body, &live)) {
        if (r.sent && S().refused.exchange(r.status) != r.status)  // each new status once: the picker keeps what it had
            Log("regions: Atlas gave no region list: status=%ld %s", static_cast<long>(r.status), r.error.c_str());
        return false;
    }
    S().refused = 0;
    std::size_t guilds;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        const bool changed = live.labels != S().live.labels;
        S().live = std::move(live);
        guilds = S().guilds.size();
        if (!changed) return true;
    }
    Log("regions: Atlas answered: %zu region labels (incl. AUTO), %zu guilds", S().live.labels.size(), guilds);
    return true;
}

std::string CodeForLabel(const std::string& label) {
    std::lock_guard<std::mutex> lock(S().mutex);
    const auto it = S().codes.find(Squash(label));
    return it == S().codes.end() ? std::string() : it->second;
}

int StageNow() {
    std::lock_guard<std::mutex> lock(S().mutex);
    return S().stage;
}
bool RowArmed() {
    std::function<std::string()> source;
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        if (S().stage < 2 || S().base.empty()) return false;
        source = S().tokenNow ? S().tokenNow : S().token;
    }
    return source && !source().empty();
}
std::vector<gr::Guild> GuildsNow() {
    std::lock_guard<std::mutex> lock(S().mutex);
    return S().guilds;
}
std::vector<std::string> WrittenNow() {
    std::lock_guard<std::mutex> lock(S().mutex);
    return S().written;
}
void WakeWorker() { S().wake.store(true); }

int RequestsForTest() { return S().requests.load(); }
std::vector<gr::Guild> GuildsForTest() {
    std::lock_guard<std::mutex> lock(S().mutex);
    return S().guilds;
}
std::vector<std::string> LabelsForTest() {
    std::lock_guard<std::mutex> lock(S().mutex);
    return S().live.labels;
}
void ResetForTests() {
    std::lock_guard<std::mutex> lock(S().mutex);
    S().stage = 0;
    S().base.clear();
    S().token = nullptr;
    S().tokenNow = nullptr;
    S().baseSource = nullptr;
    S().addressFrom = "none";
    S().live = Live{};
    S().guilds.clear();
    S().codes.clear();
    S().written.clear();
    S().wake = false;
    S().requests = 0;
    S().refused = 0;
    S().logged = 0;
}

}  // namespace evr::quest::regions
