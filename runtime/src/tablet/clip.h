// tablet/clip.h: the last two minutes, for a suspension. Only while the MOD tab says the player is a moderator, and only in
// memory: where everyone was, ten times a second, and the voice packets as they came, still encoded. When the moderator
// suspends somebody, Cut makes a file of it with everyone's places and that one player's voice; nobody else's voice ever
// leaves the memory, and what is older than two minutes is dropped. One code for PC and Quest.
//
// The file, little endian: "EVRCLIP1", u32 length of the JSON, the JSON, then records to the end:
//   u32 ms from the start, u8 kind, u8 player (its place in the JSON's "players"), u16 bytes, the bytes
//   kind 1, a place, i16 each: the head x y z (cm), its turn x y z w (1/32767), left hand and right hand from there x y z
//     (mm, the world's axes), the left and the right hand's turn
//   kind 3, a disc ("player" is its number): i16 x y z (5 mm), its turn x y z w (1/32767), u16 speed (mm/s, as the game's own
//     Speed has it), u16 bit 0: somebody holds it. Thirty times a second while it moves, and at once when its speed changes
//   kind 2, voice: u16 packet number (0..1022, round again), an Opus packet of 20 ms, 48 kHz, mono
// Player 0 is the suspended one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace evr_clip {

inline constexpr std::uint64_t kLengthMs = 120000, kPoseEveryMs = 100;
inline constexpr std::uint64_t kDiscEveryMs = 33, kRestEveryMs = 1000;
inline constexpr unsigned kMostDiscs = 8;
inline constexpr std::size_t kMostBytes = 8u << 20;     // in memory
inline constexpr std::size_t kMostUpload = 2500000;     // what the replay site takes

struct Pose {
  float at[3], turn[4], left[3], right[3], leftTurn[4], rightTurn[4];
};

struct Disc {
  float at[3], turn[4], speed;
  bool held;
};

class Recorder {
 public:
  void AddPose(std::uint64_t ms, std::uint32_t user, std::string_view name, const Pose& pose);
  /// Every frame; what is worth a record it decides itself.
  void AddDisc(std::uint64_t ms, unsigned number, const Disc& disc);
  void AddVoice(std::uint64_t ms, std::uint32_t user, std::string_view name, unsigned number, const void* sound, std::size_t bytes);
  /// The file about `name`, "" when they were not here or two players have the name. `about`: the JSON's other members, as
  /// `"key":"value"`, without the braces.
  std::string Cut(std::string_view name, const std::string& about, std::uint64_t ms) const;
  void Clear();
  std::size_t Bytes() const;

 private:
  struct Block {
    std::vector<unsigned char> bytes;
    std::uint64_t last = 0;
  };
  struct Track {
    std::uint32_t user;
    std::string name;
  };
  int TrackOf(std::uint32_t user, std::string_view name);
  void Add(std::uint64_t ms, unsigned kind, unsigned who, const void* a, std::size_t an, const void* b, std::size_t bn);

  mutable std::mutex mutex_;
  std::vector<std::shared_ptr<Block>> blocks_;  // the last one is written to
  std::vector<Track> tracks_;
  std::uint64_t start_ = 0;
  struct {
    Disc disc;
    std::uint64_t ms;
  } discs_[kMostDiscs] = {};  // as last written
};
Recorder& Get();

/// Whether the player is a moderator now. Any thread. Off: all that was recorded is gone.
void Enable(bool on);
/// The place of a transform component: quaternion, then position. Null until the platform has it.
using PlaceFn = void (*)(const void* transforms, std::uint32_t handle, float out[8]);
void Start(PlaceFn place);
/// The voice hook (voice/receiver.h), with CR15NetVoipReceiverCS.
void OnPacket(void* voip, std::uint32_t user, unsigned number, const void* sound, std::uint32_t bytes);
/// The tablet's hook (moderator_panel.h), with any component system of the players' game space.
void OnFrame(const void* system);

void ResetForTest();

}  // namespace evr_clip
