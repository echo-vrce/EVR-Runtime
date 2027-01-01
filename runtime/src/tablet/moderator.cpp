#include "tablet/moderator.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <nlohmann/json.hpp>
#include <utility>

namespace evr_moderator {
namespace {

using nlohmann::json;

std::string Text(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}
std::int64_t Whole(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0;
}
bool Yes(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_boolean() && it->get<bool>();
}
std::vector<Choice> Choices(const json& j, const char* key, std::size_t most) {
  std::vector<Choice> out;
  const auto it = j.find(key);
  if (it == j.end() || !it->is_array()) return out;
  for (const json& c : *it) {
    if (!c.is_object() || out.size() == most) continue;
    Choice one{Text(c, "key"), Plain(Text(c, "label"), 20)};
    if (!one.key.empty() && !one.label.empty()) out.push_back(std::move(one));
  }
  return out;
}

const char* Key(Action a) { return a == Action::kKick ? "kick" : a == Action::kMute ? "mute" : a == Action::kUnmute ? "unmute" : a == Action::kRename ? "rename" : "suspend"; }

int TeamOf(const std::string& team) { return team == "blue" ? 1 : team == "orange" ? 2 : 0; }

std::string Upper(std::string s) {
  for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

/// Short: a card has more to say.
std::string Ago(std::int64_t seconds) { return std::to_string(std::clamp<std::int64_t>(seconds / 60, 1, 99)) + " MIN AGO"; }

std::string Count(int n, const char* one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "S"); }

/// Who does it again and again.
std::string Recent(const Player& p) {
  if (p.recentKicks > 0 && p.recentSuspensions > 0) return std::to_string(p.recentSuspensions) + " SUSP., " + Count(p.recentKicks, "KICK");
  return p.recentSuspensions > 0 ? Count(p.recentSuspensions, "SUSPENSION") : p.recentKicks > 0 ? Count(p.recentKicks, "KICK") : "NOTHING";
}

/// What Atlas refused, for the page.
const char* Words(const Reply& r) {
  static constexpr std::array<std::array<const char*, 2>, 12> kWords{{
      {"not_a_moderator", "YOU ARE NOT A MODERATOR HERE"},
      {"match_changed", "YOU ARE IN ANOTHER LOBBY NOW"},
      {"player_left", "THE PLAYER LEFT"},
      {"self", "THAT IS YOU"},
      {"too_long", "TOO LONG FOR YOUR ROLE"},
      {"not_muted", "NOT MUTED ANY MORE"},
      {"already_muted", "ALREADY MUTED"},
      {"already_suspended", "ALREADY SUSPENDED"},
      {"expired", "TOO LATE. TRY AGAIN"},
      {"failed", "THE SERVER COULD NOT DO IT"},
      {"not_yet", "THE SERVER CANNOT DO THIS YET"},
      {"try_again", "THE SERVER HAD A PROBLEM. TRY AGAIN"},
  }};
  for (const auto& w : kWords)
    if (r.error == w[0]) return w[1];
  return r.status == 0 ? "NO CONNECTION" : "THE SERVER SAID NO";
}

}  // namespace

std::string Plain(std::string_view text, std::size_t most) {
  std::string out;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if ((c & 0xC0) == 0x80) continue;  // the rest of a letter that is a '?' already
    out.push_back(c >= 0x20 && c <= 0x7E ? static_cast<char>(c) : '?');
  }
  if (out.size() > most) out = most > 2 ? out.substr(0, most - 2) + ".." : out.substr(0, most);
  return out;
}

std::string Span(std::int64_t seconds) {
  struct Unit {
    std::int64_t seconds;
    const char* name;
  };
  static constexpr Unit kUnits[] = {{365 * 86400, "YEAR"}, {30 * 86400, "MONTH"}, {86400, "DAY"}, {3600, "HOUR"}, {60, "MINUTE"}};
  for (const Unit& u : kUnits)
    if (seconds >= u.seconds) return Count(static_cast<int>(std::min<std::int64_t>(seconds / u.seconds, 9999)), u.name);
  return "1 MINUTE";
}

