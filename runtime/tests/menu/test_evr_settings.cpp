#include <gtest/gtest.h>

#include <cmath>

#include "menu/evr_settings.h"

using namespace evr::settings;

namespace {
Can Everything() {
  Can c;
  c.sizes = SizesFor("eureka");
  c.now = {1680, 1760};
  c.rates = {72.f, 80.f, 90.f, 120.f};
  c.hands = c.combat = true;
  return c;
}
const Row& Of(const std::vector<Row>& rows, Option o) {
  for (const Row& r : rows)
    if (r.option == o) return r;
  static const Row none{};
  ADD_FAILURE();
  return none;
}
}  // namespace

TEST(EvrSettings, NothingPickedShowsTheGameAsItIs) {
  const auto rows = Rows(Picks{}, Everything());
  ASSERT_EQ(rows.size(), 5u);
  EXPECT_EQ(rows[0].values[1], "Low");
  EXPECT_EQ(rows[0].shown, 1);
  EXPECT_EQ(rows[1].values, (std::vector<std::string>{"Automatic", "72 Hz", "80 Hz", "90 Hz", "120 Hz"}));
  for (std::size_t i = 1; i < 5; ++i) EXPECT_EQ(rows[i].shown, 0);
  for (const Row& r : rows) {
    EXPECT_LE(std::string(r.path).size(), kMaxText);
    EXPECT_LE(std::string(r.name).size(), kMaxText);
    for (const auto& v : r.values) EXPECT_LE(v.size(), kMaxText);
  }
}

TEST(EvrSettings, WhatCannotWorkHasNoRow) {
  EXPECT_TRUE(Rows(Picks{}, Can{}).empty());
  Can c = Everything();
  c.rates = {72.f};  // one rate is no choice
  c.sizes = SizesFor("some-other-headset");
  c.combat = false;
  const auto rows = Rows(Picks{}, c);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].option, Option::kHands);
}

TEST(EvrSettings, EveryPickSurvivesARestart) {
  for (std::size_t row = 0; row < 5; ++row)
    for (std::size_t v = 0; v < Rows(Picks{}, Everything())[row].values.size(); ++v) {
      Picks p;
      ASSERT_TRUE(Pick(Rows(p, Everything())[row], v, &p));
      const Picks again = ParsePicks(WritePicks(p, ""));
      EXPECT_EQ(again, p);
      Can c = Everything();
      c.handsNow = static_cast<Hands>(std::max(0, again.hands));
      EXPECT_EQ(Rows(again, c)[row].shown, static_cast<int>(v));
    }
  Picks p;
  EXPECT_FALSE(Pick(Rows(p, Everything())[0], 6, &p));
  EXPECT_FALSE(Pick(Rows(p, Everything())[0], ~0ull, &p));
  EXPECT_EQ(p, Picks{});
}

TEST(EvrSettings, ADamagedFileIsNoPick) {
  EXPECT_EQ(ParsePicks(""), Picks{});
  EXPECT_EQ(ParsePicks("{\"resolution\": \"Hi"), Picks{});
  EXPECT_EQ(ParsePicks("[1]"), Picks{});
  EXPECT_EQ(ParsePicks(R"({"resolution":3,"refresh_rate":"90","hands":"both","combat":"no"})"), Picks{});
  EXPECT_EQ(ParsePicks(R"({"refresh_rate":99999999999,"resolution":"Huge"})"), Picks{});
  EXPECT_TRUE(ParsePicks(R"({"combat":false})").removeCombat);
  EXPECT_FALSE(ParsePicks(R"({"combat":true})").removeCombat);
  EXPECT_TRUE(ParsePicks(R"({"combat_effects":false})") == [] { Picks p; p.removeEffects = true; return p; }());
}

TEST(EvrSettings, KeepsWhatItDoesNotKnow) {
  Picks p;
  p.refreshRate = 90;
  const auto j = nlohmann::json::parse(WritePicks(p, R"({"later":[1],"combat":false})"));
  EXPECT_EQ(j["later"], nlohmann::json::array({1}));
  EXPECT_EQ(j["refresh_rate"], 90);
  EXPECT_FALSE(j.contains("combat"));
}

TEST(EvrSettings, RatesOfThisHeadsetOnly) {
  EXPECT_EQ(WholeRates({120.f, 72.f, 89.98f, 72.f, 0.f, 1000.f, NAN}), (std::vector<int>{72, 90, 120}));
  EXPECT_FLOAT_EQ(RateFor(90, {72.f, 89.98f}), 89.98f);
  EXPECT_EQ(RateFor(120, {72.f, 90.f}), 0.f);  // saved on another headset
  EXPECT_EQ(RateFor(0, {72.f, 90.f}), 0.f);
  Picks p;
  p.refreshRate = 144;
  EXPECT_EQ(Of(Rows(p, Everything()), Option::kRefreshRate).shown, 0);
}

