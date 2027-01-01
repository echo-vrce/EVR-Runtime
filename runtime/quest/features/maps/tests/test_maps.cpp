// lobby_swap.h and maps_rules.h. Runs on any host. With EVRQ_MANIFESTS set to a folder holding combat-without,
// combat-with, alone-without and alone-with (the merged manifests without and with the real Christmas pack, decompressed,
// in the Quest's layout; Echo's data, never in git) it also plans the real lobby.
#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <iterator>

#include "features/maps/lobby_smoke.h"
#include "features/maps/lobby_swap.h"
#include "features/maps/maps_rules.h"

using namespace evr::quest::maps;

namespace {
struct Res {
    uint64_t type, name;
    uint32_t block, offset, size;
};
struct Blk {
    uint32_t package, offset, packed, size;
};
// A manifest in the layout manifest_merge.h describes.
Bytes Manifest(uint32_t packages, const std::vector<Res>& res, std::vector<Blk> blocks) {
    for (uint32_t p = 0; p < packages; ++p) blocks.push_back({p, 1000 + p, 0, 0});
    blocks.push_back({0, 0, 0, 0});
    Bytes m(0xC0 + 72 * res.size() + 16 * blocks.size(), 0);
    std::memcpy(m.data(), &packages, 4);
    const uint64_t counts[3] = {res.size(), res.size(), blocks.size()};
    const uint64_t per[3] = {32, 40, 16};
    for (int s = 0; s < 3; ++s) {
        const uint64_t len = per[s] * counts[s];
        std::memcpy(m.data() + 0x10 + 0x40 * s, &len, 8);
        std::memcpy(m.data() + 0x30 + 0x40 * s, &counts[s], 8);
        std::memcpy(m.data() + 0x38 + 0x40 * s, &counts[s], 8);
    }
    uint8_t* r = m.data() + 0xC0;
    uint8_t* i = r + 32 * res.size();
    for (const Res& e : res) {
        std::memcpy(r, &e.type, 8), std::memcpy(r + 8, &e.name, 8), std::memcpy(r + 16, &e.block, 12);
        std::memcpy(i, &e.type, 8), std::memcpy(i + 8, &e.name, 8), std::memcpy(i + 16, &e.size, 4);
        r += 32, i += 40;
    }
    std::memcpy(i, blocks.data(), 16 * blocks.size());
    return m;
}
Bytes Base() {
    return Manifest(1, {{1, 10, 0, 0, 50}, {1, kLobbyLowspec, 0, 50, 60}, {2, kLobbyLowspec, 1, 0, 70}, {3, 30, 1, 70, 5}},
                    {{0, 0, 40, 110}, {0, 40, 40, 75}});
}
Bytes Pack() {  // package 1 is its own
    return Manifest(2, {{1, 10, 0, 0, 50}, {1, kLobbyLowspec, 2, 0, 61}, {2, kLobbyLowspec, 2, 61, 71}, {4, 40, 2, 132, 9}},
                    {{0, 0, 40, 110}, {0, 40, 40, 75}, {1, 0, 90, 141}});
}
std::vector<Entry> Table(const Plan& p, Side side, uint32_t moved) {
    std::vector<Entry> t;
    for (const Swap& s : p) t.push_back(InTable(side == Side::kStock ? s.stock : s.christmas, moved));
    return t;
}
Bytes File(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), {});
}
}  // namespace

