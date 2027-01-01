#include "tablet/moderator_site.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <future>
#include <memory>
#include <nlohmann/json.hpp>
#include <random>
#include <set>
#include <thread>

namespace evr_moderator {
namespace {

using nlohmann::json;

constexpr std::size_t kSmall = 256u * 1024u, kHistoryMost = 24u << 20;
constexpr std::uint64_t kRoleMs = 60000, kNowhereMs = 600000, kHistoryMs = 600000, kRetryMs = 60000, kPendingMs = 60000;
constexpr std::int64_t kLeftSeconds = 3600;  // who left is remembered so long
constexpr std::size_t kLeftMost = 40;
constexpr std::int64_t kKickMost = 60, kRecentSeconds = 30 * 86400;  // a suspension this short is a kick, and is counted as one

struct Reason {
  const char *key, *label, *notice;
};
// The notices are the website's; enforcement/kick takes 48 bytes.
constexpr Reason kReasons[] = {
    {"disrespect", "DISRESPECT", "Disrespectful or unkind behavior."},
    {"harassment", "HARASSMENT", "Harassment, bullying, or threats."},
    {"prejudice", "HATE SPEECH", "Prejudiced or discriminatory remarks."},
    {"explicit", "SEXUAL TALK", "Sexually explicit comments."},
    {"disruptive", "DISRUPTIVE", "Disruptive or problematic behavior."},
    {"trolling", "TROLLING", "Trolling or disruptive play."},
    {"unsportsmanlike", "BAD SPORT", "Unsportsmanlike conduct."},
    {"exploits", "PLAYSPACE ABUSE", "Using banned tactics or playspace abuse."},
    {"tactics", "EXPLOITS", "Using exploits."},
    {"inappropriate_username", "BAD USERNAME", "Inappropriate username."},
};
struct Length {
  const char *key, *label, *value;
  bool senior, muteOnly;
};
// Over 5 hours: not for who has the enforcer role alone.
constexpr Length kLengths[] = {
    {"15m", "15 MINUTES", "15m", false, false}, {"30m", "30 MINUTES", "30m", false, false}, {"1h", "1 HOUR", "1h", false, false},
    {"3h", "3 HOURS", "3h", false, false},      {"5h", "5 HOURS", "5h", false, false},      {"12h", "12 HOURS", "12h", true, false},
    {"1d", "1 DAY", "24h", true, false},        {"3d", "3 DAYS", "72h", true, false},       {"7d", "7 DAYS", "168h", true, false},
    {"30d", "30 DAYS", "720h", true, true},
};
// The replay site waits 15 minutes for a clip. What became of one is told for kToldMs.
constexpr std::uint64_t kSendMs = 600000, kToldMs = 600000, kFirstWaitMs = 3000, kMostWaitMs = 60000;
constexpr const char* kNotes = "From the in-game moderator tab.";

std::string Text(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}
bool Yes(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_boolean() && it->get<bool>();
}
std::int64_t Whole(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_number() ? static_cast<std::int64_t>(it->get<double>()) : 0;
}
const json& Part(const json& j, const char* key) {
  static const json kNone;
  if (!j.is_object()) return kNone;
  const auto it = j.find(key);
  return it != j.end() ? *it : kNone;
}

Reply Fine(const json& j) { return {true, 200, "", j.dump(-1, ' ', false, json::error_handler_t::replace)}; }
Reply No(const char* why) { return {false, 400, why, ""}; }
/// A call that only reads has failed. 404 stays: an Atlas without it.
Reply Failed(const Reply& r) { return {false, r.ok ? 500 : r.status, r.status == 403 ? "not_a_moderator" : "try_again", ""}; }

/// The player in the label of a match, null when not there. A seat that is only kept is not a player.
const json* Person(const json& label, const std::string& id) {
  if (Part(label, "players").is_array())
    for (const json& p : label["players"])
      if (p.is_object() && !Yes(p, "is_reservation") && Text(p, "user_id") == id) return &p;
  return nullptr;
}
std::string NameOf(const json& p) { return Text(p, "display_name").empty() ? Text(p, "username") : Text(p, "display_name"); }

}  // namespace

std::string NewName() {
  static std::mutex one;
  static std::set<std::uint32_t> given;
  std::lock_guard<std::mutex> lock(one);
  std::random_device random;  // the system's own
  std::uniform_int_distribution<std::uint32_t> digits(10000000, 99999999);
  std::uint32_t n;
  do n = digits(random);
  while (!given.insert(n).second);
  return "ChangeName" + std::to_string(n);
}

Reply Within(std::chrono::milliseconds most, std::function<Reply()> ask) {
  const auto answer = std::make_shared<std::promise<Reply>>();
  std::future<Reply> comes = answer->get_future();
  try {
    std::thread([answer, ask = std::move(ask)] {
      Reply r{false, 0, "", ""};
      try {
        r = ask();
      } catch (const std::exception&) {
      }
      answer->set_value(std::move(r));
    }).detach();
  } catch (const std::exception&) {  // no thread to be had
    return {false, 0, "", ""};
  }
  return comes.wait_for(most) == std::future_status::ready ? comes.get() : Reply{false, 0, "", ""};
}

bool ThroughTheWebsite(const std::string& base) {
  const std::size_t scheme = base.find("://"), from = scheme == std::string::npos ? 0 : scheme + 3;
  std::string host = base.substr(from, base.find_first_of(":/?#", from) - from);
  for (char& c : host)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  // Two names of the one game server; either may stand in a player's config.json.
  return host == "g.echovrce.com" || host == "global.echovrce.com";
}

std::string AddressOf(const std::string& base, const std::string& id) {
  if (id.rfind("clip/", 0) == 0) return std::string(kReplaySite) + "/game/" + id;
  if (ThroughTheWebsite(base)) return "https://echovrce.com/api/v3/game-moderator/" + id;
  return base + "/v2/rpc/" + id + "?unwrap";
}

std::string AccountOf(const std::string& token) {
  const std::size_t from = token.find('.'), to = from == std::string::npos ? from : token.find('.', from + 1);
  if (to == std::string::npos) return "";
  static constexpr std::string_view kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string text;
  std::uint32_t bits = 0;
  int have = 0;
  for (std::size_t i = from + 1; i < to && token[i] != '='; ++i) {
    const std::size_t v = kLetters.find(token[i]);
    if (v == std::string_view::npos) return "";
    bits = bits << 6 | static_cast<std::uint32_t>(v), have += 6;
    if (have >= 8) have -= 8, text.push_back(static_cast<char>(bits >> have & 0xFF));
  }
  const json j = json::parse(text, nullptr, false);
  return j.is_object() ? Text(j, "uid") : "";
}

std::int64_t ParseTime(const std::string& s) {
  int y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0, used = 0;
  if (std::sscanf(s.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &sec, &used) != 6 || used == 0) return 0;
  if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
  std::size_t at = static_cast<std::size_t>(used);
  if (at < s.size() && s[at] == '.')
    for (++at; at < s.size() && s[at] >= '0' && s[at] <= '9';) ++at;
  int zh = 0, zm = 0;
  std::int64_t zone = 0;
  if (at < s.size() && (s[at] == '+' || s[at] == '-')) {
    if (std::sscanf(s.c_str() + at + 1, "%2d:%2d", &zh, &zm) != 2) return 0;
    zone = (zh * 3600 + zm * 60) * (s[at] == '-' ? -1 : 1);
  }
  const std::int64_t year = mo <= 2 ? y - 1 : y, era = year / 400, yoe = year - era * 400;
  const std::int64_t doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (era * 146097 + doe - 719468) * 86400 + h * 3600 + mi * 60 + sec - zone;
}

Reply Site::Ask(const Call& call) {
  const json j = json::parse(call.json, nullptr, false);
  if (!j.is_object()) return No("invalid_request");
  if (call.rpc == "moderator/lobby") return Lobby(Yes(j, "open"));
  if (call.rpc == "moderator/info") return Info(Text(j, "match_id"), Text(j, "user_id"));
  if (call.rpc == "moderator/prepare") return Prepare(call.json);
  if (call.rpc == "moderator/confirm") return Confirm(call.json);
  return No("invalid_request");
}

/// Most players moderate no guild at all: they are asked about once in a while, and nothing else is.
bool Site::Nowhere(const std::string& self, bool* nowhere, Reply* bad) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (nowhereFor_ == self && io_.ms() - nowhereAt_ < kNowhereMs) return *nowhere = true, true;
  }
  const Reply r = io_.call("security/manifest", "{}", kSmall);
  const json j = json::parse(r.body, nullptr, false);
  if (!r.ok || !j.is_object() || !Part(j, "roles").is_array()) return *bad = Failed(r), false;
  // Atlas answers for a guild where the player has a role, if there is one.
  *nowhere = std::none_of(j["roles"].begin(), j["roles"].end(),
                          [](const json& role) { return role == "operator" || role == "owner" || role == "auditor" || role == "enforcer" || role == "allocator"; });
  if (*nowhere) {
    std::lock_guard<std::mutex> lock(mutex_);
    nowhereFor_ = self, nowhereAt_ = io_.ms();
  }
  return true;
}

