// party/friend_requests.h: friend requests in the game's own party invite popup (PC and Quest).
//
// The tablet's add friend button hands our Social object an account number (OpenFriendRequestUI). We send Atlas the game's
// own friend invite message for it. The other player's runtime reads the requests waiting for them (GET /v2/friend, state
// 2) and shows each as an entry of the game's party invite list: the popup's title is the sender's name, its question
// "ACCEPT FRIEND?" in place of "JOIN PARTY?", and YES / NO accept or remove the request.
//
// A party request uses the same popup: a friend in the menu asks to join us while we are in a lobby or match
// (party_request.h). Its question is "PARTY REQUEST?", and it goes before the friend requests, as someone is waiting.
//
// The game's scripts know one list and answer its entries by index, so it never holds both kinds: it is either the party
// invites, untouched, or one friend request, and it is empty for a moment in between so that the old popup goes away. An
// answer can then not reach the wrong entry. A party invite waits at most kPartyWaitMs behind a request nobody answers.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "evr/symbol.h"
#include "party/ask_limit.h"

namespace evr_party {

namespace sym {
inline constexpr std::uint64_t kFriendInvite = 0x7f0d7a28de3c6f70ULL;         // SNSFriendInviteRequest: account number
inline constexpr std::uint64_t kFriendInviteSuccess = 0x7f0c6a3ac83c6f77ULL;
inline constexpr std::uint64_t kFriendInviteFailure = 0x7f197e30c72c6e61ULL;  // header, id, code
inline constexpr std::uint64_t kFriendInviteNotify = 0xca09b0b36bd981b7ULL;   // someone sent us a request
inline constexpr std::uint64_t kFriendAcceptSuccess = 0x1bbda7fa06af4627ULL;  // they had asked us already: now friends
inline constexpr std::uint64_t kFriendAcceptNotify = 0xc237c84c31d3ae05ULL;   // they said yes
/// Atlas's own (no game message): a friend asks to join us; the requests are read with party/requests.
inline constexpr std::uint64_t kPartyRequestNotify = evr::Symbol64("SNSPartyRequestNotify");
}  // namespace sym

/// What a friend message from Atlas means for us. The game still gets every one of them.
enum class FriendNews { kNone, kSent, kRefused, kReceived, kNowFriends };
inline FriendNews FriendNewsOf(std::uint64_t symbol) {
  switch (symbol) {
    case sym::kFriendInviteSuccess: return FriendNews::kSent;
    case sym::kFriendInviteFailure: return FriendNews::kRefused;
    case sym::kFriendInviteNotify: return FriendNews::kReceived;
    case sym::kFriendAcceptSuccess:
    case sym::kFriendAcceptNotify: return FriendNews::kNowFriends;
    default: return FriendNews::kNone;
  }
}
/// Why Atlas refused a request (SNSFriendInviteFailure's code after the header and the id).
inline const char* FriendRefusal(const void* data, std::size_t size) {
  const int code = data != nullptr && size >= 17 ? static_cast<const std::uint8_t*>(data)[16] : -1;
  switch (code) {
    case 0: return "refused";
    case 1: return "player not found";
    case 2: return "that is us";
    case 3: return "already friends";
    case 4: return "already asked, no answer yet";
    case 5: return "friend list full";
    default: return "unknown reason";
  }
}

enum class Ask : std::uint8_t { kNone, kFriend, kParty };

struct FriendRequest {
  std::string userId;  // Nakama user id
  std::string name;
  Ask kind = Ask::kFriend;
  std::string stamp;   // a party request's: asking again later is a new request
  std::string Key() const { return (kind == Ask::kParty ? "p:" : "f:") + userId + ":" + stamp; }
};
struct FriendAnswer {
  std::string userId;
  bool accept = false;
  Ask kind = Ask::kFriend;
  std::string key;
};

/// Where a popup can be seen. The tablet forgets its open questions when a level loads, so one raised on the loading
/// screen is lost while the game still counts it: the tablet shows it only with its next question (seen 2026-12-23).
class PopupPlace {
 public:
  static constexpr int kUnknown = -1000;           // the game's state cannot be read: popups go out as they come
  static constexpr int kMenu = 3, kInGame = 9;     // CR15NetGame::EState, first word of the net game, same on PC and Quest
  static constexpr std::uint64_t kSettleMs = 3000;  // the level and its tablet are up this long

