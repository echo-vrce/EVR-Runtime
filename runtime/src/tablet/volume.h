// tablet/volume.h: how loud each other player is, for this player only. Pure logic, PC and Quest.
//
// The tablet's page of another player (LOBBY or PARTY, then the player) gets a VOLUME tile, which turns the page into
// QUIETER, the level and LOUDER (volume_page.h). Your own page is told by option 3 (GHOST ALL), which only it has.
#pragma once

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace evr_volume {

inline constexpr int kStock = 100, kMost = 200, kStep = 10;
inline constexpr std::size_t kMaxPlayers = 1000;

/// A player's name as a number, whatever its capitals: the file holds no names. 0: no name.
constexpr std::uint64_t KeyOf(std::string_view name) {
  while (!name.empty() && name.front() == ' ') name.remove_prefix(1);
  while (!name.empty() && name.back() == ' ') name.remove_suffix(1);
  if (name.empty()) return 0;
  std::uint64_t h = 0xcbf29ce484222325ULL;
  for (char c : name) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ULL;
  }
  return h == 0 ? 1 : h;
}

/// The levels that are not 100%, the last changed one last.
class Levels {
 public:
  int Of(std::uint64_t player) const {
    for (const One& one : all_)
      if (one.player == player) return one.percent;
    return kStock;
  }
  /// One step up or down. The new level.
  int Step(std::uint64_t player, bool up) {
    const int now = std::clamp(Of(player) + (up ? kStep : -kStep), 0, kMost);
    Set(player, now);
    return now;
  }
  void Set(std::uint64_t player, int percent) {
    if (player == 0) return;
    all_.erase(std::remove_if(all_.begin(), all_.end(), [&](const One& one) { return one.player == player; }), all_.end());
    if (percent == kStock) return;
    if (all_.size() >= kMaxPlayers) all_.erase(all_.begin());
    all_.push_back({player, percent});
  }
  std::size_t size() const { return all_.size(); }

  /// A line for each player: its number and the level. Anything else in the file is left out.
  std::string Text() const {
    std::string out;
    for (const One& one : all_) {
      char line[32];
      std::snprintf(line, sizeof(line), "%016llx %d\n", static_cast<unsigned long long>(one.player), one.percent);
      out += line;
    }
    return out;
  }
  void Read(std::string_view text) {
    all_.clear();
    while (!text.empty()) {
      const std::size_t end = std::min(text.find('\n'), text.size());
      const std::string_view line = text.substr(0, end);
      text.remove_prefix(std::min(end + 1, text.size()));
      One one{};
      const char* const last = line.data() + line.size();
      const auto id = std::from_chars(line.data(), last, one.player, 16);
      if (id.ec != std::errc() || id.ptr != line.data() + 16 || id.ptr == last || *id.ptr != ' ') continue;
      const auto level = std::from_chars(id.ptr + 1, last, one.percent);
      if (level.ec != std::errc() || (level.ptr != last && *level.ptr != '\r')) continue;
      if (one.percent < 0 || one.percent > kMost) continue;
      Set(one.player, one.percent);
    }
  }

 private:
  struct One {
    std::uint64_t player;
    int percent;
  };
  std::vector<One> all_;
};

/// Makes `n` samples `percent` as loud. Above 100% the peaks are bent, not cut.
inline void Scale(std::int16_t* samples, std::size_t n, int percent) {
  if (percent == kStock) return;
  constexpr float kKnee = 22000.0f, kRest = 32767.0f - kKnee;
  const float gain = static_cast<float>(std::clamp(percent, 0, kMost)) / 100.0f;
  for (std::size_t i = 0; i < n; ++i) {
    float v = static_cast<float>(samples[i]) * gain;
    if (gain > 1.0f) {
      const float over = (v < 0 ? -v : v) - kKnee;
      if (over > 0) v = (v < 0 ? -1.0f : 1.0f) * (kKnee + kRest * over / (over + kRest));
    }
    samples[i] = static_cast<std::int16_t>(v);
  }
}

// ---- the page ----

inline constexpr unsigned kGhostAll = 3;  // the option only your own page has

struct Seen {
  unsigned live = 0;         // a bit for each place: its option can be pressed
  unsigned tiles = 0;        // and: its tile is on the page
  std::uint64_t player = 0;  // whose page it is, 0: not known
};

enum class View {
  kNone,   // the page as the game has it
  kTile,   // with VOLUME in a free place
  kLevel,  // the page is QUIETER, the level and LOUDER
};

/// What is on the page. Fed at each update of it.
class Page {
 public:
  void Step(const Seen& seen, std::uint64_t nowMs) {
    if (seen.live == 0) {  // closed, or sliding out: what is on it goes with it
      if (up_) down_ = nowMs;
      up_ = false;
      if (nowMs - down_ >= kSlideMs) view_ = View::kNone;
      return;
    }
    if (!up_ || seen.player != player_ || seen.player == 0 || (seen.live >> kGhostAll & 1) != 0) {
      view_ = View::kNone;
      since_ = nowMs;
      free_ = -1;
    }
    up_ = true;
    player_ = (seen.live >> kGhostAll & 1) != 0 ? 0 : seen.player;
    if (player_ == 0 || view_ == View::kLevel) return;
    int free = -1;
    for (int i = 0; i < 8 && free < 0; ++i)
      if (((seen.live | seen.tiles) >> i & 1) == 0) free = i;
    if (free != free_) {
      free_ = free;
      since_ = nowMs;
      if (view_ == View::kTile && (free < 0 || ((seen.live | seen.tiles) >> place_ & 1) != 0)) view_ = View::kNone;
    }
    // Not at once: the page's script sets its tiles one after the other.
    if (free_ < 0 || nowMs - since_ < kSettleMs) return;
    view_ = View::kTile;
    place_ = free_;
  }
  /// VOLUME was pressed.
  void Open() {
    if (up_ && view_ == View::kTile) view_ = View::kLevel;
  }
  View Now() const { return view_; }
  int Place() const { return place_; }
  /// The page is up, so its boxes can be pressed.
  bool Up() const { return up_; }
  std::uint64_t Player() const { return player_; }

  static constexpr std::uint64_t kSlideMs = 700, kSettleMs = 60;

 private:
  View view_ = View::kNone;
  bool up_ = false;
  int place_ = 0, free_ = -1;
  std::uint64_t player_ = 0, since_ = 0, down_ = 0;
};

}  // namespace evr_volume
