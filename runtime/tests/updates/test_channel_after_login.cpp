// The update channel asked after the login (updates/channel_after_login.h).
#include <gtest/gtest.h>

#include "updates/channel_after_login.h"

using namespace evr_updates;

namespace {
const std::string kFeed = "https://x/devtest/manifest.signed.json";
const std::string kBeta = R"({"channel":"beta","feed":")" + kFeed + R"("})", kStable = R"({"channel":"stable"})";

struct Fake {
  std::string file, url, token;
  ChannelAfterLogin::Reply reply{true, 200, kBeta};
  bool canWrite = true;
  int asked = 0, written = 0;
  ChannelAfterLogin c;
  ChannelAfterLogin::Io Io() {
    return {[this](const std::string& u, const std::string& t) { return ++asked, url = u, token = t, reply; },
            [](const std::string& s) { return s == "http://a/api" ? std::string(64, 'a') : std::string(64, 'b'); },
            [this] { return file; },
            [this](const std::string& t) { return canWrite ? (++written, file = t, true) : false; }};
  }
  std::string At(std::uint64_t now, const char* base = "http://A/api") { return c.Step(now, base, "tok", Io()); }
};
}  // namespace

TEST(ChannelAfterLogin, OnlyAtlassTwoAnswersCount) {
  EXPECT_EQ(ParseChannelAnswer(kBeta).feed, kFeed);
  EXPECT_TRUE(ParseChannelAnswer(kStable).valid);
  for (const char* bad : {"", "<html>", "[]", "{}", "null", R"({"channel":5})", R"({"channel":"beta"})",
                          R"({"channel":"beta","feed":"file:///x"})"})
    EXPECT_FALSE(ParseChannelAnswer(bad).valid) << bad;
}

TEST(ChannelAfterLogin, FileRulesAreTheLoaders) {
  const ChannelAnswer beta{true, kFeed}, stable{true, ""};
  const auto keep = [](const std::string& old, const char* server, const ChannelAnswer& a) {
    const std::string t = KeepChannel(old, server, a);
    return t.empty() ? nlohmann::json() : nlohmann::json::parse(t);
  };
  const auto kept = [](const char* server, const std::string& feed, bool changed) {
    return nlohmann::json{{"server", server}, {"feed", feed}, {"changed", changed}};
  };
  EXPECT_EQ(keep("", "s1", beta), kept("s1", kFeed, false));
  const std::string old = R"({"server":"s1","feed":""})";  // a loader of up to 1.0.3 wrote it
  EXPECT_EQ(keep(old, "s1", beta), kept("s1", kFeed, true));
  EXPECT_TRUE(keep(old, "s1", stable).is_null()) << "nothing new: the file stays";
  const std::string b = kept("s1", kFeed, false).dump();
  EXPECT_TRUE(keep(b, "s2", stable).is_null()) << "another server cannot end it";
  EXPECT_EQ(keep(b, "s1", stable), kept("s1", "", true));
  EXPECT_EQ(keep(kept("s1", "", true).dump(), "s2", stable), kept("s2", "", true));
  EXPECT_TRUE(keep(b, "s1", {}).is_null());
  for (const char* bad : {"not json", "[]", R"({"server":5,"feed":""})", R"({"server":"s2","feed":"file:///x"})"})
    EXPECT_EQ(keep(bad, "s1", stable), kept("s1", "", false)) << bad;
}

TEST(ChannelAfterLogin, ATestChannelsNameIsKeptAndShown) {
  Fake f;
  f.file = R"({"server":"aaaaaaaaaaaaaaaa","feed":")" + kFeed + R"("})";  // from before names
  EXPECT_EQ(ShownChannel("beta", f.file), "beta");
  f.reply.body = R"({"channel":"beta","feed":")" + kFeed + R"(","name":"testing123"})";
  EXPECT_EQ(f.At(1000), "channel after login: testing123, saved for the next start");
  EXPECT_EQ(ShownChannel("beta", f.file), "testing123");
  EXPECT_EQ(ShownChannel("beta", R"({"name":"alpha"})"), "alpha") << "a build no server has said anything about";
  EXPECT_EQ(ShownChannel("stable", f.file), "stable");
  EXPECT_EQ(ShownChannel("", f.file), "") << "not known yet";
  for (const char* bad : {"", "not json", R"({"name":5})", R"({"name":""})", R"({"name":"Bad_Name"})", R"({"name":"stable"})"})
    EXPECT_EQ(ShownChannel("beta", bad), "beta") << bad;
}

TEST(ChannelAfterLogin, AsksOnceLoggedInAndAgainLater) {
  Fake f;
  EXPECT_EQ(f.c.Step(0, "http://A/api", "", f.Io()), "");
  EXPECT_EQ(f.asked, 0) << "no token: not logged in yet";
  EXPECT_EQ(f.At(1000), "channel after login: beta, saved for the next start");
  EXPECT_EQ(f.url, "http://A/api/evr/runtime/channel");
  EXPECT_EQ(f.token, "tok");
  EXPECT_EQ(nlohmann::json::parse(f.file)["server"], std::string(16, 'a')) << "the address in small letters";
  f.At(1000 + ChannelAfterLogin::kAgainMs - 1);
  EXPECT_EQ(f.asked, 1);
  f.At(1000 + ChannelAfterLogin::kAgainMs);
  EXPECT_EQ(f.asked, 2);
  EXPECT_EQ(f.written, 1);
  f.reply.body = kStable;
  EXPECT_EQ(f.At(1000 + 2 * ChannelAfterLogin::kAgainMs), "channel after login: stable, saved for the next start");
}

TEST(ChannelAfterLogin, AFailureChangesNothingAndIsTriedAgain) {
  Fake f;
  f.file = "before";
  for (const ChannelAfterLogin::Reply& r :
       {ChannelAfterLogin::Reply{false, 0, ""}, {true, 401, kStable}, {true, 500, ""}, {true, 200, "<html>"}}) {
    f.c = {};
    f.reply = r;
    f.At(5);
    EXPECT_EQ(f.file, "before");
  }
  f.reply = {true, 200, kBeta};
  f.canWrite = false;
  EXPECT_EQ(f.At(5 + ChannelAfterLogin::kRetryMs), "channel after login: beta, could NOT be saved");
  f.canWrite = true;
  f.At(5 + 2 * ChannelAfterLogin::kRetryMs);
  EXPECT_NE(f.file, "before");
}
