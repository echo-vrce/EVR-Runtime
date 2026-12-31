// party/full_lobby.h: a member whose leader is in a full match waits for the leader's next lobby. Pure logic, PC and Quest.
//
// The game can do this itself. CR15NetGame::LobbySessionFailureCB compares the ID in a refusal with the leader's lobby; when they
// are the same it remembers that lobby, takes the member to a social lobby and asks again only when the leader is somewhere else.
// Atlas puts the ID of the player's group there and not the ID of the lobby, so the two never matched: the game forgot at once,
// and asked for the same full match up to eight times a second. So the refusal gets the ID of the lobby that was asked for.
// Whether that is the leader's is still the game's own check. Tests: tests/party/test_full_lobby.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace evr_party {

using LobbyId = std::array<std::uint8_t, 16>;  // as it lies in the game's memory, which is also how it is sent

class FullLobby {
 public:
  static constexpr std::uint64_t kFailure = 0x4ae8365ebc45f96c;  // SNSLobbySessionFailurev4
  static constexpr std::size_t kIdAt = 8, kReasonAt = 24, kSize = 104;
  static constexpr std::uint8_t kLocked = 7, kFull = 8;
  static constexpr int kJoining = 6;  // CR15NetClientLobby's state from the request on

  using Message = std::array<std::uint8_t, kSize>;

  /// The game asks for a lobby by its ID.
  void Asked(const void* lobby) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::memcpy(asked_.data(), lobby, asked_.size());
    waiting_ = asked_ != LobbyId{};
  }

  /// A message for the game, before it gets it. True: hand it `out` in its place. `state` is the client lobby's: any other
  /// request that is refused (a search, say) is none of ours. Only a full or closed match is a reason to wait; after the
  /// others, a slow network for one, the game may try the same lobby again.
  bool Refused(std::uint64_t symbol, const void* data, std::uint64_t size, int state, Message* out) {
    if (symbol != kFailure || data == nullptr || size != kSize) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    const bool ours = waiting_ && state == kJoining;
    waiting_ = false;
    std::memcpy(out->data(), data, kSize);
    const std::uint8_t reason = (*out)[kReasonAt];
    if (!ours || (reason != kFull && reason != kLocked)) return false;
    std::memcpy(out->data() + kIdAt, asked_.data(), asked_.size());
    return true;
  }

 private:
  std::mutex mutex_;
  LobbyId asked_{};
  bool waiting_ = false;
};

}  // namespace evr_party
