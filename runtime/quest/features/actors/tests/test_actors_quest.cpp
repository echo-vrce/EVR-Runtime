// evr/actors.h and evr/events.h on the Quest, on stand-in spaces laid out as libr15's (offsets: actors_quest.h).
// EVR_U1_LEVELS (make_tables.py's output): the menu's real actor table must fit those offsets.
#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "features/actors/actors_quest.h"
#include "features/actors/tests/fake_spaces.h"

namespace a = evr::quest::actors;
using u64 = std::uint64_t;
using fake::Game, fake::Put, fake::Space;

namespace {
constexpr u64 kCard = 0x27DFDB284B22A843ULL;
std::vector<std::string> g_log;
std::string Hex(u64 v) {
    char b[20];
    std::snprintf(b, sizeof b, "%llx", static_cast<unsigned long long>(v));
    return b;
}
void Enable(void*, u64 ident) { g_log.push_back("on " + Hex(ident)); }
void Disable(void*, u64 ident) { g_log.push_back("off " + Hex(ident)); }
void Send(void* space, const void* event, std::uint32_t flags) {  // as game.cpp's detour
    const a::EventScope scope;
    u64 ev[5];
    std::memcpy(ev, event, sizeof ev);
    if (scope.Dispatch(reinterpret_cast<u64>(space), reinterpret_cast<u64>(ev))) g_log.push_back("sent " + Hex(ev[0]) + " " + std::to_string(flags));
}

struct Actors : ::testing::Test {
    void SetUp() override {
        a::ResetForTests();
        g_log.clear();
        a::InstallAt({&Enable, &Disable, &Send});
    }
};
}  // namespace

TEST_F(Actors, FindsAndSwitchesByName) {
    std::vector<u64> many(700, 1);
    many[600] = kCard;
    const Space s(many, 1);
    EXPECT_EQ(evr::ActorIndex(s.at(), kCard), 600);
    EXPECT_EQ(evr::ActorIndex(s.at(), 5), -1);
    EXPECT_TRUE(evr::SetActorEnabled(s.at(), kCard, false));
    EXPECT_TRUE(evr::SetActorEnabled(s.at(), kCard, true));
    EXPECT_FALSE(evr::SetActorEnabled(s.at(), 5, true));
    EXPECT_EQ(g_log, (std::vector<std::string>{"off ffffffff0258", "on ffffffff0258"}));
}

TEST_F(Actors, BadMemoryIsNeverRead) {
    Space s({kCard}, 1);
    for (u64 bad : {u64{0}, u64{0x10}, ~u64{0}, u64{0x123456789000}}) {
        EXPECT_EQ(evr::ActorIndex(bad, kCard), -1);
        EXPECT_FALSE(evr::SetActorEnabled(bad, kCard, true));
        u64 ev[5] = {1, 1, evr::SenderWord(0), 0, ~0ull};
        EXPECT_EQ(evr::EventSender(bad, reinterpret_cast<u64>(ev)), 0u);
        EXPECT_EQ(evr::EventSender(s.at(), bad), 0u);
        EXPECT_FALSE(evr::SendComponentEvent(bad, ev));
    }
    Put(&s.table, a::kNames, u64{0x123456789000});
    EXPECT_EQ(evr::ActorIndex(s.at(), kCard), -1);
    Put(&s.table, a::kCount, ~u64{0});
    EXPECT_EQ(evr::ActorIndex(s.at(), kCard), -1);
    EXPECT_TRUE(g_log.empty());
}

TEST_F(Actors, NothingWithoutTheGamesFunctions) {
    a::InstallAt({});
    const Space s({kCard}, 1);
    const u64 ev[5] = {};
    EXPECT_FALSE(evr::SetActorEnabled(s.at(), kCard, true));
    EXPECT_FALSE(evr::SendComponentEvent(s.at(), ev));
}

