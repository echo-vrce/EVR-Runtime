#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "menu/region_labels.h"

namespace {

using namespace evr_regions;

const char* const kStock[] = {"US EAST", "US CENTRAL NORTH", "EU WEST", "ASIA SOUTH", "US WEST", "US CENTRAL SOUTH",
                              "US EAST", "AUSTRALIA", "JAPAN", "EU CENTRAL", "LATIN AMERICA"};

// A table shaped like the wizard's: the first key, the 11 region keys, then other strings, 31 in all.
std::vector<std::uint8_t> MakeTable() {
  std::vector<std::uint64_t> keys{kTableFirstKey};
  std::vector<std::string> texts{"ADVANCED"};
  for (std::size_t i = 0; i < kRegionCount; ++i) {
    keys.push_back(kRegionKeys[i]);
    texts.push_back(kStock[i]);
  }
  while (keys.size() < kTableCount) {
    keys.push_back(0x7000000000000000ULL + keys.size());
    texts.push_back("OTHER " + std::to_string(keys.size()));
  }
  std::vector<std::uint8_t> t;
  auto put32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) t.push_back(static_cast<std::uint8_t>(v >> (8 * i))); };
  auto put64 = [&](std::uint64_t v) { for (int i = 0; i < 8; ++i) t.push_back(static_cast<std::uint8_t>(v >> (8 * i))); };
  put32(kTableCount);
  for (auto k : keys) put64(k);
  put32(kTableCount);
  std::uint32_t at = 0;
  for (const auto& s : texts) {
    put32(at);
    at += static_cast<std::uint32_t>(s.size() + 1);
  }
  put32(at);
  for (const auto& s : texts) t.insert(t.end(), s.c_str(), s.c_str() + s.size() + 1);
  return t;
}

std::string Text(const std::vector<std::uint8_t>& t, const Layout& l, std::uint64_t key) {
  const int i = KeyIndex(t.data(), l, key);
  return reinterpret_cast<const char*>(t.data() + l.poolAt + Read32(t.data() + l.offsetsAt + std::size_t(i) * 4));
}

TEST(RegionLabels, Names) {
  EXPECT_EQ(RegionLabel("gb-eng-london", "London, ENG, GB"), "GB London");
  EXPECT_EQ(RegionLabel("us-tx-dallas", ""), "US Dallas");
  EXPECT_EQ(RegionLabel("jp", ""), "JP");
  EXPECT_EQ(RegionLabel("us-ca-sanfrancisco", "San Francisco Bay Area, CA, US"), "US San Francisco");
}

TEST(RegionLabels, ParsesOnlyTheWizardTable) {
  auto t = MakeTable();
  const Layout l = Parse(t.data(), t.size());
  ASSERT_TRUE(l.ok);
  EXPECT_EQ(l.size, t.size());
  t[4] ^= 1;  // another first key
  EXPECT_FALSE(Parse(t.data(), t.size()).ok);
  auto u = MakeTable();
  EXPECT_FALSE(Parse(u.data(), u.size() - 1).ok);
}

TEST(RegionLabels, EveryPickerKeyShowsALiveRegion) {
  auto t = MakeTable();
  const Layout l = Parse(t.data(), t.size());
  const auto slots = StockSlots(t.data(), l);
  ASSERT_EQ(slots.size(), kRegionCount);
  const std::vector<std::string> labels{"GB London", "US Dallas", kAutoLabel};
  const auto out = Apply(t.data(), l, slots, labels);
  EXPECT_EQ(out, labels);
  std::set<std::string> seen;
  for (auto key : kRegionKeys) {
    const std::string s = Text(t, l, key);
    EXPECT_TRUE(s == "GB London" || s == "US Dallas" || s == kAutoLabel) << s;
    seen.insert(s);
  }
  EXPECT_EQ(seen.size(), 3u);
  EXPECT_EQ(Text(t, l, kTableFirstKey), "ADVANCED");  // the others stay
  EXPECT_EQ(Text(t, l, 0x7000000000000000ULL + 13), "OTHER 14");
  EXPECT_TRUE(Parse(t.data(), t.size()).ok);
  EXPECT_TRUE(StockSlots(t.data(), Parse(t.data(), t.size())).empty());  // changed now: slots come from the stock copy
}

TEST(RegionLabels, AgainWithTheStockSlotsReplacesTheLabels) {
  auto t = MakeTable();
  const Layout l = Parse(t.data(), t.size());
  const auto slots = StockSlots(t.data(), l);
  Apply(t.data(), l, slots, {"GB London", kAutoLabel});
  Apply(t.data(), l, slots, {"DE Frankfurt"});
  for (auto key : kRegionKeys) EXPECT_EQ(Text(t, l, key), "DE Frankfurt");
}

TEST(RegionLabels, TooManyOrTooLongStillFits) {
  auto t = MakeTable();
  const Layout l = Parse(t.data(), t.size());
  const auto slots = StockSlots(t.data(), l);
  std::vector<std::string> labels;
  for (int i = 0; i < 20; ++i) labels.push_back("XX City Number " + std::to_string(i));
  const auto out = Apply(t.data(), l, slots, labels);
  ASSERT_FALSE(out.empty());
  for (auto key : kRegionKeys) {
    const std::string s = Text(t, l, key);
    EXPECT_FALSE(s.empty());
    EXPECT_LE(s.size(), kMaxLabel);
  }
  EXPECT_EQ(Text(t, l, kTableFirstKey), "ADVANCED");
}

}  // namespace
