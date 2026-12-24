#include <gtest/gtest.h>

#include "menu/config_list.h"

using namespace evr_config_switch;

namespace {

const char* kHome = R"({"configservice_host":"ws://10.0.0.1:4280/config","loginservice_host":"ws://10.0.0.1:4280/login?password=x"})";
const char* kHomeReordered = R"({ "loginservice_host": "ws://10.0.0.1:4280/login?password=x",
  "configservice_host": "ws://10.0.0.1:4280/config" })";
const char* kOther = R"({"configservice_host":"wss://echo.example.org/config","loginservice_host":"wss://echo.example.org/login"})";

std::vector<Saved> Three() {
  return {Saved{"Home", "10.0.0.1:4280", "2026-12-20T00:00:00Z", kHome},
          Saved{"EchoVRCE", "echo.example.org", "2026-12-20T01:00:00Z", kOther},
          Saved{"Test", "t:1", "2026-12-20T02:00:00Z", R"({"configservice_host":"ws://t:1/config"})"}};
}

}  // namespace

TEST(ConfigList, ParsesTheRpcReply) {
  const auto s = ParseSaved(R"({"configs":[{"name":"Home","server":"10.0.0.1:4280","saved":"2026-12-20T00:00:00Z",
    "config":"{}"},{"name":"","config":"{}"},{"name":"NoConfig"},7]})");
  ASSERT_EQ(s.size(), 1u);
  EXPECT_EQ(s[0].name, "Home");
  EXPECT_EQ(s[0].server, "10.0.0.1:4280");
  EXPECT_TRUE(ParseSaved("not json").empty());
  EXPECT_TRUE(ParseSaved(R"({"configs":5})").empty());
}

TEST(ConfigList, WrongTypesInAFileAreNoCrash) {
  EXPECT_TRUE(ParseSaved(R"({"configs":[{"name":5,"config":"{}"},{"name":"A","config":{}}]})").empty());
  EXPECT_EQ(ServerOf(R"({"configservice_host":7})"), "");
}

TEST(ConfigList, AddedConfigsComeBeforeTheOnesOnAtlas) {
  const Saved added{"Mine", "m:1", "2026-12-21T00:00:00Z", R"({"configservice_host":"ws://m:1/config"})"};
  auto all = WithAdded(Three(), {added});
  ASSERT_EQ(all.size(), 4u);
  EXPECT_EQ(all[0].name, "Mine");
  EXPECT_EQ(all[1].name, "Home");
  EXPECT_EQ(Layout(all, kHome)[1].name, "MINE");
  EXPECT_EQ(WithAdded(Three(), {}).size(), 3u);
  EXPECT_EQ(WithAdded({}, {added}).size(), 1u);
  // The same config in both is listed once, by the name it has here
  all = WithAdded(Three(), {Saved{"House", "", "2026-12-01T00:00:00Z", kHomeReordered}});
  ASSERT_EQ(all.size(), 3u);
  EXPECT_EQ(all[0].name, "House");
  // The installer names a config it only kept by its server: Atlas's name says more
  all = WithAdded(Three(), {Saved{"10.0.0.1:4280", "10.0.0.1:4280", "2026-12-21T00:00:00Z", kHome}});
  ASSERT_EQ(all.size(), 3u);
  EXPECT_EQ(all[0].name, "Home");
  // One name, two configs: the one saved last
  all = WithAdded(Three(), {Saved{"TEST", "", "2026-12-21T00:00:00Z", added.config}});
  ASSERT_EQ(all.size(), 3u);
  EXPECT_EQ(all[0].config, added.config);
  all = WithAdded(Three(), {Saved{"test", "", "2026-12-19T00:00:00Z", added.config}});
  ASSERT_EQ(all.size(), 3u);
  EXPECT_EQ(all[2].name, "Test");
}

TEST(ConfigList, SameConfigIgnoresOrderAndSpacing) {
  EXPECT_TRUE(SameConfig(kHome, kHomeReordered));
  EXPECT_FALSE(SameConfig(kHome, kOther));
  EXPECT_FALSE(SameConfig("junk", "junk"));
}

TEST(ConfigList, ServerNeverHasTheLogin) {
  EXPECT_EQ(ServerOf(kHome), "10.0.0.1:4280");
  EXPECT_EQ(ServerOf(R"({"configservice_host":"ws://user:pw@host:1/config?x=1"})"), "host:1");
  EXPECT_EQ(ServerOf("{}"), "");
}

TEST(ConfigList, ShownNamesFitTheRow) {
  EXPECT_EQ(Shown("EchoVRCE"), "ECHOVRCE");
  EXPECT_EQ(Shown("a very long config name here"), "A VERY LONG CONFIG N..");
  EXPECT_LE(Shown(std::string(40, 'x')).size(), kMaxShown);
}

TEST(ConfigList, RunningConfigFirstThenTheOthers) {
  const auto rows = Layout(Three(), kHomeReordered);
  EXPECT_EQ(rows[0].name, "HOME");
  EXPECT_EQ(rows[0].saved, -1);  // OK on it changes nothing
  EXPECT_EQ(rows[1].name, "ECHOVRCE");
  EXPECT_EQ(rows[1].saved, 1);
  EXPECT_EQ(rows[2].name, "TEST");
  EXPECT_EQ(rows[2].saved, 2);
  EXPECT_EQ(rows[3].name, kAddHint);
  EXPECT_EQ(rows[3].saved, -1);
}

TEST(ConfigList, UnsavedRunningConfigShowsItsServer) {
  const auto rows = Layout(Three(), R"({"configservice_host":"ws://192.168.1.2:4280/config"})");
  EXPECT_EQ(rows[0].name, "192.168.1.2:4280");
  EXPECT_EQ(Layout({}, "{}")[0].name, "UNSAVED CONFIG");
  EXPECT_EQ(rows[1].saved, 0);
  EXPECT_EQ(rows[3].saved, 2);  // four saved would not all fit: three under the running one
}

TEST(ConfigList, NothingSavedOffersTheCommand) {
  const auto rows = Layout({}, kHome);
  EXPECT_EQ(rows[1].name, kAddHint);
  EXPECT_TRUE(rows[2].name.empty());
  EXPECT_EQ(rows[2].saved, -1);
}

TEST(ConfigList, PreviousConfigIsTheWayBack) {
  const std::vector<Saved> echo = {Saved{"EchoVRCE", "echo.example.org", "", kOther}};
  const auto saved = WithPrevious(echo, kHome, kOther);
  ASSERT_EQ(saved.size(), 2u);
  EXPECT_EQ(saved[0].name, "PREVIOUS");
  EXPECT_EQ(saved[0].server, "10.0.0.1:4280");
  const auto rows = Layout(saved, kOther);
  EXPECT_EQ(rows[0].name, "ECHOVRCE");
  EXPECT_EQ(rows[1].name, "PREVIOUS");
  EXPECT_EQ(rows[1].saved, 0);
  EXPECT_EQ(WithPrevious(echo, kOther, kOther).size(), 1u);          // previous is the running one
  EXPECT_EQ(WithPrevious(echo, kHomeReordered, kHome).size(), 1u);   // same config, other order
  EXPECT_EQ(WithPrevious(Three(), kHome, kOther).size(), 3u);        // already saved
  EXPECT_EQ(WithPrevious(echo, "", kOther).size(), 1u);              // none
}
