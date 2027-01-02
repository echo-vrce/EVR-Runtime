#include "voice/receiver.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>

#include "tablet/clip.h"
#include "tablet/volume.h"
#include "voice/cushion.h"
#include "voice/frames.h"

namespace evr_voice {

Game g_game;

namespace {

// CR15NetVoipReceiverCS
constexpr std::size_t kHandles = 0xD0;     // u16 place, u16 generation for each handle
constexpr std::size_t kComponents = 0x100;
constexpr std::size_t kComponentSize = 0x78;
// a speaker
constexpr std::size_t kNext = 0x02;        // u16: the packet to play next, lower 10 bits
constexpr std::size_t kUser = 0x20;        // u32
constexpr std::size_t kWait = 0x30;        // f32 ms: how long it is still waited for
constexpr std::size_t kRing = 0x38;        // -> the game's own buffer
constexpr std::size_t kTests = 0x50;       // u32: plays the microphone test
// the buffer: written by the game, read by the sound engine
constexpr std::size_t kWritten = 0x18, kRead = 0x20, kWrittenSeen = 0x80;
// SR15NetUserVoipEvent
constexpr std::size_t kEventFrame = 0x04;

constexpr std::uint64_t kMadeUp = 5760;    // samples: only the decoder's filler is this long, players send 20 or 40 ms
constexpr float kPatienceMs = 120.0f;
constexpr int kSpeakers = 64;

template <class T>
T& At(void* base, std::size_t offset) {
  return *reinterpret_cast<T*>(static_cast<char*>(base) + offset);
}

struct Speaker {
  void* component = nullptr;
  std::uint32_t user = 0;
  Frames frames;
  std::uint64_t packet = 960;  // samples in the last real one
  std::uint64_t used = 0;
  int percent = 100;
  std::int64_t asked = 0;  // ms
};
struct Voice {
  std::atomic<void*> ring{nullptr};  // whose sound this is: the component's buffer, which stays with its place
  std::atomic<std::uint32_t> user{0};
  std::uint64_t used = 0;
  Cushion cushion;
};

std::mutex g_mutex;  // the tables, never held in a call to the game
Speaker g_speakers[kSpeakers];
std::unique_ptr<Voice> g_owned[kSpeakers];
std::atomic<Voice*> g_voices[kSpeakers];  // stay for good: the sound thread reads them without the lock
std::uint64_t g_turn = 0;

std::atomic<bool> g_on{false};
void (*g_log)(const char*) = nullptr;
std::atomic<std::uint32_t> g_filled{0}, g_resumed{0};
std::int64_t g_reported = 0;  // ms; packets come on one thread
std::atomic<LevelFn> g_levels{nullptr};
constexpr std::int64_t kAskMs = 500;

std::int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void* ComponentOf(void* system, std::uint32_t handle) {
  const std::uint16_t place = At<std::uint16_t*>(system, kHandles)[(handle & 0xFFFFU) * 2];
  return At<char*>(system, kComponents) + kComponentSize * place;
}
unsigned Next(void* component) { return Number(At<std::uint16_t>(component, kNext)); }
void SetNext(void* component, unsigned number) {
  std::uint16_t& field = At<std::uint16_t>(component, kNext);
  field = static_cast<std::uint16_t>((field & ~0x3FFU) | number);
}

// Under g_mutex. The least used place is given to a new one.
Speaker& SpeakerOf(void* component) {
  const std::uint32_t user = At<std::uint32_t>(component, kUser);
  Speaker* s = nullptr;
  for (Speaker& one : g_speakers)
    if (one.component == component) s = &one;
  if (s == nullptr) {
    s = g_speakers;
    for (Speaker& one : g_speakers)
      if (one.used < s->used) s = &one;
    *s = {};
    s->component = component;
    s->user = user;
  } else if (s->user != user) {
    s->user = user;
    s->frames.Clear();
    s->percent = 100;
    s->asked = 0;
  }
  s->used = ++g_turn;
  return *s;
}

Voice* FindVoice(void* ring) {
  for (const auto& slot : g_voices) {
    Voice* v = slot.load(std::memory_order_acquire);
    if (v == nullptr) return nullptr;
    if (v->ring.load(std::memory_order_acquire) == ring) return v;
  }
  return nullptr;
}

Voice& VoiceOf(void* ring, std::uint32_t user) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Voice* v = FindVoice(ring);
  if (v == nullptr) {
    int at = 0;
    while (at < kSpeakers && g_owned[at]) ++at;
    if (at < kSpeakers) {
      g_owned[at] = std::make_unique<Voice>();
      v = g_owned[at].get();
      g_voices[at].store(v, std::memory_order_release);
    } else {
      v = g_owned[0].get();
      for (const auto& one : g_owned)
        if (one->used < v->used) v = one.get();
      v->cushion.Clear();
    }
    v->user = user;
    v->ring.store(ring, std::memory_order_release);
  } else if (v->user != user) {
    v->user = user;
    v->cushion.Clear();
  }
  v->used = ++g_turn;
  return *v;
}

void AskLevel(void* system, void* component) {
  const LevelFn percentOf = g_levels.load(std::memory_order_acquire);
  if (percentOf == nullptr) return;
  const std::int64_t now = NowMs();
  std::uint32_t user;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Speaker& s = SpeakerOf(component);
    if (s.asked != 0 && now - s.asked < kAskMs) return;
    s.asked = now;
    user = s.user;
  }
  const int percent = percentOf(system, user);
  std::lock_guard<std::mutex> lock(g_mutex);
  Speaker& s = SpeakerOf(component);
  if (s.user == user) s.percent = percent;
}