namespace {
/// Nobody twice. False: not a list of players.
bool People(const json& j, const char* key, std::vector<Player>* to) {
  const auto players = j.find(key);
  if (players == j.end()) return true;
  if (!players->is_array()) return false;
  for (const json& p : *players) {
    if (!p.is_object()) return false;
    Player one;
    one.id = Text(p, "user_id");
    one.name = Plain(Text(p, "name"), 24);
    if (one.id.empty()) return false;
    if (one.name.empty()) one.name = "NO NAME";
    one.discord = Plain(Text(p, "discord"), 24);
    one.team = Text(p, "team");
    one.lastReason = Plain(Text(p, "last_reason"), 48);
    one.lastAt = Whole(p, "last_at");
    one.suspendedUntil = Whole(p, "suspended_until");
    one.mutedUntil = Whole(p, "muted_until");
    one.seenAt = Whole(p, "seen_at");
    one.kicks = static_cast<int>(std::clamp<std::int64_t>(Whole(p, "kicks"), 0, 9999));
    one.suspensions = static_cast<int>(std::clamp<std::int64_t>(Whole(p, "suspensions"), 0, 9999));
    one.recentKicks = static_cast<int>(std::clamp<std::int64_t>(Whole(p, "recent_kicks"), 0, 9999));
    one.recentSuspensions = static_cast<int>(std::clamp<std::int64_t>(Whole(p, "recent_suspensions"), 0, 9999));
    one.self = Yes(p, "self");
    one.staff = Yes(p, "staff");
    one.noHistory = Yes(p, "no_history");
    const bool twice = std::any_of(to->begin(), to->end(), [&](const Player& o) { return o.id == one.id; });
    if (!twice) to->push_back(std::move(one));
  }
  return true;
}
}  // namespace

bool ParseLobby(std::string_view text, Lobby* out) {
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object() || j.find("moderator") == j.end() || !j["moderator"].is_boolean()) return false;
  Lobby l;
  l.moderator = Yes(j, "moderator");
  if (l.moderator) {
    l.match = Text(j, "match_id");
    l.guild = Plain(Text(j, "guild"), 32);
    l.reasons = Choices(j, "reasons", kChoices);
    l.durations = Choices(j, "durations", kChoices);
    l.muteDurations = Choices(j, "mute_durations", kChoices);
    l.closed = Yes(j, "private");
    l.historyComing = Yes(j, "history_coming");
    l.clips = Yes(j, "clips");
    if (const auto states = j.find("clip_states"); states != j.end() && states->is_object())
      for (const auto& [id, state] : states->items())
        if (state.is_string()) l.clipStates[id] = state.get<std::string>();
    if (l.match.empty() || !People(j, "players", &l.players) || !People(j, "left", &l.left)) return false;
  }
  *out = std::move(l);
  return true;
}

bool ParsePrepared(std::string_view text, Prepared* out) {
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return false;
  Prepared p{Text(j, "token"), Text(j, "user_id"), Plain(Text(j, "name"), 24), Text(j, "action"), Plain(Text(j, "reason"), 48), Plain(Text(j, "duration"), 20), Plain(Text(j, "new_name"), 24)};
  if (p.token.empty() || p.id.empty()) return false;
  *out = std::move(p);
  return true;
}

bool ParseInfo(std::string_view text, Info* out) {
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return false;
  Info i;
  i.id = Text(j, "user_id");
  if (i.id.empty()) return false;
  const auto number = [](const json& from, const char* key) { return static_cast<int>(std::clamp<std::int64_t>(Whole(from, key), 0, 999999)); };
  const auto games = [&](const char* key, Info::Games* g) {
    const auto it = j.find(key);
    if (it != j.end() && it->is_object()) *g = {number(*it, "level"), number(*it, "wins"), number(*it, "losses")};
  };
  games("arena", &i.arena);
  games("combat", &i.combat);
  if (j.find("early_quits") != j.end()) i.earlyQuits = number(j, "early_quits"), i.earlyQuitGames = number(j, "early_quit_games");
  if (const auto names = j.find("names"); names != j.end() && names->is_array()) {
    i.namesKnown = true;
    for (const json& n : *names)
      if (n.is_string() && i.names.size() < 4) i.names.push_back(Plain(n.get<std::string>(), 20));
  }
  if (const auto records = j.find("records"); records != j.end() && records->is_array()) {
    i.recordsKnown = true;
    for (const json& r : *records)
      if (r.is_object() && i.records.size() < kRecords) i.records.push_back({Yes(r, "kick"), Plain(Text(r, "reason"), 40), Whole(r, "at"), Whole(r, "seconds")});
  }
  *out = std::move(i);
  return true;
}

void Tab::Reset() {
  const bool streamer = streamer_;
  const bool moderator = moderator_;
  const std::uint32_t numbers = numbers_;  // an answer that is still on its way finds nobody
  *this = Tab();
  streamer_ = streamer;
  moderator_ = moderator;
  numbers_ = numbers;
}

