#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <set>
#include <string>

#include "evr/symbol.h"
#include "party/party_share.h"

using namespace evr_party;
using nlohmann::json;

namespace {

constexpr std::int64_t kArena = static_cast<std::int64_t>(0xcb60a4de7e1caf73);   // -3791849610740453517
constexpr std::int64_t kSocial = static_cast<std::int64_t>(0x042d9cf9cfddcf76);  // 301069346851901302

json Party(std::int64_t type, int status) {
  return {{"mm|gametype", type}, {"mm|status", status}, {"mm|eta", 12.5}, {"mm|starttime", 1766433290}};
}

// Atlas before its fix: every number a double, written in its shortest form.
std::string Rounded(const std::string& text) {
  json j = json::parse(text);
  for (auto& [key, value] : j.items())
    if (value.is_number_integer()) {
      char digits[32];
      std::snprintf(digits, sizeof digits, "%.17g", value.get<double>());
      value = json::parse(digits);
    }
  return j.dump();
}

}  // namespace

TEST(PartyShare, TypesAreTheNamesSymbols) {
  std::set<std::uint64_t> social(kSocialTypes.begin(), kSocialTypes.end()), match(kMatchTypes.begin(), kMatchTypes.end());
  for (const char* n : {"social_2.0", "social_2.0_private", "social_2.0_npe"}) EXPECT_EQ(social.count(evr::Symbol64(n)), 1u) << n;
  for (const char* n : {"echo_arena", "echo_arena_private", "echo_arena_tournament", "echo_arena_public_ai", "echo_combat",
                        "echo_combat_private", "echo_combat_tournament", "echo_arena_first_match"})
    EXPECT_EQ(match.count(evr::Symbol64(n)), 1u) << n;
}

TEST(PartyShare, MatchTypeSurvivesARelayThatRounds) {
  const std::string sent = ForSending(Party(kArena, 4).dump(), 0);
  EXPECT_NE(json::parse(Rounded(sent))["mm|gametype"].get<double>(), 0.0);
  const Received got = FromParty(Rounded(sent));
  const json j = json::parse(got.json);
  EXPECT_EQ(j["mm|gametype"].get<std::int64_t>(), kArena);
  EXPECT_EQ(j["mm|status"], 4);
  EXPECT_DOUBLE_EQ(j["mm|eta"].get<double>(), 12.5);
  EXPECT_FALSE(j.contains(kExactKey));
}

TEST(PartyShare, RoundedTypeOfAnOlderLeaderIsPutBack) {
  // As logged on 2026-12-22: no exact copy, both ids rounded.
  EXPECT_EQ(json::parse(FromParty(R"({"mm|gametype":-3791849610740453400,"mm|status":5})").json)["mm|gametype"].get<std::int64_t>(), kArena);
  EXPECT_EQ(json::parse(FromParty(R"({"mm|gametype":301069346851901300,"mm|status":11})").json)["mm|gametype"].get<std::int64_t>(), kSocial);
}

TEST(PartyShare, ExactCopyOfAnotherNumberIsNotUsed) {
  const json j = json::parse(FromParty(R"({"matchtype":-1,"evr|exact":{"matchtype":"-3791849610740453517","gone":"5"}})").json);
  EXPECT_EQ(j["matchtype"], -1);
  EXPECT_FALSE(j.contains("gone"));
}

TEST(PartyShare, SearchForALobbyReadsAsNoSearch) {
  for (int s = 0; s <= 14; ++s) {
    const int social = json::parse(FromParty(Party(kSocial, s).dump()).json)["mm|status"];
    EXPECT_EQ(social, s >= 4 && s <= 6 ? 11 : s);
    const int arena = json::parse(FromParty(Party(kArena, s).dump()).json)["mm|status"];
    EXPECT_EQ(arena, s);
  }
}

TEST(PartyShare, AccountGoesWithMemberDataAndIsHiddenFromTheGame) {
  const std::string sent = ForSending(R"({"headsettype":3})", 3999888777666555ULL);
  const Received got = FromParty(Rounded(sent));
  EXPECT_EQ(got.account, 3999888777666555ULL);
  EXPECT_EQ(json::parse(got.json), json::parse(R"({"headsettype":3})"));
  EXPECT_EQ(FromParty(ForSending("{}", 18446744073709551615ULL)).account, 18446744073709551615ULL);
  EXPECT_EQ(FromParty(ForSending("{}", 0)).account, 0u);
}

TEST(PartyShare, BadInputPassesThrough) {
  for (const char* bad : {"", "[1]", "{", "null"}) {
    EXPECT_EQ(ForSending(bad, 7), bad);
    EXPECT_EQ(FromParty(bad).json, bad);
  }
  for (const char* account : {R"({"evr|account":5})", R"({"evr|account":"-5"})", R"({"evr|account":"x"})", R"({"evr|account":""})",
                              R"({"evr|exact":7})", R"({"evr|exact":{"a":"nope"},"a":1})"})
    EXPECT_EQ(FromParty(account).account, 0u) << account;
  const std::string big = R"({"k":")" + std::string(kMaxShared - 12, 'x') + "\"}";
  EXPECT_EQ(ForSending(big, 7), big);  // no room for our key: the game's data goes as it is
}

TEST(PartyShare, TheGameGetsThePlaceThatCounts) {
  const auto arena = static_cast<std::int64_t>(kMatchTypes[0]);
  const std::string sent = json{{"matchtype", arena}, {"evr|matchtype", std::to_string(kSocialTypes[1])}, {"a", 1}}.dump();
  const Received got = FromParty(sent);
  EXPECT_EQ(got.server, kMatchTypes[0]);
  EXPECT_EQ(got.own, kSocialTypes[1]);
  const json out = json::parse(WithPlace(got.json, kSocialTypes[1]));
  EXPECT_EQ(out["matchtype"].get<std::int64_t>(), static_cast<std::int64_t>(kSocialTypes[1]));
  EXPECT_EQ(out["a"], 1);
  EXPECT_EQ(json::parse(WithPlace(got.json, kNowhere))["matchtype"], -1);
  EXPECT_EQ(WithPlace(got.json, kPlaceUnknown), got.json);
  EXPECT_EQ(WithPlace(R"({"a":1})", kNowhere), R"({"a":1})");
  EXPECT_EQ(WithPlace("{", kNowhere), "{");
}

TEST(PartyShare, ANewLeaderDoesNotGoOnWithTheOldSearch) {
  for (int s = 0; s <= 14; ++s)
    EXPECT_EQ(json::parse(TakenOver(Party(kArena, s).dump()))["mm|status"], s >= 4 && s <= 6 ? 11 : s);
  EXPECT_EQ(json::parse(TakenOver(R"({"lobby|locked":true})")), json::parse(R"({"lobby|locked":true})"));
  EXPECT_EQ(TakenOver("nope"), "{}");
}
