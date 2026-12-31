#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "menu/guild_row.h"

namespace {

using namespace evr_guild_row;

TEST(GuildRow, ValueKeysAreTheFiveDifficulties) {
  for (std::size_t i = 0; i < kValueCount; ++i) EXPECT_EQ(ValueIndex(kValueKeys[i]), static_cast<int>(i));
  EXPECT_EQ(ValueIndex(kRowLabelKey), -1);
  EXPECT_EQ(ValueIndex(0), -1);
}

TEST(GuildRow, ShownNamesFitTheField) {
  EXPECT_EQ(Shown("  Echo Combat  "), "Echo Combat");
  EXPECT_EQ(Shown("A very long guild name that goes on"), "A very lon..");
  EXPECT_LE(Shown("A very long guild name that goes on").size(), kMaxName);
  EXPECT_EQ(Shown(""), "GUILD");
  EXPECT_EQ(Shown("he_is_the_cat's server"), "he_is_the_..");
  EXPECT_EQ(Shown("INTERMEDIATE"), "INTERMEDIATE");
  // 9 ASCII bytes then a 3-byte character: the cut drops the whole character.
  const std::string s = std::string(9, 'x') + "\xE2\x98\x85" + "yyyy";
  EXPECT_EQ(Shown(s), std::string(9, 'x') + "..");
}

TEST(GuildRow, ActiveGuildFirstAtMostFive) {
  const std::string body = R"({"active":"c","guilds":[
    {"id":"a","name":"Alpha"},{"id":"b","name":"Bravo"},{"id":"c","name":"Main"},
    {"id":"d","name":"D"},{"id":"e","name":"E"},{"id":"f","name":"F"},{"id":"a","name":"Alpha again"},{"name":"no id"}]})";
  const std::vector<Guild> g = ParseGuilds(body);
  ASSERT_EQ(g.size(), 5u);
  EXPECT_EQ(g[0].id, "c");
  EXPECT_EQ(g[1].id, "a");
  EXPECT_EQ(g[1].name, "Alpha");
  EXPECT_EQ(g[4].id, "e");
}

TEST(GuildRow, BadRepliesGiveNoGuilds) {
  EXPECT_TRUE(ParseGuilds("").empty());
  EXPECT_TRUE(ParseGuilds("[]").empty());
  EXPECT_TRUE(ParseGuilds(R"({"active":"x"})").empty());
}

TEST(GuildRow, WrongTypesDoNotThrow) {
  const std::vector<Guild> g = ParseGuilds(R"({"active":null,"guilds":[{"id":"a","name":null},{"id":7}]})");
  ASSERT_EQ(g.size(), 1u);
  EXPECT_EQ(g[0].id, "a");
  EXPECT_EQ(g[0].name, "");
}

TEST(GuildRow, PickRepeatsTheList) {
  const std::vector<Guild> g{{"a", "A"}, {"b", "B"}};
  EXPECT_EQ(Pick(g, 0)->id, "a");
  EXPECT_EQ(Pick(g, 1)->id, "b");
  EXPECT_EQ(Pick(g, 4)->id, "a");
  EXPECT_EQ(Pick({}, 0), nullptr);
  EXPECT_EQ(Pick(g, -1), nullptr);
}

TEST(GuildRow, StepWrapsBothWays) {
  EXPECT_EQ(Step(0, 1, 3), 1);
  EXPECT_EQ(Step(2, 1, 3), 0);
  EXPECT_EQ(Step(0, -1, 3), 2);
  EXPECT_EQ(Step(4, 1, 3), 2);  // a pick left from a longer list
  EXPECT_EQ(Step(0, 1, 1), 0);
  EXPECT_EQ(Step(3, -1, 0), 0);
}

}  // namespace
