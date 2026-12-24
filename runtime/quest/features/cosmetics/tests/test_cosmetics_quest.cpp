// The Quest cosmetics feature's pure logic (cosmetics_logic.h) over a fake memory: the PC decisions (Story label,
// source lines, selected-frame rarity, frames, element colour, tint bookkeeping) and the constants shared with
// runtime/src/cosmetics/cosmetics_items.h.
#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "cosmetics/cosmetics_items.h"
#include "features/cosmetics/cosmetics_logic.h"
#include "features/cosmetics/cosmetics_pins.h"

namespace c = evr::quest::cosmetics;

namespace {

// Fake address space: regions at fixed addresses; a read must fall inside one region.
std::map<std::uint64_t, std::vector<std::uint8_t>> g_mem;
int g_reads = 0;
bool FakeRead(std::uint64_t addr, void* out, std::size_t n) {
  ++g_reads;
  auto it = g_mem.upper_bound(addr);
  if (it == g_mem.begin()) return false;
  --it;
  if (addr < it->first || addr + n > it->first + it->second.size()) return false;
  std::memcpy(out, it->second.data() + (addr - it->first), n);
  return true;
}
template <typename T>
void Put(std::uint64_t addr, T v) {
  auto it = g_mem.upper_bound(addr);
  --it;
  ASSERT_LE(addr + sizeof(T), it->first + it->second.size());
  std::memcpy(it->second.data() + (addr - it->first), &v, sizeof(T));
}
void Region(std::uint64_t at, std::size_t n) { g_mem[at] = std::vector<std::uint8_t>(n, 0); }

// A booth list object at 0x10000 with three items: 0 = Story chassis, 1 = Story booster, 2 = Legendary, and
// item 3's index entry points past the mid table (unreadable).
constexpr std::uint64_t kSelf = 0x10000, kIndex = 0x20000, kMid = 0x30000, kRecPtr = 0x40000, kRecs = 0x50000;
constexpr std::uint64_t kLegendary = 0x1234;
void Booth() {
  g_mem.clear();
  Region(kSelf, 0x200);
  Region(kIndex, 0x100);
  Region(kMid, 0x60 * 8);
  Region(kRecPtr, 8);
  Region(kRecs, c::kRecordBytes * 8);
  Put<std::uint64_t>(kSelf + 0xd0, kIndex);
  Put<std::uint64_t>(kSelf + 0x100, kMid);
  Put<std::uint64_t>(kSelf + 0xc0, kRecPtr);
  Put<std::uint64_t>(kRecPtr, kRecs);
  // item i -> mid slot (i + 2) -> record (5 - i): scrambled so a wrong stride or table reads a wrong record
  for (std::uint16_t i = 0; i < 3; ++i) {
    Put<std::uint16_t>(kIndex + i * 4, i + 2);
    Put<std::uint16_t>(kMid + (i + 2) * 0x60, 5 - i);
  }
  Put<std::uint16_t>(kIndex + 3 * 4, 200);  // mid slot 200: outside the mid region
  const std::uint64_t syms[3] = {evr::Symbol64("rwd_chassis_le2_delta_a"), evr::Symbol64("rwd_booster_le2_delta_a"),
                                 evr::Symbol64("rwd_chassis_body_s11_a")};
  const std::uint64_t rar[3] = {c::kStoryRarity, c::kStoryRarity, kLegendary};
  const std::uint64_t typ[3] = {evr::Symbol64("chassis"), c::kBoosterType, evr::Symbol64("chassis")};
  for (int i = 0; i < 3; ++i) {
    const std::uint64_t r = kRecs + (5 - i) * c::kRecordBytes;
    Put<std::uint64_t>(r + c::kFieldSymbol, syms[i]);
    Put<std::uint64_t>(r + c::kFieldType, typ[i]);
    Put<std::uint64_t>(r + c::kFieldRarity, rar[i]);
  }
}

}  // namespace

TEST(CosmeticsQuest, ConstantsMatchThePcFeature) {
  EXPECT_EQ(c::kStoryRarity, evr_cosmetics::kStoryRarity);
  EXPECT_STREQ(c::kStoryLabel, evr_cosmetics::kStoryLabel);
  EXPECT_STREQ(c::kStorySource, evr_cosmetics::kStorySource);
  EXPECT_STREQ(c::kStorySourceBooster, evr_cosmetics::kStorySourceBooster);
  EXPECT_EQ(c::kBoosterType, evr_cosmetics::kBoosterType);
  for (int i = 0; i < 3; ++i) EXPECT_EQ(c::kStoryFrameColour[i], evr_cosmetics::kStoryFrameColour[i]);
  EXPECT_EQ(c::kRecordBytes, evr_cdn::kEntryBytes);  // the item list's on-disk entry = the in-memory record
}

