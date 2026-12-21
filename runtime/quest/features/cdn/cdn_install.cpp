// The CDN feature's entry point (cdn_quest.h): Install = observers (stage A) + Start (stage B, off by default).
#include <chrono>
#include <thread>

#include "cdn_pinned_keys.h"  // generated from keys/cdn_pinned.txt (README.md, the integrator's lines): kCdnPinnedText
#include "features/cdn/cdn_quest.h"
#include "platform/platform.h"

namespace evr::quest::cdn {
namespace {

using evr::Log;
using evr::LogLevel;

constexpr auto kRefresh = std::chrono::minutes(10);  // cdn_pc.cpp kRefreshMs
constexpr auto kRetry = std::chrono::minutes(1);     // cdn_pc.cpp kRetryMs

void Worker(Client* c) {
    for (;;) std::this_thread::sleep_for(c->Refresh() ? kRefresh : kRetry);
}

}  // namespace

void Start(const std::string& root) {
    // Three switches (lane Q2): evr-on-cdn, a cdn_base, and the registry serving (evr-on-resources).
    std::string base, why;
    if (!ReadAllSwitches(root, &base, &why)) {
        Log(LogLevel::Info, "[EVR.CDN] off: %s; nothing registered, no request sent", why.c_str());
        return;
    }
    std::vector<evr_cdn::PinnedKey> keys = evr_cdn::ParsePinned(kCdnPinnedText);
    if (keys.empty()) {
        Log(LogLevel::Info, "[EVR.CDN] off: no CDN key pinned in this build");
        return;
    }
    if (evr::DataDir().empty()) {  // a relative cache path would land in the process's working folder
        Log(LogLevel::Warning, "[EVR.CDN] off: the data folder is not set (evr::SetDataDir); no request sent");
        return;
    }
    Settings s;
    s.dir = evr::DataDir() + "/cdn";
    s.base = base;
    s.keys = std::move(keys);
    // The Bearer: PC uses evr_social::Token() (POST <apiservice_host>/evr/runtime/token with the game config's login,
    // social_pc.cpp:298-321). Quest has no token source yet (that sign-in changes what the game sends: RULES-STAGE3
    // limit 12), so the index is asked for without one; Atlas then answers 401 and only the static index route works.
    s.token = nullptr;
    s.hand_over = true;  // every verified file to the resources registry (cdn_quest.h)
    s.root = root;       // the local-file rule: res-<type>-<name>.bin there wins
    evr::MakeDirs(s.dir + "/files");
    Log(LogLevel::Info, "[EVR.CDN] on: base %s, %zu pinned keys, cache %s", base.c_str(), s.keys.size(), s.dir.c_str());
    auto* c = new Client(std::move(s));  // lives for the process, as the PC worker's state does
    c->Boot();
    std::thread(Worker, c).detach();
}

void Install(const std::string& root, void* libr15, std::uint64_t bias) {
    InstallObservers(root, libr15, bias);
    Start(root);
}

}  // namespace evr::quest::cdn