TEST(LobbySwap, DormantIsTheInstalledLobby) {
    evr_combat::MergeResult with;
    std::string why;
    ASSERT_TRUE(evr_combat::MergeOwnResources(Base(), Pack(), 1, &with, &why)) << why;
    Bytes dormant;
    Plan plan;
    ASSERT_TRUE(PlanLobby(Base(), with.manifest, &dormant, &plan, &why)) << why;
    EXPECT_EQ(plan.size(), 2u);  // the new entry (4, 40) needs no switch
    ASSERT_EQ(dormant.size(), with.manifest.size());
    // Every entry of the installed manifest reads the same in the dormant one, and the new one is there.
    evr_combat::RawManifest b, d;
    const Bytes base = Base();
    ASSERT_TRUE(evr_combat::ReadRawManifest(base, &b));
    ASSERT_TRUE(evr_combat::ReadRawManifest(dormant, &d));
    EXPECT_EQ(d.resources, 5u);
    EXPECT_EQ(d.packages, 2u);
    EXPECT_EQ(std::memcmp(b.res, d.res, 32 * b.resources), 0);
    EXPECT_EQ(std::memcmp(b.info, d.info, 40 * b.resources), 0);
}
TEST(LobbySwap, RefusesWhatIsNotTheLobby) {
    Bytes d;
    Plan p;
    std::string why;
    EXPECT_FALSE(PlanLobby(Base(), Base(), &d, &p, &why));
    EXPECT_FALSE(PlanLobby(Base(), Bytes(10), &d, &p, &why));
    evr_combat::MergeResult with;
    const Bytes other = Manifest(2, {{1, 10, 2, 0, 50}}, {{0, 0, 40, 110}, {0, 40, 40, 75}, {1, 0, 90, 141}});
    ASSERT_TRUE(evr_combat::MergeOwnResources(Base(), other, 1, &with, &why));
    EXPECT_FALSE(PlanLobby(Base(), with.manifest, &d, &p, &why));
}
TEST(LobbySwap, TheTableMustBeWhollyOnOneSide) {
    evr_combat::MergeResult with;
    std::string why;
    ASSERT_TRUE(evr_combat::MergeOwnResources(Base(), Pack(), 1, &with, &why));
    Bytes d;
    Plan p;
    ASSERT_TRUE(PlanLobby(Base(), with.manifest, &d, &p, &why));
    uint32_t moved = 0;
    EXPECT_EQ(SideOf(p, Table(p, Side::kStock, 0), &moved), Side::kStock);
    EXPECT_EQ(moved, 0u);
    EXPECT_EQ(SideOf(p, Table(p, Side::kChristmas, 321), &moved), Side::kChristmas);
    EXPECT_EQ(moved, 321u);
    auto mixed = Table(p, Side::kStock, 0);
    mixed[1] = Table(p, Side::kChristmas, 0)[1];
    EXPECT_EQ(SideOf(p, mixed, &moved), Side::kNeither);
    auto info = Table(p, Side::kStock, 0);
    info[0].info[3] ^= 1;
    EXPECT_EQ(SideOf(p, info, &moved), Side::kNeither);
    EXPECT_EQ(SideOf(p, {}, &moved), Side::kNeither);
}
TEST(LobbySwap, PlanOnDisk) {
    Plan p(3), q;
    std::memset(static_cast<void*>(p.data()), 0x5a, 3 * sizeof(Swap));
    const std::string s = PlanBytes(p);
    ASSERT_TRUE(ReadPlan(s, &q));
    EXPECT_EQ(PlanBytes(q), s);
    EXPECT_FALSE(ReadPlan("", &q));
    EXPECT_FALSE(ReadPlan(PlanBytes({}), &q));
    EXPECT_FALSE(ReadPlan(s.substr(0, s.size() - 1), &q));
    EXPECT_FALSE(ReadPlan("X" + s.substr(1), &q));
}
TEST(LobbySwap, TheRealPacks) {
    const char* dir = std::getenv("EVRQ_MANIFESTS");
    if (dir == nullptr) GTEST_SKIP() << "EVRQ_MANIFESTS not set";
    for (const std::string which : {"combat", "alone"}) {
        const Bytes without = File(std::string(dir) + "/" + which + "-without"), with = File(std::string(dir) + "/" + which + "-with");
        ASSERT_FALSE(without.empty() || with.empty()) << which;
        Bytes d, d2;
        Plan p, p2;
        std::string why;
        ASSERT_TRUE(PlanLobby(without, with, &d, &p, &why)) << which << ": " << why;
        std::printf("%s: %zu entries switch\n", which.c_str(), p.size());
        for (const Swap& s : p) EXPECT_FALSE(s.stock == s.christmas);
        // The dormant one plans to nothing: it holds no changed entry any more.
        EXPECT_FALSE(PlanLobby(without, d, &d2, &p2, &why));
    }
}

