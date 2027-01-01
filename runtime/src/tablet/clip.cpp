#include "tablet/clip.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include "tablet/volume_panel.h"

namespace evr_clip {
namespace {

constexpr std::size_t kBlock = 64u << 10, kHead = 8, kMostTracks = 250, kMostPacket = 1024;
constexpr unsigned kPose = 1, kVoice = 2, kDisc = 3;

template <class T>
T At(const void* base, std::size_t offset) {
  T v;
  std::memcpy(&v, static_cast<const char*>(base) + offset, sizeof(v));
  return v;
}
template <class T>
void Put(std::string* to, T v) {
  to->append(reinterpret_cast<const char*>(&v), sizeof(v));
}

std::int16_t Small(float v, float scale) { return static_cast<std::int16_t>(std::lround(std::clamp(v * scale, -32767.0f, 32767.0f))); }

/// Names come from players.
std::string Quoted(std::string_view s) {
  std::string out = "\"";
  for (const char c : s) {
    if (c == '"' || c == '\\') out.push_back('\\');
    out.push_back(static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E ? '?' : c);
  }
  return out + "\"";
}

struct Record {
  std::uint32_t ms;
  unsigned kind, who;
  const unsigned char* bytes;
  std::size_t n;
};
template <class Fn>
void Each(const std::vector<unsigned char>& bytes, Fn&& fn) {
  for (std::size_t at = 0; at + kHead <= bytes.size();) {
    const Record r{At<std::uint32_t>(&bytes[at], 0), bytes[at + 4], bytes[at + 5], bytes.data() + at + kHead, At<std::uint16_t>(&bytes[at], 6)};
    fn(r);
    at += kHead + r.n;
  }
}

}  // namespace

int Recorder::TrackOf(std::uint32_t user, std::string_view name) {
  for (std::size_t i = tracks_.size(); i-- > 0;)
    if (tracks_[i].user == user && tracks_[i].name == name) return static_cast<int>(i);
  if (tracks_.size() >= kMostTracks) blocks_.clear(), tracks_.clear();  // hours in lobbies: begin anew
  tracks_.push_back({user, std::string(name)});
  return static_cast<int>(tracks_.size()) - 1;
}

/// With the lock held.
void Recorder::Add(std::uint64_t ms, unsigned kind, unsigned who, const void* a, std::size_t an, const void* b, std::size_t bn) {
  if (blocks_.empty()) start_ = ms;
  const std::size_t n = kHead + an + bn;
  if (blocks_.empty() || blocks_.back()->bytes.size() + n > kBlock) {
    std::size_t old = 0;
    while (old < blocks_.size() && (blocks_[old]->last + kLengthMs < ms || (blocks_.size() - old + 1) * kBlock > kMostBytes)) ++old;
    std::shared_ptr<Block> next = old > 0 && blocks_[0].use_count() == 1 ? std::move(blocks_[0]) : std::make_shared<Block>();
    blocks_.erase(blocks_.begin(), blocks_.begin() + static_cast<std::ptrdiff_t>(old));
    next->bytes.clear();
    next->bytes.reserve(kBlock);
    blocks_.push_back(std::move(next));
  }
  Block& block = *blocks_.back();
  block.last = ms;
  unsigned char head[kHead];
  const std::uint32_t t = static_cast<std::uint32_t>(ms - start_);
  const std::uint16_t size = static_cast<std::uint16_t>(an + bn);
  std::memcpy(head, &t, 4), head[4] = static_cast<unsigned char>(kind), head[5] = static_cast<unsigned char>(who), std::memcpy(head + 6, &size, 2);
  block.bytes.insert(block.bytes.end(), head, head + kHead);
  block.bytes.insert(block.bytes.end(), static_cast<const unsigned char*>(a), static_cast<const unsigned char*>(a) + an);
  if (bn != 0) block.bytes.insert(block.bytes.end(), static_cast<const unsigned char*>(b), static_cast<const unsigned char*>(b) + bn);
}

void Recorder::AddPose(std::uint64_t ms, std::uint32_t user, std::string_view name, const Pose& p) {
  const float* const all = p.at;
  for (int i = 0; i < 21; ++i)
    if (!std::isfinite(all[i])) return;
  std::int16_t v[21];
  for (int i = 0; i < 3; ++i) v[i] = Small(p.at[i], 100), v[7 + i] = Small(p.left[i], 1000), v[10 + i] = Small(p.right[i], 1000);
  for (int i = 0; i < 4; ++i) v[3 + i] = Small(p.turn[i], 32767), v[13 + i] = Small(p.leftTurn[i], 32767), v[17 + i] = Small(p.rightTurn[i], 32767);
  std::lock_guard<std::mutex> lock(mutex_);
  Add(ms, kPose, static_cast<unsigned>(TrackOf(user, name)), v, sizeof(v), nullptr, 0);
}

void Recorder::AddDisc(std::uint64_t ms, unsigned number, const Disc& d) {
  if (number >= kMostDiscs || !std::isfinite(d.speed)) return;
  for (int i = 0; i < 7; ++i)
    if (!std::isfinite(i < 3 ? d.at[i] : d.turn[i - 3])) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& last = discs_[number];
  float moved = 0;
  for (int i = 0; i < 3; ++i) moved += std::abs(d.at[i] - last.disc.at[i]);
  const bool rests = moved < 0.01f && d.speed < 0.05f && last.disc.speed < 0.05f;
  // A bounce or a throw: its moment matters more than the thirtieth of a second.
  const bool changed = d.held != last.disc.held || (!d.held && std::abs(d.speed - last.disc.speed) > 0.1f + 0.02f * last.disc.speed);
  if (last.ms != 0 && !changed && ms - last.ms < (rests ? kRestEveryMs : kDiscEveryMs)) return;
  last = {d, ms};
  std::int16_t v[9];
  for (int i = 0; i < 3; ++i) v[i] = Small(d.at[i], 200);
  for (int i = 0; i < 4; ++i) v[3 + i] = Small(d.turn[i], 32767);
  const std::uint16_t speed = static_cast<std::uint16_t>(std::lround(std::clamp(d.speed * 1000, 0.0f, 65535.0f))), held = d.held;
  std::memcpy(&v[7], &speed, 2), std::memcpy(&v[8], &held, 2);
  Add(ms, kDisc, number, v, sizeof(v), nullptr, 0);
}

void Recorder::AddVoice(std::uint64_t ms, std::uint32_t user, std::string_view name, unsigned number, const void* sound, std::size_t bytes) {
  if (sound == nullptr || bytes == 0 || bytes > kMostPacket) return;
  const std::uint16_t n = static_cast<std::uint16_t>(number);
  std::lock_guard<std::mutex> lock(mutex_);
  Add(ms, kVoice, static_cast<unsigned>(TrackOf(user, name)), &n, sizeof(n), sound, bytes);
}

std::string Recorder::Cut(std::string_view name, const std::string& about, std::uint64_t ms) const {
  // The blocks that are full do not change any more: only the last one is copied while the game waits.
  std::vector<std::shared_ptr<const Block>> blocks;
  std::vector<Track> tracks;
  std::uint64_t start = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (blocks_.empty()) return "";
    blocks.assign(blocks_.begin(), blocks_.end() - 1);
    blocks.push_back(std::make_shared<Block>(*blocks_.back()));
    tracks = tracks_;
    start = start_;
  }
  const std::uint64_t from = std::max(start, ms > kLengthMs ? ms - kLengthMs : 0) - start;
  struct Range {
    std::uint32_t first = ~0u, last = 0;
    bool here = false;
  };
  std::vector<Range> seen(tracks.size());
  for (const auto& b : blocks)
    Each(b->bytes, [&](const Record& r) {
      if (r.ms < from || r.kind == kDisc || r.who >= seen.size()) return;
      Range& one = seen[r.who];
      one.here = true, one.first = std::min(one.first, r.ms), one.last = std::max(one.last, r.ms);
    });
  // Another lobby gives the same player another number. Two at the same time are two players: whose voice is it?
  std::vector<int> place(tracks.size(), -1);
  std::string players;
  std::vector<Range> mine;
  int count = 1;
  for (std::size_t i = 0; i < tracks.size(); ++i) {
    if (!seen[i].here) continue;
    if (tracks[i].name == name) {
      for (const Range& o : mine)
        if (seen[i].first <= o.last && o.first <= seen[i].last) return "";
      mine.push_back(seen[i]);
      place[i] = 0;
      continue;
    }
    for (std::size_t k = 0; k < i && place[i] < 0; ++k)
      if (place[k] > 0 && tracks[k].name == tracks[i].name) place[i] = place[k];
    if (place[i] < 0) place[i] = count++, players += "," + Quoted(tracks[i].name);
  }
  if (mine.empty()) return "";
  const std::string json = "{" + about + (about.empty() ? "" : ",") + "\"ms\":" + std::to_string(ms - start - from) + ",\"players\":[" + Quoted(name) + players + "]}";
  // A full lobby with a long talk is too much: then everyone's places come less often.
  for (std::uint32_t every : {0u, 200u, 400u, 1000u}) {
    std::string out = "EVRCLIP1";
    Put(&out, static_cast<std::uint32_t>(json.size()));
    out += json;
    std::vector<std::uint32_t> last(place.size(), ~0u);
    for (const auto& b : blocks) Each(b->bytes, [&](const Record& r) {
      const bool disc = r.kind == kDisc;
      if (r.ms < from || (!disc && (r.who >= place.size() || place[r.who] < 0))) return;
      if (r.kind == kVoice && place[r.who] != 0) return;
      if (r.kind == kPose && every != 0) {
        if (last[r.who] == r.ms / every) return;
        last[r.who] = r.ms / every;
      }
      Put(&out, static_cast<std::uint32_t>(r.ms - from));
      Put(&out, static_cast<std::uint8_t>(r.kind)), Put(&out, static_cast<std::uint8_t>(disc ? r.who : static_cast<unsigned>(place[r.who])));
      Put(&out, static_cast<std::uint16_t>(r.n));
      out.append(reinterpret_cast<const char*>(r.bytes), r.n);
    });
    if (out.size() <= kMostUpload) return out;
  }
  return "";
}

