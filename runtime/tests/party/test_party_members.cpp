#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>

#include "party/party_members.h"
#include "party/party_share.h"

using namespace evr_party;
using nlohmann::json;

TEST(PartyMembers, TheGameGetsTheAccountOnceItIsKnown) {
  MemberBook book;
  EXPECT_EQ(book.GameId(100), 100u);  // an older runtime does not say
  book.Learn(100, {4, 555});
  EXPECT_EQ(book.GameId(100), 555u);
  EXPECT_EQ(book.Find(100).platform, 4u);
  book.Learn(100, {0, 0});  // data without it: what we know stays
  EXPECT_EQ(book.GameId(100), 555u);
}

TEST(PartyMembers, PlacesHaveNames) {
  EXPECT_STREQ(PlaceText(evr::Symbol64("social_2.0")), "Social Lobby");
  EXPECT_STREQ(PlaceText(evr::Symbol64("echo_combat")), "Public Combat Match");
  EXPECT_STREQ(PlaceText(kNowhere), "In Main Menu");
  EXPECT_STREQ(PlaceText(12345), "In a Match");
  EXPECT_EQ(PlaceText(kPlaceUnknown), nullptr);
  for (const std::uint64_t t : kSocialTypes) EXPECT_STREQ(PlaceText(t), "Social Lobby");
}

TEST(PartyMembers, OwnPlaceStaysWhileALevelLoads) {
  OwnPlace p;
  EXPECT_EQ(p.Tick(PopupPlace::kUnknown, 7), kPlaceUnknown);
  EXPECT_EQ(p.Tick(PopupPlace::kInGame, 7), 7u);
  EXPECT_EQ(p.Tick(6, 8), 7u);                      // loading the next one
  EXPECT_EQ(p.Tick(PopupPlace::kInGame, 8), 8u);
  EXPECT_EQ(p.Tick(PopupPlace::kInGame, kNowhere), 8u);
  EXPECT_EQ(p.Tick(PopupPlace::kMenu, 8), kNowhere);  // the lobby object may still hold the old type
}

TEST(PartyMembers, PlatformAndPlaceTravelWithTheAccount) {
  const std::uint64_t arena = evr::Symbol64("echo_arena");
  const std::string sent = ForSending(R"({"status":"Echo VR"})", 42, -1, 4, arena);
  Received got = FromParty(sent);
  EXPECT_EQ(got.account, 42u);
  EXPECT_EQ(got.platform, 4u);
  EXPECT_EQ(got.place, arena);
  EXPECT_EQ(got.json, R"({"status":"Echo VR"})");  // the game never sees our keys
  got = FromParty(ForSending("{}", 42, -1, 4, kNowhere));
  EXPECT_EQ(got.place, kNowhere);
  got = FromParty(ForSending("{}", 42));
  EXPECT_EQ(got.platform, 0u);
  EXPECT_EQ(got.place, 0u);
  EXPECT_EQ(FromParty(R"({"evr|platform":99,"evr|matchtype":"x"})").platform, 0u);
}

TEST(PartyMembers, AtlasSaysWhereAnOlderRuntimeIs) {
  const std::uint64_t arena = evr::Symbol64("echo_arena");
  json j = {{"matchtype", static_cast<std::int64_t>(arena)}};
  EXPECT_EQ(FromParty(j.dump()).place, arena);
  j["matchtype"] = static_cast<double>(static_cast<std::int64_t>(arena));  // a relay that rounds
  EXPECT_EQ(FromParty(j.dump()).place, arena);
  EXPECT_EQ(FromParty(R"({"matchtype":-1})").place, kNowhere);
  EXPECT_EQ(json::parse(FromParty(R"({"matchtype":-1})").json)["matchtype"], -1);  // the game's own key stays
  j["evr|matchtype"] = "-1";  // the runtime itself knows better
  EXPECT_EQ(FromParty(j.dump()).place, kNowhere);
}

