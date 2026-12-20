// The invite / join-code feature's libr15 functions and words. All MEASURED on libr15 md5 2b58d424... (`nm -D -S`,
// `objdump -d` over each range; README, table). This feature hooks NOTHING itself: the remote-log submit
// (NR15Logger::MetricLog) and the frame (CR15Game::Update) are game/'s hooks, which call OnMetricLog / OnFrame.
#pragma once

#include <cstdint>

namespace evr::quest::invite::pins {

struct Word {
    uint64_t vaddr;
    uint32_t value;
};

// CALLED on the game-loop thread to start a join: CR15Game::BeginMultiplayer() (x0 = CR15Game). It builds default
// match settings and calls BeginMultiplayer(settings), which takes the staged lobby id (README, "Join by lobby id").
constexpr const char* kBeginMangled = "_ZN10NRadEngine8NRadGame8CR15Game16BeginMultiplayerEv";
constexpr uint64_t kBeginVaddr = 0x01201be4;  // 52 bytes
constexpr uint32_t kBeginFirst = 0xd10183ff;  // sub sp,sp,#0x60

// CHECK ONLY: BeginMultiplayer(SR15NetMatchSettings const&) 0x1201d88 (1124 bytes), the routing this feature relies
// on. Each word must be in place, else no join is started.
constexpr const char* kRouteMangled = "_ZN10NRadEngine8NRadGame8CR15Game16BeginMultiplayerERKNS0_20SR15NetMatchSettingsE";
constexpr uint64_t kRouteVaddr = 0x01201d88;
constexpr Word kRouteWords[] = {
    {0x01201d88, 0xd10383ff},  // sub sp,sp,#0xe0
    {0x01201da4, 0x5290a208},  // mov w8,#0x8510   (x22 = this+0x8510)
    {0x01201f74, 0x38408c28},  // ldrb w8,[x1,#8]! (the lobby-user flags at this+0x8518)
    {0x01201fa0, 0x5290a508},  // mov w8,#0x8528   (the lobby-group id)
    {0x01201fd4, 0x5290a708},  // mov w8,#0x8538   (the lobby id)
    {0x01201ff0, 0x794092c2},  // ldrh w2,[x22,#0x48] (the team, this+0x8558)
    {0x01201ff8, 0x97f347ba},  // bl BeginMultiplayerWithLobbyId@plt
};

// The game's empty SUuid: `adrp x1,0x372a000; ldr x1,[x1,#0xdc8]` (0x1201fcc) loads a pointer to the 16 bytes the
// routing compares the ids with (CMemory::Compare, 16) and writes back after the call (0x1202170-0x1202198).
constexpr uint64_t kNilUuidSlotVaddr = 0x0372adc8;

}  // namespace evr::quest::invite::pins