bool Site::RoleIn(const std::string& self, const std::string& guild, bool fresh, Role* role, Reply* bad) {
  const std::string key = self + "/" + guild;
  if (!fresh) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (roleKey_ == key && io_.ms() - roleAt_ < kRoleMs) return *role = role_, true;
  }
  const Reply r = io_.call("security/manifest", json{{"guild_id", guild}}.dump(), kSmall);
  const json j = json::parse(r.body, nullptr, false);
  if (!r.ok || !j.is_object() || !Part(j, "roles").is_array()) return *bad = Failed(r), false;
  const auto has = [&](const char* what) { return std::find(j["roles"].begin(), j["roles"].end(), what) != j["roles"].end(); };
  // For who is not in the guild Atlas answers for another one: those roles say nothing here.
  const bool here = Text(j, "guild_id") == guild;
  Role now;
  now.op = has("operator");
  now.moderator = now.op || (here && has("enforcer"));  // as enforcement/kick has it
  now.senior = now.op || (here && (has("owner") || has("auditor")));
  *role = now;
  std::lock_guard<std::mutex> lock(mutex_);
  roleKey_ = key, role_ = now, roleAt_ = io_.ms();
  return true;
}

bool Site::Where(Here* here, Reply* bad) {
  here->self = AccountOf(io_.token());
  if (here->self.empty()) return *bad = {false, 0, "no_token", ""}, false;
  Reply r = io_.call("mute/match", "{}", kSmall);
  const json m = json::parse(r.body, nullptr, false);
  if (!r.ok || !m.is_object()) return *bad = Failed(r), false;
  here->match = Text(m, "match_id");
  if (here->match.empty()) return true;  // in none
  if (Part(m, "muted").is_array())
    for (const json& p : m["muted"])
      if (p.is_object()) here->muted[Text(p, "user_id")] = std::max<std::int64_t>(Whole(p, "expires_at"), 1);
  r = io_.call("match", json{{"match_ids", {here->match}}}.dump(), kSmall);
  const json a = json::parse(r.body, nullptr, false);
  if (!r.ok || !a.is_object()) return *bad = Failed(r), false;
  const json& labels = Part(a, "labels");
  if (!labels.is_array() || labels.size() != 1 || !labels[0].is_object()) return *bad = No("try_again"), false;
  here->guild = Text(labels[0], "group_id");
  here->body = labels[0].dump(-1, ' ', false, json::error_handler_t::replace);
  return true;
}

