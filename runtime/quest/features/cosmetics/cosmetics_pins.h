// The cosmetics feature's pins: libr15 functions (the same Pin format as game/pins.h, resolved the same way: dlsym by
// mangled name, required to equal load bias + vaddr) and the item card script's two candidates.
//
// Every vaddr and size is MEASURED from the .dynsym of libr15.so md5 2b58d424ad2be76fb2cc1b9a50004a77 (the identity
// game/pins.h checks before anything is installed) with lane P1's sym.py; the argument registers are READ from each
// entry's disassembly (objdump, lane P1's dis.py, which also names every PLT call). README.md has the table.
#pragma once

#include <cstdint>

#include "game/pins.h"

namespace evr::quest::cosmetics {

using Pin = evr::quest::game::Pin;

// How sure we are that the Quest function is the PC one. Stage B acts only through kNameSignature pins.
enum class Confidence { kNameSignature, kShapeMatched, kCandidate, kNotFound };

enum PinId : int {
    // hooked (stage A observes, stage B replaces the PC behaviour)
    kSetItemRarity,
    kSetSelectedRarity,
    kRarityStr,
    kAssignmentStr,
    // called by stage B (observed by stage A too)
    kCanvasSetColor,
    kCanvasEnable,
    kCanvasSetSpriteUV,
    kFindItem,
    // called by stage B, too short to hook (8 bytes: no room for the 16-byte far patch), never hooked
    kPrimitiveIdCtor,
    kPrimitiveIdToUnsigned,
    kPinCount
};

struct PinInfo {
    Pin pin;
    Confidence confidence;
    bool hook;       // stage A installs an observer
    bool x8_result;  // returns a 64-byte fixed string through x8 (the detour must keep x8)
};

constexpr PinInfo kPins[kPinCount] = {
    // sub sp,#0x90; ...; mov x20,x0; str x1,[x20,#0x60]!  -> x0 this, x1 CSymbol64 rarity (PC 0x140C46650)
    {{"SetItemRarity", "_ZN10NRadEngine8NRadGame27CR15ItemRarityFrameBehavior13SetItemRarityENS_9CSymbol64E",
      0x020f2aa8, 648},
     Confidence::kNameSignature, true, false},
    // mov x19,x0; mov x0,x1; bl FindItem; ldr x8,[x0]; ldr x8,[x8,#0x1d0]; blr x8 -> x0 this, x1 CSymbol64 item
    // (PC 0x140C46850: the same resolve + valid + field 0x70 walk)
    {{"SetSelectedRarity", "_ZN10NRadEngine8NRadGame25CR15SelectedFrameBehavior9SetRarityENS_9CSymbol64E", 0x020f6e3c,
      508},
     Confidence::kNameSignature, true, false},
    // ldr x9,[x0,#0xd0]; and x10,x1,#0xffff; ... mov x19,x8 -> x0 this, w1 item, x8 char[64] result (PC 0x140F50D40)
    {{"RarityStr", "_ZNK10NRadEngine8NRadGame19CR15NetRewardItemCS9RarityStrENS_18SCompactPoolHandleE", 0x02333f44,
      448},
     Confidence::kNameSignature, true, true},
    // ldr x9,[x0,#0xd0]; and x10,x1,#0xffff; ... mov x0,x8; bl CMemory::Fill(x8, 0, 64) -> same registers (PC 0x140F1B7E0)
    {{"AssignmentStr", "_ZNK10NRadEngine8NRadGame19CR15NetRewardItemCS13AssignmentStrENS_18SCompactPoolHandleE",
      0x02334104, 592},
     Confidence::kNameSignature, true, true},
    // str w1,[sp,#0x18]; ldr x8,[x0,#0xc0]; ... mov x20,x2 -> x0 canvas, w1 SUIPrimitiveID, x2 const float[3]
    // (PC 0x140727020)
    {{"SetColor", "_ZN10NRadEngine17CUICanvasInstance8SetColorENS_14SUIPrimitiveIDERKNS_8C3VectorE", 0x01a66018, 340},
     Confidence::kNameSignature, true, false},
    // SetItemRarity calls it as (canvas, id, 1) where PC calls 0x14071C820 element visible(canvas, id, on)
    {{"Enable", "_ZN10NRadEngine17CUICanvasInstance6EnableENS_14SUIPrimitiveIDEj", 0x01a66b2c, 232},
     Confidence::kNameSignature, true, false},
    // SetItemRarity calls it as (canvas, id, sprite) where PC calls 0x140727CE0 element sprite(canvas, id, sprite)
    {{"SetSpriteUV", "_ZN10NRadEngine17CUICanvasInstance11SetSpriteUVENS_14SUIPrimitiveIDENS_9CSymbol64E", 0x01a66850,
      348},
     Confidence::kNameSignature, true, false},
    // SetRarity calls it as x0 = item symbol, result x0 obj, x1 index (PC 0x140CE0BD0 resolve item: ItemRef{obj,index})
    {{"FindItem", "_ZN10NRadEngine8NRadGame19CR15NetRewardItemCS8FindItemENS_9CSymbol64E", 0x021312b4, 276},
     Confidence::kNameSignature, true, false},
    // SUIPrimitiveID::SUIPrimitiveID(unsigned): SetItemRarity builds the id from [element+0x60] with it
    {{"PrimitiveIdCtor", "_ZN10NRadEngine14SUIPrimitiveIDC1Ej", 0x028a6ee4, 8}, Confidence::kNameSignature, false,
     false},
    // SUIPrimitiveID::operator unsigned() const: SetColor indexes the element table with it
    {{"PrimitiveIdToUnsigned", "_ZNK10NRadEngine14SUIPrimitiveIDcvjEv", 0x028a6f24, 8}, Confidence::kNameSignature,
     false, false},
};

// ---- the item card script (PC: bin\win10\scripts\f762837db44bc4ea.dll; Quest: libf762837db44bc4ea.so, the asset
// "ui_cst_inf_item_panel" by echo-symbols). The Quest script is a node graph with named node classes and has no
// function shaped like PC's +0x1f940 / +0x32a0 among its exports. In its own symbol table (READ 2026-12-21):
// expression_2eeb386c_condition is PC's rarity getter, and execute_node_5b70d02f the grey default (0.855 = mov/movk).
constexpr uint64_t kCardRarityVaddr = 0x408b0;  // expression_2eeb386c_condition(EXECUTION_THREAD&, long long, float)
constexpr uint64_t kCardNodeColour = 0x30;      // float[3] in SETCOLORUINODE, as on PC
constexpr const char* kCardScript = "libf762837db44bc4ea.so";
constexpr const char* kCardScriptMd5 = "2546979c2f38c7f5f8ae2d3a813c0504";  // MEASURED, online-n1 copy

enum CardPinId : int { kCardRewardItemGet, kCardSetColorNode, kCardPinCount };
constexpr PinInfo kCardPins[kCardPinCount] = {
    // R15NETREWARDITEMEXPRESSION::Get(void*, long long, int, void*): the reward-item node's output getter (its
    // outputs include rarity/raritystr). x0 node, x1 output symbol, w2 kind, x3 out*. Candidate for PC +0x1f940.
    {{"CardRewardItemGet", "_ZN26R15NETREWARDITEMEXPRESSION3GetEPvxiS0_", 0x3dae4, 116}, Confidence::kCandidate, true,
     false},
    // SETCOLORUINODE::Execute(EXECUTION_THREAD&): x0 node, x1 thread. Candidate for PC +0x32a0 (the colour send).
    {{"CardSetColorNode", "_ZN14SETCOLORUINODE7ExecuteER16EXECUTION_THREAD", 0x43be4, 452}, Confidence::kCandidate,
     true, false},
};

}  // namespace evr::quest::cosmetics