void Tab::Go(Screen s, std::uint64_t ms) {
  screen_ = s;
  since_ = ms;
}

void Tab::Close() {
  // What was sent for good is waited for: its outcome is shown when the tab is opened again.
  if (screen_ == Screen::kWait || screen_ == Screen::kDone) return;
  screen_ = Screen::kClosed;
  act_ = ask_ = 0;
  ready_ = false;
  prepared_ = {};
  calls_.erase(std::remove_if(calls_.begin(), calls_.end(), [](const Call& c) { return c.rpc != "moderator/lobby"; }), calls_.end());
}

/// The tablet goes away: a question that is not sent yet is not there when it is back.
void Tab::Drop() {
  if (screen_ != Screen::kAsk && screen_ != Screen::kSure) return;
  screen_ = Screen::kPlayer;
  act_ = 0;
  ready_ = false;
  prepared_ = {};
  calls_.erase(std::remove_if(calls_.begin(), calls_.end(), [](const Call& c) { return c.rpc == "moderator/prepare"; }), calls_.end());
}

void Tab::Step(bool up, std::uint64_t ms) {
  if (!up && up_) away_ = ms, Drop();
  if (!up_ && ms - away_ > kKeepMs) Close();
  if (up && !up_) {
    since_ = ms;  // a finger that was there already presses nothing
    // The tablet may have been away for a match or two: only a fresh answer shows the tab.
    if (answered_ == 0 || ms - answered_ > kFreshMs) {
      wait_ = 0;
      if (!Open() || ms - away_ > kKeepMs) known_ = false;
    }
  }
  up_ = up;
  if (screen_ == Screen::kSure && ready_ && ms - readyAt_ > kSureLastsMs) Finish("TOO LATE. TRY AGAIN", "NOTHING WAS DONE", ms);
  if (act_ != 0 && ms - actAt_ > kAnswerMs) {
    act_ = 0;
    if (screen_ == Screen::kSure) Finish("NO CONNECTION", "NOTHING WAS DONE", ms);
    if (screen_ == Screen::kWait) Finish("NO ANSWER", "IT MAY HAVE WORKED: CHECK DISCORD", ms);
  }
  if (ask_ != 0 && ms - askAt_ > kAnswerMs) ask_ = 0, infoTrouble_ = true;
  if (list_ != 0 && ms - listAt_ > kAnswerMs) list_ = 0, trouble_ = true;
}

void Tab::Queue(const char* rpc, std::string body, std::uint64_t ms, std::uint32_t* number) {
  *number = ++numbers_;
  calls_.push_back({*number, rpc, std::move(body)});
  (number == &list_ ? listAt_ : number == &ask_ ? askAt_ : actAt_) = ms;
}

bool Tab::Take(Call* call, std::uint64_t ms) {
  // The tablet is away: only who is here is noted, for the list of who left.
  if (!up_ && moderator_ && list_ == 0 && ms - asked_ >= kShownMs) {
    asked_ = ms;
    Queue("moderator/lobby", "{}", ms, &list_);
  }
  if (up_ && list_ == 0) {
    const std::uint64_t every = Open() ? kOpenMs : wait_;
    if (wait_ == 0 || ms - asked_ >= every) {
      asked_ = ms;
      if (wait_ == 0) wait_ = kShownMs;
      Queue("moderator/lobby", Open() ? R"({"open":true})" : "{}", ms, &list_);
    }
  }
  if (calls_.empty()) return false;
  *call = std::move(calls_.front());
  calls_.erase(calls_.begin());
  return true;
}