TEST(Season, OverNewYearAndInOneYear) {
    EXPECT_TRUE(InSeason("12-01", "01-07", 12, 21));
    EXPECT_TRUE(InSeason("12-01", "01-07", 1, 7));
    EXPECT_FALSE(InSeason("12-01", "01-07", 1, 8));
    EXPECT_FALSE(InSeason("12-01", "01-07", 11, 30));
    EXPECT_TRUE(InSeason("12-01", "12-31", 12, 31));
    EXPECT_FALSE(InSeason("12-01", "12-31", 1, 1));
    EXPECT_TRUE(InSeason("", "", 7, 1));
    EXPECT_FALSE(InSeason("12-01", "", 12, 2));
    EXPECT_FALSE(InSeason("13-01", "01-07", 12, 2));
    EXPECT_FALSE(InSeason("12-01x", "01-07", 12, 2));
}
TEST(Trial, TwoDeathsInARowTurnItOff) {
    Trial t = AtStart(BeforeLoad({}, "a"), "a");
    EXPECT_FALSE(evr_maps::ChristmasOff(t.guard, "a"));
    t = AtStart(ReadTrial(WriteTrial(BeforeLoad(t, "a"))), "a");
    EXPECT_TRUE(evr_maps::ChristmasOff(t.guard, "a"));
    EXPECT_FALSE(evr_maps::ChristmasOff(t.guard, "b"));  // a new pack gets another go
    EXPECT_TRUE(t.loading.empty());
}
TEST(Trial, ALobbyThatRanClearsIt) {
    Trial t = AtStart(BeforeLoad({}, "a"), "a");
    t = Survived(BeforeLoad(t, "a"));
    t = AtStart(BeforeLoad(t, "a"), "a");
    EXPECT_FALSE(evr_maps::ChristmasOff(t.guard, "a"));
    EXPECT_EQ(AtStart(t, "a").deaths, t.deaths);  // a start without a note changes nothing
}
TEST(Trial, AnotherPackStartsClean) {
    Trial t = AtStart(BeforeLoad({}, "a"), "a");
    t = AtStart(BeforeLoad(t, "a"), "b");
    EXPECT_EQ(t.deaths, 0);
    EXPECT_FALSE(evr_maps::ChristmasOff(t.guard, "b"));
}
TEST(Trial, LeftBeforeItLoadedIsNoDeath) {
    Trial t = AtStart(BeforeLoad({}, "a"), "a");
    EXPECT_EQ(t.deaths, 1);
    t = AtStart(LeftEarly(BeforeLoad(t, "a")), "a");
    EXPECT_EQ(t.deaths, 1);
    EXPECT_FALSE(evr_maps::ChristmasOff(t.guard, "a"));
}

TEST(Trial, APlayerWhoQuitsIsNoDeath) {
    EXPECT_FALSE(Away("0\n"));
    EXPECT_FALSE(Away(""));  // not known
    EXPECT_FALSE(Away("100"));
    EXPECT_TRUE(Away("900\n"));
    EXPECT_TRUE(PlayerLeft(true, 300));
    EXPECT_FALSE(PlayerLeft(false, 300));    // in front: a game that ends here crashed
    EXPECT_FALSE(PlayerLeft(true, 20000));   // the picture had hung before the player closed it
}
TEST(Trial, WhatTheOldRulesTurnedOffGetsAnotherGo) {
    const Trial old = ReadTrial(R"({"christmas_off_for":"a","deaths":1,"loading":"a","reason":"the game died in it 2 times in a row"})");
    EXPECT_FALSE(evr_maps::ChristmasOff(old.guard, "a"));
    EXPECT_TRUE(old.loading.empty() && old.deaths == 0);
    // 1.0.13 and before: Echo's own freezes while loading counted, and are gone since.
    const Trial frozen = ReadTrial(R"({"christmas_off_for":"a","deaths":0,"loading":"","reason":"the game died in it 2 times in a row","rules":2})");
    EXPECT_FALSE(evr_maps::ChristmasOff(frozen.guard, "a"));
    Trial t = AtStart(BeforeLoad(AtStart(BeforeLoad({}, "a"), "a"), "a"), "a");
    EXPECT_TRUE(evr_maps::ChristmasOff(ReadTrial(WriteTrial(t)).guard, "a"));  // what the new ones did stays
}

