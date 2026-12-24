// party/ask_limit.h: how often the player may ask others for something (friend requests, party requests): once per player
// every kSameMs, kMany altogether per kManyMs. Atlas has its own limit; this one keeps a hammered button off the network.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace evr_party {

/// Runs under the caller's lock.
class AskLimit {
 public:
  static constexpr std::uint64_t kSameMs = 30000;
  static constexpr std::uint64_t kManyMs = 60000;
  static constexpr std::size_t kMany = 10;

  bool MayAsk(std::uint64_t player, std::uint64_t nowMs) {
    while (!asked_.empty() && nowMs - asked_.front().second >= kManyMs) asked_.erase(asked_.begin());
    if (asked_.size() >= kMany) return false;
    for (const auto& a : asked_)
      if (a.first == player && nowMs - a.second < kSameMs) return false;
    asked_.emplace_back(player, nowMs);
    return true;
  }
  /// The last ask did not get through: it does not count.
  void Forget(std::uint64_t player) {
    for (auto it = asked_.begin(); it != asked_.end(); ++it)
      if (it->first == player) {
        asked_.erase(it);
        return;
      }
  }

 private:
  std::vector<std::pair<std::uint64_t, std::uint64_t>> asked_;  // player, when
};

}  // namespace evr_party
