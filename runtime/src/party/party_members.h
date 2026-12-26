// party/party_members.h: what the game is told about the other party members, on the PC and the Quest alike. Pure,
// tested without the game.
//
//   - Who they are. The party protocol names a member by Discord id. The game compares a member with the players in its
//     lobby, and looks up their profile (stats, Combat owned), by game account {platform, number}. MemberBook keeps the
//     account each member's runtime shared (party_share.h).
//   - Where they are. The game's own status line is only its product name ("Echo VR"). PlaceText names the place.
//   - When they come. JoinHold holds "X joined the party" back until the member's name and account are here: the game
//     reads both once, at that moment.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

#include "evr/symbol.h"
#include "party/friend_requests.h"

namespace evr_party {

/// SNSUserID's platform codes (its low five bits): 1 to 7, and 16.
inline constexpr bool IsPlatform(std::uint64_t code) { return (code >= 1 && code <= 7) || code == 16; }
inline constexpr std::uint64_t PlatformOf(std::uint64_t word) { return IsPlatform(word & 0x1F) ? word & 0x1F : 0; }

struct Account {
  std::uint64_t platform = 0;  // 0: not said
  std::uint64_t number = 0;    // 0: not known
};

/// Discord id -> game account, kept for the session: the game may still ask for a member who has just left.
class MemberBook {
 public:
  void Learn(std::uint64_t member, Account account) {
    if (member != 0 && account.number != 0) known_[member] = account;
  }
  Account Find(std::uint64_t member) const {
    const auto it = known_.find(member);
    return it == known_.end() ? Account{} : it->second;
  }
  /// The id the game gets: the account number, or the Discord id of a member whose runtime does not say.
  std::uint64_t GameId(std::uint64_t member) const {
    const Account a = Find(member);
    return a.number != 0 ? a.number : member;
  }

 private:
  std::map<std::uint64_t, Account> known_;
};

inline constexpr std::uint64_t kNowhere = ~0ULL;    // no match: the main menu
inline constexpr std::uint64_t kPlaceUnknown = 0;

/// The line under a party member's name for a match type, or nullptr when it is not known (the stock line stays).
/// The words are those of the friends list (Atlas friendPresenceText).
inline const char* PlaceText(std::uint64_t matchType) {
  struct Place {
    std::uint64_t type;
    const char* text;
  };
  static constexpr Place kPlaces[] = {
      {evr::Symbol64("social_2.0"), "Social Lobby"},
      {evr::Symbol64("social_2.0_private"), "Social Lobby"},
      {evr::Symbol64("social_2.0_npe"), "Social Lobby"},
      {evr::Symbol64("echo_arena"), "Public Arena Match"},
      {evr::Symbol64("echo_arena_private"), "Private Arena Match"},
      {evr::Symbol64("echo_arena_tournament"), "Arena Tournament Match"},
      {evr::Symbol64("echo_arena_public_ai"), "Arena Match vs Bots"},
      {evr::Symbol64("echo_arena_practice"), "Arena Practice"},
      {evr::Symbol64("mpl_tutorial_arena"), "Arena Tutorial"},
      {evr::Symbol64("echo_combat"), "Public Combat Match"},
      {evr::Symbol64("echo_combat_private"), "Private Combat Match"},
      {evr::Symbol64("echo_combat_tournament"), "Combat Tournament Match"},
  };
  if (matchType == kPlaceUnknown) return nullptr;
  if (matchType == kNowhere) return "In Main Menu";
  for (const Place& p : kPlaces)
    if (p.type == matchType) return p.text;
  return "In a Match";
}

/// A match, not a social lobby or the main menu: the terminals say "Party Member In Match" and the leader cannot search.
inline constexpr bool IsMatchPlace(std::uint64_t place) {
  return place != kPlaceUnknown && place != kNowhere && place != evr::Symbol64("social_2.0") &&
         place != evr::Symbol64("social_2.0_private") && place != evr::Symbol64("social_2.0_npe");
}

/// Where each member is, by member id. Two say it: the server when a match is joined, the member's runtime once it is
/// there. Either can be behind, so the one that changed last counts.
class MemberPlaces {
 public:
  std::uint64_t Said(std::uint64_t member, std::uint64_t server, std::uint64_t own) {
    Entry& e = at_[member];
    const std::uint64_t before = e.now;
    if (own != kPlaceUnknown && own != e.own) e.now = own;
    else if (server != kPlaceUnknown && server != e.server) e.now = server;
    e.own = own;
    e.server = server;
    if (IsMatchPlace(before) && !IsMatchPlace(e.now)) back_ = true;
    return e.now;
  }
  /// The members now: nothing is remembered of who left.
  template <typename Present>
  void Keep(const Present& present) {
    for (auto it = at_.begin(); it != at_.end();) it = present(it->first) ? std::next(it) : at_.erase(it);
  }
  /// Once after a member came back from a match: a terminal keeps "Party Member In Match" until it is taken off.
  bool TakeBack() {
    const bool back = back_;
    back_ = false;
    return back;
  }

