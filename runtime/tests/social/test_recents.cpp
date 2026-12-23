// The RECENT PLAYERS page's data (social/recents.h) and the limit on asking (party/ask_limit.h).
#include <gtest/gtest.h>

#include "party/ask_limit.h"
#include "social/recents.h"

using namespace evr_social;

TEST(Recents, ReadsAtMostTheRowsThereAre) {
  std::vector<Recent> out;
  std::string body = R"({"players":[{"id":"a","name":"Alpha","avatar_url":"u","where":"match","state":"asked"},{"name":"no id"},7)";
  for (int i = 0; i < 20; ++i) body += R"(,{"id":"p)" + std::to_string(i) + R"("})";
  ASSERT_TRUE(ParseRecents(body + "]}", 10, &out));
  ASSERT_EQ(out.size(), 10u);
  EXPECT_STREQ(SeenText(out[0]), "Seen in match");
  EXPECT_STREQ(ButtonText(out[0]), "ADD");
  EXPECT_EQ(out[1].name, "PLAYER");
  EXPECT_STREQ(SeenText(out[1]), "Seen in lobby");
  EXPECT_STREQ(ButtonText(out[1]), "SEND REQUEST");
  EXPECT_FALSE(ParseRecents("{}", 10, &out));
  EXPECT_FALSE(ParseRecents("<html>", 10, &out));
}

TEST(Recents, SaysWhyThereIsNoList) {
  RpcReply r;
  EXPECT_STREQ(WhyNoRecents(r), "NOT AVAILABLE RIGHT NOW");
  for (const char* e : {"no_login", "login_refused", "nevr_signed_out", "nevr_refused", "unreachable", "no_service"}) {
    r.error = e;
    EXPECT_STRNE(WhyNoRecents(r), "NOT AVAILABLE RIGHT NOW") << e;
    EXPECT_LE(std::string(WhyNoRecents(r)).size(), 32u) << e;
  }
  r.error = "status";
  r.status = 404;
  EXPECT_STREQ(WhyNoRecents(r), "THIS SERVER HAS NO FRIENDS PAGE");
}

TEST(Recents, TheButtonFollowsTheReply) {
  RpcReply r;
  r.ok = true;
  r.body = R"({"state":"sent"})";
  EXPECT_EQ(AfterRequest(r), Recent::State::kSent);
  r.body = R"({"state":"friend"})";
  EXPECT_EQ(AfterRequest(r), Recent::State::kFriend);
  r.ok = false;
  r.error = "rate_limited";
  EXPECT_EQ(AfterRequest(r), Recent::State::kWait);
  r.error = "x";
  EXPECT_EQ(AfterRequest(r), Recent::State::kFailed);
  Recent p;
  for (const auto s : {Recent::State::kSending, Recent::State::kSent, Recent::State::kFriend}) {
    p.state = s;
    EXPECT_FALSE(CanAsk(p));
    EXPECT_LE(std::string(ButtonText(p)).size(), 16u);
  }
}

TEST(AskLimit, AForgottenAskDoesNotCount) {
  evr_party::AskLimit l;
  EXPECT_TRUE(l.MayAsk(1, 1000));
  EXPECT_FALSE(l.MayAsk(1, 1100));
  l.Forget(1);
  EXPECT_TRUE(l.MayAsk(1, 1200));
}