  /// Once per frame. True: popups may be raised now.
  bool Tick(int state, std::uint64_t nowMs) {
    left_ = false;
    if (state != state_) {
      left_ = Seen(state_) && state_ != kUnknown;
      state_ = state;
      since_ = nowMs;
    }
    return state == kUnknown || (Seen(state) && nowMs - since_ >= kSettleMs);
  }
  /// This frame the player left such a place: whatever was open there is gone and has to be raised again.
  bool Left() const { return left_; }

 private:
  static bool Seen(int state) { return state == kUnknown || state == kMenu || state == kInGame; }
  int state_ = kUnknown;
  std::uint64_t since_ = 0;
  bool left_ = false;
};

/// Runs under the caller's lock.
class FriendRequests {
 public:
  static constexpr std::uint64_t kGapMs = 3000;         // the list is empty this long when it changes kind
  static constexpr std::uint64_t kArmMs = 500;          // the popup's text is swapped this long before it opens
  static constexpr std::uint64_t kPartyWaitMs = 15000;  // a party invite waits this long for the answer
  static constexpr std::size_t kOldShown = 3;           // requests from before this start that still get a popup
  static constexpr int kTries = 2;                      // popups for one request whose answer did not reach Atlas

  /// The requests of one kind waiting for us, as Atlas lists them now (newest first).
  void Fetched(const std::vector<FriendRequest>& waiting, Ask kind = Ask::kFriend) {
    const auto listed = [&waiting](const std::string& key) {
      return std::any_of(waiting.begin(), waiting.end(), [&key](const FriendRequest& r) { return r.Key() == key; });
    };
    const char prefix = kind == Ask::kParty ? 'p' : 'f';
    for (auto it = seen_.begin(); it != seen_.end();)
      it = it->first[0] != prefix || listed(it->first) ? std::next(it) : seen_.erase(it);
    std::vector<FriendRequest>& mine = kind == Ask::kParty ? party_ : waiting_;
    mine.clear();
    for (std::size_t i = 0; i < waiting.size(); ++i) {
      if (kind == Ask::kFriend && !fetchedOnce_ && i >= kOldShown) seen_[waiting[i].Key()] = Seen{kTries, true};
      const auto it = seen_.find(waiting[i].Key());
      if (it == seen_.end() || !it->second.closed) mine.push_back(waiting[i]);
    }
    if (kind == Ask::kFriend) fetchedOnce_ = true;
    if (phase_ == Phase::kFriend && shown_.kind == kind) withdrawn_ = !listed(shown_.Key());
  }

  /// Once per frame. `partyInvites`: party invites are ready to be shown. True: raise the invite popup now.
  bool Tick(bool partyInvites, std::uint64_t nowMs) {
    if (!started_ || (phase_ == Phase::kParty && partyInvites)) {
      started_ = true;
      since_ = nowMs;
    }
    const std::uint64_t in = nowMs - since_;
    switch (phase_) {
      case Phase::kParty:
        if (partyInvites || (waiting_.empty() && party_.empty()) || in < kGapMs) return false;
        shown_ = !party_.empty() ? party_.front() : waiting_.front();
        Enter(Phase::kArming, nowMs);
        return false;
      case Phase::kArming:
        if (partyInvites) {  // nothing was on screen yet
          Enter(Phase::kGap, nowMs);
          return false;
        }
        if (in < kArmMs) return false;
        Enter(Phase::kFriend, nowMs);
        partyWaits_ = false;
        return true;
      case Phase::kFriend:
        if (withdrawn_) {
          Enter(Phase::kGap, nowMs);
        } else if (!partyInvites) {
          partyWaits_ = false;
        } else if (!partyWaits_) {
          partyWaits_ = true;
          partySince_ = nowMs;
        } else if (nowMs - partySince_ >= kPartyWaitMs) {
          Enter(Phase::kGap, nowMs);  // it comes back once the party invites are answered
        }
        return false;
      case Phase::kGap:
        if (in >= kGapMs) Enter(Phase::kParty, nowMs);
        return false;
    }
    return false;
  }

