// When the menu may begin multiplayer (menu/multiplayer.h).
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include "menu/multiplayer.h"

namespace mp = evr_multiplayer;

TEST(Multiplayer, RunsFromLoadingGlobalOn) {
  for (const std::int32_t s : {-100, -1, 0, 1, 2, 3}) EXPECT_FALSE(mp::Running(s)) << s;  // errors, sign-in, logged in
  for (const std::int32_t s : {4, 5, 6, 7, 8, 9}) EXPECT_TRUE(mp::Running(s)) << s;
}

TEST(Multiplayer, ReadsTheGamesState) {
  std::int32_t state = 3;
  std::vector<std::uint8_t> game(mp::kNetGameOffset + 8, 0);
  const std::uintptr_t at = reinterpret_cast<std::uintptr_t>(game.data());
  const std::uintptr_t space[2] = {0, at};
  const auto spaceAt = reinterpret_cast<std::uint64_t>(&space[0]);
  EXPECT_FALSE(mp::RunningIn(at));  // no net game yet
  const std::int32_t* net = &state;
  std::memcpy(game.data() + mp::kNetGameOffset, &net, sizeof(net));
  EXPECT_FALSE(mp::RunningInSpace(spaceAt));
  state = 5;
  EXPECT_TRUE(mp::RunningIn(at));
  EXPECT_TRUE(mp::RunningInSpace(spaceAt));
  EXPECT_FALSE(mp::RunningIn(0));
  EXPECT_FALSE(mp::RunningInSpace(0));
}
