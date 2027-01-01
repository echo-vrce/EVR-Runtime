// tablet/clip.h: the last two minutes for a suspension. Above all: nobody else's voice is ever in the file.
#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "tablet/clip.h"
#include "tablet/volume_panel.h"

namespace evr_clip {
namespace {

using nlohmann::json;

struct Read {
  json head;
  struct One {
    std::uint32_t ms;
    unsigned kind, who;
    std::string bytes;
  };
  std::vector<One> all;
  std::size_t Count(unsigned kind, unsigned who) const {
    std::size_t n = 0;
    for (const One& o : all) n += o.kind == kind && o.who == who;
    return n;
  }
};
Read Open(const std::string& file) {
  Read r;
  EXPECT_EQ(file.substr(0, 8), "EVRCLIP1");
  if (file.size() < 12) return r;
  std::uint32_t n;
  std::memcpy(&n, &file[8], 4);
  r.head = json::parse(file.substr(12, n), nullptr, false);
  EXPECT_TRUE(r.head.is_object());
  std::size_t at = 12 + n;
  while (at + 8 <= file.size()) {
    Read::One o{};
    std::uint16_t size;
    std::memcpy(&o.ms, &file[at], 4), std::memcpy(&size, &file[at + 6], 2);
    o.kind = static_cast<unsigned char>(file[at + 4]), o.who = static_cast<unsigned char>(file[at + 5]);
    o.bytes = file.substr(at + 8, size);
    at += 8 + size;
    r.all.push_back(o);
  }
  EXPECT_EQ(at, file.size());
  return r;
}
constexpr Pose kPose{{1.5f, -2, 300}, {0, 0, 0, 1}, {0.25f, 0, 0}, {-0.25f, 0, 0}, {1, 0, 0, 0}, {0, 1, 0, 0}};

TEST(Clip, OnlyTheSuspendedPlayersVoice) {
  Recorder r;
  for (unsigned i = 0; i < 100; ++i) {
    const std::uint64_t ms = 5000 + i * 20;
    r.AddVoice(ms, 1, "Ann", i, "ANNS VOICE", 10);
    r.AddVoice(ms, 2, "Bob", i, "BOBS VOICE", 10);
    if (i % 5 == 0) r.AddPose(ms, 1, "Ann", kPose), r.AddPose(ms, 2, "Bob", kPose), r.AddPose(ms, 3, "C\"at", kPose);
  }
  const std::string file = r.Cut("Bob", "\"version\":1", 7000);
  EXPECT_EQ(file.find("ANNS VOICE"), std::string::npos);
  const Read c = Open(file);
  EXPECT_EQ(c.head, (json{{"version", 1}, {"ms", 2000}, {"players", {"Bob", "Ann", "C\"at"}}}));
  EXPECT_EQ(c.Count(2, 0), 100u);
  EXPECT_EQ(c.Count(2, 1) + c.Count(2, 2), 0u);
  EXPECT_EQ(c.Count(1, 0), 20u);
  EXPECT_EQ(c.Count(1, 1), 20u);
  std::int16_t v[21];
  ASSERT_EQ(c.all.front().bytes.size(), 12u) << "a packet's number and the packet";
  for (const auto& o : c.all)
    if (o.kind == 1) {
      ASSERT_EQ(o.bytes.size(), sizeof(v));
      std::memcpy(v, o.bytes.data(), sizeof(v));
      EXPECT_EQ(v[0], 150);
      EXPECT_EQ(v[2], 30000);
      EXPECT_EQ(v[6], 32767);
      EXPECT_EQ(v[7], 250);
      EXPECT_EQ(v[10], -250);
      EXPECT_EQ(v[13], 32767);
      EXPECT_EQ(v[18], 32767);
      break;
    }
}

TEST(Clip, NoClipOfNobodyOrOfTwo) {
  Recorder r;
  EXPECT_EQ(r.Cut("Bob", "", 1000), "");
  r.AddVoice(1000, 1, "Bob", 0, "x", 1);
  r.AddVoice(1100, 2, "Bob", 0, "y", 1), r.AddVoice(1200, 1, "Bob", 1, "x", 1);
  EXPECT_EQ(r.Cut("Bob", "", 1300), "") << "whose voice is it?";
  EXPECT_EQ(r.Cut("bob", "", 1300), "");
  EXPECT_EQ(r.Cut("", "", 1300), "");
  Recorder again;  // the same player with a new number in the next round
  again.AddVoice(1000, 1, "Bob", 0, "x", 1), again.AddPose(1000, 2, "Ann", kPose);
  again.AddVoice(9000, 7, "Bob", 0, "y", 1), again.AddPose(9000, 8, "Ann", kPose);
  const Read c = Open(again.Cut("Bob", "", 9500));
  EXPECT_EQ(c.head["players"], (json{"Bob", "Ann"}));
  EXPECT_EQ(c.Count(2, 0), 2u);
}

TEST(Clip, TwoMinutesAndNoMore) {
  Recorder r;
  std::string packet(120, 'p');
  std::uint64_t ms = 1000;
  // An hour with fourteen players of whom five talk all the time.
  for (; ms < 3601000; ms += 20)
    for (std::uint32_t u = 0; u < 14; ++u) {
      if (u < 5) r.AddVoice(ms, u, "Player" + std::to_string(u), 0, packet.data(), packet.size());
      if (ms % 100 == 0) r.AddPose(ms, u, "Player" + std::to_string(u), kPose);
    }
  EXPECT_LE(r.Bytes(), kMostBytes);
  const std::string file = r.Cut("Player2", "", ms);
  EXPECT_LE(file.size(), kMostUpload);
  const Read c = Open(file);
  EXPECT_EQ(c.head["ms"], 120000);
  EXPECT_NEAR(static_cast<double>(c.Count(2, 0)), 6000, 2);
  EXPECT_NEAR(static_cast<double>(c.Count(1, 3)), 1200, 2) << "ten times a second";
  EXPECT_NEAR(static_cast<double>(c.all.front().ms), 0, 100);
  EXPECT_LE(c.all.back().ms, 120000u);

  Recorder flood;  // whatever comes, the memory stays small
  const std::string big(1024, 'b');
  for (int i = 0; i < 40000; ++i) flood.AddVoice(1000 + static_cast<std::uint64_t>(i), 1, "Bob", 0, big.data(), big.size());
  EXPECT_LE(flood.Bytes(), kMostBytes);
  flood.AddVoice(90000, 1, "Bob", 0, std::string(2000, 'b').data(), 2000);
  EXPECT_LE(flood.Cut("Bob", "", 41000).size(), kMostUpload);
  flood.Clear();
  EXPECT_EQ(flood.Bytes(), 0u);
}

TEST(Clip, Disc) {
  Recorder r;
  r.AddPose(1000, 1, "Bob", kPose);
  Disc d{{1, -2, 50}, {0, 0, 0, 1}, 19.71f, false};
  for (std::uint64_t ms = 1000; ms < 2000; ms += 10) {
    if (ms == 1550) d.speed = 10.81f;  // a bounce
    r.AddDisc(ms, 0, d), d.at[2] += 0.1f;
  }
  const Disc rests{{3, 0, 0}, {0, 0, 0, 1}, 0, false};
  for (std::uint64_t ms = 1000; ms < 4000; ms += 10) r.AddDisc(ms, 1, rests);
  r.AddDisc(4000, 1, {{3, 0, 0}, {0, 0, 0, 1}, 0, true});
  r.AddDisc(4001, 99, d), r.AddDisc(4001, 2, {{NAN, 0, 0}, {0, 0, 0, 1}, 0, false});
  const Read c = Open(r.Cut("Bob", "", 4100));
  EXPECT_EQ(c.head["players"], (json{"Bob"})) << "a disc is no player";
  EXPECT_NEAR(static_cast<double>(c.Count(3, 0)), 26, 2);
  EXPECT_EQ(c.Count(3, 1), 4u) << "at rest once a second, and when it is taken";
  EXPECT_EQ(c.Count(3, 2), 0u);
  for (const auto& o : c.all) {
    if (o.kind != 3 || o.who != 0) continue;
    std::int16_t v[9];
    ASSERT_EQ(o.bytes.size(), sizeof(v));
    std::memcpy(v, o.bytes.data(), sizeof(v));
    EXPECT_EQ(v[0], 200);
    EXPECT_EQ(v[6], 32767);
    EXPECT_EQ(v[7], o.ms < 550 ? 19710 : 10810) << o.ms << ": a bounce is there at once";
    EXPECT_EQ(v[8], 0);
  }
}

// ---- the game's memory ----

struct Game {
  alignas(8) char voip[0x100] = {}, space[0x500] = {}, systems[6 * 16] = {}, players[0x200] = {}, pool[2 * 0x340] = {};
  alignas(8) char discs[0x200] = {}, disc[0x230] = {}, physics[0x200] = {}, bodies[2 * 0x78] = {}, body[0x100] = {};
  alignas(8) char own[0x200] = {}, me[2 * 24] = {}, actors[2 * 16] = {}, units[0x200] = {}, rows[2 * 24] = {}, unit[2 * 0x280] = {};
  std::uint16_t slots[4] = {0, 0, 1, 7};  // handle 1 is in slot 1
  char netGame = 0, transforms = 0;
  template <class T>
  static void Put(char* at, std::size_t offset, T v) { std::memcpy(at + offset, &v, sizeof(v)); }
  Game() {
    Put(voip, 0x80, &space), Put(voip, 0xB8, &netGame);
    Put(space, 0x420, &systems), Put<std::uint64_t>(space, 0x450, 6);
    Put<std::uint64_t>(systems, 0, 5), Put<std::uint64_t>(systems, 16, 0x999D680B6B01B67EULL), Put(systems, 24, &players);
    Put(players, 0xB8, &netGame), Put<std::uint16_t>(players, 0xFC, 2), Put(players, 0x100, &pool), Put(players, 0x140, &transforms);
    Put<std::uint64_t>(systems, 48, 0x84C65832F0B8B181ULL), Put(systems, 56, &discs);
    Put<std::uint16_t>(discs, 0xF4, 1), Put(discs, 0xF8, &disc), Put(discs, 0x148, &transforms), Put(discs, 0x150, &physics);
    Put<std::uint32_t>(disc, 0x08, 40), Put<std::uint32_t>(disc, 0x0C, 0x70001);
    Put(physics, 0xC8, &slots), Put(physics, 0xF8, &bodies);
    char* const b = bodies + 0x78;
    Put<std::uint16_t>(b, 0x06, 2), Put<float>(b, 0x0C, 1), Put(b, 0x20, &body);
    Put<float>(body, 0xC8, 4), Put<float>(body, 0xCC, -4);  // less the correction: 3, -4, 0
    // Who plays here: actor 0x500, whose body is the second one, turned a quarter to the left at 10, 2, 3.
    Put<std::uint64_t>(systems, 64, 0xA0F1C26FE59A20D4ULL), Put(systems, 72, &own);
    Put(own, 0xB8, &netGame), Put<std::uint16_t>(own, 0xFC, 1), Put(own, 0x100, &me), Put(own, 0x108, &actors);
    Put<std::uint32_t>(me, 0x04, 0x10003), Put<std::uint64_t>(actors, 0, 0x500);
    Put<std::uint64_t>(systems, 80, 0xEFE7A55EDEBAE6B6ULL), Put(systems, 88, &units);
    Put(units, 0xF8, &unit), Put(units, 0x110, &rows), Put<std::uint64_t>(units, 0x118, 2);
    Put<std::uint64_t>(rows, 0, 0x400), Put<std::uint64_t>(rows, 24, 0x500), Put<std::uint16_t>(rows, 24 + 0x10, 1);
    const float turned = std::sqrt(0.5f);
    const float in[4][10] = {{0, turned, 0, turned, 10, 2, 3, 1, 1, 1}, {0, 0, 0, 1, 0, 0.5f, 0, 1, 1, 1}, {0, 0, 0, 1, 1, 0.5f, 0, 1, 1, 1}, {0, turned, 0, turned, 0, 0, -1, 1, 1, 1}};
    for (std::size_t i = 0; i < 4; ++i) std::memcpy(unit + 0x280 + i * 0x30, in[i], sizeof(in[i]));
    for (int i = 0; i < 2; ++i) {
      char* const p = pool + i * 0x340;
      Put<std::uint32_t>(p, 0x04, 70 + static_cast<std::uint32_t>(i)), Put<std::uint32_t>(p, 0x38, 0x10001 + static_cast<std::uint32_t>(i));
      Put<std::uint16_t>(p, 0x4C, 0x3800);       // 0.5
      Put<std::uint16_t>(p, 0x52 + 2, 0xBC00);   // -1
      Put<float>(p, 0x3C + 8, 1);                // the body's upright turn: not the head's, which is its place's; the left hand has none yet
      Put<float>(p, 0x68, -1);                   // the right hand's
    }
  }
};
std::uint64_t g_ms = 0;

TEST(Clip, FromTheGame) {
  ResetForTest();
  Game g;
  auto& game = evr_volume::g_platform;
  const auto before = game;
  game.now = [] { return g_ms; };
  game.userName = [](void*, std::uint32_t user) -> const char* { return user == 0x10001 ? "Ann" : user == 0x10002 ? "Bob" : user == 0x10003 ? "Mod" : nullptr; };
  const auto run = [&] {
    for (int i = 0; i < 90; ++i, g_ms += 11) {
      OnFrame(g.voip);
      OnPacket(g.voip, 0x10002, static_cast<unsigned>(i), "abc", 3);
      OnPacket(g.voip, 0x10009, static_cast<unsigned>(i), "abc", 3);
    }
  };
  g_ms = 10000;
  Enable(true), run();
  EXPECT_EQ(Get().Bytes(), 0u) << "the platform has no places";
  Enable(false);
  Start([](const void*, std::uint32_t handle, float out[8]) {
    const float at[8] = {0, 1, 0, 0, static_cast<float>(handle), 2, 3, 1};
    std::memcpy(out, at, sizeof(at));
  });
  run();
  EXPECT_EQ(Get().Bytes(), 0u) << "nothing at all for who is no moderator";
  Enable(true), run();
  const Read c = Open(Get().Cut("Bob", "", g_ms));
  EXPECT_EQ(c.head["players"], (json{"Bob", "Mod", "Ann"})) << "who records is in it too";
  EXPECT_EQ(c.Count(1, 1), c.Count(1, 0));
  EXPECT_EQ(c.Count(2, 1), 0u) << "but not with a voice";
  EXPECT_EQ(c.Count(2, 0), 90u);
  EXPECT_EQ(c.Count(1, 0), 9u) << "ten times a second";
  EXPECT_NEAR(static_cast<double>(c.Count(3, 0)), 30, 1);
  for (const auto& o : c.all) {
    if (o.kind == 3) {
      std::uint16_t v[9];
      ASSERT_EQ(o.bytes.size(), sizeof(v));
      std::memcpy(v, o.bytes.data(), sizeof(v));
      EXPECT_EQ(v[0], 8000);
      EXPECT_EQ(v[7], 5000);
      EXPECT_EQ(v[8], 1);
    }
    if (o.kind == 1 && o.who == 1) {
      const int want[21] = {1000, 250, 300, 0, 23170, 0, 23170, 0, 0, -1000, -1000, -500, 0, 0, 23170, 0, 23170, 0, 32767, 0, 0};
      std::int16_t v[21];
      ASSERT_EQ(o.bytes.size(), sizeof(v));
      std::memcpy(v, o.bytes.data(), sizeof(v));
      for (int i = 0; i < 21; ++i) EXPECT_NEAR(v[i], want[i], 1) << i;
    }
    if (o.kind != 1 || o.who != 0) continue;
    std::int16_t v[21];
    ASSERT_EQ(o.bytes.size(), sizeof(v));
    std::memcpy(v, o.bytes.data(), sizeof(v));
    EXPECT_EQ(v[0], 7100);
    EXPECT_EQ(v[4], 32767) << "the head turns as its place does";
    EXPECT_EQ(v[5], 0);
    EXPECT_EQ(v[16], 32767);
    EXPECT_EQ(v[17], -32767);
    EXPECT_EQ(v[7], 500);
    EXPECT_EQ(v[11], -1000);
  }
  // Another game space at the same time has a disc 0 as well: a disc of its own in the recording.
  Game other;
  for (int i = 0; i < 90; ++i, g_ms += 11) OnFrame(g.voip), OnFrame(other.voip);
  const Read two = Open(Get().Cut("Bob", "", g_ms));
  EXPECT_GT(two.Count(3, 0), 20u);
  EXPECT_GT(two.Count(3, 1), 20u) << "not mixed into the first";
  // A body that is not there yet, or no list of bodies: everyone else is recorded as before.
  Get().Clear(), Game::Put<std::uint64_t>(g.actors, 0, 0x999), run();
  Game::Put<const void*>(g.units, 0x110, nullptr), run();
  const Read without = Open(Get().Cut("Bob", "", g_ms));
  EXPECT_EQ(without.head["players"], (json{"Bob", "Ann"}));
  EXPECT_GT(without.Count(1, 0), 15u);
  Game::Put<const void*>(g.space, 0x420, nullptr), run();
  Game::Put<const void*>(g.voip, 0x80, nullptr), run();
  Enable(false);
  EXPECT_EQ(Get().Bytes(), 0u) << "gone with the role";
  ResetForTest();
  game = before;
}

}  // namespace
}  // namespace evr_clip
