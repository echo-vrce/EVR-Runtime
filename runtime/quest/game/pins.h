// The game build this runtime knows, and the libr15 functions it hooks: ONE table.
//
// Identity: libr15.so of the app com.readyatdawn.afk (built by mk_online.py from Ducky's delta; the code and the
// symbol tables are the same as the delta's, port map 2.1). Anything else: the runtime logs it and installs nothing.
//
// Each pin: the mangled name (resolved with dlsym on libr15) and the vaddr read from libr15's .dynsym
// (port-scratch/S/port-map.md section 2.3, re-read by lane B3's pins.py). At run time
// dlsym(name) must equal load bias + vaddr; a mismatch is logged and that pin is not used.
#pragma once

#include <cstdint>

namespace evr::quest::game {

constexpr const char* kLibr15Md5 = "2b58d424ad2be76fb2cc1b9a50004a77";
constexpr const char* kLibr15BuildId = "b243509c08ce677aeb95fa348016949b3fc45230";

enum PinId : int {
    kAddPackage,
    kR15GameUpdate,
    kExclusiveUpdateGame,
    kSendComponentEvent,
    kSendComponentEventGlobal,
    kSendComponentEventAllLoaded,
    kEnableActor,
    kDisableActor,
    // Lane F1's functions (briefs FOUND-F1.md), pass-through observers. Privacy: each detour logs only what lane B6's
    // brief allows (game.cpp says what per detour): never a token, an address string, a payload or a log text.
    kNetEventGlobal,    // CR15NetGame::SendComponentEventGlobal(CSymbol64): the hash only
    kSocial,            // CNSProvider::Social: called, and the return address as a libr15 offset
    kMetricLog,         // NR15Logger::MetricLog: the length only
    kCreateConnection,  // CSysHttp::CreateConnection: the address string's length, begins with https://127.0.0.1 y/n
    kGetGlobal,         // CEnvironment::GetGlobal: only symbol 0xdcbf969253dc35f8, only whether the result is non-null
    kTcpRaise,          // STcpBroadcasterData::Raise: the symbol and the size
    kProviderCreate,    // CNSProvider::Create: the module name if short printable ASCII, else its length
    kBeginLobbyId,      // CR15NetGame::BeginMultiplayerWithLobbyId: that it was called
    kPinCount
};
// Moved out of this table on 2026-12-20 (lane B6): SetText to features/wording (it owns that hook now), and
// SetItemRarity, SetRarity, SetColor to features/cosmetics (its table has them; two hooks on one entry would refuse).
// Moved out on 2026-12-20 (lane B7, one owner per entry, runtime/quest/README.md "Hook owners"):
//   AsyncResourceIOCallback (M9) -> features/resources: chained through Ducky's slot, no inline hook at all;
//     `evr-nohook-AsyncResourceIOCallback` now keeps the slot chain out.
//   CR15DynLoadTextureBehavior::Initialize (DynTexInit) -> features/friends (its DynLoadInit observer logs the same
//     registers; `evr-nohook-DynLoadInit`).
//   CGTextureResource::Attach (TextureAttach) -> features/cdn (its cdn.Attach observer logs the name at +0x38 too;
//     `evr-nohook-cdn.Attach`).

struct Pin {
    const char* label;    // short name used in log lines and in the per-hook switch file evr-nohook-<label>
    const char* mangled;  // exported name in libr15.so
    uint64_t vaddr;       // .dynsym value (MEASURED from the file)
    uint32_t size;        // .dynsym size
    uint32_t first = 0;   // when non-zero: the first instruction word in memory must equal this, else no hook
    bool near_only = false;  // the hook must be the 4-byte near patch (a 16-byte patch is removed again at once)
};

// Order = PinId. First words (MEASURED, pins.py) noted where they tell the argument registers.
constexpr Pin kPins[kPinCount] = {
    // stp x21,x20,[sp,#-32]!; ... mov x21,x0; mov x19,x2  -> x0 this, x1 CSymbol64 set, x2 const char* root
    {"AddPackage", "_ZN10NRadEngine16CResourceManager10AddPackageENS_9CSymbol64EPKc", 0x02543238, 60},
    // M5 candidate 1: CR15Game::Update(unsigned long long)
    {"R15GameUpdate", "_ZN10NRadEngine8NRadGame8CR15Game6UpdateEy", 0x011fd81c, 2148},
    // M5 candidate 2: CncaGame::ExclusiveUpdateGame() (Ducky swaps its GOT word; an inline hook sits under that)
    {"ExclusiveUpdateGame", "_ZN10NRadEngine8CncaGame19ExclusiveUpdateGameEv", 0x017ef62c, 352},
    // ... mov x20,x1; ldr x1,[x1]  -> x1 SComponentEvent const&, its first 8 bytes are read at once
    {"SendComponentEvent", "_ZN10NRadEngine13CncaGameSpace18SendComponentEventERKNS_15SComponentEventEj", 0x01807264,
     248},
    {"SendComponentEventGlobal",
     "_ZN10NRadEngine13CncaGameSpace24SendComponentEventGlobalERKNS_15SComponentEventEj", 0x0180281c, 332},
    {"SendComponentEventAllLoaded",
     "_ZN10NRadEngine13CncaGameSpace27SendComponentEventAllLoadedERKNS_15SComponentEventEj", 0x018073bc, 404},
    {"EnableActor", "_ZN10NRadEngine13CncaGameSpace11EnableActorENS_6SActorENS_20EActorEnableCategoryE", 0x01809728,
     1244},
    {"DisableActor", "_ZN10NRadEngine13CncaGameSpace12DisableActorENS_6SActorENS_20EActorEnableCategoryE",
     0x017fd824, 1168},
    // Lane F1 (briefs FOUND-F1.tsv: mangled name, vaddr, size, first word; confidence there is "shape-matched",
    // "name" or "candidate": observers only). First words are prologues, none is one of Ducky's jumps (F1 tsv).
    {"NetEventGlobal", "_ZN10NRadEngine8NRadGame11CR15NetGame24SendComponentEventGlobalENS_9CSymbol64E", 0x01244758,
     160, 0xf81e0ff4},
    {"Social", "_ZN10NRadEngine11CNSProvider6SocialEm", 0x0192fe20, 280, 0xa9be53fc},
    {"MetricLog", "_ZN10NRadEngine8NRadGame10NR15Logger9MetricLogEPKcy", 0x0120cc50, 344, 0xa9bc63f9},
    {"CreateConnection", "_ZN10NRadEngine8CSysHttp16CreateConnectionERmPKc", 0x00f96c08, 112, 0xa9be53f5},
    {"GetGlobal", "_ZNK10NRadEngine12CEnvironment9GetGlobalENS_9CSymbol64Ey", 0x00f92f2c, 264, 0xd10103ff},
    // Raise: x1 symbol, x2 STcpPeer (in one register), x3 data, x4 size (MEASURED, objdump 0x24fb3c4-0x24fb3cc).
    {"TcpRaise", "_ZN10NRadEngine19STcpBroadcasterData5RaiseENS_9CSymbol64ENS_8STcpPeerEPKvy", 0x024fb39c, 668,
     0xd101c3ff},
    {"ProviderCreate", "_ZN10NRadEngine11CNSProvider6CreateERmPKcPKvRKNS_20SNSProviderCallbacksE", 0x0192f3e4, 476,
     0xf81b0ffc},
    {"BeginLobbyId", "_ZN10NRadEngine8NRadGame11CR15NetGame27BeginMultiplayerWithLobbyIdERKNS_5SUuidEt", 0x0128bf64,
     192, 0xd101c3ff},
};
constexpr uint64_t kTokenGlobalSymbol = 0xdcbf969253dc35f8ULL;  // CEnvironment global looked up by the queue calls
constexpr uint64_t kTextureNameOffset = 0x38;                    // F1: Attach's later load [x0+0x38] (PC hint: name)

// Check-only pins (M8): never hooked, only verified in the loaded libr15 (address resolves, first four words equal).
// Numbers from runtime/src/quest/friends/friends_quest_pins.h:25-40 (a reference file in this tree, cannot compile);
// the names are the .dynsym names at those addresses (MEASURED: nm -D on the file).
struct CheckPin {
    const char* label;
    const char* mangled;
    uint64_t vaddr;
    uint32_t code[4];
};
constexpr CheckPin kFriendsPins[] = {
    {"Find", "_ZN10NRadEngine16CComponentHandleINS_11CCanvasUICSEE4FindEPNS_15CncaGameSpaceMTENS_9CSymbol64ES5_",
     0x16fe628, {0xd10103ff, 0xa90253f5, 0xa9037bf3, 0xaa0003f3}},
    {"RefreshCache", "_ZNK10NRadEngine16CComponentHandleINS_11CCanvasUICSEE12RefreshCacheEv", 0x12da698,
     {0xd101c3ff, 0xa90363f9, 0xa9045bf7, 0xa90553f5}},
    {"ElementID", "_ZNK10NRadEngine11CCanvasUICS9ElementIDENS_18SCompactPoolHandleENS_9CSymbol64E", 0x13931b0,
     {0xf81f0ffe, 0x92407c21, 0x910023e3, 0x97ede4c5}},
    {"FindBehavior", "_ZN10NRadEngine11CCanvasUICS12FindBehaviorENS_9CSymbol64ENS_13SUIBehaviorIDE", 0x138ff74,
     {0xd100c3ff, 0xf90013fe, 0xf9400848, 0x3dc00040}},
    {"LoadAndApplyTexture", "_ZN10NRadEngine8NRadGame26CR15DynLoadTextureBehavior19LoadAndApplyTextureENS_9CSymbol64E",
     0x20f31c8, {0xd10143ff, 0xa90207f6, 0xa90353f5, 0xa9047bf3}},
};
constexpr uint64_t kFriendsBehaviourTypeVaddr = 0x2ba17a0;  // read-only data: the CSymbol64 below
constexpr uint64_t kFriendsBehaviourType = 0xd50027525038ec0aULL;

}  // namespace evr::quest::game
