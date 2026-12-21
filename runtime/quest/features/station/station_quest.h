// The equipment station on Quest (lane ST1): the empty box after the last item of each gear column.
//
// Why: the station script lib (Ducky's lift of EchoCombat 2.0.6, libe0fdfda9a944e8ff.so) moves a cell off the canvas
// when its index is >= n, n = one byte per gear type in the page its cached pointer (lib + 0x36788) points at, which
// is Ducky's re33_ec_page (+0xED4 + type). Ducky's afk_ec writes count + 1 there (items + the "next slot" lock, whose
// picture the pack blanks): the lock's empty box stays. PC's VeilNet writes the count since 2026-12-20.
//
// Switches (game/switches.h row "station", default OFF; `evr-disable` stops the whole runtime before this):
//   none                 -> one line, nothing else.
//   evr-observe-station  -> stage A: look only (find the lib, check the pins, log what the station reads).
//   evr-on-station       -> stage B (implies the look): once the lib is loaded and BOTH pins match in memory, the
//                           station's cached page pointer is pointed at a page of OURS (one guarded 8-byte store) that
//                           mirrors Ducky's page byte for byte, except the three cells, which hold his n - 1 (floor 0).
//                           The mirror is refreshed on every frame pass. Pins are re-checked once a second; a mismatch
//                           restores the original pointer and stands down. No code patch, no hook, nothing sent.
//   evr-off-station      -> wins over evr-on-station (stage B off; the look still runs with evr-observe-station).
// Fail closed: a pin mismatch, an unreadable page or pointer, an unwritable pointer, his n outside 0..32 -> nothing is
// written (or the pointer is restored) and one line says why. A restart is the undo.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::station {

constexpr const char* kSwitchFile = "evr-observe-station";  // stage A (look only)
constexpr const char* kOnFile = "evr-on-station";            // stage B (game/switches.h)
constexpr const char* kOffFile = "evr-off-station";          // beats evr-on-station

// After the identity check (game.cpp, last). Without a switch: one line, OnFrame does nothing.
void Install(const std::string& root);

// One RunLoop pass (game.cpp's CR15Game::Update detour, x1 == 0). Stage B refreshes the mirror on every call; the
// lookup, the pin re-check and the look line run at most once a second (every call in tests).
void OnFrame();

// Tests: hand in the station lib's load address and the page instead of dl_iterate_phdr / dlsym.
using LineSink = void (*)(const char* line);
void SetLineSinkForTest(LineSink s);
void SetEveryCallForTest(bool on);
void SetTargetsForTest(uint64_t libBase, uint64_t ecPage);  // 0 = "not found"
void EnableForTest(bool stageB = false);                     // as if evr-observe-station (or evr-on-station) were there
void ResetForTest();
void SetNowForTest(uint64_t ns);  // a fixed clock (0 = the real one)
bool PokePendingForTest();
bool PinsCheckedOkForTest();
bool ArmedForTest();
const uint8_t* ShadowForTest();  // our page (kPageSize bytes)

}  // namespace evr::quest::station