void Tab::Answer(std::uint32_t number, const Reply& r, std::uint64_t ms) {
  if (number == 0) return;
  if (number == list_) {
    list_ = 0;
    Lobby lobby;
    if (!r.ok || !ParseLobby(r.body, &lobby)) {
      trouble_ = true;
      wait_ = r.status == 404 ? 600000 : 60000;  // an Atlas without the tab: hardly ever
      if (r.status == 404) known_ = false;
      return;
    }
    trouble_ = false;
    answered_ = ms;
    known_ = lobby.moderator;
    // Between two lobbies one is in none: that is not the end of it.
    moderator_ = known_ || (moderator_ && refused_ < 4);
    if (!known_) {
      // At first Atlas may not have us in the lobby yet.
      wait_ = refused_++ < 3 ? 10000 : 60000;
      Close();
      return;
    }
    refused_ = 0;
    wait_ = kShownMs;
    const bool muted = chosen_.mutedUntil != 0;
    Show(lobby);
    // MUTE became UNMUTE, or back: a press on its way was for the other one.
    if (screen_ == Screen::kPlayer && muted != (chosen_.mutedUntil != 0)) since_ = ms;
    return;
  }
  if (number == ask_) {
    ask_ = 0;
    infoHere_ = r.ok && ParseInfo(r.body, &info_) && info_.id == chosen_.id;
    infoTrouble_ = !infoHere_;
    return;
  }
  if (number != act_) return;
  act_ = 0;
  if (screen_ == Screen::kSure) {
    Prepared p;
    if (!r.ok) return Finish(Words(r), "NOTHING WAS DONE", ms);
    if (!ParsePrepared(r.body, &p) || !Same(p)) return Finish("THE SERVER ANSWERED SOMETHING ELSE", "NOTHING WAS DONE", ms);
    prepared_ = std::move(p);
    ready_ = true;
    readyAt_ = ms;
  } else if (screen_ == Screen::kWait) {
    const json j = json::parse(r.body, nullptr, false);
    if (r.ok && j.is_object() && Yes(j, "done")) {
      const char* const did = action_ == Action::kKick ? "WAS KICKED" : action_ == Action::kMute ? "IS MUTED" : action_ == Action::kUnmute ? "IS NOT MUTED ANY MORE" : action_ == Action::kRename ? "HAS A NEW NAME" : "IS SUSPENDED";
      std::string more = prepared_.duration.empty() ? "" : "FOR " + prepared_.duration;
      if (action_ == Action::kMute && Yes(j, "unsupported")) more = "THIS GAME SERVER CANNOT MUTE: FROM THE NEXT LOBBY";
      const std::string clip = action_ == Action::kSuspend ? Text(j, "clip") : "";
      if (action_ == Action::kSuspend && clip.empty()) more += ", NO CLIP";
      if (action_ == Action::kRename) more = prepared_.newName + ", FROM THE NEXT LOBBY";
      Finish(did, more, ms);
      clip_ = clip;
    } else if (r.status == 0) {
      Finish("NO ANSWER", "IT MAY HAVE WORKED: CHECK DISCORD", ms);
    } else {
      Finish(r.ok ? "THE SERVER COULD NOT DO IT" : Words(r), r.error == "failed" ? "CHECK DISCORD" : "NOTHING WAS DONE", ms);
    }
    asked_ = 0;  // the list, anew
  }
}

/// Atlas's words must be the question we asked.
bool Tab::Same(const Prepared& p) const {
  if (p.id != chosen_.id || p.name != chosen_.name || p.action != Key(action_)) return false;
  if (action_ == Action::kKick || action_ == Action::kUnmute) return true;
  if (action_ == Action::kRename) return !p.newName.empty();
  return (p.duration == duration_.label && !p.reason.empty());
}

/// Saved only when the replay site has it: the link in the notes is there before.
std::string Tab::ClipWords() const {
  const auto it = lobby_.clipStates.find(clip_);
  if (it != lobby_.clipStates.end() && it->second == "saved") return ", CLIP SAVED";
  if (it != lobby_.clipStates.end() && it->second == "failed") return ", CLIP NOT SENT";
  return ", SENDING CLIP: STAY IN ECHO";
}

void Tab::Finish(std::string says, std::string detail, std::uint64_t ms) {
  says_ = std::move(says);
  detail_ = std::move(detail);
  clip_.clear();
  act_ = 0;
  ready_ = false;
  Go(Screen::kDone, ms);
}

void Tab::Show(const Lobby& lobby) {
  const bool other = lobby.match != lobby_.match;
  std::vector<Player> was = std::move(Listed());
  lobby_ = lobby;
  const bool keep = loaded_ && !other && screen_ == Screen::kList;
  if (!keep || left_) Sort();
  if (keep) {
    // Everyone keeps the place.
    std::vector<Player>& all = Listed();
    std::vector<Player> now;
    for (Player& old : was) {
      const auto it = std::find_if(all.begin(), all.end(), [&](const Player& p) { return p.id == old.id; });
      if (it != all.end()) {
        now.push_back(*it);
      } else {
        old.gone = true;
        now.push_back(std::move(old));
      }
    }
    for (const Player& p : all)
      if (std::none_of(now.begin(), now.end(), [&](const Player& o) { return o.id == p.id; })) now.push_back(p);
    all = std::move(now);
  }
  loaded_ = true;
  if (screen_ != Screen::kClosed && screen_ != Screen::kList && !IsQuestion(screen_)) {
    chosen_.gone = true;
    for (const auto* list : {&lobby_.left, &lobby_.players})
      for (const Player& p : *list)
        if (p.id == chosen_.id && !other) chosen_ = p;
  }
  const unsigned last = Listed().empty() ? 0 : static_cast<unsigned>((Listed().size() - 1) / kCards);
  page_ = std::min(page_, last);
}

