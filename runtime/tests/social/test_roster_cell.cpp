// roster_cell.h: the friends list, replaced on one thread while others read it.
#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "social/roster_cell.h"

namespace {
using namespace evr_social;

/// `count` friends, all named after `round`, too long for a string's own buffer.
std::shared_ptr<Roster> Made(int round, int count) {
  auto r = std::make_shared<Roster>();
  for (int i = 0; i < count; ++i) {
    Friend f;
    f.id = static_cast<std::uint64_t>(i + 1);
    f.name = "a friend with a long name, round " + std::to_string(round);
    r->friends_.push_back(f);
  }
  return r;
}

TEST(RosterCell, AFetchedListIsUsedFromTheNextAdopt) {
  RosterCell cell;
  EXPECT_EQ(cell.Get()->Count(), 0u);
  cell.Fetched(Made(1, 3));
  EXPECT_EQ(cell.Get()->Count(), 0u);
  cell.Adopt();
  EXPECT_EQ(cell.Get()->Count(), 3u);
  const auto same = cell.Get();
  cell.Adopt();
  EXPECT_EQ(cell.Get(), same);  // nothing new: the same list
}

TEST(RosterCell, ARemovedFriendGoesAndAHeldListStays) {
  RosterCell cell;
  cell.Fetched(Made(1, 3));
  cell.Adopt();
  const auto held = cell.Get();
  const char* name = held->NameAt(1);
  cell.Remove(2);
  EXPECT_EQ(cell.Get()->Count(), 3u);
  cell.Adopt();
  EXPECT_EQ(cell.Get()->Count(), 2u);
  EXPECT_EQ(cell.Get()->friends_[1].id, 3u);
  EXPECT_EQ(held->Count(), 3u);
  EXPECT_STREQ(name, "a friend with a long name, round 1");
  cell.Remove(1);
  cell.Fetched(Made(2, 3));  // fetched before Atlas dropped the friend
  cell.Adopt();
  EXPECT_EQ(cell.Get()->Count(), 2u);
}

TEST(RosterCell, ReadWhileItIsReplaced) {
  RosterCell cell;
  std::atomic<bool> stop{false};
  std::atomic<int> wrong{0};
  std::vector<std::thread> readers;
  for (int t = 0; t < 6; ++t)
    readers.emplace_back([&] {
      while (!stop) {
        const auto roster = cell.Get();
        for (std::uint32_t i = 0; i < roster->Count(); ++i)  // one list, from one round
          if (std::string(roster->NameAt(i)) != roster->friends_[0].name) ++wrong;
      }
    });
  for (int round = 0; round < 20000; ++round) {
    if (round % 3 != 0) cell.Fetched(Made(round, 1 + round % 40));
    else cell.Remove(static_cast<std::uint64_t>(1 + round % 40));
    cell.Adopt();
  }
  stop = true;
  for (std::thread& t : readers) t.join();
  EXPECT_EQ(wrong, 0);
}
}  // namespace
