// Tests of party_invites.h (EVR-Runtime 0.10.4 invite fixes) against a stand-in of the party model: the model is a
// list of invites newest first, InviteAt(i) null past the end, as evr_party::Party keeps them.
#include <gtest/gtest.h>

#include <cstdint>
#include <set>
#include <vector>

#include "features/party/party_invites.h"

namespace {

using evr::quest::party::InviteGate;

struct Inv {
    std::uint64_t partyId, senderId, sentTime;
};
struct Model {
    std::vector<Inv> invites;
    const Inv* InviteAt(std::size_t i) const { return i < invites.size() ? &invites[i] : nullptr; }
};
struct Names {
    std::set<std::uint64_t> named;
    bool operator()(std::uint64_t id) const { return named.count(id) != 0; }
};

TEST(PartyInvites, HiddenUntilTheSenderIsNamedOrThreeSecondsPass) {
    InviteGate g;
    Model m{{{100, 7, 1}}};
    Names n;
    EXPECT_EQ(g.Count(m, n, 1000), 0u);
    EXPECT_EQ(g.Visible(m, 0, n, 1000), nullptr);
    EXPECT_EQ(g.Count(m, n, 1000 + 2999), 0u);
    EXPECT_EQ(g.Count(m, n, 1000 + InviteGate::kNameWaitMs), 1u);  // at most 3 s
    InviteGate h;
    n.named.insert(7);
    EXPECT_EQ(h.Count(m, n, 5), 1u);  // named: shown at once
}

TEST(PartyInvites, IndexesCountOnlyShownInvitesAndAcceptFindsTheSameOne) {
    InviteGate g;
    Model m{{{1, 10, 0}, {2, 20, 0}, {3, 30, 0}}};  // newest first
    Names n{{10, 30}};                              // 20 not named yet
    std::size_t at = 99;
    ASSERT_NE(g.Visible(m, 1, n, 0, &at), nullptr);
    EXPECT_EQ(g.Visible(m, 1, n, 0)->partyId, 3u);
    EXPECT_EQ(at, 2u);
    EXPECT_EQ(g.Visible(m, 2, n, 0), nullptr);
    EXPECT_EQ(g.Visible(m, -1, n, 0), nullptr);
    // The popup showed party 3; a newer invite arrives before accept: accept still finds party 3.
    m.invites.insert(m.invites.begin(), Inv{4, 40, 0});
    EXPECT_EQ(InviteGate::IndexOfParty(m, 3), 3);
    EXPECT_EQ(InviteGate::IndexOfParty(m, 9), -1);
}

TEST(PartyInvites, OnePopupPerInviteWhenItBecomesShown) {
    InviteGate g;
    Model m{{{1, 10, 0}, {2, 20, 0}}};
    Names n{{10}};
    EXPECT_EQ(g.DuePopups(m, n, 0), 1);     // party 1 (named)
    EXPECT_EQ(g.DuePopups(m, n, 100), 0);   // nothing new
    n.named.insert(20);
    EXPECT_EQ(g.DuePopups(m, n, 200), 1);   // party 2 once named
    EXPECT_EQ(g.DuePopups(m, n, 300), 0);
    m.invites.clear();
    EXPECT_EQ(g.DuePopups(m, n, 400), 0);   // gone: forgotten
    m.invites.push_back(Inv{1, 10, 0});
    EXPECT_EQ(g.DuePopups(m, n, 500), 1);   // the same party inviting again pops again
}

}  // namespace
