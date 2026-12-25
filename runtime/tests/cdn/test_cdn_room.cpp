#include "cdn/cdn_room.h"

#include <gtest/gtest.h>

namespace {

using namespace evr_cdn;
constexpr std::uint64_t kMb = 1ull << 20;

TEST(CdnRoom, TheRestTheUnpackedCopyAndTheSpare) {
  EXPECT_EQ(RoomNeeded(661 * kMb, 0, 512 * kMb), 1834 * kMb);  // the Christmas lobby, a player's log of 2026-12-25
  EXPECT_EQ(RoomNeeded(661 * kMb, 600 * kMb, 512 * kMb), 1234 * kMb);
  EXPECT_EQ(RoomNeeded(661 * kMb, 661 * kMb, 0), 661 * kMb);  // whole: it still has to be unpacked
}

TEST(CdnRoom, WaitsUntilThereIsRoom) {
  Shortage s;
  EXPECT_FALSE(s.Still("a", 0));  // never looked at
  EXPECT_FALSE(s.Fits("a", 1834, 668));
  EXPECT_EQ(s.Bytes(668), 1166u);
  EXPECT_TRUE(s.Still("a", 1833));
  EXPECT_FALSE(s.Still("a", 1834));
  EXPECT_EQ(s.Bytes(0), 0u);  // it is being downloaded: no longer counted
}

TEST(CdnRoom, SaysTheMostThatIsMissing) {
  Shortage s;
  EXPECT_TRUE(s.Fits("small", 100, 500));
  EXPECT_FALSE(s.Fits("a", 900, 500));
  EXPECT_FALSE(s.Fits("b", 700, 500));
  EXPECT_EQ(s.Bytes(500), 400u);
  EXPECT_EQ(s.Bytes(800), 100u);
  EXPECT_EQ(s.Bytes(900), 0u);
}

TEST(CdnRoom, RanFullThoughItShouldFitIsNotTriedForever) {
  Shortage s;
  s.RanFull("a", 1000, 5000, 600);
  EXPECT_TRUE(s.Still("a", 5000));
  EXPECT_EQ(s.Bytes(5000), 600u);
  EXPECT_FALSE(s.Still("a", 5600));
  s.RanFull("b", 1000, 10, 600);  // full in the plain way
  EXPECT_EQ(s.Bytes(10), 990u);
  s.RanFull("c", 0, 5000, 0);  // of unknown size
  EXPECT_TRUE(s.Still("c", 5000));
}

}  // namespace
