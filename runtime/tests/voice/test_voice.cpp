// Voices at lost packets and slow frames: the hooks of voice/receiver.h around a stand-in with the game's own rules
// (CR15NetVoipReceiverCS as read in echovr.exe and libr15.so), once without them and once with.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "voice/cushion.h"
#include "voice/frames.h"
#include "voice/receiver.h"

namespace {

using namespace evr_voice;

struct Ring {  // the game's buffer
  void* allocator = nullptr;
  std::uint64_t capacity = 8192;
  std::int16_t* data = nullptr;
  std::uint64_t written = 0, read = 0;
  char pad[0x58] = {};
  std::uint64_t seen = 0;
};
static_assert(offsetof(Ring, written) == 0x18 && offsetof(Ring, read) == 0x20 && offsetof(Ring, seen) == 0x80);

struct Stand {
  alignas(8) char system[0x200] = {};
  alignas(8) char component[0x78] = {};
  std::uint16_t handles[2] = {0, 1};
  Ring ring;
  std::int16_t store[8192] = {};
  std::map<unsigned, std::vector<std::int16_t>> here;
  float now = 0, elapsed = 0, last = 0;
  int refused = 0;
  std::uint64_t lost = 0;  // samples pushed out of the game's buffer

  template <class T>
  T& C(std::size_t at) { return *reinterpret_cast<T*>(component + at); }
  unsigned Next() { return Number(C<std::uint16_t>(2)); }
  void SetNext(unsigned n) { C<std::uint16_t>(2) = static_cast<std::uint16_t>(0xA800 | n); }  // the upper bits are the game's