std::vector<std::pair<std::string, Site::Seen>> Site::WhoLeft(const Here& here) {
  const json label = json::parse(here.body, nullptr, false);
  const std::int64_t now = io_.utc();
  std::vector<std::pair<std::string, Seen>> left;
  std::lock_guard<std::mutex> lock(mutex_);
  if (seenBy_ != here.self) seenBy_ = here.self, seen_.clear();
  if (Part(label, "players").is_array())
    for (const json& p : label["players"]) {
      if (!p.is_object() || Yes(p, "is_reservation")) continue;
      const std::string id = Text(p, "user_id");
      if (id.empty() || id == here.self) continue;
      const auto m = here.muted.find(id);
      seen_[id] = {here.guild, NameOf(p), Text(p, "username"), now, m != here.muted.end() ? m->second : 0};
    }
  for (auto it = seen_.begin(); it != seen_.end();) {
    if (now - it->second.at > kLeftSeconds) {
      it = seen_.erase(it);
      continue;
    }
    if (it->second.guild == here.guild && Person(label, it->first) == nullptr) left.push_back(*it);
    ++it;
  }
  std::stable_sort(left.begin(), left.end(), [](const auto& a, const auto& b) { return a.second.at > b.second.at; });
  if (left.size() > kLeftMost) left.resize(kLeftMost);
  return left;
}