TEST(EvrSettings, LevelsPerHeadset) {
  EXPECT_EQ(SizesFor("eureka"), SizesFor("panther"));
  EXPECT_EQ(SizesFor("hollywood"), SizesFor("monterey"));
  EXPECT_EQ(SizesFor(""), nullptr);
  EXPECT_EQ(NearestLevel(kSizesQuest3, {0, 0}), 1);
  EXPECT_EQ(NearestLevel(kSizesQuest3, {2376, 2568}), 2);
  EXPECT_EQ(NearestLevel(kSizesQuest2, {9000, 9000}), 5);
  for (const Sizes* t : {&kSizesQuest2, &kSizesQuest3})
    for (std::size_t i = 1; i < t->size(); ++i) EXPECT_LT((*t)[i - 1].w, (*t)[i].w);
}

TEST(EvrSettings, MirroredControllers) {
  using namespace vrapi;
  EXPECT_EQ(OtherHand(kLeft), kRight);
  EXPECT_EQ(OtherHand(kRight), kLeft);
  EXPECT_EQ(OtherHand(7), 7u);
  EXPECT_EQ(MirrorButtons(kA | kLThumb), kX | kRThumb);
  EXPECT_EQ(MirrorButtons(kA | kX | 0x24000000u), kA | kX | 0x24000000u);  // trigger and grip have no side
  EXPECT_EQ(MirrorTouches(kTouchA | kTouchY | kTouchLThumb | kTouchLRest | 0x40u), kTouchX | kTouchB | kTouchRThumb | 0x40u);
  for (std::uint32_t b = 0; b < 0x800; ++b) ASSERT_EQ(MirrorButtons(MirrorButtons(b)), b);
}

TEST(EvrSettings, PalmsTurnAboutTheForearm) {
  float q[4] = {0, 0, 0, 1};
  TurnPalm(q);
  EXPECT_FLOAT_EQ(std::fabs(q[2]), 1.f);  // 180 degrees about z
  float r[4] = {0.1f, 0.7f, -0.1f, 0.7f};
  const float before[4] = {r[0], r[1], r[2], r[3]};
  const auto forward = [](const float* p, float out[3]) {  // the direction of -z
    out[0] = -2 * (p[0] * p[2] + p[3] * p[1]), out[1] = -2 * (p[1] * p[2] - p[3] * p[0]), out[2] = -(1 - 2 * (p[0] * p[0] + p[1] * p[1]));
  };
  float a[3], b[3];
  forward(r, a);
  TurnPalm(r);
  forward(r, b);
  for (int i = 0; i < 3; ++i) EXPECT_NEAR(a[i], b[i], 1e-6);  // the hand still points the same way
  TurnPalm(r);
  for (int i = 0; i < 4; ++i) EXPECT_FLOAT_EQ(r[i], -before[i]);  // -q is the same turn
  EXPECT_EQ(DefaultHands("monterey", true), Hands::kPalms);
  EXPECT_EQ(DefaultHands("monterey", false), Hands::kAsTheyAre);
  EXPECT_EQ(DefaultHands("hollywood", true), Hands::kAsTheyAre);
  EXPECT_EQ(DefaultHands("eureka", true), Hands::kAsTheyAre);
}

TEST(EvrSettings, ThePageLooksLikeTheGamesOwn) {
  const auto j = nlohmann::json::parse(PageJson(Rows(Picks{}, Everything())));
  ASSERT_EQ(j["pages"].size(), 1u);
  EXPECT_EQ(j["pages"][0]["name"], "EVR-Runtime");
  ASSERT_EQ(j["pages"][0]["rows"].size(), 5u);
  for (const auto& r : j["pages"][0]["rows"]) {
    EXPECT_EQ(r["type"], "STRING ARRAY");
    EXPECT_LT(r["idx"].get<std::size_t>(), r["values"].size());
  }
}

TEST(EvrSettings, OnlyTheMenuGetsItAndOnce) {
  EXPECT_TRUE(IsMenu({"ECHO COMBAT", "GAMEPLAY (1/2)", "AUDIO"}));
  EXPECT_FALSE(IsMenu({"SOCIAL"}));
  EXPECT_FALSE(IsMenu({"GAMEPLAY (1/2)", "AUDIO", "EVR-Runtime"}));
  EXPECT_FALSE(IsMenu({}));
}
