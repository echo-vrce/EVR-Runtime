// tablet/moderator_site.h against a stand-in for Atlas's calls: only what the website uses, and nothing done by mistake.
#include <gtest/gtest.h>

#include <chrono>
#include <stdexcept>
#include <thread>
#include <algorithm>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "tablet/moderator_site.h"

namespace evr_moderator {
namespace {

using nlohmann::json;

std::string TokenOf(const std::string& uid) {
  static const char* kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  const std::string text = json{{"uid", uid}, {"exp", 1}}.dump();
  std::string out = "h.";
  std::uint32_t bits = 0;
  int have = 0;
  for (unsigned char c : text) {
    bits = bits << 8 | c, have += 8;
    while (have >= 6) have -= 6, out.push_back(kLetters[bits >> have & 63]);
  }
  if (have > 0) out.push_back(kLetters[bits << (6 - have) & 63]);
  return out + ".s";
}

struct Atlas {
  std::vector<std::string> roles{"enforcer"};
  int quits = 3;
  std::string quitsOf = "ann";
  std::string guild = "g", in = "m.node", token = TokenOf("me");
  json label{{"id", "m.node"}, {"group_id", "g"}, {"lobby_type", "public"}, {"level", "mpl_lobby_b2"},
             {"players",
              {{{"user_id", "me"}, {"display_name", "Me"}, {"team", "blue"}},
               {{"user_id", "ann"}, {"display_name", "Ann"}, {"username", "ann_d"}, {"discord_id", "175928847299117063"}, {"team", "orange"}},
               {{"user_id", "bob"}, {"username", "bob_d"}, {"team", "social"}},
               {{"user_id", "kept"}, {"display_name", "Kept"}, {"is_reservation", true}}}}};
  json muted = json::array();
  json journals = json::array();
  std::map<std::string, long> fails;  // by call
  std::vector<std::pair<std::string, json>> asked;
  std::uint64_t ms = 1000000;
  std::int64_t utc = ParseTime("2026-12-30T12:00:00Z");
  std::string clip;                 // what the recorder has
  std::vector<std::string> cut;     // about whom it was asked
  std::vector<std::string> sent;    // clips that arrived
  int clipTurns = 0;                // so often the clip's way is cut
  long clipStatus = 200;
  std::uint64_t waited = 0;
  std::string replays = "https://replays.test";
  Site site{{[this](const std::string& id, const std::string& body, std::size_t) { return id.rfind("clip/", 0) == 0 && id != "clip/new" ? Clip(id, body) : Call_(id, json::parse(body)); },
             [this] { return token; }, [this] { return ms; }, [this] { return utc; },
             [this](const std::string& name, const std::string&) { return cut.push_back(name), clip; }, [this] { return replays; }, [this](std::uint64_t more) { ms += more, waited += more; }}};

  Reply Clip(const std::string& id, const std::string& body) {
    asked.emplace_back(id, body.size());
    if (clipTurns-- > 0) return {false, 0, "", ""};
    if (clipStatus != 200) return {false, clipStatus, "", ""};
    sent.push_back(body);
    return {true, 200, "", "{}"};
  }

