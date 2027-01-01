// The tablet's MOD tab: the rules (tablet/moderator.h), its page, and the whole against a stand-in tablet.
#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <vector>

#include "evr/events.h"
#include "evr/symbol.h"
#include "friends/ui_canvas.h"
#include "tablet/moderator.h"
#include "tablet/moderator_page.h"
#include "tablet/moderator_panel.h"
#include "tablet/volume_page.h"
#include "tablet/volume_panel.h"

namespace evr_moderator {
namespace {

namespace ui = nevr_ui_canvas;
using nlohmann::json;
constexpr std::int64_t kNow = 1767000000;

json Person(const std::string& id, const std::string& name, const std::string& team = "blue") {
  return {{"user_id", id}, {"name", name}, {"discord", "d-" + name}, {"team", team}, {"kicks", 0}, {"suspensions", 0}};
}
json Room(const std::string& match, std::vector<json> players) {
  return {{"moderator", true},
          {"match_id", match},
          {"guild", "Guild"},
          {"players", players},
          {"reasons", {{{"key", "trolling"}, {"label", "TROLLING"}}, {{"key", "exploits"}, {"label", "EXPLOITS"}}}},
          {"durations", {{{"key", "1h"}, {"label", "1 HOUR"}}, {{"key", "7d"}, {"label", "7 DAYS"}}}},
          {"mute_durations", {{{"key", "1h"}, {"label", "1 HOUR"}}, {{"key", "7d"}, {"label", "7 DAYS"}}, {{"key", "30d"}, {"label", "30 DAYS"}}}}};
}

/// The tab with an Atlas behind it that answers at once, or not at all.
struct Play {
  Tab tab;
  std::uint64_t ms = 100000;
  json room = Room("m1", {Person("1", "Ann"), Person("2", "Bob"), Person("3", "Cat", "orange")});
  bool answers = true;
  std::vector<Call> asked;                 // all but the lists
  std::map<std::string, Reply> says;       // by rpc
  std::uint32_t last = 0;

