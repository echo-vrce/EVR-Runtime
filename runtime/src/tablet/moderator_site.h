// tablet/moderator_site.h: where the MOD tab's answers come from. The tab (moderator.h) asks four questions,
// moderator/lobby, moderator/info, moderator/prepare and moderator/confirm; they are answered here out of the calls the
// echovrce website makes, with the player's own login. Atlas needs nothing new:
//   security/manifest     the player's roles in the lobby's guild: who sees the tab
//   mute/match, match     which match the player is in, who is there, who is muted
//   enforcement/journals  the guild's kicks and suspensions
//   player/statistics, earlyquit/view
//   enforcement/kick, enforcement/mute, enforcement/mutes
//   guild/player/rename   a bad name becomes ChangeName and random digits; the player can pick another in Discord
// and on the replay site (kReplaySite, a server of its own): clip/new and clip/<id>, the last two minutes for a suspension
// (clip.h). It asks the website's server who the moderator is; its page shows a replay to signed-in moderators only.
// On the EchoVRCE server they go through the website's server (/api/v3/game-moderator, in echovrce-web), which lets only
// these through and checks the role and the 5 hours of who has the enforcer role alone. Atlas checks the role again.
// Pure logic, PC and Quest.
#pragma once

#include <cstddef>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "tablet/moderator.h"

namespace evr_moderator {

class Site {
 public:
  struct Io {
    /// One of Atlas's calls; an answer of more than `most` bytes is a failure.
    std::function<Reply(const std::string& id, const std::string& json, std::size_t most)> call;
    std::function<std::string()> token;  // the player's, "" when there is none
    std::function<std::uint64_t()> ms;
    std::function<std::int64_t()> utc;
    /// The last two minutes with this player's voice alone, "" when there is nothing or nowhere to send it. May be null.
    std::function<std::string(const std::string& name, const std::string& about)> cut = nullptr;
    /// The replay site's address, "" when there is none for this server: then there are no clips.
    std::function<std::string()> replays = nullptr;
    /// Waits between two tries to send a clip. Null: sleeps.
    std::function<void(std::uint64_t ms)> wait = nullptr;
  };
  explicit Site(Io io) : io_(std::move(io)) {}

  /// Answers one call of the tab. Worker threads only: it waits for Atlas.
  Reply Ask(const Call& call);
  /// After an answer was handed on: sends the clip of a suspension, gets the guild's history if the open tab lacks it. It
  /// can take seconds.
  void Follow();

 private:
  struct Record {
    std::string reason;
    std::int64_t at = 0, until = 0;
  };
  struct Role {
    bool moderator = false, senior = false, op = false;
  };
  struct Clip {
    std::string id, file;
  };
  struct Sent {  // a clip whose link is in the notes, and what became of it
    std::string id, state;  // "sending", "saved", "failed"
    std::uint64_t at = 0;
  };
  struct Seen {  // who was in a lobby with the player: still can be muted and suspended after leaving it
    std::string guild, name, discord;
    std::int64_t at = 0, mutedUntil = 0;
  };
  struct Here {  // the player's match
    std::string self, match, guild, body;  // body: the match's label
    std::map<std::string, std::int64_t> muted;
  };
  struct Pending {
    std::string token, match, guild, id, action, reason, length, name, newName, discord, place, reporter, lengthLabel;
    bool longOne = false;
    std::uint64_t until = 0;
  };

  Reply Lobby(bool open);
  Reply Info(const std::string& match, const std::string& id);
  Reply Prepare(const std::string& json);
  Reply Confirm(const std::string& json);
  /// Each false: `*bad` is the answer to give.
  bool Where(Here* here, Reply* bad);
  bool RoleIn(const std::string& self, const std::string& guild, bool fresh, Role* role, Reply* bad);
  bool Nowhere(const std::string& self, bool* nowhere, Reply* bad);
  bool History(const std::string& guild, const std::string& id, std::vector<Record>* out);
  bool Fetch(const std::string& guild);
  std::string Replays() const { return io_.cut != nullptr && io_.replays != nullptr ? io_.replays() : ""; }
  /// The clip for this suspension, with the id the replay site gave it; no id when there is none.
  Clip Cut(const Pending& p);

  /// True when the replay site has it. It can take kSendMs.
  bool Send(const Clip& clip);
  void Became(const std::string& id, const char* state);

  /// Who is here now is noted; the others of the last hour come back, the latest first.
  std::vector<std::pair<std::string, Seen>> WhoLeft(const Here& here);

  Io io_;
  std::mutex mutex_;  // all below; never held during a call
  std::string roleKey_, nowhereFor_;
  Role role_;
  std::uint64_t roleAt_ = 0, nowhereAt_ = 0;
  std::string historyOf_, wanted_;
  std::map<std::string, std::vector<Record>> history_;
  std::uint64_t historyAt_ = 0, failedAt_ = 0;
  bool fetching_ = false;
  Pending pending_;
  std::vector<Clip> clips_;  // to be sent
  std::vector<Sent> sent_;
  std::string seenBy_;                 // the account that has seen them
  std::map<std::string, Seen> seen_;   // by user id
  std::uint32_t tokens_ = 0;
};

/// One of Atlas's calls (moderator_call.cpp). Worker threads only. Status 0: no answer.
Reply CallAtlas(const std::string& id, const std::string& json, std::size_t most);
/// Site::Io::cut from the game's recorder, and Site::Io::replays: only for the EchoVRCE server.
/// What `ask` answers, or status 0 when that takes longer: `ask` then ends by itself, and nobody reads it.
Reply Within(std::chrono::milliseconds most, std::function<Reply()> ask);
std::string CutClip(const std::string& name, const std::string& about);
std::string ReplaySite();
/// Where the clips go, without a slash at the end. Empty: nowhere, and SUSPEND works without them.
inline constexpr const char* kReplaySite = "https://echomodreplays.up.railway.app";

/// Where a call goes. The game's entrance of the EchoVRCE server has no moderator calls, so there the website's server
/// passes them on. Any other server is asked itself: its token never goes to echovrce.com.
std::string AddressOf(const std::string& serviceBase, const std::string& id);
bool ThroughTheWebsite(const std::string& serviceBase);
/// ChangeName and eight random digits, never the same twice.
std::string NewName();
/// A gateway's "nobody answered me": what was asked may have been done.
constexpr bool Unanswered(long status) { return status == 502 || status == 504 || (status >= 520 && status <= 524); }

/// The account id in a session token, "" when there is none.
std::string AccountOf(const std::string& token);
/// Seconds since 1970 of "2026-12-30T07:01:02.5+01:00"; 0 when it is none, or the zero time.
std::int64_t ParseTime(const std::string& text);

}  // namespace evr_moderator
