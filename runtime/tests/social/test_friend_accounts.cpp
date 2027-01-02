// The numbers the game gets for the friends (social/friend_accounts.h).
#include <gtest/gtest.h>

#include "social/friend_accounts.h"

using namespace evr_social;

namespace {
Friend Of(std::uint64_t key, const char* userId, const char* picture) {
  Friend f;
  f.id = key, f.userId = userId, f.name = userId, f.avatarUrl = picture;
  return f;
}
RpcReply Says(const char* body) {
  RpcReply r;
  r.ok = true, r.status = 200, r.body = body;
  return r;
}
}  // namespace

TEST(FriendAccounts, ThePictureHasTheNumber) {
  EXPECT_EQ(AccountFromPicture("https://cdn.discordapp.com/avatars/123456789012345678/a_1f.png?size=512"), 123456789012345678ULL);
  EXPECT_EQ(AccountFromPicture("https://cdn.discordapp.com/guilds/999999999999999999/users/1234567890123456789/avatars/1f.png"), 1234567890123456789ULL);
  for (const char* none : {"", "https://cdn.discordapp.com/embed/avatars/3.png", "https://cdn.discordapp.com/avatars/", "https://cdn.discordapp.com/avatars/12345/x.png",
                           "https://cdn.discordapp.com/avatars/123456789012345678", "https://cdn.discordapp.com/avatars/99999999999999999999/x.png",
                           "https://cdn.discordapp.com/avatars/123456789012345678x/x.png", "https://example.com/avatars/123456789012345678/x.png"})
    EXPECT_EQ(AccountFromPicture(none), 0u) << none;
}

/// A friend's page asks Atlas for the profile by the number the game was given: the panel's own key is no player there.
TEST(FriendAccounts, TheGameGetsTheAccountNotThePanelsKey) {
  Roster r;
  r.friends_ = {Of(11, "u-1", "https://cdn.discordapp.com/avatars/123456789012345678/x.png"), Of(12, "u-2", "")};
  EXPECT_EQ(r.GameIdAt(0), 11u) << "not known yet: an invite still finds the friend";
  FriendAccounts a;
  EXPECT_EQ(a.Apply(&r, 1000), std::vector<std::string>{"u-2"});
  EXPECT_EQ(r.GameIdAt(0), 123456789012345678ULL);
  EXPECT_TRUE(a.Learn("u-2", Says(R"({"id":"u-2","discord_id":"223456789012345678"})"), 1000));
  EXPECT_TRUE(a.Apply(&r, 1000).empty());
  EXPECT_EQ(r.GameIdAt(1), 223456789012345678ULL);
  EXPECT_EQ(r.GameIdAt(2), 0u);
  // The invite buttons give that number back, or the key the game read before.
  ASSERT_NE(r.FindGameId(223456789012345678ULL), nullptr);
  EXPECT_EQ(r.FindGameId(223456789012345678ULL)->userId, "u-2");
  EXPECT_EQ(r.FindGameId(12)->userId, "u-2");
  EXPECT_EQ(r.FindGameId(0), nullptr);
  EXPECT_EQ(r.FindGameId(5), nullptr);
}

TEST(FriendAccounts, AsksAFewAtATimeAndNotAgainAtOnce) {
  Roster r;
  for (int i = 0; i < 12; ++i) r.friends_.push_back(Of(static_cast<std::uint64_t>(i + 1), ("u-" + std::to_string(i)).c_str(), ""));
  FriendAccounts a;
  auto ask = a.Apply(&r, 1000);
  ASSERT_EQ(ask.size(), FriendAccounts::kAtOnce);
  RpcReply refused;
  refused.status = 403;
  for (const auto& u : ask) EXPECT_FALSE(a.Learn(u, refused, 1000));
  EXPECT_EQ(a.Apply(&r, 2000).front(), "u-5") << "the next ones";
  EXPECT_EQ(a.Apply(&r, 1000 + FriendAccounts::kAgainMs).front(), "u-0");
  for (const char* bad : {"", "[]", "{}", R"({"id":"u-9","discord_id":"223456789012345678"})", R"({"id":"u-0","discord_id":7})", R"({"id":"u-0","discord_id":"abc"})"})
    EXPECT_FALSE(a.Learn("u-0", Says(bad), 1000)) << bad;
}
