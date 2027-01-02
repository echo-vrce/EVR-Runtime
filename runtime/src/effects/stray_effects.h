// Particle effects that lost the actor they follow. Pure logic, PC and Quest.
//
// Every frame Echo puts an attached effect where its actor is. When it cannot find the actor it takes "no parent", so the
// effect plays at 0,0,0. It would take an effect of a switched-off actor away, but it skips that check when the actor's
// level is gone. So the Christmas lobby's teleport party went on at 0,0,0 of the next level, and in the loading room.
#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>

namespace evr_effects {

enum class Verdict {
  Play,    // the game's own update
  Wait,    // leave it out this frame
  Remove,  // mark it as the game marks an effect it takes away (kRemoveMark)
};

constexpr std::uint8_t kRemoveMark = 2;  // CParticleEffectManager::Update removes an effect whose mode is this
constexpr std::uint64_t kWaitMs = 250;   // a script still holds it: its actor may be back (a model that is made anew)
constexpr std::uint64_t kGapMs = 1000;   // not seen for this long: another loss, or another effect at the same address

struct State {
  bool attached = false;   // follows an actor
  bool hasTarget = false;  // and was ever given one
  bool live = false;       // the actor is there now
  bool held = false;       // a script holds a handle to it
};

/// Called for every effect in every frame, from many threads. An effect whose actor is there costs no lock.
class StrayEffects {
 public:
  Verdict Judge(const void* effect, const State& s, std::uint64_t nowMs) {
    if (!s.attached || s.live) {
      if (waiting_.load(std::memory_order_relaxed) != 0) Forget(effect);
      return Verdict::Play;
    }
    if (!s.hasTarget || !s.held) {
      Forget(effect);
      return Verdict::Remove;
    }
    std::lock_guard<std::mutex> hold(lock_);
    for (auto it = lost_.begin(); it != lost_.end();) it = nowMs - it->second.seen > kGapMs ? lost_.erase(it) : std::next(it);
    const auto [it, first] = lost_.try_emplace(effect, Lost{nowMs, nowMs});
    it->second.seen = nowMs;
    const bool over = !first && nowMs - it->second.since >= kWaitMs;
    if (over) lost_.erase(it);
    waiting_.store(lost_.size(), std::memory_order_relaxed);
    return over ? Verdict::Remove : Verdict::Wait;
  }

 private:
  struct Lost {
    std::uint64_t since, seen;
  };
  void Forget(const void* effect) {
    std::lock_guard<std::mutex> hold(lock_);
    lost_.erase(effect);
    waiting_.store(lost_.size(), std::memory_order_relaxed);
  }

  std::mutex lock_;
  std::map<const void*, Lost> lost_;
  std::atomic<std::size_t> waiting_{0};
};

/// An effect's handles: a list in the scripts' own memory, each {next, the effect}, its head the effect's first word. Echo
/// walks it when it frees the effect. A level that unloads frees its scripts' memory without taking their handles off, and
/// then the walk follows whatever stands there now: the crash on leaving a lobby (Quest, libr15+0x194fa00, 2026-12-29).
/// Call this just before the game frees the effect. It ends the list at the first handle that is none of this effect's;
/// true: it did. `read(address, out, bytes)` must not crash on a bad address.
template <class Read>
inline bool CutStaleHandles(void* effect, Read read) {
  constexpr int kMost = 256;  // a script holds one or two
  auto* link = static_cast<std::uint64_t*>(effect);
  for (int i = 0; i < kMost; ++i) {
    const std::uint64_t at = *link;
    if (at == 0) return false;
    std::uint64_t handle[2]{};
    if ((at & 7) != 0 || !read(at, handle, sizeof handle) || handle[1] != reinterpret_cast<std::uint64_t>(effect)) {
      *link = 0;
      return true;
    }
    link = reinterpret_cast<std::uint64_t*>(at);
  }
  *link = 0;  // it goes round in a circle: open it here
  return true;
}

/// What a script asked for when it made an effect: SCreateParticleEffectNodeData, SSpawnParticleEffectNodeData (the same
/// layout on PC and Quest).
inline std::uint64_t Word(const void* data, std::size_t at) {
  return *reinterpret_cast<const std::uint64_t*>(static_cast<const std::uint8_t*>(data) + at);
}
/// It is to follow an actor the script names. When the game then finds no such actor, the effect's place, meant as an
/// offset from the actor, is taken as a place in the world: 0,0,0 again.
inline bool CreateFollows(const void* data) {
  const bool leaveBehind = static_cast<const std::uint8_t*>(data)[0xc] != 0;
  const bool reference = Word(data, 0x40) != ~0ull && (Word(data, 0x48) & 0xffff) != 0xffff;  // its space and number
  return !leaveBehind && (reference || Word(data, 0x50) != ~0ull);
}
inline bool SpawnFollows(const void* data) {
  const bool leaveBehind = *reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(data) + 0x1c) != 0;
  return !leaveBehind && Word(data, 0x20) != ~0ull;
}

}  // namespace evr_effects
