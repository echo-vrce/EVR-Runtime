// VeilNet over the game's broadcaster, stage A (look only): the six libr15 functions and the data offsets it relies on.
//
// Source: lane VN1's static read (CH/memos/evr-runtime-quest-port-2026-12-20-finds/VN1-veilnet-quest-finds-full.md
// sections 1-7 and VN1-pins.tsv): mangled name, vaddr and size from libr15's .dynsym, the four words from the file
// (md5 2b58d424...). Pin form = game/pins.h's, with all four words kept (game::CheckPin's `code`), because this feature
// checks the whole 16 bytes of every pin before it does anything: one mismatch and it installs nothing.
// NOTHING here has run in the game: every address and offset is static (README, "Worn round").
#pragma once

#include <cstdint>

namespace evr::quest::veilnet::pins {

enum Id : int {
    kBcastDeliver,    // hooked: SBroadcasterData::InvokeListeners(CMatSym, u64, SPeer, void const*, u64)
    kBcastSend,       // hooked: CBroadcaster::Send(CMatSym, int, void const*, u64, void const*, u64, SPeer, u64, float, CSymbol64)
    kNetGameServer,   // called: CR15NetGame::Server() const -> SPeer (x0)
    kMatchGameType,   // called: CR15NetGame::MatchGameType() const -> CSymbol64 (-1 with no lobby)
    kMatchLevelName,  // called: CR15NetGame::MatchLevelName() const -> CSymbol64 (-1 with no lobby)
    kMatchIsCombat,   // called: CR15NetGame::MatchIsCombat() const -> bool
    kCount
};
constexpr int kHooked = 2;  // the first two are hooked, the other four only called (from OnFrame, at most once a second)

struct Pin {
    const char* label;    // log lines and the per-hook switch evr-nohook-<label> (hooked pins only)
    const char* mangled;  // .dynsym name in libr15
    uint64_t vaddr;       // .dynsym value
    uint32_t size;        // .dynsym size
    uint32_t code[4];     // the first 16 bytes in memory must equal these, else the whole feature installs nothing
};

constexpr Pin kPins[kCount] = {
    // x0 imp (SBroadcasterData*), x1 type, x2 user, x3 sender (SPeer), x4 data, x5 size; returns void (VN1 sec. 2)
    {"BcastDeliver", "_ZN10NRadEngine16SBroadcasterData15InvokeListenersENS_7CMatSymEyNS_5SPeerEPKvy", 0x0250bca8, 1224,
     {0xa9ba6ffc, 0xa90167fa, 0xa9025ff8, 0xa90357f6}},
    // x0 handle (CBroadcaster*), x1 type, w2 mode, x3 data, x4 size, x5 extra, x6 extra_len, x7 dest (SPeer),
    // [sp+0] channel, [sp+8] key (CSymbol64), s0 weight (VN1 sec. 1)
    {"BcastSend", "_ZN10NRadEngine12CBroadcaster4SendENS_7CMatSymEiPKvyS3_yNS_5SPeerEyfNS_9CSymbol64E", 0x024e7e94, 1932,
     {0xfc190fe8, 0xa9016ffc, 0xa90267fa, 0xa9035ff8}},
    {"NetGameServer", "_ZNK10NRadEngine8NRadGame11CR15NetGame6ServerEv", 0x0123ca70, 76,
     {0xf956d008, 0xf9400108, 0x37080128, 0x52800889}},
    {"MatchGameType", "_ZNK10NRadEngine8NRadGame11CR15NetGame13MatchGameTypeEv", 0x0124d8bc, 28,
     {0xf9402000, 0xb4000080, 0xf9400008, 0xf9401501}},
    {"MatchLevelName", "_ZNK10NRadEngine8NRadGame11CR15NetGame14MatchLevelNameEv", 0x0128d440, 28,
     {0xf9402000, 0xb4000080, 0xf9400008, 0xf9402501}},
    {"MatchIsCombat", "_ZNK10NRadEngine8NRadGame11CR15NetGame13MatchIsCombatEv", 0x012739dc, 272,
     {0xf81f0ffe, 0xf9402000, 0xb4000800, 0xf9400008}},
};

// Data (VN1 sec. 3-6, MEASURED there in 3+ callers each).
constexpr uint64_t kNetGameInGame = 0x8510;    // CR15Game + 0x8510 -> CR15NetGame* (PC: +0x8518)
constexpr uint64_t kHandleInNetGame = 0x28c8;  // CR15NetGame + 0x28c8 -> CBroadcaster*; its first qword = the imp
constexpr uint64_t kLockInNetGame = 0x30;      // CR15NetGame + 0x30 -> u32 spin word (read as a pointer, never taken)
constexpr uint64_t kLobbyInNetGame = 0x40;     // the client lobby (MatchGameType/LevelName/IsCombat load it first)
constexpr uint64_t kFlagsPtrInNetGame = 0x2da0;  // Server() loads [[ng+0x2da0]] first
constexpr uint64_t kLobbyTypeSlot = 0x28;      // lobby vtable slot MatchGameType tail-calls
constexpr uint64_t kLobbyLevelSlot = 0x48;     // lobby vtable slot MatchLevelName tail-calls

// The hash check: SR15NetBotRPC::TypeId()::id, a lazy static in .bss; once the game has set it, it must equal VN1's
// emulation of CMatSym::Hash("SR15NetBotRPC"). Then 0x034856d16f0cb56a is the game's own hash of our name.
constexpr uint64_t kBotRpcTypeIdVaddr = 0x0376dc90;
constexpr uint64_t kBotRpcTypeIdWant = 0xd29e69cbb5e9f53aULL;

}  // namespace evr::quest::veilnet::pins
