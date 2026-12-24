// The RECENT PLAYERS page's data (social/recents.h) and the limit on asking (party/ask_limit.h).
#include <gtest/gtest.h>

#include "party/ask_limit.h"
#include "social/login_key.h"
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
  for (const char* e : {"not_logged_in", "login_refused", "unreachable", "server_old"}) {
    r.error = e;
    EXPECT_STRNE(WhyNoRecents(r), "NOT AVAILABLE RIGHT NOW") << e;
    EXPECT_LE(std::string(WhyNoRecents(r)).size(), 32u) << e;
  }
  r.error = "status";
  r.status = 404;
  EXPECT_STREQ(WhyNoRecents(r), "THIS SERVER NEEDS AN UPDATE");
}

TEST(LoginKey, IsASecretOfThisRunAndRefusalsAreToldApart) {
  using namespace login_key;
  ASSERT_EQ(Secret().size(), 64u);
  EXPECT_EQ(Secret().find_first_not_of("0123456789abcdef"), std::string::npos);
  EXPECT_EQ(Secret(), Secret());
  EXPECT_NE(Secret().substr(0, 8), Secret().substr(8, 8));
  EXPECT_EQ(WhyRefused(true, 401, "not logged in"), Refusal::kPending);
  EXPECT_EQ(WhyRefused(true, 400, "bad request"), Refusal::kOldServer);  // an Atlas from before login keys
  EXPECT_EQ(WhyRefused(true, 404, ""), Refusal::kOldServer);
  EXPECT_EQ(WhyRefused(true, 401, R"({"error":"Auth token or HTTP key required"})"), Refusal::kOldServer);
  EXPECT_EQ(WhyRefused(false, 0, ""), Refusal::kUnreachable);
  EXPECT_EQ(WhyRefused(true, 429, ""), Refusal::kUnreachable);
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
