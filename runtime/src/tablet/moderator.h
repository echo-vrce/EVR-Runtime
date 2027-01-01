// tablet/moderator.h: the tablet's MOD tab, for moderators only: who is in the lobby, and KICK, SERVER MUTE, SUSPEND, CHANGE NAME.
// Pure logic, PC and Quest. The look is moderator_page.h, the game's side moderator_panel.h.
//
// Atlas decides who sees the tab and who may do what (moderator_site.h asks it); what is here only keeps a finger from
// doing something it did not mean:
//   - An action is asked for twice. The first question is ours; the second comes after a fresh look at who is
//     there and what the player may do, and is only shown when it is what was asked for. Its YES comes after kSureMs.
//   - A press right after a change of the page (kGuardMs) is for what was there before: it does nothing.
//   - A player keeps the place in the list while the list is up, also when gone.
//   - Who left the lobby is in a list of their own for an hour: no kick, all else. While the tablet is away the lobby is
//     looked at every kShownMs for it.
//   - Whoever was pressed stays the one, by account, whatever happens to the list.
//   - Closing the tablet, another tab or a question of the game drops every question that is not sent yet.
// The tablet goes dark as soon as one looks past it: the page is still there, as it was, for kKeepMs.
// Streamer mode: no history and no Discord name is shown. The tab stays on the tablet: hidden, nobody found it again.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace evr_moderator {

inline constexpr unsigned kCards = 8, kChoices = 10, kActions = 4, kFacts = 7, kRecords = 5;

struct Player {
  std::string id, name, discord, team, lastReason;
  std::int64_t lastAt = 0, suspendedUntil = 0, mutedUntil = 0;  // unix seconds, 0: none
  int kicks = 0, suspensions = 0;
  int recentKicks = 0, recentSuspensions = 0;  // of the last 30 days
  bool self = false, staff = false, noHistory = false;
  bool gone = false;  // not in the list any more, but it is still up
  std::int64_t seenAt = 0;  // left the lobby: when last seen in it; 0: is here
};
struct Choice {
  std::string key, label;
};
struct Lobby {
  bool moderator = false;
  bool closed = false;         // a private match: Atlas does not say who is in it
  bool historyComing = false;
  bool clips = false;          // a suspension takes its clip to the replay site, which also shows who reported
  std::map<std::string, std::string> clipStates;  // by clip: "sending", "saved", "failed"
  std::string match, guild;
  std::vector<Player> players;
  std::vector<Player> left;    // who left in the last hour, the latest first
  std::vector<Choice> reasons, durations, muteDurations;
};
/// moderator/lobby's answer. False: not one.
bool ParseLobby(std::string_view json, Lobby* out);

enum class Action { kKick, kMute, kSuspend, kRename, kUnmute };  // kUnmute: the mute's button, on who is muted

/// moderator/prepare's answer: what Atlas will do.
struct Prepared {
  std::string token, id, name, action, reason, duration, newName;
};
bool ParsePrepared(std::string_view json, Prepared* out);

/// moderator/info's answer, for the INFO page. -1 and `false`: Atlas could not read it.
struct Info {
  struct Games {
    int level = -1, wins = 0, losses = 0;
  };
  struct Record {
    bool kick = false;
    std::string reason;
    std::int64_t at = 0, seconds = 0;
  };
  std::string id;
  Games arena, combat;
  int earlyQuits = -1, earlyQuitGames = 0;  // -1: not known
  bool namesKnown = false, recordsKnown = false;
  std::vector<std::string> names;
  std::vector<Record> records;
};
bool ParseInfo(std::string_view json, Info* out);

/// A call to Atlas. The answer comes back with its number.
struct Call {
  std::uint32_t number = 0;
  std::string rpc, json;
};
struct Reply {
  bool ok = false;
  long status = 0;
  std::string error, body;
};

enum class Screen { kClosed, kList, kPlayer, kInfo, kReason, kDuration, kReporter, kAsk, kSure, kWait, kDone };
inline bool IsQuestion(Screen s) { return s >= Screen::kAsk; }

enum class Button { kTab, kCard, kPrevious, kNext, kStreamer, kLeft, kBack, kAction, kInfo, kChoice, kNo, kYes };

