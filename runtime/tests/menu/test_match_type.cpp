// Every match type the CREATE GAME wizard offers, from the click's own text to the request Atlas gets.
#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include "menu/match_type.h"

using nlohmann::json;

TEST(MatchType, EveryChoiceAsksForThatMatch) {
  const struct { const char* text; json want; } kAll[] = {
      {"Lobby", {{"experience", "social"}}},
      {"Arena / Standard", {{"experience", "arena"}}},
      {"Arena / AI Teammates / BEGINNER", {{"experience", "arena"}, {"ai", "beginner"}}},
      {"Arena / AI Teammates / INTERMEDIATE", {{"experience", "arena"}, {"ai", "intermediate"}}},
      {"Arena / AI Teammates / ADVANCED", {{"experience", "arena"}, {"ai", "advanced"}}},
      {"Arena / AI Teammates / EXPERT", {{"experience", "arena"}, {"ai", "expert"}}},
      {"Arena / AI Teammates / MASTER", {{"experience", "arena"}, {"ai", "master"}}},
      {"Combat / Random", {{"experience", "combat"}}},
      {"Combat / Capture Point / Dyson", {{"experience", "combat"}, {"map", "mpl_combat_dyson"}}},
      {"Combat / Capture Point / Combustion", {{"experience", "combat"}, {"map", "mpl_combat_combustion"}}},
      {"Combat / Payload / Fission", {{"experience", "combat"}, {"map", "mpl_combat_fission"}}},
      {"Combat / Payload / Surge", {{"experience", "combat"}, {"map", "mpl_combat_gauss"}}},
  };
  for (const auto& c : kAll) {
    const auto type = evr_invite::ReadMatchType(c.text);
    ASSERT_TRUE(type) << c.text;
    json want = c.want;
    want["region"] = "default";
    want["expires_s"] = 10800;
    EXPECT_EQ(json::parse(evr_invite::CreateBody(*type, "default", 10800, "")), want) << c.text;
    want["group_id"] = "g1";
    EXPECT_EQ(json::parse(evr_invite::CreateBody(*type, "default", 10800, "g1")), want) << c.text;
  }
}

TEST(MatchType, AnUnreadableTypeIsNoLobby) {
  for (const char* text : {"", "unknown", "Arena", "Arena / ", "Arena / AI Teammates / Unkown", "Combat / Payload / Unknown",
                           "Combat / Payload / Dyson", "Lobby / Standard"})
    EXPECT_FALSE(evr_invite::ReadMatchType(text)) << text;
}
