// Where the friends panel's rows and bands stand (friends/friends_layout.h), and the order of the friends in them.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "friends/friends_layout.h"
#include "social/presence.h"

namespace fl = nevr_friends_layout;
using evr_social::Friend;
using evr_social::Group;
using evr_social::Where;

namespace {
std::vector<Friend> Many(int lobby, int online, int offline) {
  std::vector<Friend> all;
  std::uint64_t id = 1;
  const auto add = [&](int n, bool on, Where w) {
    for (int i = 0; i < n; ++i, ++id) {
      Friend f;
      f.id = id;
      f.userId = "u" + std::to_string(id);
      f.name = f.userId;
      f.online = on;
      f.where = w;
      all.push_back(f);
    }
  };
  add(lobby, true, Where::kLobby);
  add(online, true, Where::kMenu);
  add(offline, false, Where::kUnknown);
  return all;
}
}  // namespace

TEST(FriendsLayout, GroupsUnderTheirBandsAndEmptyOnesLeftOut) {
  const auto all = Many(1, 0, 2);
  const auto pages = fl::Plan(all);
  ASSERT_EQ(pages.size(), 1u);
  ASSERT_EQ(pages[0].bands.size(), 2u);
  EXPECT_EQ(pages[0].bands[0].group, Group::kLobby);
  EXPECT_EQ(pages[0].bands[1].group, Group::kOffline);
  EXPECT_EQ(fl::BandText(Group::kOffline, all), "OFFLINE (2)");
  EXPECT_EQ(pages[0].bands[0].y, fl::kListTop);
  EXPECT_EQ(pages[0].rows[0].y, fl::kListTop + fl::kBandPitch);
  EXPECT_EQ(fl::Plan({}).size(), 1u);
}

TEST(FriendsLayout, EveryFriendOnceNothingOverlapsNothingBelowTheList) {
  for (int a = 0; a < 9; ++a)
    for (int b = 0; b < 9; ++b)
      for (int c = 0; c < 12; ++c) {
        const auto all = Many(a, b, c);
        std::uint32_t next = 0;
        for (const fl::Page& p : fl::Plan(all)) {
          EXPECT_LE(p.rows.size(), fl::kRows);
          EXPECT_LE(p.bands.size(), fl::kBands);
          if (!all.empty()) ASSERT_FALSE(p.rows.empty());
          for (std::size_t i = 0; i < p.rows.size(); ++i) {
            EXPECT_EQ(p.rows[i].index, next++);
            EXPECT_LE(p.rows[i].y + fl::kRowHeight, fl::kListBottom);
            if (i > 0) EXPECT_GE(p.rows[i].y, p.rows[i - 1].y + fl::kRowPitch);
            Group over = Group::kOffline;
            float at = -1;
            for (const fl::Band& band : p.bands)
              if (band.y < p.rows[i].y && band.y > at) over = band.group, at = band.y;
            EXPECT_EQ(over, evr_social::GroupOf(all[p.rows[i].index]));
            EXPECT_GE(p.rows[i].y, at + fl::kBandPitch);
          }
        }
        EXPECT_EQ(next, all.size());
      }
}

TEST(Presence, PutsFriendsWhereAtlasSaysAndSorts) {
  evr_social::Roster r;
  r.friends_ = Many(0, 3, 1);
  for (auto& f : r.friends_) f.where = Where::kUnknown;
  EXPECT_FALSE(evr_social::ApplyPresence("oops", &r));
  EXPECT_STREQ(r.StatusTextAt(0), "");
  ASSERT_TRUE(evr_social::ApplyPresence(
      R"({"friends":[{"id":"u3","where":"lobby"},{"id":"u1","where":"match"},{"id":"zz","where":"menu"},{"id":4}]})", &r));
  EXPECT_EQ(r.friends_[0].userId, "u3");
  EXPECT_STREQ(r.StatusTextAt(0), "IN LOBBY");
  EXPECT_STREQ(r.StatusTextAt(1), "IN MATCH");
  EXPECT_EQ(r.friends_[2].userId, "u2");
  EXPECT_TRUE(r.friends_[2].online);
  EXPECT_FALSE(r.friends_[3].online);
}