TEST(CosmeticsQuest, PinsTable) {
  for (const auto& p : c::kPins) {
    EXPECT_NE(p.pin.mangled, nullptr);
    EXPECT_GT(p.pin.vaddr, 0x1000000u) << p.pin.label;
    EXPECT_LT(p.pin.vaddr, 0x35f89e8u) << p.pin.label;  // inside libr15's text (file offset == vaddr below this)
    EXPECT_FALSE(p.hook && p.pin.size < 16) << p.pin.label << ": too short to hook";
  }
  EXPECT_TRUE(c::kPins[c::kRarityStr].x8_result && c::kPins[c::kAssignmentStr].x8_result);
  for (const auto& p : c::kCardPins) EXPECT_EQ(p.confidence, c::Confidence::kCandidate);
  EXPECT_EQ(sizeof(c::Text64), 64u);
}

TEST(CosmeticsQuest, BoothFieldWalksIndexMidRecord) {
  Booth();
  std::uint64_t v = 0;
  ASSERT_TRUE(c::BoothField(&FakeRead, kSelf, 2, c::kFieldRarity, &v));
  EXPECT_EQ(v, kLegendary);
  ASSERT_TRUE(c::BoothField(&FakeRead, kSelf, 1, c::kFieldType, &v));
  EXPECT_EQ(v, c::kBoosterType);
  EXPECT_FALSE(c::BoothField(&FakeRead, kSelf, 3, c::kFieldRarity, &v));  // unreadable mid slot
  EXPECT_FALSE(c::BoothField(&FakeRead, 0x999000, 0, c::kFieldRarity, &v));  // unreadable object
}

TEST(CosmeticsQuest, StoryLabel) {
  Booth();
  EXPECT_STREQ(c::StoryLabelFor(&FakeRead, kSelf, 0), "Story");
  EXPECT_STREQ(c::StoryLabelFor(&FakeRead, kSelf, 1), "Story");
  EXPECT_EQ(c::StoryLabelFor(&FakeRead, kSelf, 2), nullptr);  // Legendary: the game's label
  EXPECT_EQ(c::StoryLabelFor(&FakeRead, kSelf, 3), nullptr);  // unreadable: the game's label
}

TEST(CosmeticsQuest, SourceLines) {
  Booth();
  std::map<std::uint64_t, std::string> sources;
  std::string line;
  ASSERT_TRUE(c::SourceLineFor(&FakeRead, kSelf, 0, sources, &line));
  EXPECT_EQ(line, "Lone Echo Story Character");
  ASSERT_TRUE(c::SourceLineFor(&FakeRead, kSelf, 1, sources, &line));
  EXPECT_EQ(line, "Lone Echo Story Item");
  EXPECT_FALSE(c::SourceLineFor(&FakeRead, kSelf, 2, sources, &line));
  // A CDN source line wins over the Story line and applies to any rarity.
  sources[evr::Symbol64("rwd_chassis_le2_delta_a")] = "Season 9 Pass";
  sources[evr::Symbol64("rwd_chassis_body_s11_a")] = "Series 11";
  ASSERT_TRUE(c::SourceLineFor(&FakeRead, kSelf, 0, sources, &line));
  EXPECT_EQ(line, "Season 9 Pass");
  ASSERT_TRUE(c::SourceLineFor(&FakeRead, kSelf, 2, sources, &line));
  EXPECT_EQ(line, "Series 11");
  EXPECT_FALSE(c::SourceLineFor(&FakeRead, kSelf, 3, sources, &line));
}

TEST(CosmeticsQuest, WriteTextTruncatesAt63) {
  c::Text64 t;
  std::memset(t.s, 'x', 64);
  c::WriteText(&t, "Story", 5);
  EXPECT_STREQ(t.s, "Story");
  EXPECT_EQ(t.s[63], 0);
  const std::string longer(100, 'a');
  c::WriteText(&t, longer.data(), longer.size());
  EXPECT_EQ(std::strlen(t.s), 63u);
}

