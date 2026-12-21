// lobby_ask_rules.h: the Christmas lobby question, and which server it goes to.
#include <gtest/gtest.h>

#include "evr/symbol.h"
#include "maps/lobby_ask_rules.h"

namespace {
using namespace evr_maps;

TEST(LobbyAsk, PacketIsWhatTheServerReads) {
  const AskPacket p = MakeAsk(0x12345678, kWantChristmas);
  const AskPacket want{'E', 'C', 'V', 'L', 'X', 1, 0, 0, 0x78, 0x56, 0x34, 0x12, 'V', 'E', 'I', 'L'};
  EXPECT_EQ(p, want);
  EXPECT_EQ(kLobbyLevel, evr::Symbol64("mpl_lobby_b2"));
  EXPECT_TRUE(IsLobbyWing(evr::Symbol64("mpl_lobby_b_arena")));
  EXPECT_TRUE(IsLobbyWing(evr::Symbol64("mpl_lobby_b_combat")));
  EXPECT_FALSE(IsLobbyWing(evr::Symbol64("mpl_arena_a")));
}

TEST(LobbyAsk, OnlyItsOwnAnswerCounts) {
  AskPacket a = MakeAsk(7, 1);
  EXPECT_FALSE(ReadAnswer(a.data(), a.size(), 7)) << "the ask itself";
  a[4] = 'Y';
  EXPECT_EQ(ReadAnswer(a.data(), a.size(), 7), std::uint8_t{1});
  EXPECT_FALSE(ReadAnswer(a.data(), a.size(), 8)) << "another ask's";
  EXPECT_FALSE(ReadAnswer(a.data(), 15, 7));
  a[5] = 0;
  EXPECT_EQ(ReadAnswer(a.data(), a.size(), 7), std::uint8_t{0}) << "a no is an answer";
  a[0] = 'x';
  EXPECT_FALSE(ReadAnswer(a.data(), a.size(), 7));
}

TEST(LobbyAsk, ServerPingsAreNoJoin) {
  const std::uint8_t ping[16] = {0xb0, 0x03, 0x5a, 0x06, 0xde, 0x79, 0x72, 0x99};
  EXPECT_TRUE(IsServerPing(ping, 16));
  EXPECT_FALSE(IsServerPing(ping, 15));
  const std::uint8_t other[16] = {};
  EXPECT_FALSE(IsServerPing(other, 16));
}

TEST(LobbyAsk, TheServerBegunLastIsTheOneJoined) {
  JoinTracker t;
  EXPECT_EQ(t.Joining(100000), 0u);
  for (std::uint64_t now = 100000; now < 110000; now += 10) t.OnSend(1, now);
  EXPECT_EQ(t.Joining(110000), 1u);
  t.OnSend(2, 110000);
  t.OnSend(1, 110010);  // the match just left still gets a last packet
  EXPECT_EQ(t.Joining(110020), 2u);
  t.OnSend(2, 110900);
  t.OnSend(1, 112000);  // back to the first after a pause
  EXPECT_EQ(t.Joining(112001), 1u);
  EXPECT_EQ(t.Joining(120000), 0u) << "long silent: offline";
  for (std::uint64_t s = 10; s < 30; ++s) t.OnSend(s, 121000 + s);  // more servers than it keeps
  EXPECT_EQ(t.Joining(121100), 29u);
}
}  // namespace