void Tab::Sort() {
  auto& all = lobby_.players;
  all.erase(std::remove_if(all.begin(), all.end(), [](const Player& p) { return p.gone; }), all.end());
  const auto rank = [](const Player& p) {
    const int team = TeamOf(p.team);
    return std::pair(p.self ? 9 : team == 0 ? 3 : team, Upper(p.name));
  };
  std::stable_sort(all.begin(), all.end(), [&](const Player& a, const Player& b) { return rank(a) < rank(b); });
  auto& left = lobby_.left;
  left.erase(std::remove_if(left.begin(), left.end(), [](const Player& p) { return p.gone; }), left.end());
  std::stable_sort(left.begin(), left.end(), [](const Player& a, const Player& b) { return a.seenAt > b.seenAt; });
}

/// The tab is opened: who is here, anew.
void Tab::List(std::uint64_t ms) {
  loaded_ = left_ = false, page_ = 0, asked_ = 0;
  Go(Screen::kList, ms);
}

bool Tab::Can(Action a, std::int64_t utc) const {
  if (chosen_.self || chosen_.gone) return false;
  if (a == Action::kKick && chosen_.seenAt != 0) return false;
  if (a == Action::kMute) return chosen_.mutedUntil == 0 && !lobby_.muteDurations.empty();
  if (a == Action::kUnmute) return chosen_.mutedUntil != 0;
  if (a == Action::kSuspend) return chosen_.suspendedUntil <= utc && !lobby_.reasons.empty() && !lobby_.durations.empty();
  return true;
}

void Tab::StockTab() {
  if (!up_) return;
  if (screen_ == Screen::kDone) screen_ = Screen::kClosed;
  Close();
}