  /// Someone asks (again): a request that was skipped or given up on gets a popup, and one that is open and may never have
  /// been noticed is raised once more.
  void AskedAgain(std::uint64_t nowMs) {
    for (auto it = seen_.begin(); it != seen_.end();)
      it = it->first[0] == 'f' && it->second.popups >= kTries ? seen_.erase(it) : std::next(it);
    if (phase_ == Phase::kFriend && shown_.kind == Ask::kFriend) Enter(Phase::kParty, nowMs);
  }

  /// The popup went away without an answer (a level loaded): it is raised again.
  void PopupLost(std::uint64_t nowMs) {
    if (phase_ == Phase::kArming || phase_ == Phase::kFriend) Enter(Phase::kParty, nowMs);
  }

  /// Whether the game may see the party's invites.
  bool PartyListShown() const { return phase_ == Phase::kParty; }
  /// The one request the game's list holds, or nullptr.
  const FriendRequest* Shown() const { return phase_ == Phase::kFriend ? &shown_ : nullptr; }
  /// Which kind of request the popup's texts are for; kNone: a party invite, the stock texts.
  Ask TextFor() const { return phase_ == Phase::kArming || phase_ == Phase::kFriend ? shown_.kind : Ask::kNone; }

  /// The player's answer to the shown request: off the list at once, so the popup closes. Empty user id: none is
  /// shown.
  FriendAnswer Answer(bool accept, std::uint64_t nowMs) {
    if (phase_ != Phase::kFriend) return {};
    FriendAnswer a{shown_.userId, accept, shown_.kind, shown_.Key()};
    Seen& s = seen_[a.key];
    ++s.popups;
    s.closed = true;
    for (std::vector<FriendRequest>* list : {&waiting_, &party_})
      list->erase(std::remove_if(list->begin(), list->end(), [&a](const FriendRequest& r) { return r.Key() == a.key; }),
                  list->end());
    Enter(Phase::kGap, nowMs);
    return a;
  }
  /// The answer did not reach Atlas: the next Fetched lists the request again, kTries popups at most.
  void AnswerLost(const std::string& key) {
    const auto it = seen_.find(key);
    if (it != seen_.end() && it->second.popups < kTries) it->second.closed = false;
  }

  /// Our own requests: whether one to this account may go out now (ask_limit.h).
  bool MayAsk(std::uint64_t account, std::uint64_t nowMs) { return limit_.MayAsk(account, nowMs); }

 private:
  enum class Phase { kParty, kArming, kFriend, kGap };
  void Enter(Phase p, std::uint64_t nowMs) {
    phase_ = p;
    since_ = nowMs;
    withdrawn_ = false;
  }

  Phase phase_ = Phase::kParty;
  bool started_ = false;
  bool fetchedOnce_ = false;
  std::uint64_t since_ = 0;
  bool partyWaits_ = false;
  std::uint64_t partySince_ = 0;
  std::vector<FriendRequest> waiting_;  // friend requests
  std::vector<FriendRequest> party_;    // party requests
  FriendRequest shown_;
  struct Seen {
    int popups = 0;
    bool closed = false;  // answered or skipped: no popup while Atlas still lists it
  };
  std::map<std::string, Seen> seen_;
  bool withdrawn_ = false;
  AskLimit limit_;
};

/// The popup's stock texts (as the scripts hold them) and ours while it asks about a friend or a party request.
struct FriendText {
  const char* stock;
  const char* friends;
  const char* party;
  const char* For(Ask kind) const {
    return kind == Ask::kFriend ? friends : kind == Ask::kParty ? party : stock;
  }
};
inline constexpr FriendText kFriendTexts[] = {
    {"JOIN PARTY?", "ACCEPT FRIEND?", "PARTY REQUEST?"},  // the tablet's YES / NO dialog
    {"PARTY INVITE", "ACCEPT FRIEND", "PARTY REQUEST"},   // the menu's popup
    {"Party Invite", "Friend Request", "Party Request"},  // the notice in a match
};
/// Our text for a stock one while the popup asks `kind`, or nullptr.
inline const char* FriendReword(const char* text, Ask kind) {
  if (text == nullptr || kind == Ask::kNone) return nullptr;
  for (const FriendText& t : kFriendTexts)
    if (std::strcmp(text, t.stock) == 0) return t.For(kind);
  return nullptr;
}

}  // namespace evr_party
