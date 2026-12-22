// link_rules.h and content_switch.h: PC's VeilNet client rules (runtime/src/combat/veilnet.cpp) between afk_ec and the
// network. Runs on any host.
#include <gtest/gtest.h>

#include "features/combat/content_switch.h"
#include "features/combat/link_rules.h"

using namespace evr::quest::combat;
using V = Link::Verdict;

namespace {
constexpr uint64_t kPrivate = 0x33bbf6842df97a3fULL, kFission = 0xdf5ca7b7dfa383d4ULL, kFissionLow = 0xcc011548ad1b0d39ULL;
constexpr uint64_t kArenaPrivate = 0x09990965f4db8c03ULL, kLobby = 0xd09afd15b1c75c04ULL;
const Addr kServer{0x0100007f, 0x1234}, kOther{0x0200007f, 0x1234};
const char kGameData[40] = {1, 2, 3};

struct Net : ::testing::Test {
    Link l;
    uint64_t now = 1000000;
    // The game talks to its server and afk_ec has found it (its first hello).
    void Join(Addr a = kServer, uint64_t imp = 7) {
        l.SetConnection(imp);
        l.OnGameSend(a, kGameData, sizeof kGameData, now);
        l.OnLayerSend(Make('H', 0), a, 5, now);
    }
    // The game goes on sending while `ms` pass, with a frame every 100 ms.
    void Pass(uint64_t ms, Addr a = kServer) {
        for (uint64_t end = now + ms; now < end;) {
            now += 100;
            l.OnGameSend(a, kGameData, sizeof kGameData, now);
            l.Tick(now, lobby);
        }
    }
    std::string Out() {
        std::string s;
        for (const Packet& p : l.TakeOut()) s += static_cast<char>(p.type);
        return s;
    }
    std::vector<Packet> In() {
        std::vector<Packet> v;
        Packet p;
        Addr from;
        while (l.NextIn(5, &p, &from)) {
            EXPECT_EQ(from, l.Server());
            v.push_back(p);
        }
        return v;
    }
    int lobby = -1;
};
}  // namespace

TEST(Session, BothSpellingsOfTheMaps) {
    EXPECT_EQ(SessionOf(kPrivate, kFission), Session::kCombatMatch);
    EXPECT_EQ(SessionOf(kPrivate, kFissionLow), Session::kCombatMatch);
    EXPECT_EQ(SessionOf(kPrivate, kLobby), Session::kCombatElsewhere);
    EXPECT_EQ(SessionOf(kArenaPrivate, kFission), Session::kOther);
    EXPECT_EQ(SessionOf(0, kFission), Session::kUnknown);
    EXPECT_EQ(SessionOf(~0ull, ~0ull), Session::kUnknown);
}
TEST(Session, Series10OnlyInAMatchLoadoutsNotInArena) {
    const uint32_t g = 0x00040300 | kSeries10Bit | 2;
    EXPECT_EQ(GateRules(g, Session::kCombatMatch), g);
    EXPECT_EQ(GateRules(g, Session::kCombatElsewhere), g & ~kSeries10Bit);
    EXPECT_EQ(GateRules(g, Session::kUnknown), g & ~kSeries10Bit);
    EXPECT_EQ(GateRules(g, Session::kOther), 0x00040300u);
}