void Tab::Press(Button what, unsigned index, std::uint64_t ms) {
  if (!up_ || !known_) return;
  if (what == Button::kTab) {
    if (!TabShown() || IsQuestion(screen_)) return;
    if (screen_ != Screen::kClosed) return Close();
    return List(ms);
  }
  if (screen_ == Screen::kClosed || ms - since_ < kGuardMs) return;
  switch (screen_) {
    case Screen::kList: {
      const std::size_t at = std::size_t{page_} * kCards + index;
      const std::vector<Player>& all = Listed();
      if (what == Button::kCard && loaded_ && index < kCards && at < all.size() && !all[at].gone) {
        chosen_ = all[at];
        Go(Screen::kPlayer, ms);
      } else if (what == Button::kPrevious && page_ > 0) {
        --page_, since_ = ms;
      } else if (what == Button::kNext && (std::size_t{page_} + 1) * kCards < all.size()) {
        ++page_, since_ = ms;
      } else if (what == Button::kStreamer) {
        streamer_ = !streamer_, since_ = ms;
      } else if (what == Button::kLeft && loaded_) {
        left_ = !left_, page_ = 0, since_ = ms;
        Sort();
      }
      return;
    }
    case Screen::kPlayer:
      if (what == Button::kBack) return Sort(), Go(Screen::kList, ms);
      if (what == Button::kInfo) {
        if (streamer_ || chosen_.gone) return;
        infoHere_ = infoTrouble_ = false;
        Queue("moderator/info", json{{"match_id", lobby_.match}, {"user_id", chosen_.id}}.dump(), ms, &ask_);
        return Go(Screen::kInfo, ms);
      }
      // Whether it can be done now is Atlas's to say; the page does not offer what is known not to.
      if (what != Button::kAction || index >= kActions || !Can(Deed(index), 0)) return;
      action_ = Deed(index);
      reason_ = {}, duration_ = {}, reporter_.clear();
      return Go(action_ == Action::kSuspend ? Screen::kReason : action_ == Action::kMute ? Screen::kDuration : Screen::kAsk, ms);
    case Screen::kInfo:
      if (what == Button::kBack) ask_ = 0, Go(Screen::kPlayer, ms);
      return;
    case Screen::kReason:
      if (what == Button::kBack) return Go(Screen::kPlayer, ms);
      if (what != Button::kChoice || index >= lobby_.reasons.size()) return;
      reason_ = lobby_.reasons[index];
      return Go(Screen::kDuration, ms);
    case Screen::kDuration:
      if (what == Button::kBack) return Go(action_ == Action::kSuspend ? Screen::kReason : Screen::kPlayer, ms);
      if (what != Button::kChoice || index >= Durations().size()) return;
      duration_ = Durations()[index];
      if (action_ != Action::kSuspend || !lobby_.clips) return Go(Screen::kAsk, ms);
      Reporters();
      return Go(Screen::kReporter, ms);
    case Screen::kReporter:
      if (what == Button::kBack) return Go(Screen::kDuration, ms);
      if (what != Button::kChoice || index >= reporters_.size()) return;
      reporter_ = reporters_[index].key;
      return Go(Screen::kAsk, ms);
    case Screen::kAsk: {
      if (what == Button::kNo) return Go(Screen::kPlayer, ms);
      if (what != Button::kYes) return;
      json body{{"match_id", lobby_.match}, {"user_id", chosen_.id}, {"action", Key(action_)}};
      if (action_ == Action::kSuspend) body["reason"] = reason_.key;
      if (!duration_.key.empty()) body["duration"] = duration_.key;
      if (!reporter_.empty()) body["reporter"] = reporter_;
      ready_ = false;
      prepared_ = {};
      Queue("moderator/prepare", body.dump(), ms, &act_);
      return Go(Screen::kSure, ms);
    }
    case Screen::kSure: {
      if (what == Button::kNo) {
        act_ = 0, ready_ = false, prepared_ = {};
        return Go(Screen::kPlayer, ms);
      }
      if (what != Button::kYes || !ready_ || ms - since_ < kSureMs || ms - readyAt_ < kGuardMs) return;
      const json body{{"token", prepared_.token}, {"user_id", prepared_.id}, {"action", prepared_.action}};
      Queue("moderator/confirm", body.dump(), ms, &act_);
      ready_ = false;
      return Go(Screen::kWait, ms);
    }
    case Screen::kDone:
      if (what != Button::kYes) return;
      Sort();
      return Go(Screen::kList, ms);
    default: return;
  }
}

/// Who can have reported: the moderator, or who is or was here. They stay as they are while one is picked.
void Tab::Reporters() {
  reporters_.clear();
  for (const Player& p : lobby_.players)
    if (p.self && !p.name.empty()) reporters_.push_back({p.name, "I SAW IT"});
  for (const auto* all : {&lobby_.players, &lobby_.left})
    for (const Player& p : *all)
      if (!p.self && p.id != chosen_.id && !p.name.empty() && reporters_.size() + 1 < kChoices) reporters_.push_back({p.name, p.name});
  reporters_.push_back({"", "SOMEONE ELSE"});
}

