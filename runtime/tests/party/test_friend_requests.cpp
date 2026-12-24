// Friend requests in the party invite popup (party/friend_requests.h) and reading them from Atlas (friend_service.h).
#include <gtest/gtest.h>

#include "party/friend_requests.h"
#include "party/friend_service.h"

using namespace evr_party;

namespace {
struct Player {
  FriendRequests r;
  std::uint64_t now = 1000;
  int popups = 0;
  void Run(std::uint64_t ms, bool party = false) {
    for (std::uint64_t t = 0; t < ms; t += 10, now += 10) popups += r.Tick(party, now) ? 1 : 0;
  }
};
const std::vector<FriendRequest> kOne = {{"a", "Alpha"}};
}  // namespace

TEST(FriendRequests, OnePopupThenTheAnswerClosesIt) {
  Player p;
  p.r.Fetched(kOne);
  p.Run(2900);
  EXPECT_TRUE(p.r.PartyListShown());
  EXPECT_EQ(p.r.TextFor(), Ask::kNone);
  p.Run(300);
  EXPECT_EQ(p.r.TextFor(), Ask::kFriend);  // the text is swapped before the popup
  EXPECT_EQ(p.r.Shown(), nullptr);
  p.Run(5000);
  EXPECT_EQ(p.popups, 1);
  ASSERT_NE(p.r.Shown(), nullptr);
  EXPECT_EQ(p.r.Shown()->name, "Alpha");
  const FriendAnswer a = p.r.Answer(true, p.now);
  EXPECT_EQ(a.userId, "a");
  EXPECT_TRUE(a.accept);
  EXPECT_EQ(p.r.Shown(), nullptr);
  EXPECT_FALSE(p.r.PartyListShown());  // empty for a moment, so the popup goes
  EXPECT_TRUE(p.r.Answer(true, p.now).userId.empty());
  p.r.Fetched(kOne);  // Atlas still lists it
  p.Run(20000);
  EXPECT_EQ(p.popups, 1);
  EXPECT_TRUE(p.r.PartyListShown());
}

TEST(FriendRequests, AskedAgainAfterNoShowsAgain) {
  Player p;
  p.r.Fetched(kOne);
  p.Run(5000);
  p.r.Answer(false, p.now);
  p.r.Fetched({});
  p.r.Fetched(kOne);
  p.Run(10000);
  EXPECT_EQ(p.popups, 2);
}

TEST(FriendRequests, ALostAnswerIsAskedOnceMoreOnly) {
  Player p;
  for (int i = 0; i < 5; ++i) {
    p.r.Fetched(kOne);
    p.Run(10000);
    if (p.r.Shown() != nullptr) {
      p.r.AnswerLost(p.r.Answer(true, p.now).key);
    }
  }
  EXPECT_EQ(p.popups, 2);
}

TEST(FriendRequests, PartyInvitesComeFirst) {
  Player p;
  p.r.Fetched(kOne);
  p.Run(30000, true);
  EXPECT_EQ(p.popups, 0);
  EXPECT_TRUE(p.r.PartyListShown());
  p.Run(5000);
  EXPECT_EQ(p.popups, 1);
  p.Run(14000, true);  // one arrives while the friend popup is up
  EXPECT_NE(p.r.Shown(), nullptr);
  p.Run(5000, true);
  EXPECT_TRUE(p.r.PartyListShown());
  p.Run(5000);
  EXPECT_EQ(p.popups, 2);  // the friend is asked again afterwards
}

TEST(FriendRequests, APartyInviteBeforeThePopupIsNotHeldUpByIt) {
  Player p;
  p.r.Fetched(kOne);
  p.Run(3200);
  p.Run(3500, true);
  EXPECT_TRUE(p.r.PartyListShown());
  EXPECT_EQ(p.popups, 0);
}

TEST(FriendRequests, AWithdrawnRequestGoesAway) {
  Player p;
  p.r.Fetched(kOne);
  p.Run(5000);
  p.r.Fetched({});
  p.Run(5000);
  EXPECT_EQ(p.r.Shown(), nullptr);
  EXPECT_TRUE(p.r.PartyListShown());
  EXPECT_EQ(p.popups, 1);
}

TEST(FriendRequests, OldRequestsDoNotFloodTheStart) {
  Player p;
  std::vector<FriendRequest> many;
  for (int i = 0; i < 20; ++i) many.push_back({std::to_string(i), "x"});
  p.r.Fetched(many);
  for (int i = 0; i < 20; ++i) {
    p.Run(10000);
    p.r.Answer(false, p.now);
  }
  EXPECT_EQ(p.popups, static_cast<int>(FriendRequests::kOldShown));
  many.insert(many.begin(), {"new", "New"});
  p.r.Fetched(many);
  p.Run(10000);
  ASSERT_NE(p.r.Shown(), nullptr);
  EXPECT_EQ(p.r.Shown()->userId, "new");
}

