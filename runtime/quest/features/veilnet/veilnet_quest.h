// VeilNet over the game's broadcaster on Quest, STAGE A ONLY: look at the game's own message broadcaster, send nothing.
//
// Off by default. Only with the file `evr-observe-veilnet` in the EVR folder: the six pins are checked (dlsym equals
// bias + vaddr, and the first 16 bytes equal VN1's words; ONE mismatch installs nothing and says which), then two
// pass-through hooks (BcastDeliver = SBroadcasterData::InvokeListeners, BcastSend = CBroadcaster::Send), each with its
// own `evr-nohook-<label>`, and the netgame look from OnFrame. Without the file: no pin read, no hook, one line.
// The hooks change no argument and no result, send nothing, register no listener and take no lock; every read of game
// memory goes through crash/guard.h (fail closed: the call passes through unchanged).
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::veilnet {

constexpr const char* kSwitchFile = "evr-observe-veilnet";

struct InstallResult {
    bool on = false;      // the switch file was there
    bool pinsOk = false;  // all six pins matched
    int hooks = 0;        // 0..2 installed
};

// After the identity check (game.cpp, after the other features). libr15 = the dlopen handle, bias = its load bias.
InstallResult Install(void* libr15, uint64_t bias, const std::string& root);

// The resolved addresses (tests hand in stand-ins). want[i] = the four words pin i must start with.
struct Targets {
    void* fn[6] = {};  // order = pins::Id
};
InstallResult InstallAt(const Targets& t, const uint32_t want[6][4], uint64_t bias, const std::string& root);

// One RunLoop pass, from game.cpp's CR15Game::Update detour (x1 == 0), x0 = the CR15Game. Returns at once unless
// installed; does its work at most once a second (or every call with SetEveryCallForTest).
void OnFrame(void* r15game);

// Tests.
using LineSink = void (*)(const char* line);
void SetLineSinkForTest(LineSink s);  // nullptr: log::Log (tag EVR)
void SetEveryCallForTest(bool on);    // OnFrame works on every call and treats every call as "60 s later"
void ResetForTest();                  // budgets, tables, counters, the cached netgame; hooks stay installed

}  // namespace evr::quest::veilnet
