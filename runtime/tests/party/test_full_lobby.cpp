// full_lobby.h: a full match of the leader is asked for once.
#include <gtest/gtest.h>

#include <algorithm>
#include <optional>

#include "party/full_lobby.h"

namespace {
using evr_party::FullLobby;
using evr_party::LobbyId;
constexpr int kIdle = 0, kJoining = 6, kFinding = 5;

LobbyId Id(std::uint8_t first) {
  LobbyId id{};
  for (std::size_t i = 0; i < id.size(); ++i) id[i] = static_cast<std::uint8_t>(first + i);
  return id;
}

// As Atlas sends it: the group's ID, 4 bytes of reason, 0xff, a text.
FullLobby::Message FromAtlas(std::uint8_t reason) {
  FullLobby::Message m{};
  for (std::size_t i = 0; i < 8; ++i) m[i] = static_cast<std::uint8_t>(0x10 + i);
  const LobbyId group = Id(0x80);
  std::copy(group.begin(), group.end(), m.begin() + 8);
  m[24] = reason;
  m[28] = 0xff;
  std::memcpy(m.data() + 32, "server is full", 14);
  return m;
}

TEST(FullLobby, TheRefusalNamesTheLobbyAndNothingElseChanges) {
  FullLobby f;
  f.Asked(Id(1).data());
  const auto in = FromAtlas(FullLobby::kFull);
  FullLobby::Message out;
  ASSERT_TRUE(f.Refused(FullLobby::kFailure, in.data(), in.size(), kJoining, &out));
  EXPECT_TRUE(std::equal(out.begin() + 8, out.begin() + 24, Id(1).begin()));
  EXPECT_TRUE(std::equal(out.begin(), out.begin() + 8, in.begin()));
  EXPECT_TRUE(std::equal(out.begin() + 24, out.end(), in.begin() + 24));
}

TEST(FullLobby, OnlyAFullOrClosedMatchIsAReasonToWait) {
  for (int reason = 0; reason < 14; ++reason) {
    FullLobby f;
    f.Asked(Id(1).data());
    const auto in = FromAtlas(static_cast<std::uint8_t>(reason));
    FullLobby::Message out;
    EXPECT_EQ(f.Refused(FullLobby::kFailure, in.data(), in.size(), kJoining, &out), reason == 7 || reason == 8) << reason;
  }
}

TEST(FullLobby, ARefusedSearchIsNoneOfOurs) {
  const auto in = FromAtlas(FullLobby::kFull);
  FullLobby::Message out;
  FullLobby f;
  EXPECT_FALSE(f.Refused(FullLobby::kFailure, in.data(), in.size(), kJoining, &out));  // nothing was asked for
  f.Asked(Id(1).data());  // this one went well; later a search is refused
  EXPECT_FALSE(f.Refused(FullLobby::kFailure, in.data(), in.size(), kFinding, &out));
  EXPECT_FALSE(f.Refused(FullLobby::kFailure, in.data(), in.size(), kJoining, &out));  // and it is forgotten
}

TEST(FullLobby, OtherMessagesAndSizesPass) {
  const auto in = FromAtlas(FullLobby::kFull);
  FullLobby::Message out;
  FullLobby f;
  f.Asked(Id(1).data());
  EXPECT_FALSE(f.Refused(0x1234, in.data(), in.size(), kJoining, &out));
  EXPECT_FALSE(f.Refused(FullLobby::kFailure, in.data(), 40, kJoining, &out));
  EXPECT_FALSE(f.Refused(FullLobby::kFailure, nullptr, in.size(), kJoining, &out));
  EXPECT_TRUE(f.Refused(FullLobby::kFailure, in.data(), in.size(), kJoining, &out));  // still waiting for its answer
}

// The game's own part, as read from FollowParty, PartyLobbyJoinError and LobbySessionFailureCB.
struct Member {
  LobbyId leader{}, own{};
  std::optional<LobbyId> refused;
  int state = kIdle, asks = 0;
  FullLobby* fix = nullptr;

  void Frame() {
    if (own == leader) return refused.reset();
    if (state != kIdle || refused == leader) return;
    refused.reset();
    state = kJoining;
    ++asks;
    if (fix) fix->Asked(leader.data());
  }
  void Told(FullLobby::Message m) {
    FullLobby::Message out;
    if (fix && fix->Refused(FullLobby::kFailure, m.data(), m.size(), state, &out)) m = out;
    state = kIdle;
    if (std::equal(leader.begin(), leader.end(), m.begin() + 8)) refused = leader;
  }
};

int AsksIn(int frames, Member* m) {
  const int before = m->asks;
  for (int i = 0; i < frames; ++i) {
    m->Frame();
    if (m->state == kJoining) m->Told(FromAtlas(FullLobby::kFull));
  }
  return m->asks - before;
}

TEST(FullLobby, TheMemberAsksOnceAndGoesWhenTheLeaderMoves) {
  Member m;
  m.own = Id(0x40);
  m.leader = Id(1);
  EXPECT_EQ(AsksIn(100, &m), 100);  // without the fix: again and again
  FullLobby f;
  m.fix = &f;
  EXPECT_EQ(AsksIn(100, &m), 1);
  m.leader = Id(2);  // full as well
  EXPECT_EQ(AsksIn(100, &m), 1);
  m.leader = Id(3);  // this one has a seat
  m.Frame();
  EXPECT_EQ(m.state, kJoining);
  m.own = m.leader;
  m.state = kIdle;
  EXPECT_EQ(AsksIn(100, &m), 0);
  m.leader = Id(1);  // back to the first one: tried again
  EXPECT_EQ(AsksIn(100, &m), 1);
}

TEST(FullLobby, ALeaderWhoMovedDuringTheAskIsFollowed) {
  FullLobby f;
  Member m;
  m.own = Id(0x40);
  m.leader = Id(1);
  m.fix = &f;
  m.Frame();
  m.leader = Id(2);
  m.Told(FromAtlas(FullLobby::kFull));  // about the first lobby
  EXPECT_FALSE(m.refused.has_value());
  m.Frame();
  EXPECT_EQ(m.state, kJoining);
}

}  // namespace