/// All that is on the page, in words. Empty text: the part is not there.
struct View {
  bool tab = false, lit = false;
  Screen screen = Screen::kClosed;
  std::string title;
  struct Card {
    std::string name, line;
    bool warn = false, muted = false, staff = false, gone = false;
    int team = 0;  // 0 none, 1 blue, 2 orange
  };
  std::vector<Card> cards;         // kList, kCards at most
  std::string pages, hint;         // kList: "1 / 2", and a line below
  std::string leftText;            // kList: the button of who left
  std::string status;              // kList, kInfo: what is there instead
  bool previous = false, next = false, streamer = false, left = false;  // left: the list is of who left
  std::vector<std::array<std::string, 2>> facts;  // kPlayer, kInfo
  bool info = false;                              // kPlayer: INFO can be pressed
  struct Record {
    std::string what, reason;
    bool warn = false;
  };
  std::vector<Record> records;                    // kInfo: kicks and suspensions, the latest first
  std::string noteTitle;
  std::string note;                               // kPlayer: the last reason, or why nothing can be done; kInfo: earlier names
  struct Deed {
    std::string label, line;
    bool can = false;
  };
  std::vector<Deed> deeds;           // kPlayer, by Action
  std::vector<std::string> choices;  // kReason, kDuration, kReporter
  Action action = Action::kKick;     // the questions: the picture
  std::string who, ask, detail, foot;
  bool no = false, yes = false;
};

class Tab {
 public:
  static constexpr std::uint64_t kGuardMs = 400, kSureMs = 1500, kSureLastsMs = 45000, kAnswerMs = 30000;
  static constexpr std::uint64_t kOpenMs = 5000, kShownMs = 30000, kFreshMs = 10000, kKeepMs = 60000;

  /// Another lobby: nothing that was known holds.
  void Reset();
  /// Each frame that the tablet's page is there. `up`: its tabs can be pressed; they cannot while the tablet is away or
  /// the game asks something of its own.
  void Step(bool up, std::uint64_t ms);
  void Press(Button what, unsigned index, std::uint64_t ms);
  /// One of the game's own tabs goes down: our page makes room.
  void StockTab();
  /// A call that is due: true once for each.
  bool Take(Call* call, std::uint64_t ms);
  void Answer(std::uint32_t number, const Reply& reply, std::uint64_t ms);

  bool TabShown() const { return up_ && known_; }
  /// The last answers said so: also while the tab waits for a fresh one.
  bool Moderator() const { return moderator_; }
  bool Open() const { return screen_ != Screen::kClosed; }
  Screen Now() const { return screen_; }
  Screen Shown() const { return up_ && known_ ? screen_ : Screen::kClosed; }
  View Look(std::uint64_t ms, std::int64_t utc) const;

  bool Streamer() const { return streamer_; }
  void SetStreamer(bool on) { streamer_ = on; }

 private:
  void Go(Screen s, std::uint64_t ms);
  void Close();
  void Drop();
  void Queue(const char* rpc, std::string json, std::uint64_t ms, std::uint32_t* number);
  void Show(const Lobby& lobby);
  void Sort();
  std::vector<Player>& Listed() { return left_ ? lobby_.left : lobby_.players; }
  void List(std::uint64_t ms);
  void Reporters();
  void Finish(std::string says, std::string detail, std::uint64_t ms);
  const std::vector<Choice>& Durations() const { return action_ == Action::kMute ? lobby_.muteDurations : lobby_.durations; }
  Action Deed(unsigned index) const { return index == 1 && chosen_.mutedUntil != 0 ? Action::kUnmute : static_cast<Action>(index); }
  bool Can(Action a, std::int64_t utc) const;
  bool Same(const Prepared& p) const;
  std::string ClipWords() const;

  bool up_ = false, known_ = false, streamer_ = false;
  Screen screen_ = Screen::kClosed;
  std::uint64_t since_ = 0;                // the screen's start
  std::uint64_t away_ = 0;                 // when the tablet went
  Lobby lobby_;
  bool loaded_ = false;                    // the list has come since the tab was opened
  bool trouble_ = false;                   // the last list did not come
  unsigned page_ = 0;
  bool left_ = false;                      // the list is of who left
  bool moderator_ = false;                 // was one a moment ago, in this lobby or the last
  Player chosen_;
  Action action_ = Action::kKick;
  Choice reason_, duration_;
  std::vector<Choice> reporters_;          // kReporter: the key is what is sent
  std::string reporter_;
  Info info_;
  bool infoHere_ = false, infoTrouble_ = false;
  Prepared prepared_;
  bool ready_ = false;                     // Atlas has said what it will do
  std::uint64_t readyAt_ = 0;
  std::string says_, detail_;              // kDone
  std::string clip_;                       // kDone: the clip that is being sent

  std::vector<Call> calls_;
  std::uint32_t numbers_ = 0, list_ = 0, act_ = 0, ask_ = 0;  // the calls whose answer is awaited, 0: none
  std::uint64_t listAt_ = 0, actAt_ = 0, askAt_ = 0, asked_ = 0, answered_ = 0, wait_ = 0;
  unsigned refused_ = 0;                   // lists in a row that said "not a moderator"
};

/// What the game's font can draw, at most `most` letters.
std::string Plain(std::string_view text, std::size_t most);
/// "25 MINUTES", "3 DAYS", "2 YEARS": rounded down, at least a minute.
std::string Span(std::int64_t seconds);

}  // namespace evr_moderator
