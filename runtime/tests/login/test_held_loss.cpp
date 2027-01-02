// held_loss.h: a drop that ends in time is not told to the game.
#include <gtest/gtest.h>

#include "login/held_loss.h"

namespace {
using evr_login::HeldLosses;
using Do = HeldLosses::Do;
using namespace evr_login::tcp_event;
constexpr HeldLosses::Loss kLoss{nullptr, 7, 0x55};
constexpr int kLoggedIn = 3, kInGame = 9;

TEST(HeldLoss, AShortDropStaysUnseen) {
  HeldLosses h;
  EXPECT_EQ(h.On(kLost, HeldLosses::kLogin, kLoggedIn, kLoss, 1000), Do::kHold);
  EXPECT_FALSE(h.Due(4000));
  EXPECT_EQ(h.On(kRestored, HeldLosses::kLogin, kLoggedIn, kLoss, 4000), Do::kBack);
  EXPECT_FALSE(h.Due(1000000));
}
TEST(HeldLoss, ALongOneIsToldOnce) {
  HeldLosses h;
  h.On(kLost, HeldLosses::kLogin, kInGame, kLoss, 1000);
  EXPECT_FALSE(h.Due(1000 + HeldLosses::kHoldMs - 1));
  const auto loss = h.Due(1000 + HeldLosses::kHoldMs);
  ASSERT_TRUE(loss);
  EXPECT_EQ(loss->peer, 7u);
  EXPECT_EQ(loss->name, 0x55u);
  EXPECT_FALSE(h.Due(1000000));
  EXPECT_EQ(h.On(kRestored, HeldLosses::kLogin, -95, kLoss, 1000001), Do::kPass);
}
TEST(HeldLoss, TriesThatFailDoNotEndTheWaitNorStartItAnew) {
  HeldLosses h;
  h.On(kLost, HeldLosses::kLogin, kLoggedIn, kLoss, 1000);
  EXPECT_EQ(h.On(kFailed, HeldLosses::kLogin, kLoggedIn, kLoss, 30000), Do::kSwallow);
  EXPECT_EQ(h.On(kLost, HeldLosses::kLogin, kLoggedIn, kLoss, 40000), Do::kSwallow);
  EXPECT_TRUE(h.Due(1000 + HeldLosses::kHoldMs));
}
TEST(HeldLoss, BeforeTheLoginAndOnAnErrorPageTheGameHearsAtOnce) {
  HeldLosses h;
  for (const int state : {-95, 0, 1, 2, 12345}) EXPECT_EQ(h.On(kLost, HeldLosses::kLogin, state, kLoss, 0), Do::kPass) << state;
  EXPECT_EQ(h.On(kFailed, HeldLosses::kLogin, kLoggedIn, kLoss, 0), Do::kPass);  // nothing waits
  EXPECT_FALSE(h.Due(1000000));
}
TEST(HeldLoss, TheMatchmakerHasItsOwnWaitAndInAMatchTheGameKnowsWhatToDo) {
  HeldLosses h;
  EXPECT_EQ(h.On(kLost, HeldLosses::kMatchmaker, kInGame, kLoss, 0), Do::kPass);
  EXPECT_EQ(h.On(kLost, HeldLosses::kMatchmaker, kLoggedIn, kLoss, 1000), Do::kHold);
  EXPECT_EQ(h.On(kLost, HeldLosses::kLogin, kLoggedIn, kLoss, 1000), Do::kHold);
  EXPECT_EQ(h.On(kRestored, HeldLosses::kLogin, kLoggedIn, kLoss, 2000), Do::kBack);
  EXPECT_TRUE(h.Due(1000 + HeldLosses::kHoldMs));
}
TEST(HeldLoss, OtherConnectionsAreLeftAlone) {
  HeldLosses h;
  EXPECT_EQ(h.On(kLost, HeldLosses::kNeither, kLoggedIn, kLoss, 0), Do::kPass);
  EXPECT_FALSE(h.Due(1000000));
}
}  // namespace
