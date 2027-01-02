// login_line.h: which connection party requests go through after the first one dropped.
#include <gtest/gtest.h>

#include "party/login_line.h"

namespace {
using evr_party::LoginLine;
using News = LoginLine::News;
constexpr std::uint64_t kFirst = 0x100000004, kSecond = 0x200000004;

LoginLine In() {
  LoginLine l;
  l.LoggedIn(kFirst);
  EXPECT_EQ(l.Now(kFirst), News::kFound);
  return l;
}

TEST(LoginLine, StaysWhileNothingChanges) {
  LoginLine l = In();
  EXPECT_EQ(l.Now(kFirst), News::kSame);
  EXPECT_EQ(l.Now(LoginLine::kUnknown), News::kSame);
  EXPECT_EQ(l.Peer(), kFirst);
  EXPECT_FALSE(l.Down());
}

TEST(LoginLine, AQuickNewConnectionIsTakenAtOnce) {
  LoginLine l = In();
  EXPECT_EQ(l.Now(kSecond), News::kNew);
  EXPECT_EQ(l.Peer(), kSecond);
  EXPECT_EQ(l.Now(kSecond), News::kSame);  // said once
}

TEST(LoginLine, WhileThereIsNoneNothingGoesOut) {
  LoginLine l = In();
  EXPECT_EQ(l.Now(LoginLine::kNone), News::kDown);
  EXPECT_EQ(l.Now(LoginLine::kNone), News::kSame);
  EXPECT_TRUE(l.Down());
  EXPECT_EQ(l.Now(kSecond), News::kNew);
  EXPECT_FALSE(l.Down());
  EXPECT_EQ(l.Now(LoginLine::kNone), News::kDown);
  EXPECT_EQ(l.Now(kSecond), News::kSame);  // the same one came back
  EXPECT_FALSE(l.Down());
}

// A game whose answer never matched the login's own connection is not believed: as it was before.
TEST(LoginLine, AnAnswerThatNeverMatchedIsNotBelieved) {
  LoginLine l;
  l.LoggedIn(kFirst);
  EXPECT_EQ(l.Now(LoginLine::kNone), News::kSame);
  EXPECT_EQ(l.Now(kSecond), News::kSame);
  EXPECT_EQ(l.Peer(), kFirst);
  EXPECT_FALSE(l.Down());
}

TEST(LoginLine, TheLogTellsTheTwoCausesApart) {
  LoginLine l = In();
  EXPECT_EQ(l.About(5000), "the login connection is the one of the login, no party message came yet");
  l.Heard(2000);
  EXPECT_EQ(l.About(5000), "the login connection is the one of the login, the last party message came 3 s ago");
  l.Now(kSecond);
  EXPECT_NE(l.About(5000).find("a newer one, followed"), std::string::npos);
  l.Now(LoginLine::kNone);
  EXPECT_NE(l.About(5000).find("is down"), std::string::npos);
}
}  // namespace