void Recorder::Clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  blocks_.clear(), blocks_.shrink_to_fit(), tracks_.clear();
  for (auto& d : discs_) d = {};
}

std::size_t Recorder::Bytes() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return blocks_.size() * kBlock;
}

// ---- the game ----

namespace {

// Alike on PC and Quest. The game's space: its component systems, {name, system} each.
constexpr std::size_t kSpace = 0x80, kNetGame = 0xB8, kSystems = 0x420, kSystemCount = 0x450;
constexpr std::uint64_t kRemotePlayers = 0x999D680B6B01B67EULL, kFrisbees = 0x84C65832F0B8B181ULL;  // R14RemotePlayer, R14Frisbee
// CR15RemotePlayerCS, and a player
constexpr std::size_t kCount = 0xFC, kPlayers = 0x100, kTransforms = 0x140, kPlayerSize = 0x340;
constexpr std::size_t kTransform = 0x04, kUser = 0x38, kLeft = 0x4C, kRight = 0x52, kLeftTurn = 0x58, kRightTurn = 0x68;
// Who plays here is no remote player. CR15PlayerBroadcasterCS has them, with their actor; CR15EchoUnitCS has the actor's body:
// its place, then the head's and both hands' in it, each a turn, a place and a size.
constexpr std::uint64_t kBroadcasters = 0xA0F1C26FE59A20D4ULL, kEchoUnits = 0xEFE7A55EDEBAE6B6ULL;  // R14PlayerBroadcaster, R15EchoUnit
constexpr std::size_t kActors = 0x108, kOwnSize = 24, kOwnUser = 0x04, kUnitRows = 0x110, kUnitRowCount = 0x118, kUnitRowSize = 24;
constexpr std::size_t kUnitRowSlot = 0x10, kUnitSize = 0x280, kPlaceSize = 0x30;
// Any component system: a handle's slot, and its slots. CR15FrisbeeCS, and a disc; CPhysicsCS, and a body's component.
constexpr std::size_t kSlots = 0xC8, kRows = 0xF8, kDiscCount = 0xF4, kDiscTransforms = 0x148, kDiscPhysics = 0x150, kDiscSize = 0x230;
constexpr std::size_t kDiscTransform = 0x08, kDiscBody = 0x0C, kBodySize = 0x78, kHeld = 0x06, kAway = 0x0C, kBody = 0x20, kVelocity = 0xC8;

std::atomic<PlaceFn> g_place{nullptr};
std::atomic<bool> g_on{false};
std::atomic<std::uint64_t> g_last{0};

const void* SystemOf(const void* any, std::uint64_t name) {
  const void* const space = At<const void*>(any, kSpace);
  if (space == nullptr) return nullptr;
  const char* const rows = At<const char*>(space, kSystems);
  const std::uint64_t count = At<std::uint64_t>(space, kSystemCount);
  for (std::uint64_t i = 0; rows != nullptr && count <= 4096 && i < count; ++i)
    if (At<std::uint64_t>(rows, i * 16) == name) return At<const void*>(rows, i * 16 + 8);
  return nullptr;
}

/// A turn from the game; `to` stays when it is none (nobody's hand yet).
void Turn(const void* from, float to[4]) {
  float q[4];
  std::memcpy(q, from, sizeof(q));
  const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
  if (n > 0.8f && n < 1.2f) std::memcpy(to, q, sizeof(q));
}

float Half(std::uint16_t h) {
  const int exponent = h >> 10 & 31;
  const float v = exponent == 0 ? 0 : std::ldexp(1.0f + static_cast<float>(h & 1023) / 1024, exponent - 15);
  return (h & 0x8000) != 0 ? -v : v;
}

/// A disc's number in the recording. A lobby has more than one game space, each with discs of its own that count from 0.
unsigned NumberOf(const void* system, unsigned disc, std::uint64_t now) {
  static std::mutex mutex;
  static struct {
    const void* system;
    unsigned disc;
    std::uint64_t seen;
  } all[kMostDiscs] = {};
  std::lock_guard<std::mutex> lock(mutex);
  unsigned free = kMostDiscs;
  for (unsigned i = 0; i < kMostDiscs; ++i) {
    const bool old = all[i].system == nullptr || now - all[i].seen > 2000;
    if (!old && all[i].system == system && all[i].disc == disc) return all[i].seen = now, i;
    if (old && free == kMostDiscs) free = i;
  }
  if (free < kMostDiscs) all[free] = {system, disc, now};
  return free;  // kMostDiscs: too many, not recorded
}

/// The discs, with the speed CR15FrisbeeCS::Speed gives: the body's velocity without the part that only corrects its place
/// after the network. What other records say about it jumps.
void Discs(const void* any, PlaceFn place, std::uint64_t now) {
  const void* const system = SystemOf(any, kFrisbees);
  if (system == nullptr) return;
  const void *const transforms = At<const void*>(system, kDiscTransforms), *const physics = At<const void*>(system, kDiscPhysics);
  const char* const discs = At<const char*>(system, kRows);
  const unsigned count = At<std::uint16_t>(system, kDiscCount);
  if (transforms == nullptr || physics == nullptr || discs == nullptr || count > 64) return;
  const char *const slots = At<const char*>(physics, kSlots), *const bodies = At<const char*>(physics, kRows);
  if (slots == nullptr || bodies == nullptr) return;
  for (unsigned i = 0; i < count; ++i) {
    const char* const d = discs + i * kDiscSize;
    const std::uint32_t transform = At<std::uint32_t>(d, kDiscTransform), body = At<std::uint32_t>(d, kDiscBody) & 0xFFFF;
    if ((transform & 0xFFFF) == 0xFFFF || body == 0xFFFF) continue;
    const char* const b = bodies + At<std::uint16_t>(slots, body * 4) * kBodySize;
    const char* const moves = At<const char*>(b, kBody);
    if (moves == nullptr) continue;
    float at[8], sum = 0;
    place(transforms, transform, at);
    Disc disc{};
    std::memcpy(disc.turn, at, sizeof(disc.turn)), std::memcpy(disc.at, at + 4, sizeof(disc.at));
    for (std::size_t k = 0; k < 3; ++k) {
      const float v = At<float>(moves, kVelocity + 4 * k) - At<float>(b, kAway + 4 * k);
      sum += v * v;
    }
    disc.speed = std::sqrt(sum), disc.held = (At<std::uint16_t>(b, kHeld) & 2) != 0;
    Get().AddDisc(now, NumberOf(system, i, now), disc);
  }
}

/// A turn and a place within those of `in`, as CTransfQ::Append has it.
struct Spot {
  float turn[4], at[3], size[3];
};
Spot Within(const Spot& in, const Spot& s) {
  const auto cross = [](const float* a, const float* b, std::size_t k) { return a[(k + 1) % 3] * b[(k + 2) % 3] - a[(k + 2) % 3] * b[(k + 1) % 3]; };
  const float *const q = in.turn, *const p = s.turn;
  Spot out = s;
  float v[3], t[3];
  for (std::size_t k = 0; k < 3; ++k) v[k] = s.at[k] * in.size[k];
  for (std::size_t k = 0; k < 3; ++k) t[k] = 2 * cross(q, v, k);
  for (std::size_t k = 0; k < 3; ++k) {
    out.at[k] = in.at[k] + v[k] + q[3] * t[k] + cross(q, t, k);
    out.turn[k] = q[3] * p[k] + p[3] * q[k] + cross(q, p, k);
  }
  out.turn[3] = q[3] * p[3] - q[0] * p[0] - q[1] * p[1] - q[2] * p[2];
  return out;
}

/// `system`: the voices or the players, both hold it.
const char* NameOf(const void* system, std::uint32_t user) {
  void* const netGame = At<void*>(system, kNetGame);
  const auto name = evr_volume::g_platform.userName;
  const char* const is = netGame != nullptr && name != nullptr ? name(netGame, user) : nullptr;
  return is != nullptr && *is != 0 ? is : nullptr;
}

/// Who plays here, as the game sends them to the others: the body's turn for the head's, the hands from the head.
void Own(const void* any, std::uint64_t now) {
  const void *const own = SystemOf(any, kBroadcasters), *const units = SystemOf(any, kEchoUnits);
  if (own == nullptr || units == nullptr) return;
  const char *const all = At<const char*>(own, kPlayers), *const actors = At<const char*>(own, kActors);
  const char *const rows = At<const char*>(units, kUnitRows), *const bodies = At<const char*>(units, kRows);
  const unsigned count = At<std::uint16_t>(own, kCount);
  const std::uint64_t many = At<std::uint64_t>(units, kUnitRowCount);
  if (all == nullptr || actors == nullptr || rows == nullptr || bodies == nullptr || count > 64 || many > 256) return;
  for (unsigned i = 0; i < count; ++i) {
    const std::uint32_t user = At<std::uint32_t>(all, i * kOwnSize + kOwnUser);
    const char* const name = NameOf(own, user);
    if (name == nullptr) continue;
    std::uint64_t row = 0;
    while (row < many && At<std::uint64_t>(rows, row * kUnitRowSize) != At<std::uint64_t>(actors, i * 16)) ++row;
    if (row == many) continue;
    const char* const b = bodies + At<std::uint16_t>(rows, row * kUnitRowSize + kUnitRowSlot) * kUnitSize;
    const Spot body = At<Spot>(b, 0), head = Within(body, At<Spot>(b, kPlaceSize));
    const Spot left = Within(body, At<Spot>(b, 2 * kPlaceSize)), right = Within(body, At<Spot>(b, 3 * kPlaceSize));
    Pose pose{};
    pose.turn[3] = pose.leftTurn[3] = pose.rightTurn[3] = 1;
    Turn(body.turn, pose.turn), Turn(left.turn, pose.leftTurn), Turn(right.turn, pose.rightTurn);
    for (std::size_t k = 0; k < 3; ++k) pose.at[k] = head.at[k], pose.left[k] = left.at[k] - head.at[k], pose.right[k] = right.at[k] - head.at[k];
    Get().AddPose(now, user, name, pose);
  }
}

}  // namespace