Reply Site::Lobby(bool open) {
  const json no{{"moderator", false}};
  const std::string self = AccountOf(io_.token());
  if (self.empty()) return {false, 0, "no_token", ""};
  Reply bad;
  bool nowhere = false;
  if (!Nowhere(self, &nowhere, &bad)) return bad;
  if (nowhere) return Fine(no);
  Here here;
  if (!Where(&here, &bad)) return bad;
  if (here.match.empty() || here.guild.empty()) return Fine(no);
  Role role;
  if (!RoleIn(self, here.guild, false, &role, &bad)) return bad;
  if (!role.moderator) return Fine(no);

  std::map<std::string, std::vector<Record>> history;
  bool known = false, coming = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    known = historyOf_ == here.guild;
    if (known) history = history_;
    wanted_ = open ? here.guild : "";
    coming = !known && (failedAt_ == 0 || io_.ms() - failedAt_ >= kRetryMs || fetching_);
  }
  json clips = json::object();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    sent_.erase(std::remove_if(sent_.begin(), sent_.end(), [&](const Sent& s) { return s.state != "sending" && io_.ms() - s.at > kToldMs; }), sent_.end());
    for (const Sent& s : sent_) clips[s.id] = s.state;
  }
  json players = json::array(), left = json::array();
  const json label = json::parse(here.body, nullptr, false);
  const std::int64_t now = io_.utc();
  const auto past = [&](const std::string& id, json* one) {
    if (!known) (*one)["no_history"] = true;
    int kicks = 0, suspensions = 0, recentKicks = 0, recentSuspensions = 0;
    std::int64_t until = 0;
    if (const auto records = history.find(id); records != history.end()) {
      for (const Record& r : records->second) {
        const bool kick = r.until - r.at <= kKickMost;
        (kick ? kicks : suspensions)++;
        if (now - r.at < kRecentSeconds) (kick ? recentKicks : recentSuspensions)++;
        if (r.until - r.at > kKickMost && r.until > now) until = std::max(until, r.until);
      }
      if (!records->second.empty()) (*one)["last_reason"] = records->second.front().reason, (*one)["last_at"] = records->second.front().at;
    }
    (*one)["kicks"] = kicks, (*one)["suspensions"] = suspensions;
    (*one)["recent_kicks"] = recentKicks, (*one)["recent_suspensions"] = recentSuspensions;
    if (until != 0) (*one)["suspended_until"] = until;
  };
  if (Part(label, "players").is_array())
    for (const json& p : label["players"]) {
      if (!p.is_object() || Yes(p, "is_reservation") || Text(p, "user_id").empty()) continue;
      const std::string id = Text(p, "user_id");
      json one{{"user_id", id}, {"name", NameOf(p)}, {"discord", Text(p, "username")}, {"team", Text(p, "team")}};
      one["self"] = id == self;
      if (const auto m = here.muted.find(id); m != here.muted.end()) one["muted_until"] = m->second;
      past(id, &one);
      players.push_back(std::move(one));
    }
  for (const auto& [id, s] : WhoLeft(here)) {
    json one{{"user_id", id}, {"name", s.name}, {"discord", s.discord}, {"seen_at", s.at}};
    if (s.mutedUntil > now) one["muted_until"] = s.mutedUntil;
    past(id, &one);
    left.push_back(std::move(one));
  }
  json reasons = json::array(), lengths = json::array(), muteLengths = json::array();
  for (const Reason& r : kReasons) reasons.push_back({{"key", r.key}, {"label", r.label}});
  for (const Length& l : kLengths) {
    if (l.senior && !role.senior) continue;
    const json one{{"key", l.key}, {"label", l.label}};
    if (!l.muteOnly) lengths.push_back(one);
    muteLengths.push_back(one);
  }
  return Fine({{"moderator", true},
               {"match_id", here.match},
               {"private", Text(label, "lobby_type") == "private"},
               {"history_coming", coming},
               {"clips", !Replays().empty()},
               {"clip_states", clips},
               {"players", players},
               {"left", left},
               {"reasons", reasons},
               {"durations", lengths},
               {"mute_durations", muteLengths}});
}

