// The CREATE GAME / JOIN VIA CODE wizard -> Atlas invite codes, on Quest (PC: runtime/src/menu/invite_pc.cpp).
//
// Stage A (always): the remote-log submit's lines are counted by LENGTH only (game/ calls OnMetricLog).
// Stage B (file `evr-on-invite` in the EVR folder): the line is parsed in memory (never logged); a wizard click
// becomes an Atlas RPC (invite/regions, invite/create, invite/revoke, invite/resolve) and a resolved code a join by
// lobby id. A request needs BOTH the switch and an address (file `evr-invite-service`) and a token (SetTokenSource);
// with any missing it sends nothing and logs that once. Logs carry kinds, lengths and statuses only: never the line,
// a code, a lobby id, a token or a name.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "features/invite/invite_logic.h"

namespace evr::quest::invite {

struct InstallResult {
    bool stageB = false;     // evr-on-invite present
    bool address = false;    // a valid address in evr-invite-service
    bool joinReady = false;  // BeginMultiplayer, its routing words and the empty SUuid all checked out
};

InstallResult Install(void* libr15, uint64_t bias, const std::string& root);

/// Stand-in entry (tests). `begin` is called as void(*)(void* cr15Game); `nil` = the game's empty SUuid.
struct Targets {
    void* begin = nullptr;
    const uint8_t* nil = nullptr;
};
InstallResult InstallAt(const Targets& t, bool stageB, const std::string& address, HttpFn http);

/// Where the player's token comes from (none by default, then nothing is sent).
void SetTokenSource(std::function<std::string()> source);

/// The service base when `evr-invite-service` is absent (lane B14: features/social ServiceBase, as on PC). Read at
/// Install. Unset or "": no request.
void SetBaseSource(std::function<std::string()> source);
/// The stage-B address Install uses: `<root>/evr-invite-service` when that file exists (parsed; "" if invalid), else the
/// base source's. `*from` gets the source's name.
std::string StageBAddress(const std::string& root, const char** from);

/// 0.10.4: features/regions' CodeForLabel (a SERVER REGION label it wrote -> Atlas code, "" otherwise) and
/// ChosenGuild (the GUILD row's Atlas group id, "" = main). Unset = the 0.10.3 behaviour (match via invite/regions,
/// no group_id).
void SetRegionSource(std::function<std::string(const std::string&)> codeForLabel,
                     std::function<std::string()> chosenGuild);

/// 0.10.6 (invite_pc.cpp Create calls evr_regions::NoteCreated): called once after every answered create (made or
/// refused, since the game opens the SHARE INVITE page for both), from the create's worker thread. game.cpp hands
/// features/regions' NoteCreated. Unset = nothing called (the 0.10.4 behaviour).
void SetCreatedSink(std::function<void()> sink);

/// game/ DMetricLog, before the original: x0 = line, x1 = length. Any thread the game logs from.
void OnMetricLog(uint64_t line, uint64_t length);

/// game/ DR15GameUpdate when x1 == 0, with x0 (the CR15Game): starts a queued join on the game-loop thread.
void OnFrame(void* cr15Game);

/// wording's SetText detour: the summary page writes "<notset>" again each time it is shown (after CLOSE on the share
/// page); while a created code is held, that is the code. nullptr = keep the text.
const char* FilterText(uint64_t item, const char* text);

/// Test helpers: requests sent so far; wait until no worker is running.
int RequestsForTest();
void WaitIdleForTest();

}  // namespace evr::quest::invite