  Stand() {
    ring.data = store;
    *reinterpret_cast<void**>(system + 0xD0) = handles;
    *reinterpret_cast<std::uint16_t*>(system + 0xFC) = 1;
    *reinterpret_cast<void**>(system + 0x100) = component;
    C<std::uint32_t>(0x20) = 0x10003;
    C<Ring*>(0x38) = &ring;
    SetNext(kNone);
  }
};
Stand* g_stand = nullptr;

void GameReceive(void*, std::uint32_t, const void* event, const void* sound, std::uint32_t bytes) {
  Stand& s = *g_stand;
  std::uint16_t field;
  std::memcpy(&field, static_cast<const char*>(event) + 4, 2);
  const unsigned n = Number(field);
  if (s.Next() == kNone || s.now - s.C<float>(0x34) > 0.5f) s.SetNext(n);
  if (IsLate(n, s.Next())) { ++s.refused; return; }
  s.C<float>(0x34) = s.now;
  if (n == s.Next()) s.C<float>(0x30) = 120;
  else if (After(n, s.Next()) >= 25) { s.SetNext((n + kNumbers - 24) % kNumbers); s.C<float>(0x30) = 120; }
  auto* p = static_cast<const std::int16_t*>(sound);
  s.here[n].assign(p, p + bytes / 2);
}
void GameDecoded(void*, void*, const Samples* v) {
  Ring& r = g_stand->ring;
  const std::uint64_t used = r.written - r.read;
  if (used + v->count > r.capacity) { g_stand->lost += used + v->count - r.capacity; r.read += used + v->count - r.capacity; }
  for (std::uint64_t i = 0; i < v->count; ++i) r.data[(r.written + i) % r.capacity] = v->data[i];
  r.written += v->count;
}
std::uint64_t GameInput(void*, std::int16_t* out, std::uint64_t wanted, std::uint64_t) {
  Ring& r = g_stand->ring;
  const std::uint64_t got = std::min(wanted, r.written - r.read);
  for (std::uint64_t i = 0; i < got; ++i) out[i] = r.data[(r.read + i) % r.capacity];
  r.read += got;
  return got;
}
DecodedFn g_decoded = &GameDecoded;
void Play(std::vector<std::int16_t> pcm) {
  const Samples v{pcm.data(), pcm.size()};
  g_decoded(g_stand->system, g_stand->component, &v);
}
void Advance() { g_stand->SetNext((g_stand->Next() + 1) % kNumbers); g_stand->C<float>(0x30) = 120; }
void GameDecode(void*, std::uint32_t from, std::uint32_t to) {
  Stand& s = *g_stand;
  if (from >= to || s.Next() == kNone) return;
  if (s.now - s.C<float>(0x34) > 1.0f) { s.SetNext(kNone); return; }
  if (!s.here.count(s.Next())) {
    s.C<float>(0x30) -= s.elapsed;
    if (s.C<float>(0x30) <= 0) { Play(std::vector<std::int16_t>(5760, -7777)); Advance(); }
  }
  for (auto it = s.here.find(s.Next()); it != s.here.end(); it = s.here.find(s.Next())) {
    auto pcm = std::move(it->second);
    s.here.erase(it);
    Play(std::move(pcm));
    Advance();
  }
  for (auto it = s.here.begin(); it != s.here.end();) it = IsLate(it->first, s.Next()) ? s.here.erase(it) : std::next(it);
}

struct Case {
  float fps = 90;
  std::function<bool(unsigned)> lost = [](unsigned) { return false; };
  bool twice = false;                      // the server sends each packet again with the next one
  int speakerStall = 0, listenerStall = 0;  // ms, every 5 s
};
struct Result {
  int cuts = 0;           // times speech stopped
  double silence = 0;     // ms of silence while somebody spoke
  double heard = 0;       // % of what was said that was played
  double filler = 0;      // ms made up
  double lag = 0, end = 0;  // ms behind: at most, and at the end
};

// A minute of speech. Each sample says which 1 ms it belongs to, so that what was heard can be counted.
Result Run(const Case& c, bool fixed) {
  ResetForTest();
  Stand s;
  g_stand = &s;
  g_game = {&GameReceive, &GameDecode, &GameDecoded, &GameInput};
  Start(nullptr);
  g_decoded = fixed ? &OnDecoded : &GameDecoded;
  const ReceiveFn receive = fixed ? &OnReceive : &GameReceive;
  const DecodeFn decode = fixed ? &OnDecode : &GameDecode;
  const InputFn input = fixed ? &OnInput : &GameInput;
  constexpr int kEnd = 30000;
  std::vector<bool> heard(kEnd + 1);
  Result r;
  std::vector<unsigned> said, again;
  double frame = 0, lastFrame = 0;
  bool speaking = false, was = false;
  std::vector<std::int16_t> out(512);
  double pull = 0;
  auto stalled = [](int t, int ms) { return ms != 0 && t > 5000 && t % 5000 < ms; };
  auto send = [&](unsigned k) {
    std::int16_t pcm[960];
    for (int i = 0; i < 960; ++i) pcm[i] = static_cast<std::int16_t>(1000 + (k * 20 + i / 48));
    struct { std::uint32_t who; std::uint16_t number; } event{0x10003, static_cast<std::uint16_t>(k % kNumbers | 0x5400)};
    receive(s.system, 0x10000, &event, pcm, sizeof(pcm));
  };
  std::vector<unsigned> socket;
  for (int t = 0; t < kEnd; ++t) {
    s.now = static_cast<float>(t) / 1000;
    if (t % 20 == 0) said.push_back(static_cast<unsigned>(t / 20));
    if (!stalled(t, c.speakerStall)) {
      for (unsigned k : said) {
        for (unsigned old : again) if (!c.lost(old * 2 + 1)) socket.push_back(old);
        again.clear();
        if (!c.lost(k * 2)) socket.push_back(k);
        if (c.twice) again.push_back(k);
      }
      said.clear();
    }
    if (t >= frame && !stalled(t, c.listenerStall)) {
      s.elapsed = static_cast<float>(t - lastFrame);
      lastFrame = t;
      frame = t + 1000.0 / c.fps;
      for (unsigned k : socket) send(k);
      socket.clear();
      decode(s.system, 0, 1);
    }
    if (t >= pull) {
      pull += 512.0 / 48;
      const std::uint64_t got = input(s.system, out.data(), out.size(), 0x10000);
      if (got != 0) speaking = true;
      if (speaking && t > 1000) {
        r.silence += static_cast<double>(512 - got) / 48;
        if (got < 512 && !was) ++r.cuts;
        was = got < 512;
      }
      for (std::uint64_t i = 0; i < got; ++i) {
        if (out[i] == -7777) { r.filler += 1.0 / 48; continue; }
        const int ms = out[i] - 1000;
        // Where two pieces blend or fade a sample says nothing.
        if (ms < 0 || ms >= kEnd || i + 4 >= got || out[i] != out[i + 4]) continue;
        heard[static_cast<std::size_t>(ms)] = true;
        r.end = t - ms;
        if (t > 1000) r.lag = std::max(r.lag, r.end);
      }
    }
  }
  int n = 0;
  for (int i = 1000; i < kEnd - 1000; ++i) n += heard[static_cast<std::size_t>(i)];
  r.heard = 100.0 * n / (kEnd - 2000);
  g_stand = nullptr;
  return r;
}

std::function<bool(unsigned)> Loss(unsigned percent) {
  return [percent](unsigned n) {
    std::uint32_t x = (n + 1) * 2654435761U;
    x ^= x >> 15, x *= 0x85ebca6bU, x ^= x >> 13;
    return x % 100 < percent;
  };
}
struct Pair { Result was, now; };
Pair Both(const char* name, const Case& c) {
  const Pair p{Run(c, false), Run(c, true)};
  auto line = [&](const char* which, const Result& r) {
    std::printf("%-34s %-6s heard %5.1f %%  cuts %3d  silence %5.0f ms  made up %5.0f ms  behind %3.0f ms, at the end %3.0f\n", name, which,
                r.heard, r.cuts, r.silence, r.filler, r.lag, r.end);
  };
  line("before", p.was), line("after", p.now);
  return p;
}

TEST(Voice, NothingLostStaysWhole) {
  const Pair p = Both("nothing lost, 90 fps", {});
  EXPECT_GT(p.now.heard, 99.5);
  EXPECT_LE(p.now.cuts, 1);
  EXPECT_LT(p.now.lag, 130);
}
TEST(Voice, LostPacketsCostOnlyThemselves) {
  for (unsigned percent : {1U, 2U, 5U, 10U}) {
    Case c;
    c.lost = Loss(percent);
    const Pair p = Both((std::to_string(percent) + " % lost").c_str(), c);
    EXPECT_GT(p.now.heard, 100.0 - percent * 1.5 - 1.5);
    EXPECT_LT(p.now.filler, p.was.filler / 3);
    EXPECT_LE(p.now.silence, p.was.silence + 40);
    EXPECT_LT(p.now.lag, 260);
  }
}
TEST(Voice, SentTwiceNothingIsMissing) {
  for (unsigned percent : {2U, 5U, 10U}) {
    Case c;
    c.lost = Loss(percent), c.twice = true;
    const Pair p = Both((std::to_string(percent) + " % lost, each sent twice").c_str(), c);
    EXPECT_GT(p.now.heard, 97.5);
  }
}
TEST(Voice, SlowFrames) {
  for (float fps : {72.0f, 45.0f, 30.0f, 20.0f, 12.0f}) {
    Case c;
    c.fps = fps;
    const Pair p = Both((std::to_string(static_cast<int>(fps)) + " fps").c_str(), c);
    EXPECT_GT(p.now.heard, 98.5);
    EXPECT_LE(p.now.cuts, 5);
    EXPECT_LE(p.now.cuts, p.was.cuts + 2);
  }
}
TEST(Voice, TheListenersGameStandsStill) {
  for (int ms : {100, 200, 300, 400}) {
    Case c;
    c.listenerStall = ms;
    const Pair p = Both(("listener stalls " + std::to_string(ms) + " ms").c_str(), c);
    EXPECT_GT(p.now.heard, 97.0);
    EXPECT_GE(p.now.heard, p.was.heard - 0.5);
    EXPECT_LT(p.now.end, 300);
  }
}
TEST(Voice, TheSpeakersGameStandsStill) {
  for (int ms : {100, 200, 300, 400}) {
    Case c;
    c.speakerStall = ms;
    const Pair p = Both(("speaker stalls " + std::to_string(ms) + " ms").c_str(), c);
    EXPECT_GT(p.now.heard, 97.0);
    EXPECT_GE(p.now.heard, p.was.heard - 0.5);
    EXPECT_LT(p.now.filler, 1);
  }
}

TEST(VoiceFrames, OvertakenTwiceIsLost) {
  Frames f;
  f.Came(5, 5, 5);
  f.Played(5, 6);
  EXPECT_FALSE(f.IsGap(6));
  f.Came(7, 6, 6);
  EXPECT_TRUE(f.IsGap(6));
  EXPECT_FALSE(f.IsLost(6)) << "its copy may still come";
  f.Came(8, 6, 6);
  EXPECT_TRUE(f.IsLost(6));
  f.Came(6, 6, 6);
  EXPECT_FALSE(f.IsLost(6));
}
TEST(VoiceFrames, RoundTheEnd) {
  Frames f;
  f.Came(1021, 1021, 1021);
  f.Played(1021, 1022);
  f.Came(0, 1022, 1022);
  f.Came(1, 1022, 1022);
  EXPECT_TRUE(f.IsLost(1022));
  f.Played(1022, 2);
  EXPECT_FALSE(f.IsGap(2));
  EXPECT_TRUE(f.Resumes(3, 6));
  EXPECT_FALSE(f.Resumes(1, 6)) << "played already";
  EXPECT_FALSE(f.Resumes(kNone, 6));
  EXPECT_FALSE(f.Resumes(3, kNone));
}
TEST(VoiceCushion, AShortWordIsPlayedToo) {
  auto c = std::make_unique<Cushion>();
  std::vector<std::int16_t> in(960, 5000), out(480);
  c->Push(in.data(), in.size());
  std::size_t got = 0;
  for (int i = 0; i < 10; ++i) got += c->Pull(out.data(), out.size());
  EXPECT_EQ(got, 960U);
}
TEST(VoiceCushion, MoreThanFitsKeepsTheNewest) {
  auto c = std::make_unique<Cushion>();
  std::vector<std::int16_t> in(Cushion::kRoom + 100);
  for (std::size_t i = 0; i < in.size(); ++i) in[i] = static_cast<std::int16_t>(i);
  c->Push(in.data(), in.size());
  EXPECT_EQ(c->Waiting(), Cushion::kRoom);
  EXPECT_EQ(c->TakeStats().dropped, 100U);
}
TEST(VoiceReceiver, AnotherSpeakerInThePlaceStartsEmpty) {
  ResetForTest();
  Stand s;
  g_stand = &s;
  g_game = {&GameReceive, &GameDecode, &GameDecoded, &GameInput};
  Start(nullptr);
  std::vector<std::int16_t> in(1920, 5000), out(4000);
  const Samples v{in.data(), in.size()};
  OnDecoded(s.system, s.component, &v);
  EXPECT_EQ(s.ring.read, s.ring.written) << "the game's own buffer stays empty";
  s.C<std::uint32_t>(0x20) = 0x20004;
  in.assign(960, 100);
  const Samples w{in.data(), in.size()};
  OnDecoded(s.system, s.component, &w);
  std::size_t got = 0;
  for (int i = 0; i < 3; ++i) got += OnInput(s.system, out.data(), out.size(), 0x10000);
  EXPECT_EQ(got, 960U);
  g_stand = nullptr;
}

int g_asked = 0;
TEST(VoiceReceiver, EachSpeakerHasTheirOwnLevel) {
  ResetForTest();
  Stand s;
  g_stand = &s;
  g_game = {&GameReceive, &GameDecode, &GameDecoded, &GameInput};
  g_asked = 0;
  SetLevels([](void* system, std::uint32_t user) {
    ++g_asked;
    EXPECT_EQ(system, g_stand->system);
    return user == 0x10003 ? 50 : 100;
  });
  Start(nullptr);
  std::int16_t pcm[960] = {};
  struct { std::uint32_t who; std::uint16_t number; } event{0x10003, 0};
  for (int i = 0; i < 5; ++i, ++event.number) OnReceive(s.system, 0x10000, &event, pcm, sizeof(pcm));
  EXPECT_EQ(g_asked, 1) << "not at every packet";
  auto loud = [&] {
    std::vector<std::int16_t> in(1920, 5000), out(4000);
    const Samples v{in.data(), in.size()};
    OnDecoded(s.system, s.component, &v);
    for (int i = 0; i < 3; ++i)
      if (OnInput(s.system, out.data(), out.size(), 0x10000) > 960) return static_cast<int>(out[960]);
    return -1;
  };
  EXPECT_EQ(loud(), 2500);
  s.C<std::uint32_t>(0x20) = 0x20004;  // somebody else in the place
  EXPECT_EQ(loud(), 5000);
  g_stand = nullptr;
}

}  // namespace