bool Site::Send(const Clip& clip) {
  const std::uint64_t from = io_.ms();
  bool unsure = false;
  for (std::uint64_t pause = kFirstWaitMs;; pause = std::min(pause * 2, kMostWaitMs)) {
    const Reply r = io_.call("clip/" + clip.id, clip.file, kSmall);
    if (r.ok) return true;
    // An earlier try arrived and only its answer was lost: the site takes a clip once.
    if (r.status == 404 && unsure) return true;
    if (r.status != 0 && r.status < 500 && r.status != 429) return false;
    unsure = unsure || r.status != 429;
    if (io_.ms() - from + pause > kSendMs) return false;
    if (io_.wait != nullptr) io_.wait(pause);
    else std::this_thread::sleep_for(std::chrono::milliseconds(pause));
  }
}

void Site::Became(const std::string& id, const char* state) {
  std::lock_guard<std::mutex> lock(mutex_);
  sent_.erase(std::remove_if(sent_.begin(), sent_.end(), [&](const Sent& s) { return s.id == id; }), sent_.end());
  sent_.push_back({id, state, io_.ms()});
}

void Site::Follow() {
  for (;;) {
    Clip clip;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (clips_.empty()) break;
      clip = std::move(clips_.back());
      clips_.pop_back();
    }
    Became(clip.id, Send(clip) ? "saved" : "failed");
  }
  std::string guild;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::uint64_t now = io_.ms();
    if (wanted_.empty() || fetching_ || (failedAt_ != 0 && now - failedAt_ < kRetryMs) || (historyOf_ == wanted_ && now - historyAt_ < kHistoryMs)) return;
    guild = wanted_;
  }
  Fetch(guild);
}

/// The website's own call gives the whole guild's journals, with much that is not for here: only what is shown is kept,
/// journal by journal while it is read.
bool Site::Fetch(const std::string& guild) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (fetching_) return false;
    fetching_ = true;
  }
  const Reply r = io_.call("enforcement/journals", json{{"group_id", guild}}.dump(), kHistoryMost);
  std::map<std::string, std::vector<Record>> all;
  bool good = r.ok, whole = false;
  if (good) {
    const json rest = json::parse(
        r.body,
        [&](int depth, json::parse_event_t event, json& j) {
          if (event != json::parse_event_t::object_end || depth != 2 || !j.is_object() || j.find("records") == j.end()) return true;
          const json &records = Part(Part(j, "records"), guild.c_str()), &voids = Part(Part(j, "voids"), guild.c_str());
          std::vector<Record> mine;
          if (records.is_array())
            for (const json& one : records) {
              if (!one.is_object() || (voids.is_object() && voids.find(Text(one, "id")) != voids.end())) continue;
              Record k{Text(one, "suspension_notice"), ParseTime(Text(one, "created_at")), ParseTime(Text(one, "suspension_expiry"))};
              // The website's Edit window takes a suspension back by an end in 1970, without an entry in "voids".
              if (k.at != 0 && k.until > k.at) mine.push_back(std::move(k));
            }
          std::stable_sort(mine.begin(), mine.end(), [](const Record& a, const Record& b) { return a.at > b.at; });
          if (!mine.empty()) all[Text(j, "user_id")] = std::move(mine);
          return false;
        },
        false);
    whole = rest.is_object() && rest.find("journals") != rest.end();
  }
  good = good && whole;
  std::lock_guard<std::mutex> lock(mutex_);
  fetching_ = false;
  failedAt_ = good ? 0 : std::max<std::uint64_t>(io_.ms(), 1);
  if (good) historyOf_ = guild, history_ = std::move(all), historyAt_ = io_.ms();
  return good;
}

