// combat_terminal.h: the tables of a small level that looks like the game's.
#include <gtest/gtest.h>

#include <cmath>

#include "evr/symbol.h"
#include "maps/combat_terminal.h"

namespace {
using namespace evr_combat_terminal;
using detail::Get;
using detail::Put;

void Header(Bytes* b, std::size_t at, std::size_t stride, std::size_t n, std::uint32_t align = 0) {
  Put<u64>(b, at + 8, stride * n), Put<std::uint32_t>(b, at + 24, align), Put<std::uint32_t>(b, at + 28, 1);
  Put<u64>(b, at + 40, n), Put<u64>(b, at + 48, n);
}
Bytes Rows(std::size_t stride, const std::vector<u64>& owners) {
  Bytes b(56 + stride * owners.size());
  Header(&b, 0, stride, owners.size());
  for (std::size_t i = 0; i < owners.size(); ++i) {
    for (std::size_t k = 0; k < stride; ++k) b[56 + i * stride + k] = static_cast<std::uint8_t>(i * 7 + k);
    Put(&b, 56 + i * stride + 8, owners[i]);
  }
  return b;
}
Bytes Actors(const std::vector<u64>& ids) {  // sorted as signed numbers
  const std::size_t n = ids.size(), words = (n + 63) / 64;
  Bytes b(784);
  constexpr std::size_t at[13] = {0, 64, 128, 184, 240, 296, 352, 408, 464, 528, 592, 656, 720};
  constexpr std::size_t stride[13] = {16, 64, 8, 8, 8, 48, 2, 2, 8, 8, 8, 8, 8};
  for (int i = 0; i < 13; ++i) Header(&b, at[i], stride[i], i == 1 ? 0 : i < 8 ? n : words);
  for (const std::size_t k : {520, 584, 648, 712, 776}) Put<u64>(&b, k, n);
  const auto add = [&b](auto v) { b.resize(b.size() + sizeof v), Put(&b, b.size() - sizeof v, v); };
  for (std::size_t i = 0; i < n; ++i) add(ids[i]), add(u64{i});
  for (const u64 id : ids) add(id);
  for (std::size_t i = 0; i < 2 * n; ++i) add(~u64{0});
  for (std::size_t i = 0; i < n; ++i)
    for (int k = 0; k < 12; ++k) add(static_cast<float>(i) + 0.5f);
  for (std::size_t i = 0; i < 2 * n; ++i) add(std::uint16_t{0xffff});
  b.resize((b.size() + 7) / 8 * 8);
  for (std::size_t i = 0; i < 5 * words; ++i) add(i < words ? ~u64{0} >> (n % 64 ? 64 - n % 64 : 0) : u64{0});
  return b;
}

TEST(CombatTerminal, NamesAndPlace) {
  EXPECT_EQ(kLobbyPc, evr::Symbol64("mpl_lobby_b2"));
  EXPECT_EQ(kLobbyQuest, evr::Symbol64("mpl_lobby_b2_lowspec"));
  EXPECT_EQ(kCombatPc, evr::Symbol64("mpl_lobby_b_combat"));
  EXPECT_EQ(kCombatQuest, evr::Symbol64("mpl_lobby_b_combat_lowspec"));
  // as far from one station's stand as from the other's
  const float ax = kBodyPose[4] - 38.911f, az = kBodyPose[6] + 35.694f, bx = kBodyPose[4] - 41.183f, bz = kBodyPose[6] + 37.006f;
  EXPECT_NEAR(ax * ax + az * az, bx * bx + bz * bz, 0.01f);
}

TEST(CombatTerminal, RowsAreCopiedForTheNewPieces) {
  const Bytes in = Rows(176, {5, kOldBody, kOldPanel});
  Bytes out;
  std::string why;
  ASSERT_TRUE(AppendRows(in, 176, 0x20, Stand(), &out, &why)) << why;
  ASSERT_EQ(out.size(), in.size() + 2 * 176);
  EXPECT_EQ(Get<u64>(out, 48), 5u);
  EXPECT_EQ(Get<u64>(out, 8), 5u * 176);
  EXPECT_TRUE(std::equal(in.begin() + 56, in.end(), out.begin() + 56));
  EXPECT_EQ(Get<u64>(out, in.size() + 8), kBody);
  EXPECT_EQ(Get<float>(out, in.size() + 0x30), kBodyPose[4]);
  EXPECT_EQ(out[in.size() + 100], in[56 + 176 + 100]);
  Bytes again;
  EXPECT_FALSE(AppendRows(out, 176, 0x20, Stand(), &again, &why));
  EXPECT_FALSE(AppendRows(Rows(176, {5, 9}), 176, 0x20, Stand(), &again, &why));
  EXPECT_FALSE(AppendRows(Rows(176, {kOldBody, kOldPanel, kOldBody}), 176, 0x20, Stand(), &again, &why));
  EXPECT_FALSE(AppendRows(Bytes(in.begin(), in.end() - 1), 176, 0x20, Stand(), &again, &why));
}

TEST(CombatTerminal, TheFrustumTableIsTheOneThatIsCounted) {
  EXPECT_STREQ(kTables[kFrustumTable].name, "CFrustumCullCR");
  EXPECT_EQ(CullRowOf(Rows(32, {5, 6, kBody, 7}), kBody), 2u);
}

TEST(CombatTerminal, FixedPiecesStayInOneBlock) {
  Bytes in = Rows(32, {5, kOldBody, kOldPanel, 7, 8});
  const auto kind = [](Bytes* b, std::size_t row, std::uint32_t v) { Put(b, 56 + row * 32 + 20, v); };
  for (std::size_t i = 0; i < 5; ++i) kind(&in, i, i < 3 ? 0 : 1);
  Bytes out;
  std::string why;
  ASSERT_TRUE(AddCullRows(in, Stand(), &out, &why)) << why;
  ASSERT_EQ(out.size(), in.size() + 64);
  EXPECT_EQ(Get<u64>(out, 48), 7u);
  const u64 want[7] = {5, kOldBody, kOldPanel, kBody, kPanel, 7, 8};
  for (std::size_t i = 0; i < 7; ++i) {
    EXPECT_EQ(Get<u64>(out, 56 + i * 32 + 8), want[i]) << i;
    EXPECT_EQ(Get<std::uint32_t>(out, 56 + i * 32 + 20), i < 5 ? 0u : 1u) << i;
  }
  Bytes again;
  EXPECT_FALSE(AddCullRows(out, Stand(), &again, &why));
  Bytes mixed(in);
  kind(&mixed, 0, 1);
  EXPECT_FALSE(AddCullRows(mixed, Stand(), &again, &why)) << "a loose piece in front of a fixed one";
}

TEST(CombatTerminal, ActorsGrowPastAWordOfBits) {
  std::vector<u64> ids{0x9000000000000000ull};  // a negative one first
  for (u64 i = 1; i <= 60; ++i) ids.push_back(i);
  ids.push_back(kOldBody), ids.push_back(kOldPanel);
  const Bytes in = Actors(ids);  // 63 actors: the second new one needs another word
  Bytes out;
  std::string why;
  ASSERT_TRUE(AppendActors(in, Stand(), &out, &why)) << why;
  EXPECT_EQ(Get<u64>(out, 128 + 48), 65u);
  EXPECT_EQ(Get<u64>(out, 520), 65u);
  EXPECT_EQ(Get<u64>(out, 464 + 48), 2u);
  for (std::size_t i = 1; i < 65; ++i)
    EXPECT_LT(Get<std::int64_t>(out, 784 + 16 * (i - 1)), Get<std::int64_t>(out, 784 + 16 * i));
  EXPECT_EQ(Get<u64>(out, 784 + 16 * 65 + 63 * 8), kBody);
  Bytes more;
  EXPECT_FALSE(AppendActors(out, Stand(), &more, &why));
  EXPECT_EQ(why, "already there");
  for (std::size_t n = 0; n < in.size(); n += 13) EXPECT_FALSE(AppendActors(Bytes(in.begin(), in.begin() + n), Stand(), &more, &why));
}

TEST(CombatTerminal, ElevenPlaces) {
  Bytes in(56 + 16 * 16 + 8);
  for (int i = 0; i < 16; ++i) Put<u64>(&in, 56 + 16 * i, i == 0 ? kOldPlace : i < 10 ? u64(i) : ~0ull);
  Bytes out;
  std::string why;
  int places = 0;
  ASSERT_TRUE(AddToList(in, &out, &places, &why)) << why;
  EXPECT_EQ(places, 11);
  EXPECT_EQ(Get<u64>(out, 56 + 16 * 10), kPlace);
  EXPECT_FALSE(AddToList(out, &in, &places, &why));
}

TEST(CombatTerminal, OnlyTheTerminalsScriptCounts) {
  Bytes in(56 + 2 * 720 + 2 * 24);
  Header(&in, 0, 720, 2);
  for (int i = 0; i < 2; ++i) {
    Put(&in, 56 + 720 * i + 8, i == 0 ? u64{7} : kJumper);
    Header(&in, 56 + 720 * i + 48 + 56 * 4, 24, 1);
    Put(&in, 56 + 1440 + 24 * i, kListCount), Put(&in, 56 + 1440 + 24 * i + 8, ~u64{0}), Put(&in, 56 + 1440 + 24 * i + 16, u64{10});
  }
  Bytes out;
  std::string why;
  ASSERT_TRUE(CountOneMore(in, &out, &why)) << why;
  EXPECT_EQ(Get<u64>(out, 56 + 1440 + 16), 10u);
  EXPECT_EQ(Get<u64>(out, 56 + 1440 + 24 + 16), 11u);
  EXPECT_FALSE(CountOneMore(out, &in, &why));
}

TEST(CombatTerminal, LightRowsStaySorted) {
  Bytes in(0x178 + 24 + 3 * 24 + 32);
  const auto header = [&in](std::size_t at, std::uint64_t n) {
    Put<u64>(&in, at + 8, n * 24), Put<u64>(&in, at + 0x28, n), Put<u64>(&in, at + 0x30, n);
  };
  header(0, 1), header(0x40, 3);
  const u64 ids[3] = {0x8000000000000001ull, kOldBody, kOldPanel};
  for (std::size_t i = 0; i < 3; ++i) Put(&in, 0x178 + 24 + 24 * i, ids[i]), Put(&in, 0x178 + 24 + 24 * i + 8, std::int32_t{-1});
  for (std::uint32_t i = 0; i < 3; ++i) Put(&in, 0x178 + 24 + 24 * i + 16, 70 + i);  // where it is seen from
  Put<u64>(&in, 0xf8 + 8, 24), Put<u64>(&in, 0xf8 + 0x28, 3), Put<u64>(&in, 0xf8 + 0x30, 3);
  const std::size_t list = 0x178 + 24 + 3 * 24;
  for (std::size_t i = 0; i < 3; ++i) Put(&in, list + 8 * i, ids[i]);
  Put<u64>(&in, in.size() - 8, 77);
  Bytes out;
  std::string why;
  ASSERT_TRUE(AppendLight(in, Stand(), &out, &why)) << why;
  ASSERT_EQ(out.size(), in.size() + 48 + 16);
  EXPECT_EQ(Get<u64>(out, 0x40 + 0x30), 5u);
  for (std::size_t i = 1; i < 5; ++i) EXPECT_LT(Get<std::int64_t>(out, 0x178 + 24 * i), Get<std::int64_t>(out, 0x178 + 24 * (i + 1)));
  for (std::size_t i = 0; i < 5; ++i) {
    const auto id = Get<u64>(out, 0x178 + 24 + 24 * i);
    if (id == kBody) EXPECT_EQ(Get<std::uint32_t>(out, 0x178 + 24 + 24 * i + 16), 71u);
    if (id == kPanel) EXPECT_EQ(Get<std::uint32_t>(out, 0x178 + 24 + 24 * i + 16), 72u);
  }
  // Pieces whose model has a replacement: without the copies here the game never draws them.
  EXPECT_EQ(Get<u64>(out, 0xf8 + 0x30), 5u);
  EXPECT_EQ(Get<u64>(out, 0xf8 + 8), 40u);
  bool stand = false, panel = false;
  for (std::size_t i = 0; i < 5; ++i) {
    const auto id = Get<u64>(out, list + 48 + 8 * i);
    stand |= id == kBody, panel |= id == kPanel;
    if (i > 0) EXPECT_LT(Get<std::int64_t>(out, list + 48 + 8 * (i - 1)), static_cast<std::int64_t>(id));
  }
  EXPECT_TRUE(stand && panel);
  EXPECT_EQ(Get<u64>(out, out.size() - 8), 77u);
  Put(&in, 0x178 + 24 + 24 + 8, std::int32_t{3});
  EXPECT_FALSE(AppendLight(in, Stand(), &out, &why)) << "a baked piece needs its own part of the lightmap";
}

TEST(CombatTerminal, StandsOnTheStationsCircle) {
  // both stations and ours are as far from the middle, and ours faces it
  const auto far = [](float x, float z) { return std::hypot(x - 40.70287f, z + 35.21387f); };
  EXPECT_NEAR(far(38.911f, -35.694f), far(kBodyPose[4], kBodyPose[6]), 0.002f);
  EXPECT_NEAR(far(41.183f, -37.006f), far(kBodyPose[4], kBodyPose[6]), 0.002f);
  EXPECT_NEAR((40.70287f - kBodyPose[4]) / far(kBodyPose[4], kBodyPose[6]), 0.5f, 0.002f);
  // the screen's place is 0.191 m in front of the stand
  EXPECT_NEAR(std::hypot(kPlacePose[4] - kBodyPose[4], kPlacePose[6] - kBodyPose[6]), 0.191f, 0.001f);
}

TEST(CombatTerminal, TheScriptStaysAwakeAtThePlace) {
  Bytes in = Rows(48, {5, kJumper, 7});
  Put(&in, 56 + 48 + 40, 0.0f), Put(&in, 56 + 48 + 44, 16.0f);
  Bytes out;
  std::string why;
  ASSERT_TRUE(StayAwake(in, &out, &why)) << why;
  EXPECT_EQ(Get<float>(out, 56 + 48 + 44), kAwake);
  EXPECT_GT(kAwake, std::hypot(kPlacePose[4], kPlacePose[6]) + 3.0f);
  Put(&out, 56 + 48 + 44, 16.0f);
  EXPECT_EQ(out, in);
  Put(&in, 56 + 48 + 44, 20.0f);
  EXPECT_FALSE(StayAwake(in, &out, &why));
}

TEST(CombatTerminal, ARowIsTakenOutWithItsList) {
  Bytes in = Rows(32, {5, kJumper, 7}), out;
  std::string why;
  ASSERT_TRUE(RemoveRow(in, 32, false, kJumper, &out, &why)) << why;
  EXPECT_EQ(detail::Flat(out, 32), 2u);
  EXPECT_EQ(Get<u64>(out, 56 + 32 + 8), 7u);
  EXPECT_FALSE(RemoveRow(out, 32, false, kJumper, &out, &why));

  in = Rows(88, {5, kScreen, 7});
  const std::size_t size[3] = {32, 64, 0};
  for (int i = 0; i < 3; ++i) Put<u64>(&in, 56 + 88 * i + 40, size[i]);
  for (int i = 0; i < 2; ++i) in.insert(in.end(), size[i], static_cast<std::uint8_t>(i + 1));
  ASSERT_TRUE(RemoveRow(in, 88, true, kScreen, &out, &why)) << why;
  ASSERT_EQ(out.size(), 56u + 2 * 88 + 32);
  EXPECT_EQ(Get<u64>(out, 56 + 88 + 8), 7u);
  EXPECT_EQ(out.back(), 1);
  in.pop_back();
  EXPECT_FALSE(RemoveRow(in, 88, true, kScreen, &out, &why));
}

TEST(CombatTerminal, TheStandIsSolid) {
  const Bytes in = Rows(48, {5, 6});
  Bytes out;
  std::string why;
  ASSERT_TRUE(AddShapes(in, &out, &why)) << why;
  ASSERT_EQ(detail::Flat(out, 48), 4u);
  const std::size_t at = 56 + 2 * 48;
  EXPECT_EQ(Get<u64>(out, at), Get<u64>(in, 56));
  EXPECT_EQ(Get<u64>(out, at + 8), kBody);
  EXPECT_EQ(Get<u64>(out, at + 24), 0x10u);
  EXPECT_EQ(Get<u64>(out, at + 40), 0xc9a71c55008660a1ull);
  EXPECT_EQ(Get<u64>(out, at + 48 + 40), 0xc072a194fdf3e8cfull);
  EXPECT_FALSE(AddShapes(out, &out, &why));

  // and its pieces have a node, which the stations' rows leave out
  Bytes t = Rows(176, {kOldBody, kOldPanel, 7});
  for (int i = 0; i < 3; ++i) Put(&t, 56 + 176 * i + 84, std::uint32_t{1});
  ASSERT_TRUE(Edit(5, t, &out, &why)) << why;
  for (int i = 0; i < 5; ++i) EXPECT_EQ(Get<std::uint32_t>(out, 56 + 176 * i + 84), i < 3 ? 1u : 0u);
}

}  // namespace
