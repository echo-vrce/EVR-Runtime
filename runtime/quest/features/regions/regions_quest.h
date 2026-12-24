// CREATE GAME wizard: SERVER REGION lists Atlas's live regions, on Quest (port of runtime/src/menu/regions_pc.cpp and
// regions.h, EVR-Runtime 0.10.4). Lane U2, 2026-12-20.
//
// Stage A (default): a resources-registry transform on the wizard's language table (regions_pins.h) only looks: on
//   each load it logs once whether region_labels.h accepts the table (layout, 11 stock slots). Nothing is sent and
//   nothing is served.
// Stage B (file `evr-on-regions` in the EVR folder): a worker asks Atlas invite/guilds and invite/regions (30 s after
//   an answer, 5 s after none) and the transform serves the table with Atlas's labels when the game loads it. It SENDS,
//   so it needs, besides the switch, the address (first line of `evr-invite-service`, the same Atlas service as
//   features/invite) AND a token (SetTokenSource); with either missing nothing is sent and that is logged once.
//   The registry calls transforms only at its level 2 (`evr-on-resources`).
// `evr-off-regions`: nothing at all.
// Differences from the PC, on purpose: the PC finds the loaded table by a heap scan and rewrites it in place on the
// game-loop thread; here the table is edited as the game LOADS it (labels known by then are shown; a later answer
// shows on the next load). The GUILD row is guild_row_quest.h (lane U3); stage B needs the switch, the address AND
// a token, and the install line names whichever of the three is missing.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "features/invite/invite_logic.h"
#include "menu/guild_row.h"

namespace evr::quest::regions {

/// 0 = off (evr-off-regions), 1 = stage A, 2 = stage B. Starts the worker in stage B with an address.
int Install(const std::string& root);
/// The same with a given transport; `startWorker` false leaves the rounds to RefreshOnce (tests).
int InstallWith(const std::string& root, evr::quest::invite::HttpFn http, bool startWorker);

/// Where the Atlas token comes from (the integrator passes the same source as features/invite).
void SetTokenSource(std::function<std::string()> source);
/// A token source that never waits, for what the game's own threads ask (RowArmed). Unset: the one above.
void SetTokenNow(std::function<std::string()> source);

/// The Atlas base when `evr-invite-service` is absent (lane B14: features/social ServiceBase, as on PC). Read at
/// Install. Unset or "": no request.
void SetBaseSource(std::function<std::string()> source);

/// regions.h: Atlas's code for a label the picker shows ("AUTO" -> "default"), "" when not one of ours.
std::string CodeForLabel(const std::string& label);
/// regions.h: the GUILD row's pick (Atlas group id; guild_row_logic.cpp); "" (main guild) unless it is the GUILD
/// row in stage B and Atlas's guild list arrived.
std::string ChosenGuild();

/// One worker round (guilds, then regions for ChosenGuild()); true when Atlas answered the regions.
bool RefreshOnce();

// For the GUILD row (guild_row_logic.cpp).
int StageNow();                                  // 0 off / not installed, 1 stage A, 2 stage B
bool RowArmed();                                 // stage B with an address and a non-empty token
std::vector<evr_guild_row::Guild> GuildsNow();   // Atlas's list, main first; empty before it arrived
std::vector<std::string> WrittenNow();           // the region labels as last served (kRegionKeys[k] shows [k % n])
void WakeWorker();                               // the pick changed: ask Atlas for its regions now

// Tests.
int RequestsForTest();
std::vector<evr_guild_row::Guild> GuildsForTest();
std::vector<std::string> LabelsForTest();
void ResetForTests();

}  // namespace evr::quest::regions