View Tab::Look(std::uint64_t ms, std::int64_t utc) const {
  View v;
  v.tab = TabShown();
  v.screen = Shown();
  v.lit = v.tab && v.screen != Screen::kClosed;
  v.streamer = streamer_;
  v.action = action_;
  if (v.screen == Screen::kClosed) return v;
  const char* const kHidden = "HIDDEN";
  switch (v.screen) {
    case Screen::kList: {
      v.title = left_ ? "MOD - WHO LEFT" : loaded_ && !lobby_.guild.empty() ? "MOD - " + Upper(lobby_.guild) : "MOD";
      v.left = left_;
      const std::vector<Player>& all = left_ ? lobby_.left : lobby_.players;
      const auto left = std::count_if(lobby_.left.begin(), lobby_.left.end(), [](const Player& p) { return !p.gone; });
      v.leftText = loaded_ && left > 0 ? "WHO LEFT (" + std::to_string(left) + ")" : "WHO LEFT";
      const std::size_t n = loaded_ ? all.size() : 0, from = std::size_t{page_} * kCards;
      for (std::size_t i = from; i < n && i < from + kCards; ++i) {
        const Player& p = all[i];
        View::Card c;
        c.name = p.name, c.team = TeamOf(p.team), c.staff = p.staff, c.gone = p.gone;
        c.muted = !streamer_ && p.mutedUntil > utc;
        if (p.gone) c.line = left_ ? "NOT IN THIS LIST ANY MORE" : "LEFT";
        else if (p.self) c.line = "YOU";
        else if (streamer_) c.line = "";
        else if (p.noHistory) c.line = lobby_.historyComing ? "LOADING HISTORY..." : "HISTORY NOT AVAILABLE";
        else if (p.suspensions > 0) c.line = Count(p.suspensions, "SUSPENSION") + (p.kicks > 0 ? ", " + Count(p.kicks, "KICK") : ""), c.warn = true;
        else if (p.kicks > 0) c.line = Count(p.kicks, "KICK"), c.warn = true;
        else c.line = "NO HISTORY";
        if (left_ && !p.gone) c.line = Ago(utc - p.seenAt) + (streamer_ || (!c.warn && !p.noHistory) ? "" : ", " + (c.warn ? c.line : std::string("NO HISTORY YET")));
        if (p.staff && !p.gone && !p.self) c.line = c.warn ? "STAFF, " + c.line : "STAFF";
        v.cards.push_back(std::move(c));
      }
      v.previous = page_ > 0;
      v.next = from + kCards < n;
      if (n > kCards) v.pages = std::to_string(page_ + 1) + " / " + std::to_string((n - 1) / kCards + 1);
      if (trouble_) (v.cards.empty() ? v.status : v.hint) = "NO CONNECTION";
      else if (!loaded_) v.status = "LOADING...";
      else if (v.cards.empty() && left_) v.status = "NOBODY LEFT IN THE LAST HOUR";
      else if (v.cards.empty() && lobby_.closed) v.status = "NOT IN PRIVATE MATCHES";
      else if (std::any_of(lobby_.clipStates.begin(), lobby_.clipStates.end(), [](const auto& c) { return c.second == "failed"; })) v.hint = "A CLIP WAS NOT SENT: ITS LINK IS EMPTY";
      else if (streamer_) v.hint = "HISTORY AND DISCORD NAMES ARE HIDDEN";
      return v;
    }
    case Screen::kPlayer: {
      v.title = chosen_.name;
      const Player& p = chosen_;
      const auto fact = [&](const char* what, std::string is) { v.facts.push_back({what, streamer_ ? kHidden : std::move(is)}); };
      v.facts.push_back({"TEAM", p.seenAt != 0 ? "LEFT THE LOBBY" : TeamOf(p.team) == 1 ? "BLUE" : TeamOf(p.team) == 2 ? "ORANGE" : "NONE"});
      fact("DISCORD", p.discord.empty() ? "?" : Plain(p.discord, 18));
      fact("LAST 30 DAYS", p.noHistory ? "?" : Recent(p));
      fact("SUSPENSIONS", p.noHistory ? "?" : std::to_string(p.suspensions));
      fact("KICKS", p.noHistory ? "?" : std::to_string(p.kicks));
      fact("LAST", p.noHistory ? "?" : p.lastAt > 0 ? Span(utc - p.lastAt) + " AGO" : "NEVER");
      fact("MUTED", p.mutedUntil > utc ? Span(p.mutedUntil - utc) + " LEFT" : "NO");
      v.note = p.gone ? "THIS PLAYER LEFT" : p.self ? "THIS IS YOU" : streamer_ ? "" : p.lastReason;
      if (!v.note.empty()) v.noteTitle = v.note == p.lastReason ? "LAST REASON" : "NOTE";
      v.deeds = {{"KICK", p.seenAt != 0 ? "NOT IN THE LOBBY ANY MORE" : "OUT OF THIS LOBBY", Can(Action::kKick, utc)},
                 p.mutedUntil != 0 ? View::Deed{"UNMUTE", "EVERYONE HEARS THEM AGAIN", Can(Action::kUnmute, utc)} : View::Deed{"SERVER MUTE", "NOBODY HEARS THEM: PICK A TIME", Can(Action::kMute, utc)},
                 {"SUSPEND", p.suspendedUntil > utc ? "ALREADY SUSPENDED" : "PICK A REASON AND A TIME", Can(Action::kSuspend, utc)},
                 {"CHANGE NAME", "TO CHANGENAME AND NUMBERS", Can(Action::kRename, utc)}};
      v.info = !streamer_ && !p.gone;
      return v;
    }
    case Screen::kInfo: {
      v.title = "INFO " + chosen_.name;
      if (!infoHere_) {
        v.status = infoTrouble_ ? "NO INFO. TRY AGAIN" : "LOADING...";
        return v;
      }
      const auto won = [](const Info::Games& g) {
        if (g.level < 0) return std::string("?");
        const int all = g.wins + g.losses;
        return std::to_string(g.wins) + " OF " + std::to_string(all) + (all > 0 ? " (" + std::to_string(g.wins * 100LL / all) + "%)" : "");
      };
      const auto level = [](const Info::Games& g) { return g.level < 0 ? std::string("?") : std::to_string(g.level); };
      v.facts = {{"ARENA LEVEL", level(info_.arena)}, {"ARENA WINS", won(info_.arena)}, {"COMBAT LEVEL", level(info_.combat)}, {"COMBAT WINS", won(info_.combat)}};
      if (info_.earlyQuits >= 0) v.facts.push_back({"EARLY QUITS", std::to_string(info_.earlyQuits) + (info_.earlyQuitGames > 0 ? " OF " + std::to_string(info_.earlyQuitGames) + " MATCHES" : "")});
      for (std::size_t i = 0; i < info_.names.size(); ++i) v.note += (i == 0 ? "" : ", ") + info_.names[i];
      if (v.note.empty() && info_.namesKnown) v.note = "NONE";
      if (!v.note.empty()) v.noteTitle = "EARLIER NAMES";
      v.note = Plain(v.note, 60);
      for (const Info::Record& r : info_.records) {
        const std::string ago = utc > r.at ? Span(utc - r.at) + " AGO" : "NOW";
        v.records.push_back({(r.kick ? std::string("KICK") : Span(r.seconds)) + ", " + ago, r.reason, !r.kick});
      }
      if (v.records.empty()) v.status = info_.recordsKnown ? "NO KICKS OR SUSPENSIONS" : lobby_.historyComing ? "LOADING. GO BACK AND TRY AGAIN" : "RECORD NOT AVAILABLE";
      return v;
    }
    case Screen::kReason:
    case Screen::kDuration:
      v.title = (v.screen == Screen::kReason ? "WHY? " : "HOW LONG? ") + chosen_.name;
      for (const Choice& c : v.screen == Screen::kReason ? lobby_.reasons : Durations()) v.choices.push_back(c.label);
      return v;
    case Screen::kReporter:
      v.title = "WHO REPORTED? " + chosen_.name;
      for (const Choice& c : reporters_) v.choices.push_back(c.label);
      return v;
    default: break;
  }
  v.who = chosen_.name;
  switch (v.screen) {
    case Screen::kAsk:
      v.ask = "KICK FROM THE LOBBY?";
      if (action_ == Action::kSuspend) v.ask = "SUSPEND FOR " + duration_.label + "?", v.detail = reason_.label;
      if (action_ == Action::kMute) v.ask = "MUTE FOR " + duration_.label + "?", v.detail = "NOBODY WILL HEAR THEM";
      if (action_ == Action::kUnmute) v.ask = "UNMUTE?", v.detail = "EVERYONE WILL HEAR THEM AGAIN";
      if (action_ == Action::kRename) v.ask = "CHANGE THE NAME?", v.detail = "THEY CAN PICK A NEW ONE IN DISCORD";
      v.foot = chosen_.staff ? "STEP 1 OF 2: STAFF" : "STEP 1 OF 2";
      v.no = v.yes = true;
      return v;
    case Screen::kSure:
      v.no = true;
      v.foot = chosen_.staff ? "STEP 2 OF 2: STAFF" : "STEP 2 OF 2";
      if (!ready_) {
        v.ask = "ASKING THE SERVER...";
        return v;
      }
      v.who = prepared_.name;
      v.ask = action_ == Action::kUnmute ? "REALLY UNMUTE?" : "REALLY KICK?";
      if (action_ == Action::kSuspend) v.ask = "REALLY SUSPEND FOR " + prepared_.duration + "?";
      if (action_ == Action::kMute) v.ask = "REALLY MUTE FOR " + prepared_.duration + "?";
      if (action_ == Action::kRename) v.ask = "REALLY CHANGE THE NAME?";
      v.detail = action_ == Action::kRename ? "TO " + prepared_.newName : action_ == Action::kUnmute ? "EVERYONE WILL HEAR THEM AGAIN" : action_ == Action::kKick ? "" : prepared_.reason;
      v.yes = ms - since_ >= kSureMs && ms - readyAt_ >= kGuardMs;
      return v;
    case Screen::kWait: v.ask = "PLEASE WAIT..."; return v;
    default:
      v.ask = says_, v.detail = clip_.empty() ? detail_ : detail_ + ClipWords();
      v.yes = true;
      return v;
  }
}

}  // namespace evr_moderator