TEST(Memory, TooLittleMeansTheNormalLobby) {
    EXPECT_EQ(FreeMb("MemTotal:        7848240 kB\nMemFree:          100 kB\nMemAvailable:     409600 kB\n"), 400ul);
    EXPECT_EQ(FreeMb("MemTotal: 1 kB\n"), 0ul);
    EXPECT_EQ(FreeMb(""), 0ul);
    EXPECT_TRUE(RoomForChristmas(0));  // not known
    EXPECT_FALSE(RoomForChristmas(399));
    EXPECT_TRUE(RoomForChristmas(400));
}

TEST(Trial, RubbishFile) {
    for (const char* s : {"", "[]", "nope", "{\"loading\": 3, \"deaths\": -4}"}) {
        const Trial t = ReadTrial(s);
        EXPECT_TRUE(t.loading.empty());
        EXPECT_EQ(t.deaths, 0);
    }
}

TEST(Smoke, OnlyTheSmokeIsTurnedOff) {
    const uint64_t ids[4] = {0x1842386e1a3a999dULL, kSmoke, 0xebe410fc4c33137bULL, kSmoke};
    std::vector<unsigned char> t(kEffectsAt + 4 * kEffectSize, 7), out;
    const uint32_t bytes = 4 * kEffectSize, count = 4;
    std::memcpy(&t[8], &bytes, 4), std::memcpy(&t[40], &count, 4);
    for (int i = 0; i < 4; ++i) std::memcpy(&t[kEffectsAt + i * kEffectSize + kEffectResource], &ids[i], 8);
    ASSERT_EQ(WithoutSmoke(t.data(), t.size(), &out), 2);
    ASSERT_EQ(out.size(), t.size());
    for (std::size_t i = 0; i < t.size(); ++i) {
        const std::size_t in = i < kEffectsAt ? 0 : (i - kEffectsAt) % kEffectSize, n = i < kEffectsAt ? 0 : (i - kEffectsAt) / kEffectSize;
        const bool smoke = i >= kEffectsAt && n % 2 == 1 && in >= kEffectResource && in < kEffectResource + 8;
        ASSERT_EQ(out[i], smoke ? 0xff : t[i]) << i;
    }
    const std::vector<unsigned char> once = out;
    EXPECT_EQ(WithoutSmoke(once.data(), once.size(), &out), 0);  // done already
    EXPECT_TRUE(out.empty());
}

TEST(Smoke, AnotherLayoutIsLeftAlone) {
    std::vector<unsigned char> t(kEffectsAt + kEffectSize, 0), out;
    uint32_t bytes = kEffectSize, count = 1;
    std::memcpy(&t[kEffectsAt + kEffectResource], &kSmoke, 8);
    EXPECT_EQ(WithoutSmoke(t.data(), t.size(), &out), 0);  // the counts say nothing is there
    std::memcpy(&t[8], &bytes, 4), std::memcpy(&t[40], &count, 4);
    EXPECT_EQ(WithoutSmoke(t.data(), t.size() - 1, &out), 0);
    EXPECT_EQ(WithoutSmoke(t.data(), 10, &out), 0);
    count = 0xffffffff;
    std::memcpy(&t[40], &count, 4);
    EXPECT_EQ(WithoutSmoke(t.data(), t.size(), &out), 0);
}
