// Asking a friend in a game to let us join their party (party/party_request.h).
#include <gtest/gtest.h>

#include "party/party_request.h"

using namespace evr_party;

namespace {
int Frames(FriendRequests& r, std::uint64_t& now, std::uint64_t ms) {
  int popups = 0;
  for (std::uint64_t t = 0; t < ms; t += 10, now += 10) popups += r.Tick(false, now) ? 1 : 0;
  return popups;
}
}  // namespace

TEST(PartyRequest, GoesBeforeFriendRequestsAndHasItsOwnText) {
  FriendRequests r;
  std::uint64_t now = 1000;
  r.Fetched({{"f", "Friend"}});
  r.Fetched({{"p", "Joiner", Ask::kParty, "1"}}, Ask::kParty);
  EXPECT_EQ(Frames(r, now, 5000), 1);
  ASSERT_NE(r.Shown(), nullptr);
  EXPECT_EQ(r.Shown()->name, "Joiner");
  EXPECT_EQ(r.TextFor(), Ask::kParty);
  const FriendAnswer a = r.Answer(true, now);
  EXPECT_EQ(a.kind, Ask::kParty);
  EXPECT_EQ(a.userId, "p");
  r.Fetched({{"p", "Joiner", Ask::kParty, "1"}}, Ask::kParty);  // still listed: not asked again
  EXPECT_EQ(Frames(r, now, 10000), 1);
  EXPECT_EQ(r.TextFor(), Ask::kFriend);
}

TEST(PartyRequest, TheSamePlayerMayAskAgainAndBothKindsStayApart) {
  FriendRequests r;
  std::uint64_t now = 1000;
  r.Fetched({{"p", "Joiner", Ask::kParty, "1"}}, Ask::kParty);
  EXPECT_EQ(Frames(r, now, 5000), 1);
  r.Fetched({}, Ask::kFriend);  // the friend list does not withdraw a party request
  EXPECT_EQ(Frames(r, now, 100), 0);
  ASSERT_NE(r.Shown(), nullptr);
  r.Answer(false, now);
  r.Fetched({{"p", "Joiner", Ask::kParty, "2"}}, Ask::kParty);
  EXPECT_EQ(Frames(r, now, 10000), 1);
  r.Fetched({}, Ask::kParty);  // it ran out
  Frames(r, now, 5000);
  EXPECT_EQ(r.Shown(), nullptr);
}

TEST(PartyRequest, OnlyTheInviteWeAskedForIsTakenOnce) {
  AwaitedInvite w;
  EXPECT_FALSE(w.Takes(0, 1000));
  EXPECT_FALSE(w.Takes(5, 1000));
  w.Expect(5, 1000);
  EXPECT_FALSE(w.Takes(6, 2000));
  EXPECT_TRUE(w.Takes(5, 3000));
  EXPECT_FALSE(w.Takes(5, 4000));
  w.Expect(5, 5000);
  EXPECT_FALSE(w.Takes(5, 5000 + AwaitedInvite::kWaitMs));
}

TEST(PartyRequest, ReadsTheListAndTheReply) {
  std::vector<FriendRequest> out;
  EXPECT_TRUE(ParsePartyRequests(R"({"requests":[{"id":"a","name":"Alpha","stamp":"9"},{"id":"b"},{"name":"x"},3]})", &out));
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0].Key(), "p:a:9");
  EXPECT_EQ(out[1].name, "PLAYER");
  EXPECT_FALSE(ParsePartyRequests("[]", &out));
  evr_social::RpcReply r;
  r.ok = true;
  r.body = R"({"account_id":"3963667097037078"})";
  EXPECT_EQ(OutcomeOf(r).sender, 3963667097037078u);
  EXPECT_STREQ(OutcomeOf(r).label, "REQUEST SENT");
  r.body = "junk";
  EXPECT_EQ(OutcomeOf(r).sender, 0u);
  r = {};
  for (const char* e : {"target_offline", "target_in_menu", "same_party", "party_full", "target_outdated", "not_in_game", "not_friends", "rate_limited", "?"}) {
    r.error = e;
    EXPECT_LE(std::string(OutcomeOf(r).label).size(), 16u);
  }
}