bool Site::History(const std::string& guild, const std::string& id, std::vector<Record>* out) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (historyOf_ != guild) return false;
  const auto it = history_.find(id);
  if (it != history_.end()) *out = it->second;
  return true;
}

Reply Site::Info(const std::string& match, const std::string& id) {
  Here here;
  Role role;
  Reply bad;
  if (!Where(&here, &bad)) return bad;
  if (here.match != match || match.empty()) return No("match_changed");
  if (!RoleIn(here.self, here.guild, false, &role, &bad)) return bad;
  if (!role.moderator) return No("not_a_moderator");
  json out{{"user_id", id}};
  const Reply s = io_.call("player/statistics", json{{"user_id", id}, {"group_id", here.guild}}.dump(), kSmall);
  const json stats = s.ok ? json::parse(s.body, nullptr, false) : json();
  const auto games = [&](const char* mode, const char* wins, const char* losses) {
    const json& g = Part(Part(stats, "stats"), mode);
    if (g.is_object()) out[mode] = {{"level", Whole(Part(g, "Level"), "val")}, {"wins", Whole(Part(g, wins), "val")}, {"losses", Whole(Part(g, losses), "val")}};
  };
  games("arena", "ArenaWins", "ArenaLosses");
  games("combat", "CombatWins", "CombatLosses");
  // This guild's numbers, not "state", which is of all guilds. Atlas says 0 and 0 also when it could not read them.
  const Reply q = io_.call("earlyquit/view", json{{"group_id", here.guild}, {"target_user_id", id}}.dump(), kSmall);
  const json quits = q.ok ? json::parse(q.body, nullptr, false) : json();
  const json& ours = Part(quits, "guild");
  const std::int64_t quit = Whole(ours, "quits"), finished = Whole(ours, "completions");
  if (Text(quits, "user_id") == id && quit >= 0 && finished >= 0 && quit + finished > 0) out["early_quits"] = quit, out["early_quit_games"] = quit + finished;
  std::vector<Record> records;
  if (History(here.guild, id, &records)) {
    out["records"] = json::array();
    for (const Record& r : records)
      if (out["records"].size() < kRecords)
        out["records"].push_back({{"kick", r.until - r.at <= kKickMost}, {"reason", r.reason}, {"at", r.at}, {"seconds", std::max<std::int64_t>(r.until - r.at, 1)}});
  }
  return Fine(out);
}

Site::Clip Site::Cut(const Pending& p) {
  if (Replays().empty()) return {};
  Clip clip;
  clip.file = io_.cut(p.name, "\"version\":1,\"at\":" + std::to_string(io_.utc()));
  if (clip.file.empty()) return {};
  // The site gives the id. Without one: no clip, and no link that leads nowhere.
  const json about{{"group_id", p.guild}, {"target_user_id", p.id}, {"player", p.name}, {"discord", p.discord}, {"reason", p.reason}, {"length", p.lengthLabel}, {"reporter", p.reporter}, {"place", p.place}};
  const Reply r = io_.call("clip/new", about.dump(-1, ' ', false, json::error_handler_t::replace), kSmall);
  const json j = json::parse(r.body, nullptr, false);
  if (r.ok && j.is_object()) clip.id = Text(j, "id");
  if (clip.id.size() != 32 || clip.id.find_first_not_of("0123456789abcdef") != std::string::npos) return {};
  return clip;
}