TEST_F(Net, RawWhileTheServerOnlySpeaksRaw) {
    Join();
    EXPECT_EQ(l.OnLayerSend(Make('V', 9), kServer, 5, now), V::kPass);
    Packet a = Make('A', 0);
    EXPECT_EQ(l.OnRaw(&a, kServer, now), V::kPass);
    Packet v = Make('V', 10);
    EXPECT_EQ(l.OnRaw(&v, kServer, now), V::kPass);
}
TEST_F(Net, RawFromAnyoneElseIsDropped) {
    Join();
    for (const char t : {'V', 'P', 'T', 'O', 'K', 'M', 'A', 'G', 'L', 'R'}) {
        Packet p = Make(t, 1);
        EXPECT_EQ(l.OnRaw(&p, kOther, now), V::kDrop) << t;
        EXPECT_EQ(l.OnRaw(&p, Addr{kServer.ip, 99}, now), V::kDrop) << t;
    }
    EXPECT_EQ(l.Refused(), 20u);
}
TEST_F(Net, WhatAfkEcDoesNotKnowNeverReachesTheGame) {
    Join();
    for (const char t : {'X', 'Y', 'S', 'C', 'M', '\0', '?'}) {
        Packet p = Make(t, 1);
        EXPECT_EQ(l.OnRaw(&p, kServer, now), V::kDrop) << t;
    }
}
TEST_F(Net, OverTheGameOnceTheServerAnswersThere) {
    Join();
    Pass(100);
    EXPECT_EQ(Out(), "H");
    l.OnDelivered(Make('A', 0), now);
    const auto in = In();
    ASSERT_EQ(in.size(), 1u);
    EXPECT_EQ(in[0].type, 'A');
    // Now nothing goes raw, and nothing raw counts, not even from the server's address (it can be forged).
    EXPECT_EQ(l.OnLayerSend(Make('T', 5), kServer, 5, now), V::kDrop);
    EXPECT_EQ(l.OnLayerSend(Make('T', 5), kServer, 5, now), V::kDrop);  // afk_ec's second copy
    EXPECT_EQ(l.OnLayerSend(Make('H', 0), kServer, 5, now), V::kDrop);
    EXPECT_EQ(Out(), "T");
    Packet p = Make('K', 3);
    EXPECT_EQ(l.OnRaw(&p, kServer, now), V::kDrop);
}
TEST_F(Net, BackToRawWhenTheGameAnswersStop) {
    Join();
    l.OnDelivered(Make('A', 0), now);
    Pass(Link::kAnswerMs + 100);
    EXPECT_FALSE(l.OverGame(now));
    EXPECT_EQ(l.OnLayerSend(Make('H', 0), kServer, 5, now), V::kPass);
}
TEST_F(Net, HellosFiveThenEveryThirtySeconds) {
    Join();
    Pass(10000);
    EXPECT_EQ(Out(), "HHHHH");
    Pass(20000);
    EXPECT_EQ(Out(), "");
    Pass(2000);
    EXPECT_EQ(Out(), "H");
    Pass(30000);
    EXPECT_EQ(Out(), "H");
}
TEST_F(Net, HellosKeepGoingWhileAnswered) {
    Join();
    std::string all;
    for (int i = 0; i < 20; ++i) {
        l.OnDelivered(Make('A', 0), now);
        Pass(2000);
        all += Out();
    }
    EXPECT_EQ(all, std::string(20, 'H'));
}
TEST_F(Net, TheLobbyIsReportedBeforeTheHello) {
    Join();
    lobby = 1;
    Pass(100);
    const auto out = l.TakeOut();
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].type, 'S');
    EXPECT_EQ(out[0].id, 1u);
    EXPECT_EQ(out[1].type, 'H');
}
TEST_F(Net, RulesAreToldAgainWhenTheMatchLoads) {
    Join();
    l.SetSession(SessionOf(kPrivate, kLobby));
    l.OnDelivered(Make('A', 0), now);
    l.OnDelivered(Make('G', kSeries10Bit | 2), now);
    auto in = In();
    ASSERT_EQ(in.size(), 2u);
    EXPECT_EQ(in[1].id, 2u);
    l.SetSession(SessionOf(kPrivate, kFissionLow));
    l.Tick(now, -1);
    in = In();
    ASSERT_EQ(in.size(), 1u);
    EXPECT_EQ(in[0].id, kSeries10Bit | 2);
    l.Tick(now, -1);
    EXPECT_TRUE(In().empty());
    l.SetSession(SessionOf(kPrivate, kLobby));
    l.Tick(now, -1);
    in = In();
    ASSERT_EQ(in.size(), 1u);
    EXPECT_EQ(in[0].id, 2u);
}
TEST_F(Net, StockListsWhereNobodyAnswers) {
    Join();
    Pass(9000);
    EXPECT_FALSE(l.Stock());
    EXPECT_TRUE(In().empty());
    Pass(3000);
    ASSERT_TRUE(l.Stock());
    const auto in = In();
    ASSERT_EQ(in.size(), 2u);
    EXPECT_EQ(in[0].type, 'A');
    EXPECT_EQ(in[1].type, 'G');
    EXPECT_EQ(in[1].id, kLoadoutsClassic);
    // afk_ec believes in a server now; that one hears nothing of it.
    EXPECT_EQ(l.OnLayerSend(Make('V', 1), kServer, 5, now), V::kDrop);
    EXPECT_EQ(l.OnLayerSend(Make('H', 0), kServer, 5, now), V::kDrop);
    // A real answer ends it at once.
    Packet a = Make('A', 0);
    EXPECT_EQ(l.OnRaw(&a, kServer, now), V::kPass);
    EXPECT_FALSE(l.Stock());
    EXPECT_EQ(l.OnLayerSend(Make('V', 1), kServer, 5, now), V::kPass);
}
TEST_F(Net, StockEndsOnTheNextServer) {
    Join();
    Pass(12000);
    ASSERT_TRUE(l.Stock());
    In();
    l.SetConnection(8);
    l.OnGameSend(kOther, kGameData, sizeof kGameData, now);
    EXPECT_EQ(l.OnLayerSend(Make('H', 0), kOther, 5, now), V::kPass);
    EXPECT_FALSE(l.Stock());
    Pass(3000, kOther);
    EXPECT_FALSE(l.Stock());
}
TEST_F(Net, StockListsCanBeOff) {
    l.SetStockLists(false);
    Join();
    Pass(20000);
    EXPECT_FALSE(l.Stock());
    EXPECT_TRUE(In().empty());
}
TEST_F(Net, NothingOfTheLastServerCounts) {
    Join();
    l.OnDelivered(Make('A', 0), now);
    l.OnDelivered(Make('G', 2), now);
    l.SetConnection(8);
    EXPECT_FALSE(l.OverGame(now));
    EXPECT_TRUE(In().empty());
    EXPECT_FALSE(l.HasOut());
}
TEST_F(Net, MutedSaysAndHearsNothing) {
    l.SetMuted(true);
    Join();
    EXPECT_EQ(l.OnLayerSend(Make('H', 0), kServer, 5, now), V::kDrop);
    Packet a = Make('A', 0);
    EXPECT_EQ(l.OnRaw(&a, kServer, now), V::kDrop);
    l.OnDelivered(Make('G', 1), now);
    Pass(20000);
    EXPECT_EQ(Out(), "");
    EXPECT_TRUE(In().empty());
    // But a Christmas lobby without EchoCombat is still reported.
    lobby = 1;
    Pass(1000);
    EXPECT_EQ(Out(), "S");
    Pass(1500);
    EXPECT_EQ(Out(), "S");
}
TEST_F(Net, OnlyOnTheGamesOwnSocket) {
    Join();
    l.OnDelivered(Make('A', 0), now);
    Packet p;
    Addr from;
    EXPECT_FALSE(l.NextIn(6, &p, &from));
    EXPECT_TRUE(l.NextIn(5, &p, &from));
}
TEST_F(Net, ServerPingsAreNoSignOfJoining) {
    uint64_t ping[2] = {0x997279de065a03b0ULL, 1};
    l.OnGameSend(kOther, ping, sizeof ping, now);
    EXPECT_FALSE(static_cast<bool>(l.Joining(now)));
    l.OnGameSend(kServer, kGameData, sizeof kGameData, now);
    EXPECT_EQ(l.Joining(now), kServer);
}
TEST(Wire, PacketBytes) {
    const Packet p = Make('H', 0x01020304);
    const unsigned char want[16] = {'E', 'C', 'V', 'L', 'H', 0, 0, 0, 4, 3, 2, 1, 'V', 'E', 'I', 'L'};
    EXPECT_EQ(std::memcmp(&p, want, 16), 0);
    Packet q;
    EXPECT_TRUE(ReadPacket(want, 16, &q));
    EXPECT_FALSE(ReadPacket(want, 15, &q));
    EXPECT_FALSE(ReadPacket(kGameData, 16, &q));
}
TEST(Config, OffOnlyWhenItSaysFalse) {
    EXPECT_TRUE(SettingOn("", "combat"));
    EXPECT_TRUE(SettingOn("{}", "combat"));
    EXPECT_TRUE(SettingOn("rubbish", "combat"));
    EXPECT_TRUE(SettingOn("[]", "combat"));
    EXPECT_TRUE(SettingOn("{\"combat\": \"no\"}", "combat"));
    EXPECT_TRUE(SettingOn("{\"maps\": false}", "combat"));
    EXPECT_FALSE(SettingOn("{\"combat\": false}", "combat"));
    EXPECT_FALSE(SettingOn("{\"maps\": false}", "maps"));
}
