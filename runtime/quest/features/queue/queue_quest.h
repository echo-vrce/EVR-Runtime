// The matchmaker queue and the FIND MATCH bar's times on Quest (PC: runtime/src/menu/queue_pc.cpp). README.md.
// On by default; off with `evr-off-queue`.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::queue {

/// `apiHost`: the config's apiservice_host ("" = off: the queue has nobody to ask).
void Install(void* libr15, std::uint64_t bias, const std::string& root, const std::string& apiHost);

/// game.cpp DCreateConnection: our server when `url` is the queue's own address (it was Oculus'), else null.
const char* Address(const char* url);
/// game.cpp DGetGlobal, when the token global is missing: an empty token, as on PC (its three readers, the queue's
/// Join, Heartbeat and Leave, do not check for null). 0 when off.
std::uint64_t TokenStandIn();

struct Targets {
    void* average = nullptr;            // float CR15NetGame::MatchmakerAverageElapsedTime()
    int (*estimate)(void*) = nullptr;   // CR15NetGame::MatchmakerQueueEstimatedWaitTime()
    void* partyInt = nullptr;           // CR15NetPartyIntExpression::operator()(out, thread)
    std::uint32_t* stateTests[2] = {};  // the `b.ne` after `cmp w8, #3` in the estimate and the position getter
    const char* url = nullptr;
    void* switchTo = nullptr;  // CR15NetMatchmakerQueues::SwitchToQueueForMatchType(CSymbol64)
};
int InstallAt(const Targets& t, const std::string& apiHost);  // tests; how many of the 6 parts are on

}  // namespace evr::quest::queue