TEST_F(Actors, TheSpaceOfAnActor) {
    const Space one({1, 2}, 1), menu({3, kCard}, 2);
    Game g{&one, &menu};
    EXPECT_EQ(a::FindSpace(kCard), 0u);  // before the first frame
    a::OnFrame(g.game.data());
    EXPECT_EQ(a::FindSpace(kCard), menu.at());
    EXPECT_EQ(a::FindSpace(99), 0u);
    EXPECT_TRUE(a::SpaceLoaded(menu.at()));
    Put(&g.game, a::kSpaceCount, u64{1});  // the menu is gone
    EXPECT_FALSE(a::SpaceLoaded(menu.at()));
    EXPECT_EQ(a::FindSpace(kCard), 0u);
    Put(&g.game, a::kSpaceCount, u64{1} << 40);
    EXPECT_EQ(a::FindSpace(1), 0u);
}

TEST_F(Actors, SenderOfAnEvent) {
    const Space s({11, 22, 33}, 1);
    u64 ev[5] = {1, 1, evr::SenderWord(2), 0, ~0ull};
    EXPECT_EQ(evr::EventSender(s.at(), reinterpret_cast<u64>(ev)), 33u);
    ev[2] = evr::SenderWord(3);
    EXPECT_EQ(evr::EventSender(s.at(), reinterpret_cast<u64>(ev)), 0u);
    ev[2] = ~0ull;
    EXPECT_EQ(evr::EventSender(s.at(), reinterpret_cast<u64>(ev)), 0u);
}

TEST_F(Actors, ListenersSeeAnEventOnceAndMayRewriteOrDropIt) {
    static int seen;
    static u64 inner;
    seen = 0;
    const Space s({1}, 1), child({1}, 2);
    inner = child.at();
    evr::OnComponentEvent([](u64, u64 e) {
        ++seen;
        auto* w = reinterpret_cast<u64*>(e);
        if (w[0] == 5) {
            const u64 nested[5] = {6, 0, ~0ull, 0, ~0ull};
            EXPECT_TRUE(evr::SendComponentEvent(inner, nested));  // sent while another is handled: not dispatched
            w[0] = 7;
        }
    });
    evr::GateComponentEvents([](u64, u64 e) { return *reinterpret_cast<u64*>(e) != 9; });
    const u64 five[5] = {5}, nine[5] = {9};
    EXPECT_TRUE(evr::SendComponentEvent(s.at(), five));
    EXPECT_TRUE(evr::SendComponentEvent(s.at(), nine));
    EXPECT_EQ(seen, 1);
    EXPECT_EQ(g_log, (std::vector<std::string>{"sent 6 1", "sent 7 1"}));
}

TEST_F(Actors, ActorListenersGetTheName) {
    static std::vector<std::string> got;
    got.clear();
    evr::OnActorEnabled([](u64, u64 actor, bool on) { got.push_back(Hex(actor) + (on ? "+" : "-")); });
    const Space s({0xa, 0xb}, 1);
    a::AfterActor(s.at(), evr::SenderWord(1), true);
    a::AfterActor(s.at(), evr::SenderWord(2), false);
    a::AfterActor(0, 0, false);
    EXPECT_EQ(got, (std::vector<std::string>{"b+", "0-", "0-"}));
}

TEST_F(Actors, TheRealMenuTableHasThisLayout) {
    const char* d = std::getenv("EVR_U1_LEVELS");
    ASSERT_NE(d, nullptr);
    std::ifstream f(std::string(d) + "/9f0d727d-54ba92c.mnu_master_lowspec.CActorDataResource.bin", std::ios::binary);
    const std::vector<char> b(std::istreambuf_iterator<char>(f), {});
    ASSERT_GT(b.size(), 784u);
    const auto word = [&b](std::size_t at) { u64 v; std::memcpy(&v, b.data() + at, 8); return v; };
    // The arrays follow the header in its order; the names' field gives their bytes and count.
    EXPECT_EQ(word(a::kCount), 200u);
    EXPECT_EQ(word(a::kNames + 8), 200u * 8);
    std::size_t at = 784 + 16 * word(0x30), indices = 0;
    for (u64 k = 0; k < word(0x70); ++k) indices += word(at + 64 * k + 56);
    at = (at + 64 * word(0x70) + 2 * indices + 7) / 8 * 8;
    EXPECT_EQ(word(at + 106 * 8), kCard);  // #106, as on PC
}
