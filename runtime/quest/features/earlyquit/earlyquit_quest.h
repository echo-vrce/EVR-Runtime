// The early-quit lockout on Quest (PC: runtime/src/earlyquit/lockout_pc.cpp). README.md has the table, the switches
// and the headset check list.
//
// Stage A (always): pass-through observers on the server's penalty update, the penalty from the profile, the penalty expression and the feature-flags
// callback; they log numbers only (stamps, seconds, counts, flag bytes).
// Stage B (only with a file `evr-on-earlyquit` in the EVR folder): the PC's behaviour, all of it local state and
// display: the update's expiry becomes the countdown (bits 45/46 as on PC) and the penalty event is raised again; the
// expression's "countdown active" follows the seconds left; the flags callback keeps every flag Atlas sends; bit 46
// (the menu's EARLY QUIT page) is kept only for an early quit Atlas reported. NOTHING here sends to any server.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::earlyquit {

struct InstallResult {
    int observers = 0;          // of 4
    bool stageB = false;        // evr-on-earlyquit present
    bool flagsPatched = false;  // the mask word is ours after Install (stage B only)
    bool redispatch = false;    // the dispatcher and the event literal checked out
};

/// Resolves the pins on `libr15` (a dlopen handle) with `bias`, checks each against pins.h's vaddr and first word,
/// skips a pin whose `evr-nohook-<label>` exists in `root`, and installs. Call once, after game/'s identity check.
InstallResult Install(void* libr15, uint64_t bias, const std::string& root);

/// Stand-in entry (tests): the four hook targets, the dispatcher, the event word and the mask word, already resolved.
struct Targets {
    void* update = nullptr;               // EarlyQuitUpdateCB
    void* load = nullptr;                 // LoadEarlyQuitPenalty
    void* expression = nullptr;
    void* flagsCallback = nullptr;
    void* dispatch = nullptr;             // (netGame, hash)
    const uint64_t* eventWord = nullptr;  // must hold pins::kPenaltyEvent
    uint32_t* maskWord = nullptr;         // flagsCallback + pins::kFlagsMaskAt
};
InstallResult InstallAt(const Targets& t, bool stageB);

/// Once per frame on the game-loop thread (game/: DR15GameUpdate with x1 == 0). Stage B: bit 46 against the report.
void OnFrame();

/// The CR15NetGame of the last penalty update (the first comes at login); null before.
void* NetGame();

/// Test knob: stage B on or off after InstallAt (the hooks stay).
void SetStageBForTest(bool on);

}  // namespace evr::quest::earlyquit