TEST(PartyMembers, AJoinWaitsForNameAndDataButNotForever) {
  JoinHold h;
  h.Add(1, 1000);
  h.Add(2, 1000);
  h.Add(1, 1500);  // told twice: one line
  EXPECT_TRUE(h.Due(1100, [](std::uint64_t) { return false; }).empty());
  EXPECT_EQ(h.Due(1200, [](std::uint64_t id) { return id == 2; }), std::vector<std::uint64_t>{2});
  EXPECT_TRUE(h.Holds(1));
  EXPECT_EQ(h.Due(4000, [](std::uint64_t) { return false; }), std::vector<std::uint64_t>{1});
  EXPECT_FALSE(h.Drop(1));
  h.Add(3, 5000);
  EXPECT_TRUE(h.Drop(3));  // came and went
  EXPECT_TRUE(h.Due(9000, [](std::uint64_t) { return true; }).empty());
}

TEST(PartyMembers, AProfileIsAskedForOnceUntilTheMemberComesBack) {
  ProfileAsks a;
  a.Known(1, {4, 0});
  EXPECT_TRUE(a.Take().empty());
  a.Known(1, {4, 11});
  a.Known(1, {4, 11});
  const auto first = a.Take();
  ASSERT_EQ(first.size(), 1u);
  EXPECT_EQ(first[0].number, 11u);
  a.Again(first[0]);
  EXPECT_EQ(a.Take().size(), 1u);
  a.Asked(1000);
  EXPECT_FALSE(a.ReasonsDue(2000));
  EXPECT_TRUE(a.ReasonsDue(3500));
  EXPECT_FALSE(a.ReasonsDue(3600));
  EXPECT_TRUE(a.ReasonsDue(9000));
  EXPECT_FALSE(a.ReasonsDue(99000));
  a.Keep([](std::uint64_t) { return false; });
  a.Known(1, {4, 11});
  EXPECT_EQ(a.Take().size(), 1u);
}

TEST(PartyMembers, AskingAgainRaisesThePopupAgain) {
  FriendRequests r;
  const std::vector<FriendRequest> asks = {{"u1", "One", Ask::kFriend, ""}};
  r.Fetched(asks);
  std::uint64_t now = 1000;
  int popups = 0;
  const auto run = [&](std::uint64_t ms) {
    for (const std::uint64_t end = now + ms; now < end; now += 100) popups += r.Tick(false, now) ? 1 : 0;
  };
  run(10000);
  EXPECT_EQ(popups, 1);
  run(10000);
  EXPECT_EQ(popups, 1);  // open, not answered
  r.AskedAgain(now);
  run(10000);
  EXPECT_EQ(popups, 2);
}

TEST(PartyMembers, ThePlaceSaidLastCounts) {
  constexpr std::uint64_t kLobby = evr::Symbol64("social_2.0"), kArena = evr::Symbol64("echo_arena");
  MemberPlaces p;
  EXPECT_EQ(p.Said(1, kLobby, kLobby), kLobby);
  EXPECT_EQ(p.Said(1, kArena, kLobby), kArena);  // the server first: the match loads
  EXPECT_EQ(p.Said(1, kArena, kArena), kArena);
  EXPECT_FALSE(p.TakeBack());
  EXPECT_EQ(p.Said(1, kArena, kLobby), kLobby);  // the server is behind
  EXPECT_TRUE(p.TakeBack());
  EXPECT_FALSE(p.TakeBack());
  EXPECT_EQ(p.Said(1, kArena, kLobby), kLobby);  // said again: nothing new
  EXPECT_EQ(p.Said(1, kLobby, kLobby), kLobby);
  EXPECT_FALSE(p.TakeBack());
}

TEST(PartyMembers, EveryMemberBackFromAMatchIsTold) {
  constexpr std::uint64_t kLobby = evr::Symbol64("social_2.0"), kArena = evr::Symbol64("echo_arena");
  MemberPlaces p;
  for (std::uint64_t m = 1; m <= 3; ++m) p.Said(m, kArena, kArena);
  for (std::uint64_t m = 1; m <= 3; ++m) {
    p.Said(m, kLobby, kArena);
    EXPECT_TRUE(p.TakeBack()) << m;
    p.Said(m, kLobby, kLobby);
    EXPECT_FALSE(p.TakeBack()) << m;
  }
  p.Said(4, kArena, kPlaceUnknown);  // an older version: only the server says it
  p.Said(4, kNowhere, kPlaceUnknown);
  EXPECT_TRUE(p.TakeBack());
  p.Said(5, kArena, kArena);
  p.Keep([](std::uint64_t) { return false; });
  EXPECT_EQ(p.Said(5, kLobby, kPlaceUnknown), kLobby);
  EXPECT_FALSE(p.TakeBack());
}