/// Changes nothing: looks anew who is there and what the player may do, and says what would be done.
Reply Site::Prepare(const std::string& text) {
  const json j = json::parse(text, nullptr, false);
  Pending p;
  p.match = Text(j, "match_id"), p.id = Text(j, "user_id"), p.action = Text(j, "action");
  p.reporter = Text(j, "reporter");
  const std::string reasonKey = Text(j, "reason"), lengthKey = Text(j, "duration");
  const Reason* reason = std::find_if(std::begin(kReasons), std::end(kReasons), [&](const Reason& r) { return reasonKey == r.key; });
  const Length* length = std::find_if(std::begin(kLengths), std::end(kLengths), [&](const Length& l) { return lengthKey == l.key; });
  const bool mute = p.action == "mute", unmute = p.action == "unmute", kick = p.action == "kick", suspend = p.action == "suspend", rename = p.action == "rename";
  const bool hasReason = reason != std::end(kReasons), hasLength = length != std::end(kLengths);
  // Never a length of our own making: "0" would end what is in force.
  const bool good = kick || unmute || rename ? reasonKey.empty() && lengthKey.empty() : mute ? reasonKey.empty() && hasLength : suspend && hasReason && hasLength && !length->muteOnly;
  if (!good || p.id.empty() || p.match.empty()) return No("invalid_request");
  if (hasLength) p.length = length->value, p.lengthLabel = length->label, p.longOne = length->senior;
  p.reason = suspend ? reason->notice : mute ? "Muted by a moderator" : unmute ? "Unmuted by a moderator" : "Timeout";
  if (kick) p.length = "1s";
  if (unmute) p.length = "0";
  if (rename) p.newName = NewName();

  Here here;
  Role role;
  Reply bad;
  if (!Where(&here, &bad)) return bad;
  if (here.match != p.match) return No("match_changed");
  if (!RoleIn(here.self, here.guild, true, &role, &bad)) return bad;
  if (!role.moderator) return No("not_a_moderator");
  if (p.longOne && !role.senior) return No("too_long");
  if (p.id == here.self) return No("self");
  p.guild = here.guild;
  const json label = json::parse(here.body, nullptr, false);
  const json* const person = Person(label, p.id);
  std::string name = person != nullptr ? NameOf(*person) : "";
  p.discord = person != nullptr ? Text(*person, "username") : "", p.place = Text(label, "level").empty() ? Text(label, "mode") : Text(label, "level");
  if (person == nullptr) {
    // Who left cannot be kicked, but all else can be done: Atlas goes by the account.
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = seen_.find(p.id);
    if (kick || seenBy_ != here.self || it == seen_.end() || it->second.guild != p.guild) return No("player_left");
    name = it->second.name, p.discord = it->second.discord;
  }
  if (mute || unmute) {
    const Reply r = io_.call("enforcement/mutes", json{{"group_id", p.guild}, {"target_user_id", p.id}}.dump(), kSmall);
    const json m = json::parse(r.body, nullptr, false);
    if (!r.ok || !Part(m, "mutes").is_array()) return Failed(r);
    if (mute && !m["mutes"].empty()) return No("already_muted");
    if (unmute && m["mutes"].empty()) return No("not_muted");
  }
  if (suspend) {
    std::vector<Record> records;
    if (History(p.guild, p.id, &records) && std::any_of(records.begin(), records.end(), [&](const Record& r) { return r.until - r.at > kKickMost && r.until > io_.utc(); }))
      return No("already_suspended");
  }
  p.name = name;
  json out{{"user_id", p.id}, {"name", name.empty() ? "NO NAME" : name}, {"action", p.action}};
  if (mute || suspend) out["reason"] = p.reason, out["duration"] = length->label;
  if (rename) out["new_name"] = p.newName;
  std::lock_guard<std::mutex> lock(mutex_);
  p.token = std::to_string(++tokens_);
  p.until = io_.ms() + kPendingMs;
  out["token"] = p.token;
  pending_ = p;
  return Fine(out);
}

