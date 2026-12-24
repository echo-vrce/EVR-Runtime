// party/party_download.h: the party's leader waits while a member downloads assets (PC and Quest). Pure, tested without
// the game.
//
// Each runtime adds its own download progress to its member data (party_share.h) while the CDN works. The leader's
// runtime takes the slowest member: matches cannot be searched for (cdn_terminal_*), and the lobby's terminals say why.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "cdn/cdn_progress.h"
#include "party/party_share.h"

namespace evr_party {

inline constexpr int kNoDownload = -1;

/// Our own download as the party hears it: 0..100, or kNoDownload.
inline int DownloadPercent(const evr_cdn::Progress& p) {
  switch (p.phase) {
    case evr_cdn::Phase::Idle: return kNoDownload;
    case evr_cdn::Phase::Installing: return 100;
    case evr_cdn::Phase::Downloading: return std::min(evr_cdn::Percent(p), 99);
  }
  return kNoDownload;
}

/// When our progress is worth a message to the party: its start and end at once, steps now and then, and a sign of life.
class DownloadShare {
 public:
  static constexpr int kStep = 4;
  static constexpr std::uint64_t kGapMs = 3000, kAliveMs = 30000;
  /// True: share `percent` now.
  bool Due(int percent, std::uint64_t nowMs) {
    const bool began = (percent < 0) != (shared_ < 0);
    if (!began && percent < 0) return false;
    const std::uint64_t since = nowMs - at_;
    if (!began && !(since >= kGapMs && std::abs(percent - shared_) >= kStep) && since < kAliveMs) return false;
    shared_ = percent;
    at_ = nowMs;
    return true;
  }

 private:
  int shared_ = kNoDownload;
  std::uint64_t at_ = 0;
};

/// The leader's side: what each member last said, by the game's member index.
class DownloadWait {
 public:
  static constexpr std::uint64_t kSilentMs = 90000;  // three signs of life missed: nobody is locked out by a lost message
  void Said(std::size_t member, int percent, std::uint64_t nowMs) {
    if (member < said_.size()) said_[member] = {percent, nowMs};
  }
  void Gone(std::size_t member) {
    if (member < said_.size()) said_[member] = {};
  }
  /// The slowest member's percent while the leader has to wait, else kNoDownload.
  int Percent(bool leader, std::uint64_t nowMs) const {
    int slowest = kNoDownload;
    if (!leader) return slowest;
    for (const One& o : said_)
      if (o.percent >= 0 && nowMs - o.at < kSilentMs && (slowest < 0 || o.percent < slowest)) slowest = o.percent;
    return slowest;
  }

 private:
  struct One {
    int percent = kNoDownload;
    std::uint64_t at = 0;
  };
  std::array<One, 10> said_{};
};

/// Whether a search for `type` waits. A lobby is no match: the way back to one is never blocked, nor is a search that
/// names no type.
inline bool WaitsForDownload(std::uint64_t type, int waitPercent) {
  return waitPercent >= 0 && type != ~std::uint64_t{0} &&
         std::find(kSocialTypes.begin(), kSocialTypes.end(), type) == kSocialTypes.end();
}

}  // namespace evr_party
