// gpu_guard_rules.h: the Christmas lobby off after it hung the GPU, back on for a new map.
#include <gtest/gtest.h>

#include "maps/gpu_guard_rules.h"

namespace {
using namespace evr_maps;

TEST(GpuGuard, OffOnlyForTheMapThatHung) {
  const std::string hung = LobbyMapKey(693553735, 134423513684132688ull);
  const GpuGuard g = AfterDeviceLost({}, true, hung, "DXGI_ERROR_DEVICE_HUNG");
  EXPECT_TRUE(ChristmasOff(g, hung));
  EXPECT_FALSE(ChristmasOff(g, LobbyMapKey(693553735, 134423513684132689ull)));  // a new map: another go
  EXPECT_FALSE(ChristmasOff({}, hung));
}

TEST(GpuGuard, ANewFixInTheRuntimeGetsAnotherGo) {
  // as 0.10.10 and 0.10.11 wrote it, without the fix number
  EXPECT_FALSE(ChristmasOff({"693553735 134423513684132688", "DXGI_ERROR_DEVICE_HUNG"}, LobbyMapKey(693553735, 134423513684132688ull)));
}

TEST(GpuGuard, ALossOutsideTheChristmasLobbyChangesNothing) {
  const std::string key = LobbyMapKey(10, 20);
  EXPECT_TRUE(AfterDeviceLost({}, false, key, "x").off_for.empty());
  const GpuGuard before{"1 2", "earlier"};
  EXPECT_EQ(AfterDeviceLost(before, false, key, "x").off_for, "1 2");
  EXPECT_TRUE(AfterDeviceLost({}, true, LobbyMapKey(0, 5), "no map installed").off_for.empty());
}

TEST(GpuGuard, AMatchAfterTheLobbyLeavesIt) {
  EXPECT_TRUE(LeavesLobby("loader.session fire level=mpl_arena_a origin=api class=play-stock"));
  EXPECT_TRUE(LeavesLobby("loader.session fire level=mpl_combat_dyson origin=api class=play-map"));
  for (const char* line : {"loader.session fire level=mpl_lobby_b2 origin=api class=play-map",
                           "loader.session fire level=mpl_lobby_b2 origin=api class=play-stock",
                           "loader.session fire level=mpl_lobby_b_arena origin=api class=inherit",
                           "loader.session fire level=mnu_master_mp_ingame origin=api class=session",
                           "loader.live live=none", ""})
    EXPECT_FALSE(LeavesLobby(line)) << line;
}

TEST(GpuGuard, FileRoundTripAndJunk) {
  const GpuGuard g = ReadGpuGuard(WriteGpuGuard({"5 6", "DXGI_ERROR_DEVICE_HUNG"}));
  EXPECT_EQ(g.off_for, "5 6");
  EXPECT_EQ(g.reason, "DXGI_ERROR_DEVICE_HUNG");
  EXPECT_TRUE(ReadGpuGuard("not json").off_for.empty());
  EXPECT_TRUE(ReadGpuGuard("[1]").off_for.empty());
  EXPECT_TRUE(ReadGpuGuard(R"({"christmas_off_for": 3})").off_for.empty());
}

}  // namespace
