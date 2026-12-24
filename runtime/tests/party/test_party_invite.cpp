// The friends panel's invite makes the party first (party/party_invite.h), and the tablet's status text.
#include <gtest/gtest.h>

#include "party/party_invite.h"
#include "party/party_rules.h"

namespace {
int g_created = 0, g_polls = 0, g_readyAfter = 0;
bool g_canCreate = true;
bool Create() { ++g_created; return g_canCreate; }
bool InParty() { return g_created > 0 && g_polls >= g_readyAfter; }
constexpr evr_party::PartyMaker kMaker{&Create, &InParty};

struct Result { evr_social::RpcReply reply; int sent = 0; };
Result Ask(const evr_party::PartyMaker* maker, const char* refusal, int readyAfter = 3) {
  g_created = g_polls = 0;
  g_readyAfter = readyAfter;
  Result out;
  out.reply = evr_party::InviteMakingParty(
      maker,
      [&] {
        ++out.sent;
        evr_social::RpcReply r;
        r.ok = *refusal == '\0' || (std::string(refusal) == "not_in_party" && g_created > 0 && InParty());
        if (!r.ok) r.error = refusal;
        return r;
      },
      [](int) { ++g_polls; });
  return out;
}
}  // namespace

TEST(PartyInvite, MakesThePartyThenSends) {
  const Result r = Ask(&kMaker, "not_in_party");
  EXPECT_TRUE(r.reply.ok);
  EXPECT_EQ(r.sent, 2);
  EXPECT_EQ(g_created, 1);
}

TEST(PartyInvite, InAPartyNothingIsMade) {
  const Result r = Ask(&kMaker, "");
  EXPECT_TRUE(r.reply.ok);
  EXPECT_EQ(r.sent, 1);
  EXPECT_EQ(g_created, 0);
}

TEST(PartyInvite, OtherRefusalsStand) {
  const Result r = Ask(&kMaker, "target_offline");
  EXPECT_EQ(r.reply.error, "target_offline");
  EXPECT_EQ(r.sent, 1);
  EXPECT_EQ(g_created, 0);
}

TEST(PartyInvite, GivesUpWhenNoPartyComes) {
  const Result r = Ask(&kMaker, "not_in_party", 1 << 30);
  EXPECT_EQ(r.reply.error, "not_in_party");
  EXPECT_EQ(r.sent, 1);
  EXPECT_EQ(g_polls, evr_party::kPartyWaitMs / evr_party::kPartyPollMs);
}

TEST(PartyInvite, WithoutAMakerOrAccountTheAnswerStands) {
  EXPECT_EQ(Ask(nullptr, "not_in_party").reply.error, "not_in_party");
  g_canCreate = false;
  const Result r = Ask(&kMaker, "not_in_party");
  g_canCreate = true;
  EXPECT_EQ(r.reply.error, "not_in_party");
  EXPECT_EQ(r.sent, 1);
}

TEST(PartyInvite, TabletStatusText) {
  EXPECT_STREQ(evr_party::FriendStatusText(true), "Online");
  EXPECT_STREQ(evr_party::FriendStatusText(false), "Offline");
}