TEST(CosmeticsQuest, SelectedRarityFromResolvedItem) {
  Booth();  // the resolved object has the same layout as the booth object (Quest SetRarity: +0xd0, +0xc0, +0x100)
  EXPECT_EQ(c::SelectedRarity(&FakeRead, kSelf, 0, true), c::kStoryRarity);
  EXPECT_EQ(c::SelectedRarity(&FakeRead, kSelf, 2, true), kLegendary);
  EXPECT_EQ(c::SelectedRarity(&FakeRead, kSelf, 0, false), 0u);  // valid() said no
  EXPECT_EQ(c::SelectedRarity(&FakeRead, 0, 0, true), 0u);
  EXPECT_EQ(c::SelectedRarity(&FakeRead, kSelf, 0x10000 + 0, true), c::kStoryRarity);  // index is cut to u16
}

TEST(CosmeticsQuest, FrameAndElementRgb) {
  g_mem.clear();
  const std::uint64_t self = 0x1000, canvas = 0x2000, element = 0x3000, sprites = 0x4000, elems = 0x5000;
  Region(self, 0x80);
  Region(canvas, 0x100);
  Region(element, 0x80);
  Region(sprites, 0x60);
  Region(elems, 0xe0 * 4);
  Put<std::uint64_t>(self + 0x48, canvas);
  Put<std::uint64_t>(self + 0x50, element);
  Put<std::uint64_t>(self + 0x58, sprites);
  Put<std::uint32_t>(element + 0x60, 2);
  Put<std::uint64_t>(sprites + 0x08, 0xC0FFEE);
  Put<std::uint64_t>(sprites + 0x28, 0xBEEF);
  c::FrameRef f;
  ASSERT_TRUE(c::Frame(&FakeRead, self, c::kItemCommonSprite, &f));
  EXPECT_EQ(f.canvas, canvas);
  EXPECT_EQ(f.id, 2u);
  EXPECT_EQ(f.sprite, 0xC0FFEEu);
  ASSERT_TRUE(c::Frame(&FakeRead, self, c::kSelectedCommonSprite, &f));
  EXPECT_EQ(f.sprite, 0xBEEFu);
  EXPECT_FALSE(c::Frame(&FakeRead, 0x777000, c::kItemCommonSprite, &f));

  Put<std::uint64_t>(canvas + 0x90, elems);
  Put<std::uint32_t>(canvas + 0xc0, 3);
  Put<int>(elems + 2 * 0xe0 + 8, 1);
  const float rgb[3] = {0.25f, 0.5f, 0.75f};
  for (int i = 0; i < 3; ++i) Put<float>(elems + 2 * 0xe0 + 0x78 + i * 4, rgb[i]);
  float got[3] = {};
  ASSERT_TRUE(c::ElementRgb(&FakeRead, canvas, 2, got));
  EXPECT_EQ(got[1], 0.5f);
  EXPECT_FALSE(c::ElementRgb(&FakeRead, canvas, 3, got));  // index == count
  Put<int>(elems + 2 * 0xe0 + 8, 4);
  EXPECT_FALSE(c::ElementRgb(&FakeRead, canvas, 2, got));  // type 4 keeps no rgb there
}

TEST(CosmeticsQuest, TintTableSavesOnceAndGivesBack) {
  c::TintTable t;
  const float a[3] = {1, 2, 3}, b[3] = {7, 8, 9};
  EXPECT_TRUE(t.Save(0x10, 1, a));
  EXPECT_FALSE(t.Save(0x10, 1, b));  // known: the first (original) colour is kept
  EXPECT_TRUE(t.Save(0x10, 2, b));
  float got[3] = {};
  ASSERT_TRUE(t.Take(0x10, 1, got));
  EXPECT_EQ(got[0], 1.0f);
  EXPECT_FALSE(t.Take(0x10, 1, got));  // handed back once
  EXPECT_FALSE(t.Take(0x20, 2, got));  // another canvas
  EXPECT_EQ(t.size(), 1u);
  for (std::uint32_t i = 0; i < 400; ++i) t.Save(0x30, i, a);
  EXPECT_EQ(t.size(), c::TintTable::kMax);
}

// The item card: only the grey default is replaced (0.855 three times); every rarity with a colour of its own keeps it.
TEST(CosmeticsQuest, OnlyTheCardsGreyBecomesPink) {
  const float grey[3] = {0.85490203f, 0.85490203f, 0.85490203f}, other[3] = {0.85490203f, 0.5f, 0.85490203f};
  std::uint32_t w[3];
  std::memcpy(w, grey, sizeof w);
  EXPECT_TRUE(evr::quest::cosmetics::IsCardGrey(w));
  std::memcpy(w, other, sizeof w);
  EXPECT_FALSE(evr::quest::cosmetics::IsCardGrey(w));
}
