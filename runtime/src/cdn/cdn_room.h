// cdn/cdn_room.h: the CDN's files that do not fit on the disk, pure logic shared by PC and Quest.
//
// A file that does not fit is not downloaded and does not hold matchmaking: the terminals say how much to free
// (cdn_progress.h) and the worker looks at the free space again, without asking a server, until there is room.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>

namespace evr_cdn {

/// Free bytes it takes to get a file of `size`, of which `have` are here: the rest of it, its unpacked copy beside it,
/// and `spare` left alone.
inline constexpr std::uint64_t RoomNeeded(std::uint64_t size, std::uint64_t have, std::uint64_t spare) {
  return (size > have ? size - have : 0) + size + spare;
}

class Shortage {
 public:
  /// Whether a file found too big before still is. Known by its sha256.
  bool Still(const std::string& sha, std::uint64_t room) {
    const auto it = need_.find(sha);
    if (it == need_.end()) return false;
    if (room < it->second) return true;
    need_.erase(it);
    return false;
  }
  /// Whether a file fits, asked before its download.
  bool Fits(const std::string& sha, std::uint64_t needed, std::uint64_t room) {
    if (room >= needed) return true;
    need_[sha] = needed;
    return false;
  }
  /// The disk ran full on the way. When the free space says it should have fitted, only more than now is worth a try:
  /// else it would be tried, and matchmaking held, every minute.
  void RanFull(const std::string& sha, std::uint64_t needed, std::uint64_t room, std::uint64_t size) {
    need_[sha] = room < needed ? needed : room + std::max<std::uint64_t>(size, 1);
  }
  /// Bytes to free so that each of them fits by itself; 0: none is too big.
  std::uint64_t Bytes(std::uint64_t room) const {
    std::uint64_t most = 0;
    for (const auto& [sha, need] : need_)
      if (need > room) most = std::max(most, need - room);
    return most;
  }

 private:
  std::map<std::string, std::uint64_t> need_;
};

}  // namespace evr_cdn