/// Does what was prepared, once. Until the last call nothing has been done, and a failure says so.
Reply Site::Confirm(const std::string& text) {
  const json j = json::parse(text, nullptr, false);
  Pending p;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    p = std::move(pending_);
    pending_ = {};
  }
  if (p.token.empty() || Text(j, "token") != p.token || Text(j, "user_id") != p.id || Text(j, "action") != p.action || io_.ms() > p.until) return No("expired");
  const auto notDone = [](Reply bad) { return bad.status == 0 ? No("try_again") : bad; };
  Reply bad;
  Role role;
  if (p.action == "kick") {
    Here here;
    if (!Where(&here, &bad)) return notDone(bad);
    if (here.match != p.match) return No("match_changed");
    if (Person(json::parse(here.body, nullptr, false), p.id) == nullptr) return No("player_left");
  }
  if (!RoleIn(AccountOf(io_.token()), p.guild, true, &role, &bad)) return notDone(bad);
  if (!role.moderator) return No("not_a_moderator");
  if (p.longOne && !role.senior) return No("too_long");

  const bool mute = p.action == "mute", unmute = p.action == "unmute", rename = p.action == "rename";
  Clip clip;
  if (p.action == "suspend") clip = Cut(p);
  const std::string notes = clip.id.empty() ? kNotes : std::string(kNotes) + " The last 2 minutes: " + Replays() + "/r/" + clip.id;
  const Reply r = rename ? io_.call("guild/player/rename", json{{"group_id", p.guild}, {"target_user_id", p.id}, {"new_display_name", p.newName}, {"is_locked", false}}.dump(), kSmall)
                  : mute || unmute
                      ? io_.call("enforcement/mute", json{{"group_id", p.guild}, {"target_user_id", p.id}, {"duration", p.length}, {"reason", p.reason}}.dump(), kSmall)
                      : io_.call("enforcement/kick",
                                 json{{"group_id", p.guild}, {"target_user_id", p.id}, {"suspension_duration", p.length}, {"user_notice", p.reason}, {"moderator_notes", notes}}.dump(),
                                 kSmall);
  const std::string clipId = clip.id;
  if (!clipId.empty() && (r.ok || r.status == 0)) {  // no answer: the note with the link may have arrived
    Became(clipId, "sending");
    std::lock_guard<std::mutex> lock(mutex_);
    clips_.push_back(std::move(clip));
  }
  if (!r.ok) {
    if (r.status == 0) return r;  // it may have arrived
    if (rename && r.status == 404) return No("not_yet");
    if (r.status == 401 || r.status == 403) return No("not_a_moderator");
    return {false, r.status, r.status >= 500 ? "failed" : "refused", ""};
  }
  const json a = json::parse(r.body, nullptr, false);
  if (!a.is_object()) return {false, 500, "failed", ""};
  const std::int64_t now = io_.utc(), until = Whole(a, "suspension_expiry");
  const bool done = mute || unmute ? Part(a, "muted").is_boolean() && Yes(a, "muted") == mute : Yes(a, "success");
  if (done && (mute || unmute)) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = seen_.find(p.id); it != seen_.end()) it->second.mutedUntil = mute ? std::max<std::int64_t>(Whole(a, "expires_at"), now + 60) : 0;
  }
  if (done && rename) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = seen_.find(p.id); it != seen_.end()) it->second.name = p.newName;
  } else if (done && !mute && !unmute) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (historyOf_ == p.guild) {
      auto& mine = history_[p.id];
      mine.insert(mine.begin(), Record{p.reason, now, std::max(until, now + 1)});
    }
  }
  return Fine({{"done", done}, {"unsupported", mute && Whole(a, "applied") == 0 && Whole(a, "unsupported") > 0}, {"clip", clipId}});
}

}  // namespace evr_moderator