void Report() {
  const std::int64_t now = NowMs();
  if (g_log == nullptr || now - g_reported < 60000) return;
  g_reported = now;
  CushionStats sum;
  std::size_t most = 0;
  for (const auto& slot : g_voices) {
    Voice* const v = slot.load(std::memory_order_acquire);
    if (v == nullptr) break;
    const CushionStats s = v->cushion.TakeStats();
    sum.dry += s.dry, sum.dropped += s.dropped, sum.skipped += s.skipped;
    most = std::max(most, v->cushion.Target());
  }
  const unsigned filled = g_filled.exchange(0), resumed = g_resumed.exchange(0);
  if (filled + resumed + sum.dry + sum.dropped + sum.skipped == 0) return;
  char line[256];
  std::snprintf(line, sizeof(line),
                "voice: since the last line: %u lost packets filled, %u times played on after a speaker's stall, %u cuts, "
                "%u ms without room, %u ms of catching up; longest cushion now %u ms",
                filled, resumed, sum.dry, static_cast<unsigned>(sum.dropped / kMs), static_cast<unsigned>(sum.skipped / kMs),
                static_cast<unsigned>(most / kMs));
  g_log(line);
}

}  // namespace

void OnReceive(void* system, std::uint32_t handle, const void* event, const void* sound, std::uint32_t bytes) {
  if (!g_on.load(std::memory_order_acquire)) return g_game.receive(system, handle, event, sound, bytes);
  std::uint16_t field;
  std::memcpy(&field, static_cast<const char*>(event) + kEventFrame, sizeof(field));
  const unsigned number = Number(field);
  void* const component = ComponentOf(system, handle);
  AskLevel(system, component);
  evr_clip::OnPacket(system, At<std::uint32_t>(component, kUser), number, sound, bytes);  // only for a moderator
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (SpeakerOf(component).frames.Resumes(number, Next(component))) {
      SetNext(component, number);
      At<float>(component, kWait) = kPatienceMs;
      g_resumed.fetch_add(1, std::memory_order_relaxed);
    }
  }
  const unsigned before = Next(component);
  g_game.receive(system, handle, event, sound, bytes);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    SpeakerOf(component).frames.Came(number, before, Next(component));
  }
  Report();
}

void OnDecode(void* system, std::uint32_t from, std::uint32_t to) {
  if (!g_on.load(std::memory_order_acquire)) return g_game.decode(system, from, to);
  for (std::uint32_t k = from; k < to; ++k) {
    void* const component = At<char*>(system, kComponents) + kComponentSize * k;
    // Once for what is there, and once more for each packet that was lost before more of it.
    for (int turn = 0; turn < 25; ++turn) {
      const unsigned before = Next(component);
      const bool speaks = before != kNone && At<std::uint32_t>(component, kTests) == 0;
      if (speaks) {
        std::lock_guard<std::mutex> lock(g_mutex);
        const bool lost = SpeakerOf(component).frames.IsLost(before);
        if (lost) At<float>(component, kWait) = 0.0f;
        else if (turn != 0) break;
      } else if (turn != 0) {
        break;
      }
      g_game.decode(system, k, k + 1);
      if (!speaks) break;
      std::lock_guard<std::mutex> lock(g_mutex);
      SpeakerOf(component).frames.Played(before, Next(component));
    }
  }
}

void OnDecoded(void* system, void* component, const Samples* samples) {
  if (!g_on.load(std::memory_order_acquire)) return g_game.decoded(system, component, samples);
  Samples now = *samples;
  int percent;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Speaker& s = SpeakerOf(component);
    percent = s.percent;
    if (now.count >= kMadeUp) {
      // The filler: as long as what was lost, and none when the speaker just stopped.
      if (!s.frames.IsGap(Next(component))) return;
      now.count = s.packet;
      g_filled.fetch_add(1, std::memory_order_relaxed);
    } else if (now.count != 0) {
      s.packet = now.count;
    }
  }
  g_game.decoded(system, component, &now);  // corrects the loudness in place
  evr_volume::Scale(now.data, static_cast<std::size_t>(now.count), percent);
  void* const ring = At<void*>(component, kRing);
  VoiceOf(ring, At<std::uint32_t>(component, kUser)).cushion.Push(now.data, static_cast<std::size_t>(now.count));
  // The game's own buffer stays empty: OnInput, its only reader, takes the sound from the cushion.
  const std::uint64_t written = At<std::uint64_t>(ring, kWritten);
  At<std::uint64_t>(ring, kWrittenSeen) = written;
  reinterpret_cast<std::atomic<std::uint64_t>*>(static_cast<char*>(ring) + kRead)->store(written, std::memory_order_release);
}

std::uint64_t OnInput(void* system, std::int16_t* out, std::uint64_t wanted, std::uint64_t handle) {
  if (!g_on.load(std::memory_order_acquire)) return g_game.input(system, out, wanted, handle);
  Voice* const v = FindVoice(At<void*>(ComponentOf(system, static_cast<std::uint32_t>(handle)), kRing));
  return v == nullptr ? 0 : v->cushion.Pull(out, static_cast<std::size_t>(wanted));
}

void SetLevels(LevelFn percentOf) { g_levels.store(percentOf, std::memory_order_release); }

void Start(void (*log)(const char* line)) {
  g_log = log;
  g_on.store(true, std::memory_order_release);
}

void ResetForTest() {
  for (auto& slot : g_voices) slot = nullptr;
  for (auto& one : g_owned) one.reset();
  for (Speaker& s : g_speakers) s = {};
  g_filled = g_resumed = 0;
  g_reported = 0;
  g_on = false;
  g_levels = nullptr;
  g_log = nullptr;
  g_game = {};
}

}  // namespace evr_voice
