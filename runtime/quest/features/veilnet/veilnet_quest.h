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

// Stage B (features/combat, evr-on-combat): VeilNet's messages go to the bridge instead of the game, which has no
// listener for them, and the bridge sends through the same broadcaster. Set before Install: it then hooks BcastDeliver
// even without evr-observe-veilnet (BcastSend stays unhooked: it is only called).
struct Bridge {
    // A VeilNet message on the game's own connection, from its server. Game thread.
    void (*deliver)(const unsigned char* packet16);
    // Something is waiting to be sent (any thread); and the packets, 16 bytes each, at most `max`. Game thread.
    bool (*waiting)();
    int (*take)(unsigned char (*packets)[16], int max);
};
void SetBridge(const Bridge* b);
// The game's connection as OnFrame last saw it. Game thread. False before the first look.
bool Current(uint64_t* imp, uint64_t* type, uint64_t* level);
// Sends what waits, when the game's lock is free. Called after each delivery and by the bridge's owner once a frame.
void Flush();

// Tests.
using LineSink = void (*)(const char* line);
void SetLineSinkForTest(LineSink s);  // nullptr: log::Log (tag EVR)
void SetEveryCallForTest(bool on);    // OnFrame works on every call and treats every call as "60 s later"
void ResetForTest();                  // budgets, tables, counters, the cached netgame; hooks stay installed

}  // namespace evr::quest::veilnet