  static Reply Fine(const json& j) { return {true, 200, "", j.dump()}; }
  static Reply No(const char* why, long status = 400) { return {false, status, why, ""}; }
  void Run(std::uint64_t more = 0, bool up = true) {
    ms += more;
    tab.Step(up, ms);
    for (Call c; tab.Take(&c, ms);) {
      last = c.number;
      if (c.rpc != "moderator/lobby") asked.push_back(c);
      if (!answers) continue;
      if (c.rpc == "moderator/lobby") tab.Answer(c.number, Fine(room), ms);
      else if (says.count(c.rpc) != 0) tab.Answer(c.number, says[c.rpc], ms);
      else if (c.rpc == "moderator/prepare") tab.Answer(c.number, Fine(Agree(json::parse(c.json))), ms);
      else if (c.rpc == "moderator/confirm") tab.Answer(c.number, Fine({{"done", true}}), ms);
    }
  }
  json Agree(const json& r) const {
    std::string name;
    for (const json& p : room["players"])
      if (p["user_id"] == r["user_id"]) name = p["name"];
    json out{{"token", "t"}, {"user_id", r["user_id"]}, {"name", name}, {"action", r["action"]}, {"seconds", 60}};
    if (r["action"] == "mute" || r["action"] == "suspend") out["reason"] = "Trolling.", out["duration"] = r["duration"] == "30d" ? "30 DAYS" : r["duration"] == "7d" ? "7 DAYS" : "1 HOUR";
    if (r["action"] == "rename") out["new_name"] = "ChangeName12345678";
    return out;
  }
  void Press(Button b, unsigned i = 0, std::uint64_t after = 2000) {
    ms += after;
    tab.Press(b, i, ms);
    Run();
  }
  View Look() const { return tab.Look(ms, kNow); }
  Play& Open() {
    Run();
    Press(Button::kTab);
    return *this;
  }
  /// To the first question about a card's player.
  Play& Ask(unsigned card, Action a) {
    Open();
    Press(Button::kCard, card);
    Press(Button::kAction, static_cast<unsigned>(a));
    if (a == Action::kSuspend) Press(Button::kChoice, 0), Press(Button::kChoice, 1);
    if (a == Action::kMute) Press(Button::kChoice, 2);
    return *this;
  }
  std::size_t Sent(const char* rpc) const {
    std::size_t n = 0;
    for (const Call& c : asked) n += c.rpc == rpc;
    return n;
  }
};

TEST(ModeratorTab, OnlyForModerators) {
  Play p;
  p.room = {{"moderator", false}};
  p.Run();
  EXPECT_FALSE(p.Look().tab);
  p.Press(Button::kTab);
  EXPECT_FALSE(p.tab.Open());
  p.room = {{"moderator", "yes"}};
  p.Run(60000);
  EXPECT_FALSE(p.Look().tab) << "nonsense is a no";

  Play q;
  q.answers = false;
  q.Run();
  EXPECT_FALSE(q.Look().tab) << "not before Atlas says so";
  q.tab.Answer(q.last, Play::No("", 404), q.ms);
  q.Run(60000);
  EXPECT_FALSE(q.Look().tab);

  Play r;
  r.Ask(0, Action::kKick);
  EXPECT_TRUE(r.Look().tab);
  r.room = {{"moderator", false}};
  r.Run(6000);
  EXPECT_FALSE(r.Look().tab) << "no longer one";
  EXPECT_EQ(r.Look().screen, Screen::kClosed);
  r.Press(Button::kYes);
  EXPECT_TRUE(r.asked.empty());
}

TEST(ModeratorTab, AsksAtlasNowAndThen) {
  Play p;
  p.room = {{"moderator", false}};
  int lists = 0;
  for (int i = 0; i < 600; ++i) {  // a minute with the tablet up
    p.ms += 100;
    p.tab.Step(true, p.ms);
    for (Call c; p.tab.Take(&c, p.ms); ++lists) p.tab.Answer(c.number, Play::Fine(p.room), p.ms);
  }
  EXPECT_LE(lists, 5);
  EXPECT_GE(lists, 3);
  p.tab.Step(false, p.ms);
  Call c;
  EXPECT_FALSE(p.tab.Take(&c, p.ms + 1000000)) << "not while the tablet is away";
}

TEST(ModeratorTab, KickTakesTwoYes) {
  Play p;
  p.Ask(1, Action::kKick);
  View v = p.Look();
  EXPECT_EQ(v.screen, Screen::kAsk);
  EXPECT_EQ(v.who, "Bob");
  EXPECT_TRUE(p.asked.empty()) << "nothing is sent before the first yes";
  p.Press(Button::kYes);
  ASSERT_EQ(p.asked.size(), 1u);
  EXPECT_EQ(json::parse(p.asked[0].json), (json{{"match_id", "m1"}, {"user_id", "2"}, {"action", "kick"}}));
  EXPECT_EQ(p.Look().screen, Screen::kSure);
  EXPECT_FALSE(p.Look().yes) << "too soon";
  p.Press(Button::kYes, 0, 0), p.Press(Button::kYes, 0, 700);
  EXPECT_EQ(p.Sent("moderator/confirm"), 0u) << "tapped again and again";
  p.Run(1500);
  EXPECT_TRUE(p.Look().yes);
  p.Press(Button::kYes);
  ASSERT_EQ(p.Sent("moderator/confirm"), 1u);
  EXPECT_EQ(json::parse(p.asked[1].json), (json{{"token", "t"}, {"user_id", "2"}, {"action", "kick"}}));
  EXPECT_EQ(p.Look().screen, Screen::kDone);
  EXPECT_EQ(p.Look().ask, "WAS KICKED");
  p.Press(Button::kYes);
  EXPECT_EQ(p.Look().screen, Screen::kList);
  EXPECT_EQ(p.asked.size(), 2u);
}

TEST(ModeratorTab, ASuspensionWithAClipAsksWhoReported) {
  Play p;
  p.room["clips"] = true;
  p.room["players"][0]["self"] = true;
  p.Ask(1, Action::kSuspend);
  ASSERT_EQ(p.tab.Now(), Screen::kReporter);
  EXPECT_EQ(p.Look().choices, (std::vector<std::string>{"I SAW IT", "Bob", "SOMEONE ELSE"}));
  p.Press(Button::kBack);
  EXPECT_EQ(p.tab.Now(), Screen::kDuration);
  p.Press(Button::kChoice, 1), p.Press(Button::kChoice, 1), p.Press(Button::kYes);
  EXPECT_EQ(json::parse(p.asked.back().json)["reporter"], "Bob");
  Play q;  // a full lobby: the choices fit the page
  q.room["clips"] = true;
  for (int i = 4; i < 20; ++i) q.room["players"].push_back(Person(std::to_string(i).c_str(), ("P" + std::to_string(i)).c_str()));
  q.Ask(0, Action::kSuspend);
  EXPECT_EQ(q.Look().choices.size(), kChoices);
  EXPECT_EQ(q.Look().choices.back(), "SOMEONE ELSE");
  q.Press(Button::kChoice, kChoices - 1), q.Press(Button::kYes);
  EXPECT_FALSE(json::parse(q.asked.back().json).contains("reporter"));
}

TEST(ModeratorTab, SuspendSendsKeysOnly) {
  Play p;
  p.Ask(2, Action::kSuspend);
  EXPECT_EQ(p.Look().ask, "SUSPEND FOR 7 DAYS?");
  EXPECT_EQ(p.Look().detail, "TROLLING");
  p.Press(Button::kYes);
  ASSERT_EQ(p.asked.size(), 1u);
  EXPECT_EQ(json::parse(p.asked[0].json), (json{{"match_id", "m1"}, {"user_id", "3"}, {"action", "suspend"}, {"reason", "trolling"}, {"duration", "7d"}}));
  p.Run(2000);
  EXPECT_EQ(p.Look().ask, "REALLY SUSPEND FOR 7 DAYS?");
  EXPECT_EQ(p.Look().detail, "Trolling.");
  p.Press(Button::kNo);
  EXPECT_EQ(p.Look().screen, Screen::kPlayer);
  p.Press(Button::kYes);
  EXPECT_EQ(p.Sent("moderator/confirm"), 0u);
}

TEST(ModeratorTab, AMuteHasATimeAndNoReason) {
  Play p;
  p.Open();
  p.Press(Button::kCard, 0);
  p.Press(Button::kAction, static_cast<unsigned>(Action::kMute));
  EXPECT_EQ(p.Look().screen, Screen::kDuration);
  EXPECT_EQ(p.Look().choices.size(), 3u) << "its own times";
  p.Press(Button::kBack);
  EXPECT_EQ(p.Look().screen, Screen::kPlayer);
  p.Press(Button::kAction, static_cast<unsigned>(Action::kMute));
  p.Press(Button::kChoice, 2);
  EXPECT_EQ(p.Look().ask, "MUTE FOR 30 DAYS?");
  p.Press(Button::kYes);
  ASSERT_EQ(p.asked.size(), 1u);
  EXPECT_EQ(json::parse(p.asked[0].json), (json{{"match_id", "m1"}, {"user_id", "1"}, {"action", "mute"}, {"duration", "30d"}}));
  p.Run(2000);
  EXPECT_EQ(p.Look().ask, "REALLY MUTE FOR 30 DAYS?");
  p.Press(Button::kYes);
  EXPECT_EQ(p.Look().ask, "IS MUTED");
  EXPECT_EQ(p.Look().detail, "FOR 30 DAYS");
}

TEST(ModeratorTab, ABadNameIsChanged) {
  Play p;
  p.Ask(1, Action::kRename);
  EXPECT_EQ(p.Look().ask, "CHANGE THE NAME?");
  p.Press(Button::kYes);
  ASSERT_EQ(p.asked.size(), 1u);
  EXPECT_EQ(json::parse(p.asked[0].json), (json{{"match_id", "m1"}, {"user_id", "2"}, {"action", "rename"}}));
  p.Run(2000);
  EXPECT_EQ(p.Look().ask, "REALLY CHANGE THE NAME?");
  EXPECT_EQ(p.Look().detail, "TO ChangeName12345678");
  p.Press(Button::kYes);
  EXPECT_EQ(p.Look().ask, "HAS A NEW NAME");
  EXPECT_EQ(p.Look().detail, "ChangeName12345678, FROM THE NEXT LOBBY");

  Play q;  // a website that cannot do it yet
  q.Ask(1, Action::kRename);
  q.says["moderator/confirm"] = Play::No("not_yet", 404);
  q.Press(Button::kYes), q.Press(Button::kYes);
  EXPECT_EQ(q.Look().ask, "THE SERVER CANNOT DO THIS YET");

  Play r;  // no name in the answer: not what was asked
  r.Ask(1, Action::kRename);
  r.says["moderator/prepare"] = Play::Fine({{"token", "t"}, {"user_id", "2"}, {"name", "Bob"}, {"action", "rename"}});
  r.Press(Button::kYes);
  EXPECT_EQ(r.Look().detail, "NOTHING WAS DONE");
}

TEST(ModeratorTab, TheLast30DaysAndTheClip) {
  Play p;
  p.room["players"][1]["recent_suspensions"] = 2, p.room["players"][1]["recent_kicks"] = 1;
  p.room["players"][2]["no_history"] = true;
  p.Open();
  const auto recent = [&](unsigned card) {
    p.Press(Button::kCard, card);
    std::string is;
    for (const auto& f : p.Look().facts) {
      if (f[0] == "LAST 30 DAYS") is = f[1];
      EXPECT_EQ(f[0].find("DISCORD AGE"), std::string::npos);
    }
    p.Press(Button::kBack);
    return is;
  };
  EXPECT_EQ(recent(0), "NOTHING");
  EXPECT_EQ(recent(1), "2 SUSP., 1 KICK");
  EXPECT_EQ(recent(2), "?") << "never a clean record that nobody read";
  for (const bool clip : {true, false}) {  // saved is said only when it is
    Play q;
    q.Ask(1, Action::kSuspend);
    q.says["moderator/confirm"] = Play::Fine({{"done", true}, {"clip", clip ? "c1" : ""}});
    q.Press(Button::kYes), q.Press(Button::kYes);
    EXPECT_EQ(q.Look().detail, clip ? "FOR 7 DAYS, SENDING CLIP: STAY IN ECHO" : "FOR 7 DAYS, NO CLIP");
    for (const auto& [state, words] : {std::pair{"sending", "SENDING CLIP: STAY IN ECHO"}, std::pair{"saved", "CLIP SAVED"}, std::pair{"failed", "CLIP NOT SENT"}}) {
      q.room["clip_states"] = {{"c1", state}, {"other", "saved"}};
      q.Run(6000);
      EXPECT_EQ(q.Look().detail, clip ? std::string("FOR 7 DAYS, ") + words : "FOR 7 DAYS, NO CLIP");
      EXPECT_LE(q.Look().detail.size(), 55u);
    }
    q.Press(Button::kYes);
    EXPECT_EQ(q.Look().hint, "A CLIP WAS NOT SENT: ITS LINK IS EMPTY");
    q.room["clip_states"] = {{"c1", "saved"}};
    q.Run(6000);
    EXPECT_EQ(q.Look().hint, "");
  }
}

TEST(ModeratorTab, WhoIsMutedCanBeUnmuted) {
  Play p;
  p.Open();
  p.Press(Button::kCard, 1);
  p.room["players"][1]["muted_until"] = kNow + 600;
  p.Run(6000);
  p.Press(Button::kAction, 1, 100);
  EXPECT_EQ(p.Look().screen, Screen::kPlayer) << "it was MUTE a moment ago";
  p.Press(Button::kAction, 1);
  EXPECT_EQ(p.Look().ask, "UNMUTE?");
  p.Press(Button::kYes);
  ASSERT_EQ(p.asked.size(), 1u);
  EXPECT_EQ(json::parse(p.asked[0].json), (json{{"match_id", "m1"}, {"user_id", "2"}, {"action", "unmute"}}));
  p.Run(2000);
  EXPECT_EQ(p.Look().ask, "REALLY UNMUTE?");
  p.Press(Button::kYes);
  EXPECT_EQ(p.Sent("moderator/confirm"), 1u);
  EXPECT_EQ(p.Look().ask, "IS NOT MUTED ANY MORE");
}

TEST(ModeratorTab, StaffAreMarkedButNotSpared) {
  Play p;
  p.room["players"][0]["staff"] = true;
  p.Ask(0, Action::kKick);
  EXPECT_EQ(p.Look().foot, "STEP 1 OF 2: STAFF");
  p.Press(Button::kYes);
  p.Run(2000);
  EXPECT_EQ(p.Look().foot, "STEP 2 OF 2: STAFF");
  p.Press(Button::kYes);
  EXPECT_EQ(p.Look().ask, "WAS KICKED");
  p.Press(Button::kYes);
  EXPECT_EQ(p.Look().cards[0].line, "STAFF");
}

TEST(ModeratorTab, AtlasMustSayWhatWasAsked) {
  for (int what = 0; what < 6; ++what) {
    Play p;
    p.Ask(1, Action::kSuspend);
    json other = p.Agree({{"user_id", "2"}, {"action", "suspend"}, {"duration", "7d"}});
    if (what == 0) other["user_id"] = "3";
    if (what == 1) other["name"] = "Cat";
    if (what == 2) other["action"] = "kick";
    if (what == 3) other["duration"] = "1 HOUR";
    if (what == 4) other.erase("token");
    if (what == 5) other.erase("reason");
    p.says["moderator/prepare"] = Play::Fine(other);
    p.Press(Button::kYes);
    EXPECT_EQ(p.Look().screen, Screen::kDone) << what;
    EXPECT_EQ(p.Look().detail, "NOTHING WAS DONE") << what;
    p.Press(Button::kYes), p.Press(Button::kYes);
    EXPECT_EQ(p.Sent("moderator/confirm"), 0u) << what;
  }
}

TEST(ModeratorTab, TheListMovesTheChosenOneDoesNot) {
  Play p;
  p.Open();
  EXPECT_EQ(p.Look().cards[0].name, "Ann");
  // Ann leaves and somebody comes whose name is the first: no card moves.
  p.room = Room("m1", {Person("9", "Aaa"), Person("3", "Cat", "orange"), Person("2", "Bob")});
  p.Run(6000);
  View v = p.Look();
  ASSERT_EQ(v.cards.size(), 4u);
  EXPECT_EQ(v.cards[0].name, "Ann");
  EXPECT_TRUE(v.cards[0].gone);
  EXPECT_EQ(v.cards[1].name, "Bob");
  EXPECT_EQ(v.cards[2].name, "Cat");
  EXPECT_EQ(v.cards[3].name, "Aaa");
  p.Press(Button::kCard, 0);
  EXPECT_EQ(p.Look().screen, Screen::kList) << "who left cannot be pressed";
  p.Press(Button::kCard, 1);
  p.Press(Button::kAction, 0);
  p.room = Room("m1", {Person("9", "Aaa"), Person("3", "Cat")});
  p.Run(6000);
  EXPECT_EQ(p.Look().who, "Bob");
  p.says["moderator/prepare"] = Play::No("player_left");
  p.Press(Button::kYes);
  EXPECT_EQ(json::parse(p.asked[0].json)["user_id"], "2");
  EXPECT_EQ(p.Look().ask, "THE PLAYER LEFT");
}

TEST(ModeratorTab, APressRightAfterAChangeIsForWhatWasThere) {
  Play p;
  p.Open();
  p.Press(Button::kCard, 0);
  p.Press(Button::kAction, 0, 100);
  EXPECT_EQ(p.Look().screen, Screen::kPlayer);
  p.Press(Button::kAction, 0, 400);
  EXPECT_EQ(p.Look().screen, Screen::kAsk);
  p.Press(Button::kYes, 0, 100);
  EXPECT_TRUE(p.asked.empty());
}

TEST(ModeratorTab, ClosingDropsEverything) {
  for (int how = 0; how < 3; ++how) {
    Play p;
    p.Ask(0, Action::kMute);
    p.Press(Button::kYes);
    p.Run(2000);
    ASSERT_TRUE(p.Look().yes);
    if (how == 0) p.Run(0, false), p.Run(61000);                     // the tablet goes, and comes back much later
    if (how == 1) p.tab.StockTab();                                  // another tab
    if (how == 2) p.tab.Reset(), p.Run();                            // another lobby
    EXPECT_EQ(p.Look().screen, Screen::kClosed) << how;
    p.Press(Button::kYes);
    EXPECT_EQ(p.Sent("moderator/confirm"), 0u) << how;
    p.Press(Button::kTab), p.Press(Button::kYes);
    EXPECT_EQ(p.Look().screen, Screen::kList) << how;
    EXPECT_EQ(p.Sent("moderator/confirm"), 0u) << how;
  }
}

json Crowd(int n) {
  std::vector<json> all;
  for (int i = 0; i < n; ++i) all.push_back(Person("p" + std::to_string(i), "Player" + std::to_string(10 + i)));
  return Room("m1", all);
}

/// The tablet is dark whenever one looks past it.
TEST(ModeratorTab, ALookAwayChangesNothing) {
  Play p;
  p.room = Crowd(12);
  p.Open();
  p.Press(Button::kNext);
  ASSERT_EQ(p.Look().pages, "2 / 2");
  for (std::uint64_t away : {50, 9000, 20000, 59000}) {
    p.Run(100, false);
    EXPECT_FALSE(p.Look().tab);
    p.tab.Press(Button::kCard, 0, p.ms);
    p.answers = false;
    p.Run(away);
    p.answers = true;
    EXPECT_EQ(p.Look().screen, Screen::kList) << away;
    EXPECT_TRUE(p.Look().tab) << "not only once Atlas has answered again";
    EXPECT_EQ(p.Look().pages, "2 / 2") << away;
    p.Run(31000);
  }
  p.Press(Button::kCard, 0), p.Press(Button::kAction, 2);
  p.Run(100, false), p.Run(5000);
  EXPECT_EQ(p.Look().screen, Screen::kReason);
  p.Press(Button::kChoice, 0), p.Press(Button::kChoice, 1);
  ASSERT_EQ(p.Look().screen, Screen::kAsk);
  p.Run(100, false), p.Run(5000);
  EXPECT_EQ(p.Look().screen, Screen::kPlayer) << "a question is asked again";
  p.Run(100, false), p.Run(61000);
  EXPECT_EQ(p.Look().screen, Screen::kClosed);
  EXPECT_TRUE(p.asked.empty());
}

TEST(ModeratorTab, WhoLeft) {
  Play p;
  p.room["left"] = json::array();
  p.Open();
  EXPECT_EQ(p.Look().leftText, "WHO LEFT");
  p.Press(Button::kLeft);
  EXPECT_EQ(p.Look().status, "NOBODY LEFT IN THE LAST HOUR");
  EXPECT_TRUE(p.Look().left);
  json dan = Person("4", "Dan"), eve = Person("5", "Eve");
  dan["seen_at"] = kNow - 300, dan["suspensions"] = 1, eve["seen_at"] = kNow - 20;
  p.room["left"] = {dan};
  p.Run(6000);
  EXPECT_EQ(p.Look().leftText, "WHO LEFT (1)");
  p.room["left"] = {eve, dan};
  p.Run(6000);
  View v = p.Look();
  ASSERT_EQ(v.cards.size(), 2u);
  EXPECT_EQ(v.cards[0].name, "Dan") << "nobody moves under the finger";
  EXPECT_EQ(v.cards[0].line, "5 MIN AGO, 1 SUSPENSION");
  EXPECT_EQ(v.cards[1].line, "1 MIN AGO");
  p.Press(Button::kCard, 0);
  v = p.Look();
  EXPECT_EQ(v.title, "Dan");
  EXPECT_FALSE(v.deeds[0].can) << "nobody to kick";
  EXPECT_TRUE(v.deeds[1].can && v.deeds[2].can && v.info);
  p.Press(Button::kAction, 0);
  EXPECT_EQ(p.Look().screen, Screen::kPlayer);
  p.room["players"].push_back(Person("4", "Dan")), p.room["left"] = {eve};
  p.Run(6000);
  EXPECT_TRUE(p.Look().deeds[0].can) << "is back";
  p.room["players"].erase(3), p.room["left"] = {eve, dan};
  p.Run(6000);
  p.Press(Button::kAction, 2), p.Press(Button::kChoice, 0), p.Press(Button::kChoice, 1);
  for (const json& one : {dan}) p.room["players"].push_back(one);  // the stand-in finds names there
  p.Press(Button::kYes), p.Press(Button::kYes);
  EXPECT_EQ(p.Sent("moderator/confirm"), 1u);
  EXPECT_EQ(p.Look().ask, "IS SUSPENDED");
  p.tab.StockTab();
  p.Press(Button::kTab);
  EXPECT_FALSE(p.Look().left) << "the tab opens with who is here";
}

TEST(ModeratorTab, WhoIsHereIsNotedWhileTheTabletIsAway) {
  const auto lists = [](bool moderator) {
    Play p;
    p.room["moderator"] = moderator;
    p.Run();
    int n = 0;
    for (int i = 0; i < 60; ++i) {
      p.ms += 5000;
      p.tab.Step(false, p.ms);
      for (Call c; p.tab.Take(&c, p.ms); ++n) p.tab.Answer(c.number, Play::Fine(p.room), p.ms);
    }
    return n;
  };
  EXPECT_EQ(lists(true), 10) << "every half a minute";
  EXPECT_EQ(lists(false), 0) << "nothing for all other players";
}

TEST(ModeratorTab, AnAnswerThatComesTooLateDoesNothing) {
  Play p;
  p.Ask(0, Action::kKick);
  p.answers = false;
  p.Press(Button::kYes);
  const std::uint32_t first = p.last;
  p.Press(Button::kNo);
  p.Press(Button::kBack);
  p.Press(Button::kCard, 1);
  p.Press(Button::kAction, 0);
  p.Press(Button::kYes);
  p.tab.Answer(first, Play::Fine({{"token", "old"}, {"user_id", "1"}, {"name", "Ann"}, {"action", "kick"}}), p.ms);
  p.Run(2000);
  EXPECT_FALSE(p.Look().yes) << "that was about Ann";
  p.Run(31000);
  EXPECT_EQ(p.Look().ask, "NO CONNECTION");

  Play q;  // the second question is not left standing
  q.Ask(0, Action::kKick);
  q.Press(Button::kYes);
  q.Run(46000);
  EXPECT_EQ(q.Look().detail, "NOTHING WAS DONE");
}

TEST(ModeratorTab, WhatWasSentIsTold) {
  Play p;
  p.Ask(0, Action::kKick);
  p.Press(Button::kYes);
  p.answers = false;
  p.Press(Button::kYes);
  EXPECT_EQ(p.Look().screen, Screen::kWait);
  const std::uint32_t number = p.last;
  p.Run(0, false);
  p.tab.Answer(number, Play::No("failed", 500), p.ms);
  p.answers = true;
  p.Run(100);
  EXPECT_EQ(p.Look().ask, "THE SERVER COULD NOT DO IT") << "also after the tablet was away";

  Play q;
  q.Ask(0, Action::kMute);
  q.Press(Button::kYes);
  q.says["moderator/confirm"] = Play::Fine({{"done", true}, {"unsupported", true}});
  q.Press(Button::kYes);
  EXPECT_NE(q.Look().detail.find("CANNOT MUTE"), std::string::npos);

  Play r;
  r.Ask(0, Action::kMute);
  r.Press(Button::kYes);
  r.answers = false;
  r.Press(Button::kYes);
  r.Run(31000);
  EXPECT_NE(r.Look().detail.find("IT MAY HAVE WORKED"), std::string::npos) << "never a plain no when we do not know";
}

TEST(ModeratorTab, NotOnYourselfNorTwice) {
  Play p;
  json me = Person("1", "Me"), staff = Person("2", "Staff"), muted = Person("3", "Muted"), away = Person("4", "Out");
  me["self"] = true, staff["staff"] = true, muted["muted_until"] = kNow + 600, away["suspended_until"] = kNow + 600;
  p.room = Room("m1", {me, staff, muted, away});
  p.Open();
  std::map<std::string, std::string> can;
  for (unsigned i = 0; i < 4; ++i) {
    p.Press(Button::kCard, i);
    const View v = p.Look();
    for (const auto& d : v.deeds) can[v.title] += d.can ? '1' : '0';
    if (v.title == "Muted") EXPECT_EQ(v.deeds[1].label, "UNMUTE");
    if (v.title == "Me") {
      for (unsigned a = 0; a < kActions; ++a) p.Press(Button::kAction, a);
      EXPECT_EQ(p.Look().screen, Screen::kPlayer);
    }
    p.Press(Button::kBack);
  }
  EXPECT_EQ(can, (std::map<std::string, std::string>{{"Me", "0000"}, {"Staff", "1111"}, {"Muted", "1111"}, {"Out", "1101"}}));
  EXPECT_TRUE(p.asked.empty());
}

TEST(ModeratorTab, InfoOnAPlayer) {
  Play p;
  p.Open();
  p.Press(Button::kCard, 1);
  p.says["moderator/info"] = Play::Fine({{"user_id", "2"},
                                         {"arena", {{"level", 12}, {"wins", 30}, {"losses", 10}}},
                                         {"early_quits", 3},
                                         {"names", {"Robert"}},
                                         {"records", {{{"kick", true}, {"reason", "Timeout"}, {"at", kNow - 7200}, {"seconds", 1}}, {{"reason", "Trolling."}, {"at", kNow - 86400 * 40}, {"seconds", 86400 * 3}}}}});
  p.Press(Button::kInfo);
  ASSERT_EQ(p.asked.size(), 1u);
  EXPECT_EQ(json::parse(p.asked[0].json), (json{{"match_id", "m1"}, {"user_id", "2"}}));
  View v = p.Look();
  EXPECT_EQ(v.facts[1][1], "30 OF 40 (75%)");
  EXPECT_EQ(v.facts[2][1], "?") << "Atlas could not read Combat";
  EXPECT_EQ(v.facts[4][1], "3");
  EXPECT_EQ(v.note, "Robert");
  ASSERT_EQ(v.records.size(), 2u);
  EXPECT_EQ(v.records[0].what, "KICK, 2 HOURS AGO");
  EXPECT_EQ(v.records[1].what, "3 DAYS, 1 MONTH AGO");
  p.Press(Button::kBack);
  EXPECT_EQ(p.Look().screen, Screen::kPlayer);

  p.says["moderator/info"] = Play::Fine({{"user_id", "2"}});
  p.Press(Button::kInfo);
  EXPECT_EQ(p.Look().facts.size(), 4u) << "early quits: for global operators";
  EXPECT_EQ(p.Look().noteTitle, "");
  EXPECT_EQ(p.Look().status, "RECORD NOT AVAILABLE") << "never a clean record that nobody read";
  p.Press(Button::kBack);
  p.says["moderator/info"] = Play::Fine({{"user_id", "3"}, {"records", json::array()}});
  p.Press(Button::kInfo);
  EXPECT_TRUE(p.Look().facts.empty()) << "about another one";
}

TEST(ModeratorTab, StreamerModeHidesHistoryNotTheTab) {
  Play p;
  json bob = Person("2", "Bob");
  bob["suspensions"] = 2, bob["last_reason"] = "Trolling.";
  p.room = Room("m1", {bob});
  p.Open();
  EXPECT_EQ(p.Look().cards[0].line, "2 SUSPENSIONS");
  p.Press(Button::kStreamer);
  View v = p.Look();
  EXPECT_TRUE(v.tab);
  EXPECT_EQ(v.screen, Screen::kList);
  EXPECT_EQ(v.cards[0].line, "");
  p.Press(Button::kCard, 0);
  v = p.Look();
  EXPECT_EQ(v.note, "");
  EXPECT_FALSE(v.info);
  for (const auto& f : v.facts) EXPECT_EQ(f[1].find("Bob"), std::string::npos) << f[1];
  p.Press(Button::kInfo);
  EXPECT_TRUE(p.asked.empty());

  p.tab.StockTab();
  EXPECT_FALSE(p.tab.Open());
  EXPECT_TRUE(p.Look().tab) << "closed, it is still on the tablet";
  p.Press(Button::kTab);
  EXPECT_TRUE(p.tab.Open());
  p.Run();
  p.Press(Button::kStreamer);
  EXPECT_EQ(p.Look().cards[0].line, "2 SUSPENSIONS");
}

TEST(ModeratorTab, Words) {
  EXPECT_EQ(Plain("a\xC3\xA9" "b\n", 10), "a?b?");
  EXPECT_EQ(Plain("abcdefgh", 6), "abcd..");
  EXPECT_EQ(Span(1), "1 MINUTE");
  EXPECT_EQ(Span(7200), "2 HOURS");
  EXPECT_EQ(Span(86400 * 3), "3 DAYS");
  Lobby l;
  for (const char* bad : {"", "[]", "{}", R"({"moderator":true})", R"({"moderator":true,"match_id":"m","players":[{"name":"x"}]})", R"({"moderator":true,"match_id":"m","players":7})"})
    EXPECT_FALSE(ParseLobby(bad, &l)) << bad;
}

// ---- the page ----

constexpr std::uint64_t kTheirTab = evr::Symbol64("another_mods_tab");
ui::Canvas RootPage() {
  ui::Canvas c;
  ui::detail::Put<std::uint32_t>(c.header.data() + 20, 1024), ui::detail::Put<std::uint32_t>(c.header.data() + 24, 768);
  for (const char* n : {"entry_playerstat", "list", "ui_ar_tablet_bg_mp", "ui_ar_tablet_label"}) {
    ui::ElementSpec s;
    s.name = evr::Symbol64(std::string_view(n));
    s.offsets = {0, 0, 100, 100};
    ui::Append(&c, s);
  }
  ui::RefreshLayout(&c), ui::RefreshHeaderCounts(&c);
  return c;
}

constexpr std::size_t kHead = 56, kRow = 296;
constexpr std::uint64_t kSwipe = 0x556819fa696d48c4ULL, kPlayer = 0xbedd89349a5c23f1ULL, kElsewhere = 0x0e3444a528a0ff05ULL;
std::vector<unsigned char> Table() {
  const std::pair<std::uint64_t, std::uint64_t> rows[] = {{kSwipe, kRootActor},       {77, kPlayer},            {kStockTab, kRootActor},
                                                          {kStockTab + 1, kRootActor}, {kStockTab + 2, kRootActor}, {kStockTab + 3, kRootActor}, {78, kElsewhere},
                                                          {kTheirTab, kRootActor}};
  const std::uint64_t n = std::size(rows), bytes = n * kRow;
  std::vector<unsigned char> t(kHead + bytes);
  std::memcpy(&t[8], &bytes, 8), std::memcpy(&t[40], &n, 8), std::memcpy(&t[48], &n, 8);
  for (std::size_t i = 0; i < n; ++i) std::memcpy(&t[kHead + i * kRow], &rows[i], 16);
  return t;
}

bool Overlap(const ui::Rect& a, const ui::Rect& b) { return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1; }

TEST(ModeratorPage, ThePageKeepsItsOwnAndGetsOursHidden) {
  const ui::Canvas stock = RootPage();
  ui::Canvas c = stock;
  std::string why;
  ASSERT_TRUE(EditRoot(&c, &why)) << why;
  ASSERT_EQ(c.elements.size(), stock.elements.size() + Parts().size());
  for (std::size_t i = 0; i < c.elements.size(); ++i) {
    if (i < stock.elements.size()) EXPECT_EQ(c.elements[i].raw, stock.elements[i].raw);
    else EXPECT_EQ(c.elements[i].raw[16], 1);
  }
  std::set<std::uint64_t> names;
  for (const Part& p : Parts()) {
    names.insert(p.name);
    EXPECT_TRUE(p.at.x0 >= 0 && p.at.x0 < p.at.x1 && p.at.x1 <= 1024);
    EXPECT_TRUE(p.at.y0 >= 0 && p.at.y0 < p.at.y1 && p.at.y1 <= 768);
  }
  EXPECT_EQ(names.size(), Parts().size());
  const auto bytes = ui::Encode(c);
  ui::Canvas back;
  EXPECT_TRUE(ui::Decode(bytes.data(), bytes.size(), &back, &why)) << why;
  EXPECT_FALSE(EditRoot(&c, &why)) << "twice";
  ui::Canvas odd = stock;
  odd.elements[1].set_name(5);
  EXPECT_FALSE(EditRoot(&odd, &why));
}

TEST(ModeratorPage, TheTouchBoxes) {
  auto t = Table();
  const auto stock = t;
  ASSERT_TRUE(EditButtons(&t));
  EXPECT_EQ(t.size(), stock.size() + Boxes().size() * kRow);
  EXPECT_TRUE(std::equal(stock.begin() + kHead, stock.end(), t.begin() + kHead));
  EXPECT_FALSE(EditButtons(&t)) << "twice";
  auto odd = stock;
  odd[kHead + 3 * kRow]++;
  EXPECT_FALSE(EditButtons(&odd)) << "a tab is missing";
}

/// The game's page may still be drawn below ours: on every open screen a solid plate lies under all of ours and covers
/// where the game's lists are.
TEST(ModeratorPage, NothingOfTheGamesIsSeenBetweenOurs) {
  const auto covered = [](const View& v) {
    const Drawn d = Draw(v);
    std::size_t i = 0;
    while (i < Parts().size() && (d.on[i] == 0 || Parts()[i].at.y0 >= 641)) ++i;  // the tab is beside the page
    if (i == Parts().size()) return false;
    const Part& p = Parts()[i];
    return p.type != ui::kText && p.type != ui::kSprite && p.colour[3] == 1 && p.at.x0 <= 28 && p.at.x1 >= 970 && p.at.y0 <= 112 && p.at.y1 >= 640;
  };
  for (Screen s : {Screen::kList, Screen::kPlayer, Screen::kInfo, Screen::kSure, Screen::kDone}) {
    View v;
    v.tab = v.lit = true, v.screen = s;
    EXPECT_TRUE(covered(v)) << static_cast<int>(s);
  }
  View closed;
  closed.tab = true;
  EXPECT_FALSE(covered(closed));
}

/// On every screen nothing that can be pressed lies on another, every button is seen, and the second yes is not where the
/// first one was.
TEST(ModeratorPage, WhatCanBePressedIsApart) {
  std::vector<ui::Rect> first, second;
  const auto check = [&](const Play& p) {
    const View v = p.Look();
    const Drawn d = Draw(v);
    std::vector<ui::Rect> live;
    for (std::size_t i = 0; i < Boxes().size(); ++i)
      if (d.live[i] != 0) {
        for (const ui::Rect& o : live) EXPECT_FALSE(Overlap(o, Boxes()[i].at)) << static_cast<int>(v.screen) << " " << i;
        live.push_back(Boxes()[i].at);
        if (Boxes()[i].what == Button::kYes) (v.screen == Screen::kSure ? second : first).push_back(Boxes()[i].at);
      }
    for (std::size_t i = 0; i < Parts().size(); ++i) EXPECT_LT(d.text[i].size(), std::max<std::size_t>(Parts()[i].capacity, 1));
    return live.size();
  };
  Play p;
  std::vector<json> many;
  for (int i = 0; i < 20; ++i) many.push_back(Person(std::to_string(i + 1), "A name of twenty.. " + std::to_string(i)));
  p.room = Room("m1", many);
  p.Run();
  EXPECT_EQ(check(p), 1u) << "the tab";
  p.Press(Button::kTab);
  EXPECT_EQ(check(p), 1u + 8 + 3);
  p.Press(Button::kNext);
  EXPECT_EQ(check(p), 1u + 8 + 4);
  p.Press(Button::kCard, 3);
  EXPECT_EQ(check(p), 1u + 1 + kActions + 1);
  p.Press(Button::kInfo);
  EXPECT_EQ(check(p), 2u);
  p.Press(Button::kBack);
  p.Press(Button::kAction, 2);
  EXPECT_EQ(check(p), 2u + 2);
  p.Press(Button::kChoice, 0), p.Press(Button::kChoice, 0);
  EXPECT_EQ(check(p), 2u) << "NO and YES, and nothing else";
  p.Press(Button::kYes);
  EXPECT_EQ(check(p), 1u) << "NO alone at first";
  p.Run(2000);
  EXPECT_EQ(check(p), 2u);
  p.Press(Button::kYes);
  EXPECT_EQ(check(p), 1u);
  ASSERT_FALSE(second.empty());
  for (const ui::Rect& a : first)
    for (const ui::Rect& b : second) EXPECT_FALSE(Overlap(a, b));
}

// ---- the whole ----

struct Tablet {
  std::vector<unsigned char> table = Table();
  std::size_t all = 0;
  alignas(8) char buttons[0x200] = {}, resource[0x40] = {}, instance[6][0x400] = {};
  std::vector<std::uint16_t> handles, slots, reasons;
  std::vector<char> instances;
  std::map<std::uint64_t, std::string> text;
  std::map<std::uint64_t, bool> on;
  std::set<std::uint64_t> lit{0x05a501ed6f664219ULL, 0x123e7045b00fc187ULL, 0x18e79a12ae1e86f3ULL, 0x45e35be1504ad85bULL};
  std::vector<Call> calls;
  std::vector<std::string> logs;
  std::string saved = "-";
  std::uint64_t now = 100000;
  bool ours = true;
  int shows = 0;