  Reply Call_(const std::string& id, const json& j) {
    asked.emplace_back(id, j);
    if (fails.count(id) != 0) return {false, fails[id], "", ""};
    json out;
    if (id == "security/manifest") out = {{"roles", roles}, {"guild_id", guild}};
    else if (id == "mute/match") out = {{"match_id", in}, {"muted", muted}};
    else if (id == "match") out = {{"labels", {label}}};
    else if (id == "enforcement/journals") out = {{"journals", journals}};
    else if (id == "enforcement/mutes") {
      out = {{"mutes", json::array()}};
      for (const json& m : muted)
        if (m["user_id"] == j["target_user_id"]) out["mutes"].push_back({{"expires_at", 1}});
    } else if (id == "enforcement/mute") out = {{"muted", j["duration"] != "0"}, {"applied", 1}};
    else if (id == "enforcement/kick") out = {{"success", true}, {"suspension_expiry", utc + (j["suspension_duration"] == "1s" ? 1 : 3600)}};
    else if (id == "player/statistics") out = {{"stats", {{"arena", {{"Level", {{"val", 12.0}, {"cnt", 1}}}, {"ArenaWins", {{"val", 30}, {"cnt", 1}}}}}}}};
    else if (id == "earlyquit/view") {
      EXPECT_EQ(j, (json{{"group_id", "g"}, {"target_user_id", "ann"}}));
      out = {{"user_id", quitsOf}, {"group_id", "g"}, {"state", {{"num_early_quits", 9}}}, {"guild", {{"quits", quits}, {"completions", 17}, {"quit_rate", 0.15}}}, {"recent_records", json::array()}};
      if (quits == 0) out["guild"]["completions"] = 0;
    }
    else if (id == "clip/new") out = {{"id", "0123456789abcdef0123456789abcdef"}};
    else if (id == "guild/player/rename") out = {{"success", true}, {"new_name", j["new_display_name"]}};
    else ADD_FAILURE() << id;
    return {true, 200, "", out.dump()};
  }
  Reply Ask(const char* rpc, const json& j) { return site.Ask({1, rpc, j.dump()}); }
  Lobby List(bool open = false) {
    Lobby l;
    const Reply r = Ask("moderator/lobby", open ? json{{"open", true}} : json::object());
    EXPECT_TRUE(r.ok && ParseLobby(r.body, &l)) << r.error;
    site.Follow();
    return l;
  }
  Reply Prepare(const char* action, const char* who = "ann", const char* length = "", const char* reason = "") {
    json j{{"match_id", "m.node"}, {"user_id", who}, {"action", action}};
    if (*length) j["duration"] = length;
    if (*reason) j["reason"] = reason;
    return Ask("moderator/prepare", j);
  }
  Reply Confirm(const Reply& prepared) {
    const json p = json::parse(prepared.body, nullptr, false);
    return Ask("moderator/confirm", p.is_object() ? json{{"token", p["token"]}, {"user_id", p["user_id"]}, {"action", p["action"]}} : json::object());
  }
  std::vector<json> Done() const {  // whatever changes anything
    std::vector<json> out;
    for (const auto& [id, j] : asked)
      if (id == "enforcement/kick" || id == "enforcement/mute" || id == "guild/player/rename") out.push_back(j);
    return out;
  }
  int Asked(const char* what) const {
    int n = 0;
    for (const auto& a : asked) n += a.first == what;
    return n;
  }
};

TEST(ModeratorSite, TheWebsiteIsNotWaitedForLong) {
  const auto from = std::chrono::steady_clock::now();
  const Reply slow = Within(std::chrono::milliseconds(50), [] { return std::this_thread::sleep_for(std::chrono::milliseconds(700)), Reply{true, 200, "", "late"}; });
  EXPECT_LT(std::chrono::steady_clock::now() - from, std::chrono::milliseconds(500));
  EXPECT_FALSE(slow.ok);
  EXPECT_EQ(slow.status, 0);
  EXPECT_EQ(Within(std::chrono::seconds(5), [] { return Reply{true, 200, "", "x"}; }).body, "x");
  EXPECT_FALSE(Within(std::chrono::seconds(5), []() -> Reply { throw std::runtime_error("no"); }).ok);
}

TEST(ModeratorSite, OnlyModeratorsOfThisGuild) {
  Atlas a;
  EXPECT_TRUE(a.List().moderator);
  for (const std::vector<std::string>& roles : {std::vector<std::string>{}, {"allocator"}, {"auditor"}, {"owner"}, {"tester", "developer"}}) {
    Atlas b;
    b.roles = roles;
    EXPECT_FALSE(b.List().moderator);
    EXPECT_FALSE(b.Prepare("kick").ok);
    EXPECT_TRUE(b.Done().empty());
  }
  Atlas other;  // Atlas answers for another guild, where the player is one
  other.guild = "elsewhere";
  EXPECT_FALSE(other.List().moderator);
  EXPECT_EQ(other.Prepare("kick").error, "not_a_moderator");
  other.roles = {"operator"};
  EXPECT_TRUE(other.Prepare("kick").ok) << "a global operator is one everywhere";
  Atlas none;
  none.in = "";
  EXPECT_FALSE(none.List().moderator);
  Atlas out;
  out.token = "";
  EXPECT_FALSE(out.Ask("moderator/lobby", json::object()).ok);
  EXPECT_TRUE(out.asked.empty());
}

TEST(ModeratorSite, OtherPlayersCostAtlasNothing) {
  Atlas a;
  a.roles = {};
  for (int i = 0; i < 9; ++i) a.List(), a.ms += 60000;
  EXPECT_EQ(a.asked.size(), 1u);
  a.token = TokenOf("another"), a.roles = {"enforcer"};
  EXPECT_TRUE(a.List().moderator) << "another account is asked about anew";
}

TEST(ModeratorSite, WhoIsHere) {
  Atlas a;
  a.muted = {{{"user_id", "bob"}, {"expires_at", a.utc + 60}}};
  const Lobby l = a.List();
  ASSERT_EQ(l.players.size(), 3u) << "a kept seat is nobody";
  EXPECT_TRUE(l.players[0].self);
  EXPECT_EQ(l.players[1].name, "Ann");
  EXPECT_EQ(l.players[1].discord, "ann_d");
  EXPECT_EQ(l.players[2].name, "bob_d");
  EXPECT_EQ(l.players[2].mutedUntil, a.utc + 60);
  EXPECT_EQ(l.match, "m.node");
  a.label["lobby_type"] = "private", a.label.erase("players");
  EXPECT_TRUE(a.List().closed);
}

TEST(ModeratorSite, WhoLeftCanStillBeMutedAndSuspended) {
  Atlas a;
  const json all = a.label["players"];
  EXPECT_TRUE(a.List().left.empty());
  a.utc += 300;
  a.label["players"] = {all[0], all[2]};
  Lobby l = a.List();
  ASSERT_EQ(l.left.size(), 1u);
  EXPECT_EQ(l.left[0].name, "Ann");
  EXPECT_EQ(l.left[0].discord, "ann_d");
  EXPECT_EQ(l.left[0].seenAt, a.utc - 300);
  EXPECT_EQ(a.Prepare("kick").error, "player_left");
  EXPECT_EQ(a.Prepare("suspend", "stranger", "1h", "trolling").error, "player_left") << "only who was here";
  Reply p = a.Prepare("suspend", "ann", "1h", "trolling");
  ASSERT_TRUE(p.ok) << p.error;
  EXPECT_EQ(json::parse(p.body)["name"], "Ann");
  EXPECT_TRUE(a.Confirm(p).ok);
  ASSERT_EQ(a.Done().size(), 1u);
  EXPECT_EQ(a.Done()[0]["target_user_id"], "ann");
  p = a.Prepare("mute", "ann", "1h");
  EXPECT_TRUE(a.Confirm(p).ok);
  EXPECT_NE(a.List().left[0].mutedUntil, 0) << "so that UNMUTE is offered";

  // The next lobby of this guild has none of them; another guild's list never has.
  a.in = "n.node", a.label["id"] = "n.node", a.label["players"] = {all[0]};
  EXPECT_EQ(a.List().left.size(), 2u);
  a.label["group_id"] = a.guild = "h";
  EXPECT_TRUE(a.List().left.empty());
  a.label["group_id"] = a.guild = "g";
  EXPECT_EQ(a.List().left.size(), 2u);
  a.utc += 3301;
  EXPECT_EQ(a.List().left.size(), 1u) << "an hour";
  a.token = TokenOf("another");
  EXPECT_TRUE(a.List().left.empty());
}

TEST(ModeratorSite, LengthByRole) {
  for (const char* role : {"enforcer", "auditor", "owner", "operator"}) {
    Atlas a;
    a.roles = {"enforcer", role};
    const bool senior = std::string(role) != "enforcer";
    const Lobby l = a.List();
    EXPECT_EQ(l.durations.back().key, senior ? "7d" : "5h") << role;
    EXPECT_EQ(l.muteDurations.back().key, senior ? "30d" : "5h") << role;
    EXPECT_LE(l.muteDurations.size(), kChoices);
    EXPECT_EQ(l.reasons.size(), 10u);
    EXPECT_TRUE(a.Prepare("mute", "ann", "5h").ok);
    EXPECT_EQ(a.Prepare("mute", "ann", "12h").ok, senior);
    const Reply p = a.Prepare("suspend", "ann", "7d", "trolling");
    EXPECT_EQ(p.error, senior ? "" : "too_long");
    a.roles = {"enforcer"};  // the role is lost between the two popups
    EXPECT_FALSE(a.Confirm(p).ok);
    EXPECT_TRUE(a.Done().empty()) << role;
  }
}

TEST(ModeratorSite, WhatIsSent) {
  Atlas a;
  Reply p = a.Prepare("kick");
  Prepared shown;
  ASSERT_TRUE(ParsePrepared(p.body, &shown));
  EXPECT_EQ(shown.name, "Ann");
  EXPECT_TRUE(a.Done().empty()) << "nothing before the second yes";
  EXPECT_TRUE(json::parse(a.Confirm(p).body)["done"]);
  const char* notes = "From the in-game moderator tab.";
  EXPECT_EQ(a.Done().back(), (json{{"group_id", "g"}, {"target_user_id", "ann"}, {"suspension_duration", "1s"}, {"user_notice", "Timeout"}, {"moderator_notes", notes}}));

  p = a.Prepare("suspend", "ann", "3h", "harassment");
  ASSERT_TRUE(ParsePrepared(p.body, &shown));
  EXPECT_EQ(shown.duration, "3 HOURS");
  EXPECT_EQ(shown.reason, "Harassment, bullying, or threats.");
  a.Confirm(p);
  EXPECT_EQ(a.Done().back(), (json{{"group_id", "g"}, {"target_user_id", "ann"}, {"suspension_duration", "3h"}, {"user_notice", shown.reason}, {"moderator_notes", notes}}));

  a.Confirm(a.Prepare("mute", "bob", "1h"));
  EXPECT_EQ(a.Done().back(), (json{{"group_id", "g"}, {"target_user_id", "bob"}, {"duration", "1h"}, {"reason", "Muted by a moderator"}}));
  a.muted = {{{"user_id", "bob"}, {"expires_at", 5}}};
  EXPECT_EQ(a.Prepare("mute", "bob", "1h").error, "already_muted");
  EXPECT_TRUE(json::parse(a.Confirm(a.Prepare("unmute", "bob")).body)["done"]);
  EXPECT_EQ(a.Done().back()["duration"], "0");
  EXPECT_EQ(a.Prepare("unmute", "ann").error, "not_muted");
  EXPECT_EQ(a.Done().size(), 4u);
}

TEST(ModeratorSite, ANewNameEveryTime) {
  Atlas a;
  std::vector<std::string> names;
  for (int i = 0; i < 50; ++i) {
    const Reply p = a.Prepare("rename");
    Prepared shown;
    ASSERT_TRUE(ParsePrepared(p.body, &shown));
    EXPECT_TRUE(json::parse(a.Confirm(p).body)["done"]);
    const std::string name = a.Done().back()["new_display_name"];
    EXPECT_EQ(shown.newName, name) << "what was shown is what is done";
    EXPECT_EQ(name.size(), 18u);
    EXPECT_EQ(name.rfind("ChangeName", 0), 0u);
    EXPECT_EQ(std::count(names.begin(), names.end(), name), 0);
    names.push_back(name);
  }
  EXPECT_EQ(a.Done().back(), (json{{"group_id", "g"}, {"target_user_id", "ann"}, {"new_display_name", names.back()}, {"is_locked", false}}));
  EXPECT_EQ(a.Prepare("rename", "ann", "1h").error, "invalid_request");
  EXPECT_EQ(a.Prepare("rename", "me").error, "self");
  a.fails["guild/player/rename"] = 404;
  EXPECT_EQ(a.Confirm(a.Prepare("rename")).error, "not_yet");
}

TEST(ModeratorSite, ASuspensionTakesItsClip) {
  Atlas a;
  a.clip = std::string("EVRCLIP1\0binary", 15);
  const auto confirm = [&](const char* action, const char* length = "", const char* reason = "") { return json::parse(a.Confirm(a.Prepare(action, "ann", length, reason)).body); };
  EXPECT_EQ(confirm("suspend", "1h", "trolling")["clip"], "0123456789abcdef0123456789abcdef");
  EXPECT_EQ(a.cut, std::vector<std::string>{"Ann"});
  EXPECT_EQ(a.Done().back()["moderator_notes"], "From the in-game moderator tab. The last 2 minutes: https://replays.test/replay/0123456789abcdef0123456789abcdef");
  EXPECT_TRUE(a.sent.empty()) << "the suspension does not wait for it";
  EXPECT_TRUE(json::parse(a.site.Ask({1, "moderator/lobby", "{}"}).body)["clips"]);
  for (const auto& [id, body] : a.asked) {
    if (id != "clip/new") continue;
    EXPECT_EQ(body["group_id"], "g");
    EXPECT_EQ(body["target_user_id"], "ann");
    EXPECT_EQ(body["player"], "Ann");
    EXPECT_EQ(body["discord"], "ann_d");
    EXPECT_EQ(body["length"], "1 HOUR");
    EXPECT_EQ(body["reporter"], "");
    EXPECT_EQ(body["place"], "mpl_lobby_b2");
  }
  a.clipTurns = 1;
  a.site.Follow();
  EXPECT_EQ(a.sent, std::vector<std::string>{a.clip}) << "tried again";
  a.site.Follow();
  EXPECT_EQ(a.sent.size(), 1u);
  confirm("kick"), confirm("mute", "1h"), confirm("rename");
  EXPECT_EQ(a.cut.size(), 1u) << "for a suspension alone";

  Atlas b;  // nothing recorded, or a website without clips: suspended all the same
  EXPECT_EQ(json::parse(b.Confirm(b.Prepare("suspend", "ann", "1h", "trolling")).body)["clip"], "");
  EXPECT_EQ(b.Asked("clip/new"), 0);
  Atlas c;
  c.clip = a.clip, c.fails["clip/new"] = 404;
  const json done = json::parse(c.Confirm(c.Prepare("suspend", "ann", "1h", "trolling")).body);
  EXPECT_TRUE(done["done"]);
  EXPECT_EQ(done["clip"], "");
  EXPECT_EQ(c.Done().back()["moderator_notes"], "From the in-game moderator tab.");

  Atlas e;  // no website: not even asked
  e.clip = a.clip, e.replays = "";
  EXPECT_EQ(json::parse(e.Confirm(e.Prepare("suspend", "ann", "1h", "trolling")).body)["clip"], "");
  EXPECT_FALSE(json::parse(e.site.Ask({1, "moderator/lobby", "{}"}).body)["clips"]);
  EXPECT_TRUE(e.cut.empty());

  Atlas d;  // refused: nobody's voice is sent
  d.clip = a.clip, d.fails["enforcement/kick"] = 403;
  EXPECT_FALSE(d.Confirm(d.Prepare("suspend", "ann", "1h", "trolling")).ok);
  d.site.Follow();
  EXPECT_TRUE(d.sent.empty());
}

TEST(ModeratorSite, AClipIsSavedOnlyWhenItArrived) {
  const auto states = [](Atlas& a) { return json::parse(a.site.Ask({1, "moderator/lobby", "{}"}).body)["clip_states"]; };
  const auto suspend = [](Atlas& a) { a.clip = "EVRCLIP1", a.Confirm(a.Prepare("suspend", "ann", "1h", "trolling")); };
  const std::string id = "0123456789abcdef0123456789abcdef";
  Atlas a;
  EXPECT_EQ(states(a), json::object());
  suspend(a);
  EXPECT_EQ(states(a)[id], "sending");
  a.clipTurns = 6;  // the way is cut for more than a minute
  a.site.Follow();
  EXPECT_EQ(states(a)[id], "saved");
  EXPECT_EQ(a.sent.size(), 1u);
  EXPECT_GT(a.waited, 60000u);
  a.ms += 700000;
  EXPECT_EQ(states(a), json::object()) << "told for ten minutes";

  Atlas down;  // for good: before the site's 15 minutes are over
  suspend(down), down.clipTurns = 100000;
  down.site.Follow();
  EXPECT_EQ(states(down)[id], "failed");
  EXPECT_LE(down.waited, 600000u);
  EXPECT_LT(down.Asked(("clip/" + id).c_str()), 20);

  Atlas refused;
  suspend(refused), refused.clipStatus = 400;
  refused.site.Follow();
  EXPECT_EQ(states(refused)[id], "failed");
  EXPECT_EQ(refused.Asked(("clip/" + id).c_str()), 1);

  Atlas lost;  // it arrived, the answer did not: the site takes a clip once
  suspend(lost), lost.clipTurns = 1, lost.clipStatus = 404;
  lost.site.Follow();
  EXPECT_EQ(states(lost)[id], "saved");

  Atlas gone;
  suspend(gone), gone.clipStatus = 404;
  gone.site.Follow();
  EXPECT_EQ(states(gone)[id], "failed");
}

TEST(ModeratorSite, ReasonsFitTheServer) {
  Atlas a;
  for (const Choice& r : a.List().reasons) {
    a.Confirm(a.Prepare("suspend", "ann", "1h", r.key.c_str()));
    const std::string notice = a.Done().back()["user_notice"];
    EXPECT_TRUE(!notice.empty() && notice.size() <= 48) << notice;
  }
  EXPECT_EQ(a.Done().size(), 10u);
}

TEST(ModeratorSite, OnceAndOnlyWhatWasShown) {
  Atlas a;
  Reply p = a.Prepare("kick");
  EXPECT_TRUE(a.Confirm(p).ok);
  EXPECT_EQ(a.Confirm(p).error, "expired") << "a second press";
  p = a.Prepare("kick");
  a.ms += 61000;
  EXPECT_EQ(a.Confirm(p).error, "expired");
  p = a.Prepare("kick");
  json other = json::parse(p.body);
  other["user_id"] = "bob";
  EXPECT_EQ(a.Ask("moderator/confirm", other).error, "expired");
  EXPECT_EQ(a.Confirm(p).error, "expired") << "a wrong one ends it";
  p = a.Prepare("kick");
  a.Prepare("kick", "bob");
  EXPECT_EQ(a.Confirm(p).error, "expired") << "the last question counts";
  EXPECT_EQ(a.Done().size(), 1u);
}

TEST(ModeratorSite, Refusals) {
  Atlas a;
  EXPECT_EQ(a.Prepare("kick", "me").error, "self");
  EXPECT_EQ(a.Prepare("kick", "gone").error, "player_left");
  EXPECT_EQ(a.Prepare("kick", "kept").error, "player_left");
  EXPECT_EQ(a.Prepare("kick", "").error, "invalid_request");
  EXPECT_EQ(a.Prepare("kick", "ann", "1h").error, "invalid_request");
  EXPECT_EQ(a.Prepare("mute").error, "invalid_request");
  EXPECT_EQ(a.Prepare("mute", "ann", "0").error, "invalid_request");
  EXPECT_EQ(a.Prepare("unmute", "ann", "1h").error, "invalid_request");
  EXPECT_EQ(a.Prepare("suspend", "ann", "1h").error, "invalid_request");
  EXPECT_EQ(a.Prepare("suspend", "ann", "30d", "trolling").error, "invalid_request") << "a mute's time";
  EXPECT_EQ(a.Prepare("ban").error, "invalid_request");
  Reply p = a.Prepare("kick");
  a.in = "other.node";
  EXPECT_EQ(a.Confirm(p).error, "match_changed");
  a.in = "m.node";
  p = a.Prepare("kick");
  a.label["players"].erase(1);
  a.label["owner"] = "ann";
  EXPECT_EQ(a.Confirm(p).error, "player_left");
  EXPECT_TRUE(a.Done().empty());
}

/// "Nothing was done" is only said when it is so.
TEST(ModeratorSite, FailuresAreToldApart) {
  for (const char* what : {"security/manifest", "mute/match", "match"}) {
    Atlas a;
    const Reply p = a.Prepare("kick");
    a.fails[what] = 0;
    const Reply r = a.Confirm(p);
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.status, 0) << what;
    EXPECT_EQ(r.error, "try_again");
    EXPECT_FALSE(a.Prepare("kick").ok);
    EXPECT_TRUE(a.Done().empty()) << what;
  }
  const std::pair<long, const char*> outcomes[] = {{0, ""}, {403, "not_a_moderator"}, {404, "refused"}, {500, "failed"}};
  for (const auto& [status, error] : outcomes) {
    Atlas a;
    const Reply p = a.Prepare("mute", "ann", "1h");
    a.fails["enforcement/mute"] = status;
    const Reply r = a.Confirm(p);
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, error);
    if (status == 0) EXPECT_EQ(r.status, 0) << "it may have arrived";
  }
}

