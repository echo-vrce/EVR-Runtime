// party/login_line.h: which of the game's connections our party requests go through. Pure logic, PC and Quest.
//
// Echo logs in once. When its login connection drops it opens a new one, under a new number, without logging in again (Atlas:
// evr_login_restore.go; the game: STcpBroadcasterData::SConnection). No message says so when it is quick. So the number that
// LoginSuccess came from can be of a connection that is gone, and all we send to it is lost: parties did not work until the game
// was restarted (a player's log, 2026-12-29). The game asks for the number each time it sends (CTcpBroadcaster::ConnectionPeer),
// and so do we. Tests: tests/party/test_login_line.cpp.
#pragma once

#include <cstdint>
#include <string>

namespace evr_party {

class LoginLine {
 public:
  static constexpr std::uint64_t kUnknown = 0;      // the game could not be asked
  static constexpr std::uint64_t kNone = ~0ull;     // it has no login connection now

  enum class News {
    kSame,
    kFound, // the game names the login's own connection: from here on its word is used
    kDown,  // there is none: hold what is to be sent
    kNew,   // another one: Atlas took us out of our party when the old one closed, and what waited for an answer gets none
  };

  void LoggedIn(std::uint64_t peer) { peer_ = peer, sure_ = down_ = false, changes_ = 0; }
  /// A party message came, on any connection.
  void Heard(std::uint64_t nowMs) { heardAt_ = nowMs, heard_ = true; }

  /// What the game says now. It is believed only once it has named the connection that LoginSuccess came from.
  News Now(std::uint64_t game) {
    if (game == kUnknown) return News::kSame;
    if (!sure_) {
      sure_ = game == peer_;
      return sure_ ? News::kFound : News::kSame;
    }
    if (game == kNone) {
      const bool first = !down_;
      down_ = true;
      return first ? News::kDown : News::kSame;
    }
    down_ = false;
    if (game == peer_) return News::kSame;
    peer_ = game;
    ++changes_;
    return News::kNew;
  }

  std::uint64_t Peer() const { return peer_; }
  bool Down() const { return down_; }
  /// For the log, when a request got no answer: with the connection the same and messages still coming, the server is asked why.
  std::string About(std::uint64_t nowMs) const {
    return std::string("the login connection is ") +
           (!sure_ ? "not known to the game" : down_ ? "down" : changes_ != 0 ? "a newer one, followed" : "the one of the login") +
           (heard_ ? ", the last party message came " + std::to_string((nowMs - heardAt_) / 1000) + " s ago" : ", no party message came yet");
  }

 private:
  int changes_ = 0;
  std::uint64_t heardAt_ = 0;
  bool heard_ = false;
  std::uint64_t peer_ = 0;
  bool sure_ = false, down_ = false;
};

}  // namespace evr_party