TEST(FriendRequests, AskingIsLimited) {
  FriendRequests r;
  EXPECT_TRUE(r.MayAsk(1, 1000));
  EXPECT_FALSE(r.MayAsk(1, 5000));
  EXPECT_TRUE(r.MayAsk(1, 31000));
  for (std::uint64_t i = 2; i < 10; ++i) EXPECT_TRUE(r.MayAsk(i, 32000));
  EXPECT_FALSE(r.MayAsk(99, 33000));
  EXPECT_TRUE(r.MayAsk(99, 95000));
}

TEST(FriendRequests, TheTextsFitTheirPlaces) {
  EXPECT_STREQ(FriendReword("JOIN PARTY?", Ask::kFriend), "ACCEPT FRIEND?");
  EXPECT_STREQ(FriendReword("JOIN PARTY?", Ask::kParty), "PARTY REQUEST?");
  EXPECT_EQ(FriendReword("JOIN PARTY?", Ask::kNone), nullptr);
  EXPECT_EQ(FriendReword("JOIN PARTY", Ask::kFriend), nullptr);
  EXPECT_EQ(FriendReword(nullptr, Ask::kFriend), nullptr);
  for (const FriendText& t : kFriendTexts) {  // the scripts' own 16 bytes
    EXPECT_LT(std::strlen(t.friends), 16u);
    EXPECT_LT(std::strlen(t.party), 16u);
  }
}

TEST(FriendRequests, MessagesAndRefusals) {
  EXPECT_EQ(sym::kPartyRequestNotify, 0x31068d524e5ad0f5ULL);  // Atlas sends this number (evr/core_packet.go)
  EXPECT_EQ(FriendNewsOf(sym::kFriendInviteNotify), FriendNews::kReceived);
  EXPECT_EQ(FriendNewsOf(sym::kFriendAcceptNotify), FriendNews::kNowFriends);
  EXPECT_EQ(FriendNewsOf(0x1234), FriendNews::kNone);
  std::uint8_t bytes[24] = {};
  bytes[16] = 3;
  EXPECT_STREQ(FriendRefusal(bytes, sizeof bytes), "already friends");
  EXPECT_STREQ(FriendRefusal(bytes, 16), "unknown reason");
}

TEST(FriendRequests, ReadsOnlyReceivedRequests) {
  std::vector<FriendRequest> out;
  EXPECT_TRUE(ParseFriendRequests(R"({"friends":[
    {"user":{"id":"a","username":"ua","display_name":"Alpha"},"state":2},
    {"user":{"id":"b","username":"ub"},"state":2},
    {"user":{"id":"c","username":"uc"},"state":0},
    {"user":{"id":"d","username":"ud"},"state":3},
    {"user":{"id":7},"state":2},{"state":2},5]})", &out));
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0].name, "Alpha");
  EXPECT_EQ(out[1].name, "ub");
  out.clear();
  EXPECT_TRUE(ParseFriendRequests("{}", &out));
  EXPECT_FALSE(ParseFriendRequests("<html>", &out));
  EXPECT_FALSE(ParseFriendRequests(R"({"friends":3})", &out));
}

TEST(PopupPlace, OpensOnlyOnceTheLobbyHasSettled) {
  PopupPlace p;
  std::uint64_t now = 1000;
  for (const int state : {4, 5, 7, 8}) EXPECT_FALSE(p.Tick(state, now += 5000)) << state;  // loading
  EXPECT_FALSE(p.Tick(PopupPlace::kInGame, now += 10));
  EXPECT_FALSE(p.Tick(PopupPlace::kInGame, now + PopupPlace::kSettleMs - 1));
  EXPECT_TRUE(p.Tick(PopupPlace::kInGame, now + PopupPlace::kSettleMs));
  EXPECT_FALSE(p.Left());
}

TEST(PopupPlace, LeavingIsSaidOnce) {
  PopupPlace p;
  p.Tick(PopupPlace::kMenu, 1000);
  EXPECT_TRUE(p.Tick(PopupPlace::kMenu, 9000));
  EXPECT_FALSE(p.Left());
  EXPECT_FALSE(p.Tick(4, 9010));
  EXPECT_TRUE(p.Left());
  p.Tick(4, 9020);
  EXPECT_FALSE(p.Left());
  p.Tick(PopupPlace::kInGame, 9030);
  EXPECT_FALSE(p.Left());
}

TEST(PopupPlace, AnUnreadableStateHoldsNothingBack) {
  PopupPlace p;
  EXPECT_TRUE(p.Tick(PopupPlace::kUnknown, 0));
  EXPECT_FALSE(p.Left());
}

TEST(FriendRequests, APopupLostToALevelLoadComesAgain) {
  Player p;
  p.r.Fetched(kOne);
  p.Run(5000);
  ASSERT_EQ(p.popups, 1);
  ASSERT_NE(p.r.Shown(), nullptr);
  p.r.PopupLost(p.now);
  EXPECT_EQ(p.r.Shown(), nullptr);
  p.Run(5000);
  EXPECT_EQ(p.popups, 2);
  ASSERT_NE(p.r.Shown(), nullptr);
  p.r.Answer(true, p.now);
  p.r.PopupLost(p.now);  // answered: nothing to raise again
  p.Run(9000);
  EXPECT_EQ(p.popups, 2);
}
