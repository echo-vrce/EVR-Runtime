// The CREATE GAME wizard's GUILD row on Quest (lane U3, 2026-12-20). Port of runtime/src/menu/regions_pc.cpp's
// LocLookupHook, ElementVisibleHook, WriteRowTexts and HintFilter (EVR-Runtime 0.10.4); the pure rules are
// runtime/src/menu/guild_row.h, used UNCHANGED. Pins: regions_pins.h kRowPins (lane F4's static read).
//
// Stage A (default): observers only. The LocLookup hook passes through and logs each new wizard key once (the key
//   hash and its index, never a text); FilterEnable (a callback from features/cosmetics' Enable detour: cosmetics owns
//   that hook) logs the row's element ids only (canvas pointer, CanvasName hash, id, on) and returns `on` unchanged.
//   OnRowFrame does nothing. Nothing is written into the game.
// Stage B (armed = `evr-on-regions` + an address in `evr-invite-service` + a non-empty token, the same three the
//   requests need): for a game type with no AI the row's elements (49/53/57 on kRowCanvas, 21 on kPickerCanvas) are
//   kept shown; the next frame pass writes "GUILD" into element 51 and the picked guild's shown name into 52 by CALLING
//   CUICanvasInstance::SetText (no hook); the arrows' hover sprites (55/59) shown twice step the pick; the hint line
//   becomes guild_row.h kHint through guild_hint.h (wording's detour). ChosenGuild() is the pick's id only once the
//   guild list arrived and while it is the GUILD row; else "" (Atlas then uses the main guild).
// Logs: pointers, hashes, indexes, counts. Never a guild's name or id.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::regions {

using CanvasNameFn = std::uint64_t (*)(void* canvas);
using CanvasSetTextFn = std::uint32_t (*)(void* canvas, std::uint32_t id, const char* text);

/// Resolves kRowPins (dlsym == bias + vaddr, first word), hooks LocLookup unless `evr-nohook-LocLookup` or
/// `evr-off-regions`; 1 when the hook is in. Call after regions::Install (it reads the stage Install set).
int InstallRow(void* libr15, std::uint64_t bias, const std::string& root);

/// The Enable callback (features/cosmetics DEnable: canvas x0, SUIPrimitiveID w1, on w2): the `on` to hand the game.
std::uint64_t FilterEnable(std::uint64_t canvas, std::uint64_t id, std::uint64_t on);
/// Another feature's look at every Enable call, at any stage of this one (features/configswitch). Set once, at start.
using EnableListenerFn = void (*)(std::uint64_t canvas, std::uint64_t id, std::uint64_t on);
void SetEnableListener(EnableListenerFn fn);
/// The LocLookup detour's logic, after the original returned (table x1, string id x2).
void OnLookup(std::uint64_t table, std::uint64_t id);
/// The frame pass (game.cpp, CR15Game::Update with x1 == 0): writes the row's texts when they are due.
void OnRowFrame();
/// regions.h CodeForShownRegion: Atlas's code for the SERVER REGION value the game looked up last, "" if not ours.
std::string CodeForShownRegion();

/// 0.10.6 regions.h NoteCreated: a create was answered (made or refused; features/invite calls it through
/// invite::SetCreatedSink). While it is the GUILD row, OnRowFrame writes the GUILD texts again every 100 ms for 3 s,
/// into the row and into the SHARE INVITE page's 4th row (guild_row.h kShareLabelElement / kShareValueElement on the
/// picker canvas), because the game puts the AI row's stock texts back there. Any thread. Nothing in stage A.
void NoteCreated();
/// 0.10.6 regions.h SetCanvasText: CUICanvasInstance::SetText through the pointer InstallRow resolved (for
/// features/configswitch). False for a null canvas or text, or before the setter is known. Game-loop thread.
bool SetCanvasText(void* canvas, std::uint32_t id, const char* text);
bool CanSetCanvasText();  // the setter is known

/// Where a canvas instance's ASSET id lives on Quest (lane B13): `*(*(canvas + 0x08) + 0x38)`. +0x08 is the
/// CUICanvasResource that CUICanvasInstance::Load stores (READ libr15 0x01a62960 `str x8, [x21, #0x8]`), +0x38 the
/// name CResource::SetName stores (READ 0x013e7de4 `str x1, [x0, #0x38]`), the same place PC reads (res+0x38). The
/// game's CanvasName() (0x01a65ae0) returns `*(*(res + 0x70))` instead: the first word of the canvas DATA, which is the
/// generic 0x41d2c43c1435060d ("canvas") for every canvas, so it can never equal a row's asset id.
/// MEASURED (lane B13, unworn launch at menu load, guild_row_hooks.cpp's probe over canvas+0..0x3f8 and res+0..0xf8):
/// the row's asset id 0xa88246756dd350af was at res+0x38 and nowhere else for ids 55 and 59 (one canvas), the picker's
/// at res+0x38 and nowhere else for id 21 (another canvas, now flagged "row element"); never in the canvas object.
constexpr std::uint64_t kCanvasResourceOffset = 0x08;
constexpr std::uint64_t kResourceNameOffset = 0x38;
/// The canvas's asset id by the offsets above; 0 for a null canvas or a canvas with no resource yet.
std::uint64_t CanvasAssetId(void* canvas);

/// The canvas calls (guild_row_hooks.cpp passes CanvasAssetId-with-a-probe / the game's CanvasSetText).
void SetCanvasCalls(CanvasNameFn name, CanvasSetTextFn setText);

// Tests: the canvas calls by stand-ins, and a clean slate.
void SetCanvasCallsForTest(CanvasNameFn name, CanvasSetTextFn setText);
using ClockFn = long long (*)();
void SetClockForTest(ClockFn clock);  // milliseconds; null = the steady clock again
void ResetRowForTests();
int RowPickForTest();
bool RowIsGuildForTest();

}  // namespace evr::quest::regions
