// The libr15 functions the FRIENDS panel needs on the Quest, in the Pin format of runtime/quest/game/pins.h.
//
// Each vaddr, size and mangled name: MEASURED from libr15.so's .dynsym (md5 2b58d424..., lane P2's pins.py, the same
// file game/pins.h names). Each first-four-words entry: MEASURED from the same file (file offset == vaddr below
// 0x35f89e8). Argument registers: MEASURED from the entry's disassembly (/usr/bin/objdump, lane P2's dis.sh).
// The pins the panel shares with the base runtime (AddPackage, SendComponentEvent, SetText) stay in game/pins.h: the
// base runtime already hooks them, and a second inline hook on the same entry is not taken (see README).
#pragma once

#include <cstdint>

#include "game/pins.h"

namespace evr::quest::friends::pins {

using evr::quest::game::Pin;

enum Confidence : int {
    kNameOnly,       // the symbol's name says what it is; the PC match is by name alone
    kNameSignature,  // name + the entry's register use match the PC function's shape
};

enum FriendsPinId : int {
    kDynLoadInit,          // observer (stage A)
    kLoadAndApplyTexture,  // observer (stage A); the PC's SetTexture
    kCanvasFind,           // called by stage B pictures only (not installed: waits, README)
    kCanvasRefreshCache,
    kCanvasElementId,
    kCanvasFindBehavior,
    kFriendsPinCount
};

// Order = FriendsPinId.
constexpr Pin kPins[kFriendsPinCount] = {
    // x0 this, w1 SCompactPoolHandle (stored +0x44), w2 u16 (+0x40), x3 CUICanvasInstance* (+0x48),
    // x4 SUI2Primitive* (+0x50); returns w0. PC: echovr.exe 0x140c3ebd0 (element record at +0x50 there too).
    {"DynLoadInit",
     "_ZN10NRadEngine8NRadGame26CR15DynLoadTextureBehavior10InitializeENS_18SCompactPoolHandleEtPNS_17CUICanvasInstanceEPNS_"
     "13SUI2PrimitiveE",
     0x020f2ebc, 628},
    // x0 this, x1 CSymbol64 texture; checks +0x60 (the customization system), stores the texture at +0x68: the same two
    // offsets as the PC's CR15DynLoadTextureBehavior::SetTexture (echovr.exe 0x140c42a20).
    {"DynLoadApply", "_ZN10NRadEngine8NRadGame26CR15DynLoadTextureBehavior19LoadAndApplyTextureENS_9CSymbol64E",
     0x020f31c8, 360},
    {"CanvasFind", "_ZN10NRadEngine16CComponentHandleINS_11CCanvasUICSEE4FindEPNS_15CncaGameSpaceMTENS_9CSymbol64ES5_",
     0x016fe628, 196},
    {"CanvasRefresh", "_ZNK10NRadEngine16CComponentHandleINS_11CCanvasUICSEE12RefreshCacheEv", 0x012da698, 568},
    {"CanvasElementId", "_ZNK10NRadEngine11CCanvasUICS9ElementIDENS_18SCompactPoolHandleENS_9CSymbol64E", 0x013931b0, 28},
    {"CanvasFindBehavior", "_ZN10NRadEngine11CCanvasUICS12FindBehaviorENS_9CSymbol64ENS_13SUIBehaviorIDE", 0x0138ff74,
     204},
};

// First four instruction words at each vaddr (MEASURED; the five shared with runtime/src/quest/friends/friends_quest_pins.h
// agree word for word). Checked at run time before a hook or a call.
constexpr uint32_t kFirstWords[kFriendsPinCount][4] = {
    {0xd10103ff, 0xf9000bf6, 0xa90253f5, 0xa9037bf3},
    {0xd10143ff, 0xa90207f6, 0xa90353f5, 0xa9047bf3},
    {0xd10103ff, 0xa90253f5, 0xa9037bf3, 0xaa0003f3},
    {0xd101c3ff, 0xa90363f9, 0xa9045bf7, 0xa90553f5},
    {0xf81f0ffe, 0x92407c21, 0x910023e3, 0x97ede4c5},
    {0xd100c3ff, 0xf90013fe, 0xf9400848, 0x3dc00040},
};

constexpr Confidence kConfidence[kFriendsPinCount] = {kNameSignature, kNameSignature, kNameOnly,
                                                       kNameOnly,      kNameOnly,      kNameOnly};

// Offsets inside a CR15DynLoadTextureBehavior (MEASURED in the two entries above).
constexpr uint64_t kBehaviourCanvas = 0x48;         // CUICanvasInstance*
constexpr uint64_t kBehaviourPrimitive = 0x50;      // SUI2Primitive* (PC: the element record, name in its first word)
// The lobby's news board. The server names the menu's UPDATE picture for it, except to clients it knows as EVR-Runtime.
constexpr uint64_t kNewsBoard = 0xe32dc7d3d48e43b5;    // the board's element (the UPDATE card's is 0x82eea8bd15a151b9)
constexpr uint64_t kNewsTexture = 0x4bc2590a55dc5b9e;  // ui_mnu_news_latest
constexpr uint64_t kLobbyPoster = 0x85c8a8ec5d6c774a;  // evr_lobby_poster
/// The texture an element is to load.
constexpr uint64_t TextureFor(uint64_t element, uint64_t texture, bool havePoster) {
    return havePoster && element == kNewsBoard && texture == kNewsTexture ? kLobbyPoster : texture;
}
static_assert(TextureFor(kNewsBoard, kNewsTexture, true) == kLobbyPoster);
static_assert(TextureFor(kNewsBoard, kNewsTexture, false) == kNewsTexture);
static_assert(TextureFor(0x82eea8bd15a151b9, kNewsTexture, true) == kNewsTexture);  // the menu keeps its card
static_assert(TextureFor(kNewsBoard, 1, true) == 1);                                // a guild's own poster stays

constexpr uint64_t kBehaviourCustomization = 0x60;  // non-zero once initialised
constexpr uint64_t kBehaviourTexture = 0x68;        // the current texture name

}  // namespace evr::quest::friends::pins