/// An Atlas that is older than the mute calls: the rest still works.
TEST(ModeratorSite, AnAtlasWithoutMutes) {
  Atlas a;
  a.fails["enforcement/mutes"] = a.fails["enforcement/mute"] = 404;
  EXPECT_TRUE(a.List().moderator);
  EXPECT_EQ(a.Prepare("mute", "ann", "1h").status, 404);
  EXPECT_TRUE(a.Confirm(a.Prepare("kick")).ok);
  Atlas b;
  b.fails["mute/match"] = 404;
  EXPECT_EQ(b.Ask("moderator/lobby", json::object()).status, 404) << "the tab stays away";
}

json Rec(const char* id, const char* why, const char* at, const char* until) { return {{"id", id}, {"suspension_notice", why}, {"created_at", at}, {"suspension_expiry", until}, {"notes", "secret"}}; }

TEST(ModeratorSite, History) {
  Atlas a;
  a.journals = {{{"user_id", "ann"},
                 {"records", {{"g", {Rec("1", "old", "2026-12-01T10:00:00.5Z", "2026-12-01T10:00:01.5Z"), Rec("2", "now", "2026-12-30T11:00:00Z", "2026-12-31T11:00:00+01:00"), Rec("3", "voided", "2026-12-30T11:30:00Z", "2027-12-30T11:00:00Z"), Rec("4", "a note", "2026-12-30T11:30:00Z", "0001-01-01T00:00:00Z"),
                                      Rec("6", "voided in the website's Edit window", "2026-12-30T11:40:00Z", "1970-01-01T00:00:01Z")}}, {"other", {Rec("5", "elsewhere", "2026-12-30T11:50:00Z", "2027-12-30T11:00:00Z")}}}},
                 {"voids", {{"g", {{"3", {{"record_id", "3"}}}}}}}},
                {{"user_id", "bob"}, {"records", nullptr}, {"voids", nullptr}}};
  Lobby l = a.List();
  EXPECT_TRUE(l.players[1].noHistory);
  EXPECT_EQ(a.Asked("enforcement/journals"), 0) << "not before the tab is opened";
  l = a.List(true);
  EXPECT_TRUE(l.historyComing);
  l = a.List(true);
  EXPECT_FALSE(l.players[1].noHistory);
  EXPECT_EQ(l.players[1].kicks, 1);
  EXPECT_EQ(l.players[1].suspensions, 1);
  EXPECT_EQ(l.players[1].recentKicks, 1);
  EXPECT_EQ(l.players[1].recentSuspensions, 1);
  EXPECT_EQ(l.players[1].lastReason, "now");
  EXPECT_EQ(l.players[1].suspendedUntil, ParseTime("2026-12-31T10:00:00Z"));
  EXPECT_EQ(l.players[2].kicks, 0);
  EXPECT_EQ(a.Prepare("suspend", "ann", "1h", "trolling").error, "already_suspended");
  for (int i = 0; i < 20; ++i) a.List(true);
  EXPECT_EQ(a.Asked("enforcement/journals"), 1) << "it is big";

  a.Confirm(a.Prepare("kick", "bob"));
  EXPECT_EQ(a.List(true).players[2].kicks, 1) << "ours is there at once";

  Info i;
  ASSERT_TRUE(ParseInfo(a.Ask("moderator/info", {{"match_id", "m.node"}, {"user_id", "ann"}}).body, &i));
  ASSERT_EQ(i.records.size(), 2u);
  EXPECT_EQ(i.records[0].reason, "now");
  EXPECT_TRUE(i.records[1].kick);
  EXPECT_EQ(i.arena.level, 12);
  EXPECT_EQ(i.arena.wins, 30);
  EXPECT_EQ(i.arena.losses, 0);
  EXPECT_EQ(i.combat.level, -1);
  EXPECT_EQ(i.earlyQuits, 3) << "an ordinary moderator sees them, of this guild";
  EXPECT_EQ(i.earlyQuitGames, 20);
  const auto quits = [&] {
    Info now;
    EXPECT_TRUE(ParseInfo(a.Ask("moderator/info", {{"match_id", "m.node"}, {"user_id", "ann"}}).body, &now));
    return now.earlyQuits;
  };
  a.quitsOf = "bob";
  EXPECT_EQ(quits(), -1) << "another player's";
  a.quitsOf = "ann", a.quits = 0;
  EXPECT_EQ(quits(), -1) << "0 of 0 may mean it could not be read";
  a.fails["earlyquit/view"] = 403;
  EXPECT_EQ(quits(), -1);

  Atlas b;
  b.fails["enforcement/journals"] = 0;
  b.List(true), b.List(true);
  l = b.List(true);
  EXPECT_FALSE(l.historyComing);
  EXPECT_TRUE(l.players[1].noHistory);
  EXPECT_EQ(b.Asked("enforcement/journals"), 1);
  b.ms += 61000, b.fails.clear();
  b.List(true);
  EXPECT_FALSE(b.List(true).players[1].noHistory);
}

