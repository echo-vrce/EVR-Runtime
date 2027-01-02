// login_watch.h: "Logging in" ends.
#include <gtest/gtest.h>

#include "login/login_watch.h"

namespace {
using W = evr_login::LoginWatch;
using Do = W::Do;

/// The game, one frame each 100 ms.
struct Game {
  W watch;
  std::uint64_t now = 5000;
  int state = 2;
  std::uint32_t flags = 0;
  bool connected = true;

  /// The first thing the watch does within `ms`, else kNothing.
  Do Run(std::uint64_t ms) {
    for (const std::uint64_t end = now + ms; now < end; now += 100)
      if (const Do d = watch.Step(state, flags, connected, now); d != Do::kNothing) return d;
    return Do::kNothing;
  }
};

TEST(LoginWatch, ANormalLoginIsLeftAlone) {
  Game g;
  g.connected = false;
  g.flags = W::kSent;
  EXPECT_EQ(g.Run(5000), Do::kNothing);
  g.connected = true;
  EXPECT_EQ(g.Run(8000), Do::kNothing);
  g.flags = W::kLoggedIn;
  EXPECT_EQ(g.Run(5000), Do::kNothing);
  g.state = 3;
  EXPECT_EQ(g.Run(600000), Do::kNothing);
}
TEST(LoginWatch, ALoginLostWithItsConnectionIsSentOnTheNextOne) {
  Game g;
  g.flags = W::kSent;
  g.Run(1000);
  g.flags = 0, g.connected = false;
  EXPECT_EQ(g.Run(4000), Do::kNothing);
  g.connected = true;
  EXPECT_EQ(g.Run(2000), Do::kLogIn);
}
TEST(LoginWatch, ARequestThatNeverWentOutOrHadNoAnswerIsSentAgain) {
  for (const std::uint32_t flags : {W::kBegun, W::kSent}) {
    Game g;
    g.flags = flags;
    EXPECT_EQ(g.Run(9000), Do::kNothing);
    EXPECT_EQ(g.Run(7000), Do::kLogIn);
  }
}
TEST(LoginWatch, AMissingProfileIsAskedForAgain) {
  Game g;
  g.flags = W::kLoggedIn;
  EXPECT_EQ(g.Run(11000), Do::kProfile);
}
TEST(LoginWatch, ItEndsOnTheFailurePage) {
  for (const std::uint32_t flags : {0u, W::kBegun, W::kSent, W::kLoggedIn}) {
    Game g;
    g.flags = flags;
    int again = 0;
    Do d;
    while ((d = g.Run(100000)) != Do::kFail && again < 100) ++again, g.now += 100;
    EXPECT_EQ(d, Do::kFail);
    EXPECT_LE(again, W::kTries);
    EXPECT_LE(g.now, 5000 + W::kLongestMs + 1000);
  }
}
TEST(LoginWatch, NoConnectionEndsOnTheFailurePage) {
  Game g;
  g.connected = false;
  EXPECT_EQ(g.Run(29000), Do::kNothing);
  EXPECT_EQ(g.Run(2000), Do::kFail);
}
TEST(LoginWatch, AConnectionThatComesAndGoesEndsToo) {
  Game g;
  Do d = Do::kNothing;
  for (int i = 0; i < 200 && d != Do::kFail; ++i) {
    g.connected = i % 2 == 0;
    d = g.Run(900);
  }
  EXPECT_EQ(d, Do::kFail);
}
TEST(LoginWatch, RetryStartsAnew) {
  Game g;
  g.connected = false;
  EXPECT_EQ(g.Run(31000), Do::kFail);
  g.state = -0x5e;
  EXPECT_EQ(g.Run(60000), Do::kNothing);
  g.state = 2;
  EXPECT_EQ(g.Run(29000), Do::kNothing);
}
TEST(LoginWatch, ASleepingHeadsetDoesNotCount) {
  Game g;
  g.flags = W::kSent;
  g.Run(3000);
  g.now += 3600000;
  EXPECT_EQ(g.Run(5000), Do::kNothing);
  EXPECT_EQ(g.Run(8000), Do::kLogIn);
}
TEST(LoginWatch, AnOfflineUserIsLeftAlone) {
  Game g;
  g.flags = W::kOffline;
  EXPECT_EQ(g.Run(600000), Do::kNothing);
}
}  // namespace