Recorder& Get() {
  static Recorder& all = *new Recorder();  // never destroyed: other threads may still be in it when the game ends
  return all;
}

void Start(PlaceFn place) { g_place.store(place, std::memory_order_release); }

void Enable(bool on) {
  if (g_on.load(std::memory_order_relaxed) == on) return;
  g_on.store(on, std::memory_order_release);
  if (!on) Get().Clear();
}

void OnPacket(void* voip, std::uint32_t user, unsigned number, const void* sound, std::uint32_t bytes) {
  if (!g_on.load(std::memory_order_acquire) || g_place.load(std::memory_order_acquire) == nullptr) return;
  if (const char* const name = NameOf(voip, user)) Get().AddVoice(evr_volume::g_platform.now(), user, name, number, sound, bytes);
}

void OnFrame(const void* any) {
  if (!g_on.load(std::memory_order_acquire)) return;
  const PlaceFn place = g_place.load(std::memory_order_acquire);
  if (place == nullptr) return;
  const std::uint64_t now = evr_volume::g_platform.now();
  Discs(any, place, now);
  std::uint64_t last = g_last.load(std::memory_order_relaxed);
  if (now - last < kPoseEveryMs) return;
  const void* const system = SystemOf(any, kRemotePlayers);
  if (system == nullptr || !g_last.compare_exchange_strong(last, now)) return;
  Own(any, now);
  const void* const transforms = At<const void*>(system, kTransforms);
  const char* const players = At<const char*>(system, kPlayers);
  const unsigned count = At<std::uint16_t>(system, kCount);
  if (transforms == nullptr || players == nullptr || count > 64) return;
  for (unsigned i = 0; i < count; ++i) {
    const char* const p = players + i * kPlayerSize;
    const std::uint32_t user = At<std::uint32_t>(p, kUser), transform = At<std::uint32_t>(p, kTransform);
    const char* const name = NameOf(system, user);
    if (name == nullptr || (transform & 0xFFFF) == 0xFFFF) continue;
    float at[8];
    place(transforms, transform, at);
    Pose pose{};
    pose.leftTurn[3] = pose.rightTurn[3] = 1;
    std::memcpy(pose.turn, at, sizeof(pose.turn)), std::memcpy(pose.at, at + 4, sizeof(pose.at));
    // The place's own turn is the head's. What the player has at 0x3C is the upright body's: it only follows the turning.
    Turn(p + kLeftTurn, pose.leftTurn), Turn(p + kRightTurn, pose.rightTurn);
    for (std::size_t k = 0; k < 3; ++k) pose.left[k] = Half(At<std::uint16_t>(p, kLeft + 2 * k)), pose.right[k] = Half(At<std::uint16_t>(p, kRight + 2 * k));
    Get().AddPose(now, user, name, pose);
  }
}

void ResetForTest() {
  g_on = false;
  g_last = 0;
  g_place = nullptr;
  Get().Clear();
}

}  // namespace evr_clip