TEST(ModeratorSite, OnlyTheOfficialServerGoesThroughTheWebsite) {
  for (const char* base : {"http://g.echovrce.com:80/api", "https://g.echovrce.com", "http://G.EchoVRCE.com/api", "http://global.echovrce.com:80", "HTTP://GLOBAL.ECHOVRCE.COM:80"})
    EXPECT_EQ(AddressOf(base, "mute/match"), "https://echovrce.com/api/v3/game-moderator/mute/match") << base;
  EXPECT_EQ(AddressOf("https://g.echovrce.com", "clip/new"), "https://echovrce.com/api/v3/game-moderator/clip/new");
  for (const std::string base : {"http://127.0.0.1:4280", "https://g.echovrce.com.evil.test", "https://evil.test/g.echovrce.com", "https://g.echovrce.com@evil.test", "http://xg.echovrce.com", "http://global.echovrce.com.evil.test", "http://xglobal.echovrce.com"})
    EXPECT_EQ(AddressOf(base, "match"), base + "/v2/rpc/match?unwrap");
  EXPECT_TRUE(Unanswered(504) && Unanswered(502) && Unanswered(524));
  EXPECT_FALSE(Unanswered(503) || Unanswered(500) || Unanswered(403)) << "503: the role was not checked, nothing was done";
}

TEST(ModeratorSite, TimesAndTokens) {
  EXPECT_EQ(ParseTime("1970-01-02T00:00:00Z"), 86400);
  EXPECT_EQ(ParseTime("2024-02-29T23:59:59.123456789-05:00"), 1709269199);
  for (const char* bad : {"", "x", "2026-12", "0001-01-01T00:00:00Z", "2026-13-01T00:00:00Z"}) EXPECT_EQ(ParseTime(bad), 0) << bad;
  EXPECT_EQ(AccountOf(TokenOf("8f-1")), "8f-1");
  for (const char* bad : {"", "a", "a.b", "a.!.c", "a.e30.c"}) EXPECT_EQ(AccountOf(bad), "") << bad;
}

}  // namespace
}  // namespace evr_moderator
