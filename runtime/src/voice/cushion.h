// voice/cushion.h: the sound of one speaker between the game (which decodes once a frame) and the sound engine (which
// reads all the time). Pure logic, PC and Quest.
//
// The game's own buffer starts to play at the first sample and holds 8192 (170 ms): a slow frame runs it dry, and what
// comes in one go after a stall pushes the oldest speech out. This one waits for a little sound before it starts, waits
// longer only for as long as the frames or the network need it, and has room for half a second.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace evr_voice {

constexpr std::size_t kMs = 48;  // samples in a millisecond

struct CushionStats {
  std::uint32_t dry = 0;      // ran out while somebody spoke
  std::uint32_t dropped = 0;  // samples that found no room
  std::uint32_t skipped = 0;  // samples of quiet left out to catch up
};

class Cushion {
 public:
  static constexpr std::size_t kRoom = 500 * kMs;
  static constexpr std::size_t kLeast = 40 * kMs;    // waited for at the start of speech when all is well
  static constexpr std::size_t kMost = 160 * kMs;    // and at most
  static constexpr std::size_t kPause = 400 * kMs;   // nothing for so long: the speaker paused, nothing ran out
  static constexpr std::size_t kSlack = 60 * kMs;    // more than this over the target: catch up
  static constexpr std::size_t kStep = 5 * kMs;      // left out at a time
  static constexpr std::size_t kCalm = 5000 * kMs;   // played without a gap: wait a little less from now on
  static constexpr std::size_t kFade = 2 * kMs;
  static constexpr int kQuiet = 330;                 // -40 dBFS

  // Decoded sound, from the game.
  void Push(const std::int16_t* in, std::size_t n) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (n > kRoom) in += n - kRoom, stats_.dropped += static_cast<std::uint32_t>(n - kRoom), n = kRoom;
    if (count_ + n > kRoom) {
      const std::size_t out = count_ + n - kRoom;
      Skip(out);
      stats_.dropped += static_cast<std::uint32_t>(out);
    }
    if (n != 0 && count_ == 0 && silent_ != 0 && silent_ < kPause) {
      // It ran out in the middle of speech: so much more would have carried it.
      target_ = std::min(kMost, target_ + silent_);
      ++stats_.dry;
      calm_ = 0;
    }
    if (n != 0) silent_ = 0;
    const std::size_t at = (head_ + count_) % kRoom, first = std::min(n, kRoom - at);
    std::memcpy(ring_ + at, in, first * sizeof(*in));
    std::memcpy(ring_, in + first, (n - first) * sizeof(*in));
    count_ += n;
  }

  // The sound engine wants `n` samples. Gives how many there are; the rest is silence, as with the game's own buffer.
  std::size_t Pull(std::int16_t* out, std::size_t n) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!playing_) {
      if (count_ == 0) {
        if (silent_ != 0) silent_ = std::min(silent_ + n, kPause);
        return 0;
      }
      waited_ += n;
      // A word shorter than the target is played too, once as much time has gone by.
      if (count_ < target_ && waited_ < target_) return 0;
      playing_ = true;
      starts_ = true;
    }
    waited_ = 0;
    CatchUp(n);
    const std::size_t got = std::min(n, count_);
    for (std::size_t i = 0; i < got; ++i) out[i] = ring_[(head_ + i) % kRoom];
    Skip(got);
    if (starts_) {
      const std::size_t fade = std::min(kFade, got);
      for (std::size_t i = 0; i < fade; ++i) out[i] = static_cast<std::int16_t>(out[i] * static_cast<int>(i) / static_cast<int>(fade));
      starts_ = false;
    }
    if (got < n) {
      const std::size_t fade = std::min(kFade, got);
      for (std::size_t i = 0; i < fade; ++i) out[got - 1 - i] = static_cast<std::int16_t>(out[got - 1 - i] * static_cast<int>(i) / static_cast<int>(fade));
      playing_ = false;
      silent_ = std::max<std::size_t>(1, n - got);
    } else if ((calm_ += n) >= kCalm) {
      calm_ = 0;
      target_ = std::max(kLeast, target_ - std::min(target_, 10 * kMs));
    }
    return got;
  }

  void Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    head_ = count_ = waited_ = silent_ = calm_ = turn_ = 0;
    target_ = kLeast;
    playing_ = starts_ = false;
  }
  std::size_t Waiting() {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_;
  }
  std::size_t Target() {
    std::lock_guard<std::mutex> lock(mutex_);
    return target_;
  }
  CushionStats TakeStats() {
    std::lock_guard<std::mutex> lock(mutex_);
    const CushionStats s = stats_;
    stats_ = {};
    return s;
  }

 private:
  void Skip(std::size_t n) {
    head_ = (head_ + n) % kRoom;
    count_ -= n;
  }

  // Late after a stall: 5 ms of quiet are left out at each read, and of speech at every fourth when it is far behind.
  void CatchUp(std::size_t n) {
    if (count_ < std::max(target_, n) + kSlack + 2 * kStep) return;
    bool quiet = true;
    for (std::size_t i = 0; i < 2 * kStep && quiet; ++i) {
      const int v = ring_[(head_ + i) % kRoom];
      quiet = v < kQuiet && v > -kQuiet;
    }
    const bool far = count_ > std::max(target_, n) + 100 * kMs;
    if (!quiet && !(far && ++turn_ % 4 == 0)) return;
    // The two halves blend, so that no click is heard.
    for (std::size_t i = 0; i < kStep; ++i) {
      std::int16_t& b = ring_[(head_ + kStep + i) % kRoom];
      const int a = ring_[(head_ + i) % kRoom], w = static_cast<int>(i);
      b = static_cast<std::int16_t>((a * (static_cast<int>(kStep) - w) + b * w) / static_cast<int>(kStep));
    }
    Skip(kStep);
    stats_.skipped += static_cast<std::uint32_t>(kStep);
  }

  std::mutex mutex_;
  std::int16_t ring_[kRoom] = {};
  std::size_t head_ = 0, count_ = 0;
  std::size_t target_ = kLeast;
  std::size_t waited_ = 0;  // since the first sound of this start
  std::size_t silent_ = 0;  // since it ran out; 0: it did not
  std::size_t calm_ = 0, turn_ = 0;
  bool playing_ = false, starts_ = false;
  CushionStats stats_;
};

}  // namespace evr_voice
