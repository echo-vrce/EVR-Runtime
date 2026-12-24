// The platform-free half of the Quest cosmetics feature: the Story rarity constants and the decisions the PC feature
// (runtime/src/cosmetics/cosmetics_pc.cpp) makes, written over a memory reader so they run in a test without a game.
//
// Names and logic follow cosmetics_pc.cpp: FieldAt, BoothField, Frame, ElementRgb, the label and source-line choice,
// and the tint bookkeeping (Tint/Untint). Only the memory access differs: every read goes through a Reader (in the
// game: process_vm_readv on our own process, so a bad pointer is a failed read, not a fault).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "evr/symbol.h"

namespace evr::quest::cosmetics {

// ---- the Story rarity (the same values as runtime/src/cosmetics/cosmetics_items.h; test_cosmetics_quest checks) ----
inline constexpr std::uint64_t kStoryRarity = evr::Symbol64("story");
static_assert(kStoryRarity == 0xE32DC7C9CD8056A9ULL, "NewCosmetics writes this rarity symbol");
inline constexpr const char* kStoryLabel = "Story";
inline constexpr const char* kStorySource = "Lone Echo Story Character";
inline constexpr const char* kStorySourceBooster = "Lone Echo Story Item";
inline constexpr std::uint64_t kBoosterType = evr::Symbol64("booster");
inline constexpr float kStoryFrameColour[3] = {0xFC / 255.0f, 0x00 / 255.0f, 0x87 / 255.0f};  // #FC0087

// ---- layouts (PC values READ from cosmetics_pc.cpp; Quest values READ from libr15's disassembly, README table) ----
inline constexpr std::size_t kRecordBytes = 664;       // 0x298: `madd ..., #0x298` in RarityStr and SetRarity
inline constexpr std::size_t kMidStride = 0x60;        // `mov w12, #0x60` in RarityStr
inline constexpr std::size_t kFieldSymbol = 0x00;      // the item's internal name symbol
inline constexpr std::size_t kFieldType = 0x68;
inline constexpr std::size_t kFieldRarity = 0x70;      // `ldr x9, [x9, #0x70]` in RarityStr
inline constexpr std::size_t kBoothIndex = 0xd0, kBoothRecords = 0xc0, kBoothMid = 0x100;
inline constexpr std::size_t kFrameCanvas = 0x48, kFrameElement = 0x50, kFrameSprites = 0x58, kFrameRarity = 0x60;
inline constexpr std::size_t kElementId = 0x60;        // `ldr w1, [x8, #0x60]` with x8 = this+0x50
inline constexpr std::size_t kItemCommonSprite = 0x08;      // SetItemRarity: Common/first two rarities -> +0x08
inline constexpr std::size_t kSelectedCommonSprite = 0x28;  // SetRarity: the same rarities -> +0x28
inline constexpr std::size_t kValidVtableSlot = 0x1d0;      // Quest (PC: 0x1c8): `ldr x8, [x8, #0x1d0]; blr x8`
inline constexpr std::size_t kCanvasElements = 0x90, kCanvasCount = 0xc0, kElementBytes = 0xe0, kElementType = 0x08,
                             kElementRgb = 0x78;

// Reads n bytes at addr into out; false when any byte is unreadable (or addr is 0).
using Reader = bool (*)(std::uint64_t addr, void* out, std::size_t n);

template <typename T>
bool ReadAt(Reader rd, std::uint64_t at, T* out) {
  return at != 0 && rd(at, out, sizeof(T));
}
inline std::uint64_t Ptr(Reader rd, std::uint64_t at) {
  std::uint64_t p = 0;
  return ReadAt(rd, at, &p) ? p : 0;
}

// An item record's u64 field: item -> u16 index table (stride 4) -> u16 (stride 0x60) -> 664-byte record.
inline bool FieldAt(Reader rd, std::uint64_t index, std::uint64_t mid, std::uint64_t records, std::uint16_t item,
                    std::size_t field, std::uint64_t* out) {
  std::uint16_t a = 0, b = 0;
  return index != 0 && mid != 0 && records != 0 && ReadAt(rd, index + std::uint64_t{item} * 4, &a) &&
         ReadAt(rd, mid + std::uint64_t{a} * kMidStride, &b) &&
         ReadAt(rd, records + std::uint64_t{b} * kRecordBytes + field, out);
}
// The same from a booth list object (RarityStr / AssignmentStr `this`; on Quest CR15NetRewardItemCS).
inline bool BoothField(Reader rd, std::uint64_t self, std::uint16_t item, std::size_t field, std::uint64_t* out) {
  return FieldAt(rd, Ptr(rd, self + kBoothIndex), Ptr(rd, self + kBoothMid), Ptr(rd, Ptr(rd, self + kBoothRecords)),
                 item, field, out);
}

// The canvas, element id and the sprite at `common` of a frame behaviour.
struct FrameRef {
  std::uint64_t canvas = 0;
  std::uint32_t id = 0;
  std::uint64_t sprite = 0;
};
inline bool Frame(Reader rd, std::uint64_t self, std::size_t common, FrameRef* f) {
  const std::uint64_t c = Ptr(rd, self + kFrameCanvas), element = Ptr(rd, self + kFrameElement),
                      sprites = Ptr(rd, self + kFrameSprites);
  if (c == 0 || element == 0 || sprites == 0 || !ReadAt(rd, element + kElementId, &f->id) ||
      !ReadAt(rd, sprites + common, &f->sprite))
    return false;
  f->canvas = c;
  return true;
}

// CUICanvasInstance: elements at +0x90 (0xe0 each), count at +0xc0; element types 1-3 keep rgb at +0x78.
// `index` is the element's index (SUIPrimitiveID's unsigned value on Quest).
inline bool ElementRgb(Reader rd, std::uint64_t canvas, std::uint32_t index, float rgb[3]) {
  std::uint32_t count = 0;
  int type = 0;
  const std::uint64_t elements = Ptr(rd, canvas + kCanvasElements);
  if (!ReadAt(rd, canvas + kCanvasCount, &count) || index >= count || elements == 0) return false;
  const std::uint64_t e = elements + std::uint64_t{index} * kElementBytes;
  if (!ReadAt(rd, e + kElementType, &type) || type < 1 || type > 3) return false;
  return rd(e + kElementRgb, rgb, 12);
}

// The 64-byte fixed string the game's text functions return (through x8 on AArch64).
struct Text64 {
  char s[64];
};
inline void WriteText(Text64* out, const char* text, std::size_t n) {
  std::memset(out->s, 0, sizeof(out->s));
  std::memcpy(out->s, text, n < 63 ? n : 63);
}

// RarityLabelHook's decision: the label to write, or nullptr to keep the game's.
inline const char* StoryLabelFor(Reader rd, std::uint64_t self, std::uint16_t item) {
  std::uint64_t rarity = 0;
  return BoothField(rd, self, item, kFieldRarity, &rarity) && rarity == kStoryRarity ? kStoryLabel : nullptr;
}

// AssignmentStrHook's decision: a CDN item's source line first, else a Story item's line; false = keep the game's.
inline bool SourceLineFor(Reader rd, std::uint64_t self, std::uint16_t item,
                          const std::map<std::uint64_t, std::string>& sources, std::string* line) {
  std::uint64_t sym = 0, rarity = 0, type = 0;
  if (!BoothField(rd, self, item, kFieldSymbol, &sym)) return false;
  const auto it = sources.find(sym);
  if (it != sources.end()) return *line = it->second, true;
  if (BoothField(rd, self, item, kFieldRarity, &rarity) && rarity == kStoryRarity) {
    *line = BoothField(rd, self, item, kFieldType, &type) && type == kBoosterType ? kStorySourceBooster : kStorySource;
    return true;
  }
  return false;
}

// SetSelectedRarityHook's rarity: from the item FindItem resolved (obj, index), after its vtable's valid(index).
inline std::uint64_t SelectedRarity(Reader rd, std::uint64_t obj, std::uint32_t index, bool valid) {
  std::uint64_t rarity = 0;
  if (obj != 0 && valid)
    FieldAt(rd, Ptr(rd, obj + kBoothIndex), Ptr(rd, obj + kBoothMid), Ptr(rd, Ptr(rd, obj + kBoothRecords)),
            static_cast<std::uint16_t>(index), kFieldRarity, &rarity);
  return rarity;
}

/// The item card's default text colour, 0.855 three times.
inline bool IsCardGrey(const std::uint32_t (&rgb)[3]) {
  return rgb[0] == 0x3f5adadc && rgb[1] == rgb[0] && rgb[2] == rgb[0];
}

// Tint bookkeeping: a tinted element's own colour is saved once and handed back when it next shows another rarity.
class TintTable {
 public:
  static constexpr std::size_t kMax = 256;
  struct Entry {
    std::uint64_t canvas;
    std::uint32_t id;
    float rgb[3];
  };
  // Remember (canvas, id)'s colour unless known or full. Returns true when it was added.
  bool Save(std::uint64_t canvas, std::uint32_t id, const float rgb[3]) {
    for (const Entry& e : entries_)
      if (e.canvas == canvas && e.id == id) return false;
    if (entries_.size() >= kMax) return false;
    Entry e{canvas, id, {rgb[0], rgb[1], rgb[2]}};
    entries_.push_back(e);
    return true;
  }
  bool Known(std::uint64_t canvas, std::uint32_t id) const {
    for (const Entry& e : entries_)
      if (e.canvas == canvas && e.id == id) return true;
    return false;
  }
  // Take (canvas, id)'s saved colour out of the table; false when it was not tinted.
  bool Take(std::uint64_t canvas, std::uint32_t id, float rgb[3]) {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
      if (entries_[i].canvas != canvas || entries_[i].id != id) continue;
      std::memcpy(rgb, entries_[i].rgb, 12);
      entries_[i] = entries_.back();
      entries_.pop_back();
      return true;
    }
    return false;
  }
  std::size_t size() const { return entries_.size(); }

 private:
  std::vector<Entry> entries_;
};

}  // namespace evr::quest::cosmetics