 private:
  struct Entry {
    std::uint64_t server = kPlaceUnknown, own = kPlaceUnknown, now = kPlaceUnknown;
  };
  std::map<std::uint64_t, Entry> at_;
  bool back_ = false;
};

/// Our own place, from the net game's state and its lobby's match type. While a level loads the last one stays.
class OwnPlace {
 public:
  std::uint64_t Tick(int state, std::uint64_t matchType) {
    if (state == PopupPlace::kMenu) place_ = kNowhere;
    if (state == PopupPlace::kInGame && matchType != 0 && matchType != kNowhere) place_ = matchType;
    return place_;
  }
  std::uint64_t Get() const { return place_; }

 private:
  std::uint64_t place_ = kPlaceUnknown;
};

class JoinHold {
 public:
  static constexpr std::uint64_t kLongestMs = 3000;
  void Add(std::uint64_t member, std::uint64_t nowMs) {
    if (!Holds(member)) held_.push_back({member, nowMs});
  }
  bool Holds(std::uint64_t member) const {
    for (const Held& h : held_)
      if (h.member == member) return true;
    return false;
  }
  /// The member left. True: the game never heard that they came, so it need not hear that they went.
  bool Drop(std::uint64_t member) {
    for (std::size_t i = 0; i < held_.size(); ++i)
      if (held_[i].member == member) {
        held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(i));
        return true;
      }
    return false;
  }
  void Clear() { held_.clear(); }
  /// The members the game may hear of now, in the order they came.
  template <typename Ready>
  std::vector<std::uint64_t> Due(std::uint64_t nowMs, const Ready& ready) {
    std::vector<std::uint64_t> out;
    std::vector<Held> still;
    for (const Held& h : held_) {
      if (ready(h.member) || nowMs - h.since >= kLongestMs) out.push_back(h.member);
      else still.push_back(h);
    }
    held_.swap(still);
    return out;
  }

 private:
  struct Held {
    std::uint64_t member, since;
  };
  std::vector<Held> held_;
};

/// The profiles to ask the game for: once for each member and account. A terminal that wrote "Party Member Needs
/// Combat" before the profile was here keeps the text, so the party reasons are taken off after it (the scripts write
/// one again when it still holds).
class ProfileAsks {
 public:
  void Known(std::uint64_t member, Account account) {
    if (member == 0 || account.number == 0) return;
    std::uint64_t& asked = asked_[member];
    if (asked == account.number) return;
    asked = account.number;
    waiting_.push_back(account);
  }
  /// The members now: who left and comes back is asked for again.
  template <typename Present>
  void Keep(const Present& present) {
    for (auto it = asked_.begin(); it != asked_.end();) it = present(it->first) ? std::next(it) : asked_.erase(it);
  }
  std::vector<Account> Take() {
    std::vector<Account> out;
    out.swap(waiting_);
    return out;
  }
  void Again(Account account) { waiting_.push_back(account); }  // the game was not ready for it
  void Asked(std::uint64_t nowMs) { clearAt_ = {nowMs + 2500, nowMs + 8000}; }
  bool ReasonsDue(std::uint64_t nowMs) {
    if (clearAt_.empty() || nowMs < clearAt_.front()) return false;
    clearAt_.erase(clearAt_.begin());
    return true;
  }

 private:
  std::map<std::uint64_t, std::uint64_t> asked_;
  std::vector<Account> waiting_;
  std::vector<std::uint64_t> clearAt_;
};

}  // namespace evr_party