  template <class T>
  static void Put(char* at, std::size_t offset, T v) { std::memcpy(at + offset, &v, sizeof(v)); }
  float& Alpha(int i) { return *reinterpret_cast<float*>(&instance[i][0x358]); }
  /// How much is seen of the game's own pages: the root's, the profile, the list of LOBBY, PARTY and FRIENDS, a player's.
  float Seen() { return Alpha(0) + Alpha(1) + Alpha(2) + Alpha(3) + Alpha(4) + Alpha(5); }
  Tablet();
  ~Tablet() { ResetForTest(), evr_volume::ResetForTest(); }
  std::uint64_t NameOf(std::size_t i) const {
    std::uint64_t n;
    std::memcpy(&n, &table[kHead + i * kRow], 8);
    return n;
  }
  void Up(bool up) {
    for (std::size_t i = 0; i < all; ++i) reasons[i] = static_cast<std::uint16_t>(up ? reasons[i] & ~3 : reasons[i] | 3);
  }
  void Frame(std::uint64_t ms = 100) { now += ms, evr_volume::OnUpdate(buttons); }
  void Reply(const json& j) {
    ASSERT_FALSE(calls.empty());
    OnReply(calls.back().number, {true, 200, "", j.dump()});
    Frame();
  }
  void Event(std::uint64_t box, const char* what) {
    char e[evr::event_layout::kEventBytes] = {};
    Put(e, evr::event_layout::kSymbolOffset, evr::Symbol64(std::string_view(what)));
    Put(e, evr::event_layout::kComponentOffset, box);
    OnEvent(1, reinterpret_cast<std::uint64_t>(e));
  }
  /// As a finger does it: only a box that is live has events.
  bool Press(Button b, unsigned index = 0) {
    now += 2000;
    Frame();
    for (std::size_t i = 0; i < Boxes().size(); ++i) {
      if (Boxes()[i].what != b || Boxes()[i].index != index || reasons[all - Boxes().size() + i] != 0) continue;
      Event(Boxes()[i].name, "delegate_OnFullyDepressed"), Event(Boxes()[i].name, "delegate_OnRelease");
      Frame();
      return true;
    }
    return false;
  }
  bool Shown(const std::string& what) const {
    for (const auto& [name, says] : text)
      if (says == what && on.count(name) != 0 && on.at(name)) return true;
    return false;
  }
};
Tablet* g_t = nullptr;

Tablet::Tablet() {
  g_t = this;
  ResetForTest(), evr_volume::ResetForTest();
  EXPECT_TRUE(EditButtons(&table));
  all = (table.size() - kHead) / kRow;
  handles.resize(all * 2), slots.resize(all), reasons.assign(all, 3), instances.resize(all * 400);
  for (std::size_t i = 0; i < all; ++i) {
    slots[i] = static_cast<std::uint16_t>(all - 1 - i);
    handles[slots[i] * 2u] = static_cast<std::uint16_t>(i), handles[slots[i] * 2u + 1] = static_cast<std::uint16_t>(3 + i);
    Put(instances.data(), i * 400, static_cast<std::uint16_t>(i));
  }
  Put<const void*>(resource, 0, table.data() + kHead), Put<std::uint64_t>(resource, 0x30, all);
  Put<const void*>(buttons, 0x80, this), Put<const void*>(buttons, 0xD0, resource), Put<const void*>(buttons, 0xE0, handles.data());
  Put<const void*>(buttons, 0xF0, slots.data()), Put<const void*>(buttons, 0xF8, reasons.data()), Put<const void*>(buttons, 0x110, instances.data());
  Put(buttons, 0x10A, static_cast<std::uint16_t>(all));
  for (int i = 0; i < 6; ++i) Alpha(i) = i == 2 ? 0.5f : 1.0f;
  for (const Part& p : Parts()) on[p.name] = false, text[p.name] = p.text;

  auto& g = evr_volume::g_platform;
  g.update = [](void*) {};
  g.also = &OnUpdate;
  g.enable = [](void*, std::uint32_t h, std::uint32_t why) { g_t->reasons[g_t->handles[(h & 0xFFFF) * 2]] &= static_cast<std::uint16_t>(~why); };
  g.disable = [](void*, std::uint32_t h, std::uint32_t why) { g_t->reasons[g_t->handles[(h & 0xFFFF) * 2]] |= static_cast<std::uint16_t>(why); };
  g.canvas = [](void*, std::uint64_t actor) { return evr_volume::Canvas{g_t, actor == kRootActor ? 1u : actor == 0x48afb33a2589e5a4ULL ? 3u : actor == evr_volume::kPageActor ? 4u : 2u}; };
  g.element = [](const evr_volume::Canvas& at, std::uint64_t name, std::uint32_t* number) -> const void* {
    *number = 0;
    if (at.handle != 1) return g_t->instance[at.handle + 1];
    if (name == 0x865c42eeee19d750ULL) return g_t->instance[0];
    if (name == 0x85543e45166a31b2ULL) return g_t->instance[1];
    if (name == 0xb0f748428df4b2a2ULL) return g_t->instance[2];
    return name == Parts().front().name && g_t->ours ? g_t : nullptr;
  };
  g.show = [](const evr_volume::Canvas&, std::uint64_t e, bool s) {
    ++g_t->shows;
    if (g_t->on.count(e) != 0) g_t->on[e] = s;
    else if (s) g_t->lit.insert(e);
    else g_t->lit.erase(e);
  };
  g.text = [](const evr_volume::Canvas&, std::uint64_t e, const char* s) { g_t->text[e] = s; };
  g.now = [] { return g_t->now; };
  g_platform.alpha = [](void* canvas, float v) { Put(static_cast<char*>(canvas), 0x358, v); };
  g_platform.send = [](const Call& c) { g_t->calls.push_back(c); };
  g_platform.utc = [] { return kNow; };
  g_platform.read = [] { return std::string(); };
  g_platform.save = [](const std::string& s) { g_t->saved = s; };
  g_platform.log = [](const char* l) { g_t->logs.emplace_back(l); };
  EXPECT_TRUE(Start());
}

const json kRoom = Room("m1", {Person("1", "SecretName"), Person("2", "Bob")});

TEST(ModeratorTablet, FromTheTabToTheKick) {
  Tablet t;
  t.Frame();
  EXPECT_TRUE(t.calls.empty()) << "nothing while the tablet is away";
  t.Up(true);
  t.Frame();
  ASSERT_EQ(t.calls.size(), 1u);
  EXPECT_FALSE(t.Press(Button::kTab)) << "not before Atlas has said so";
  t.Reply(kRoom);
  EXPECT_TRUE(t.Shown("MOD"));
  EXPECT_EQ(t.reasons[0], 0) << "the game's own list is as it was";
  ASSERT_TRUE(t.Press(Button::kTab));
  t.Reply(kRoom);
  EXPECT_TRUE(t.Shown("Bob"));
  EXPECT_EQ(t.Seen(), 0);
  EXPECT_TRUE(t.lit.empty());
  EXPECT_EQ(t.reasons[0], 0x4000) << "a finger on our page does not move the list below";
  EXPECT_EQ(t.reasons[1], 0x4000) << "nor press what can be done with a player";
  EXPECT_EQ(t.reasons[6], 0) << "the game's own question can be answered";
  const int shows = t.shows;
  for (int i = 0; i < 30; ++i) t.Frame();
  EXPECT_EQ(t.shows, shows) << "drawn once, never flashing";
  t.Alpha(1) = 0.75f;  // the game shows its list anew
  t.Frame();
  EXPECT_EQ(t.Alpha(1), 0);

  t.Reply(kRoom);
  ASSERT_TRUE(t.Press(Button::kCard, 0));
  ASSERT_TRUE(t.Press(Button::kAction, 0));
  EXPECT_FALSE(t.Press(Button::kTab)) << "a question stands alone";
  ASSERT_TRUE(t.Press(Button::kYes));
  while (t.calls.back().rpc != "moderator/prepare") t.calls.pop_back();
  t.Reply({{"token", "t"}, {"user_id", "2"}, {"name", "Bob"}, {"action", "kick"}});
  EXPECT_TRUE(t.Shown("REALLY KICK?"));
  EXPECT_NE(t.calls.back().rpc, "moderator/confirm");
  ASSERT_TRUE(t.Press(Button::kYes));
  while (t.calls.back().rpc != "moderator/confirm") t.calls.pop_back();
  t.Reply({{"done", true}});
  EXPECT_TRUE(t.Shown("WAS KICKED"));
  for (const auto& l : t.logs) EXPECT_EQ(l.find("SecretName"), std::string::npos);
}

TEST(ModeratorTablet, ClosingGivesTheGamesPageBack) {
  Tablet t;
  t.Up(true), t.Frame(), t.Reply(kRoom);
  ASSERT_TRUE(t.Press(Button::kTab));
  t.Reply(kRoom);
  t.Alpha(1) = 0.75f, t.Frame();
  t.Event(kStockTab, "delegate_OnFullyDepressed"), t.Frame();
  EXPECT_EQ(t.Alpha(0), 1.0f);
  EXPECT_EQ(t.Alpha(1), 0.75f) << "as the game last had it";
  EXPECT_EQ(t.Alpha(2), 0.5f);
  EXPECT_EQ(t.lit.size(), 4u);
  EXPECT_EQ(t.reasons[0], 0);
  EXPECT_EQ(t.reasons[1], 0);
  EXPECT_FALSE(t.Shown("Bob"));
  EXPECT_TRUE(t.Shown("MOD"));

  ASSERT_TRUE(t.Press(Button::kTab));
  // The game asks something of its own: its boxes are off, but the tablet is there.
  for (std::size_t i = 0; i < t.all; ++i) t.reasons[i] |= 1;
  t.Frame();
  for (const auto& [name, on] : t.on) EXPECT_FALSE(on);
  EXPECT_EQ(t.Alpha(0), 1.0f);
  for (std::size_t i = t.all - Boxes().size(); i < t.all; ++i) EXPECT_NE(t.reasons[i], 0);
}

/// The tab of another tablet mod beside ours.
TEST(ModeratorTablet, AnotherModsTab) {
  Tablet t;
  const std::uint64_t theirs = kTheirTab;
  g_platform.otherTabs = []() -> const std::uint64_t* {
    static const std::uint64_t tabs[] = {kTheirTab, 0};
    return tabs;
  };
  auto page = RootPage();  // not the seven elements of the game's
  const auto bytes = ui::Encode(page);
  const void* out = nullptr;
  std::uint64_t size = 0;
  ASSERT_TRUE(ServePage(bytes.data(), bytes.size(), &out, &size, nullptr));
  delete[] static_cast<const unsigned char*>(out);
  EXPECT_EQ(TabState(), 0);
  t.Up(true), t.Frame(), t.Reply(kRoom);
  EXPECT_EQ(TabState(), 1);
  ASSERT_TRUE(t.Press(Button::kTab));
  t.Reply(kRoom);
  EXPECT_EQ(TabState(), 2);
  EXPECT_EQ(t.reasons[0], 0x4000);
  EXPECT_EQ(t.reasons[7], 0) << "it can be pressed while our page is open";
  t.Event(theirs, "delegate_OnFullyDepressed"), t.Event(theirs, "delegate_OnRelease"), t.Frame();
  EXPECT_FALSE(t.Shown("Bob"));
  EXPECT_TRUE(t.Shown("MOD"));
  EXPECT_EQ(TabState(), 1);
  EXPECT_EQ(t.Alpha(4), 1.0f);
  t.Up(false);
  for (int i = 0; i < 30; ++i) t.Frame(1000);
  t.Up(true), t.Frame();
  EXPECT_FALSE(t.Shown("MOD")) << "it waits for a fresh answer";
  EXPECT_EQ(TabState(), 1) << "the other mod's tab does not flash up in its place";
}

/// One looks past the tablet and back: the page stays as it was, and the game's own never comes through.
TEST(ModeratorTablet, ALookAway) {
  Tablet t;
  t.Up(true), t.Frame(), t.Reply(kRoom);
  ASSERT_TRUE(t.Press(Button::kTab));
  t.Reply(kRoom);
  const int shows = t.shows;
  t.Up(false);
  for (int i = 0; i < 50; ++i) {
    if (i < 10) t.Alpha(4) = 1.0f - 0.1f * static_cast<float>(i), t.Alpha(3) = 0.5f;  // the game fades its pages
    t.Frame();
    ASSERT_TRUE(t.Shown("Bob"));
    ASSERT_EQ(t.Seen(), 0);
    for (std::size_t b = t.all - Boxes().size(); b < t.all; ++b) ASSERT_NE(t.reasons[b], 0);
  }
  EXPECT_EQ(t.shows, shows);
  // Meanwhile the game lights its tab and shows its page.
  t.Alpha(1) = 0.75f, t.Alpha(4) = 1.0f, t.lit.insert(0x05a501ed6f664219ULL);
  t.Up(true), t.Frame();
  EXPECT_TRUE(t.Shown("Bob"));
  EXPECT_EQ(t.Seen(), 0);
  EXPECT_TRUE(t.lit.empty());
  EXPECT_EQ(t.reasons[0], 0x4000);
  EXPECT_TRUE(t.Press(Button::kCard, 0));

  t.Up(false);
  for (int i = 0; i < 70; ++i) t.Frame(1000);
  for (const auto& [name, on] : t.on) EXPECT_FALSE(on) << "gone for long: closed";
  EXPECT_EQ(t.Alpha(1), 0.75f);
  EXPECT_EQ(t.Alpha(4), 1.0f) << "LOBBY, PARTY and FRIENDS have their list again";
  EXPECT_EQ(t.lit.size(), 4u);
}

TEST(ModeratorTablet, NotAModerator) {
  Tablet t;
  t.Up(true), t.Frame(), t.Reply({{"moderator", false}});
  for (int i = 0; i < 20; ++i) t.Frame();
  for (const auto& [name, on] : t.on) EXPECT_FALSE(on);
  EXPECT_EQ(t.shows, 0);
  for (const Box& b : Boxes()) EXPECT_FALSE(t.Press(b.what, b.index));
  EXPECT_EQ(t.lit.size(), 4u);
}

TEST(ModeratorTablet, StreamerModeIsKept) {
  Tablet t;
  t.Up(true), t.Frame(), t.Reply(kRoom);
  ASSERT_TRUE(t.Press(Button::kTab));
  t.Reply(kRoom);
  ASSERT_TRUE(t.Press(Button::kStreamer));
  EXPECT_EQ(t.saved, "streamer");
  t.Event(kStockTab, "delegate_OnFullyDepressed"), t.Event(kStockTab, "delegate_OnRelease"), t.Frame();
  EXPECT_FALSE(t.Shown("Bob"));
  EXPECT_TRUE(t.Shown("MOD"));
  t.now += 1000;
  ASSERT_TRUE(t.Press(Button::kTab)) << "the way back";
  t.Reply(kRoom);
  EXPECT_TRUE(t.Shown("Bob"));
  t.now += 1000;
  ASSERT_TRUE(t.Press(Button::kStreamer));
  EXPECT_EQ(t.saved, "");
}

TEST(ModeratorTablet, StaysAway) {
  {
    Tablet t;
    t.ours = false;
    t.Up(true), t.Frame(), t.Frame();
    EXPECT_TRUE(t.calls.empty()) << "a page without our parts";
    EXPECT_EQ(t.shows, 0);
  }
  Tablet t;
  const void* out = nullptr;
  std::uint64_t size = 0;
  const auto page = ui::Encode(RootPage());
  ASSERT_TRUE(ServePage(page.data(), page.size(), &out, &size, nullptr));
  EXPECT_GT(size, page.size());
  delete[] static_cast<const unsigned char*>(out);
  EXPECT_FALSE(ServePage("short", 5, &out, &size, nullptr));
  // A tablet mod that counts the page's elements keeps it as it made it.
  g_platform.otherTabs = []() -> const std::uint64_t* { return nullptr; };
  auto real = RootPage();
  ui::ElementSpec extra;
  extra.offsets = {0, 0, 10, 10};
  for (extra.name = 5; real.elements.size() < 7; ++extra.name) ui::Append(&real, extra);
  ui::RefreshLayout(&real), ui::RefreshHeaderCounts(&real);
  const auto games = ui::Encode(real);
  ASSERT_TRUE(ServePage(games.data(), games.size(), &out, &size, nullptr)) << "loaded, but the page is the game's";
  delete[] static_cast<const unsigned char*>(out);
  auto more = real;
  ui::Append(&more, extra), ui::RefreshLayout(&more), ui::RefreshHeaderCounts(&more);
  const auto theirs = ui::Encode(more);
  EXPECT_FALSE(ServePage(theirs.data(), theirs.size(), &out, &size, nullptr));
  g_platform.otherTabs = []() -> const std::uint64_t* {
    static const std::uint64_t none[] = {0};
    return none;
  };
  ASSERT_TRUE(ServePage(theirs.data(), theirs.size(), &out, &size, nullptr));
  delete[] static_cast<const unsigned char*>(out);
  const auto table = Table();
  ASSERT_TRUE(ServeTable(table.data(), table.size(), &out, &size, nullptr));
  delete[] static_cast<const unsigned char*>(out);
  EXPECT_FALSE(ServeTable("short", 5, &out, &size, nullptr));
  ResetForTest();
  EXPECT_FALSE(Start()) << "without the game's functions";
  EXPECT_FALSE(ServeTable(table.data(), table.size(), &out, &size, nullptr));
}

}  // namespace
}  // namespace evr_moderator
