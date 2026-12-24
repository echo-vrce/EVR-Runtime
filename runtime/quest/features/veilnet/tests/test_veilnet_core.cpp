// VeilNet stage A, the platform-free part: gates, the dest class, every line's fields, the bounded tables.
#include <gtest/gtest.h>

#include <string>
#include <thread>
#include <vector>

#include "features/veilnet/veilnet_core.h"

using namespace evr::quest::veilnet;

namespace {
constexpr uint64_t kPrivate = 0x33bbf6842df97a3fULL, kArenaPrivate = 0x09990965f4db8c03ULL;
constexpr uint64_t kFission = 0xdf5ca7b7dfa383d4ULL, kArenaMap = 0x576ed3f8428ebc4bULL;
bool Has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }
}  // namespace

TEST(VeilNetCore, PcGateIsTheFourTypesAndTheFourMaps) {
    EXPECT_TRUE(PcCombatType(kPrivate));
    EXPECT_TRUE(PcCombatType(0x3d5c3976578a321aULL));
    EXPECT_FALSE(PcCombatType(kArenaPrivate));
    EXPECT_FALSE(PcCombatType(0x6b44ed1ad5234fbcULL));  // echo_combat_tournament: MatchIsCombat yes, PC's list no
    EXPECT_TRUE(PcCombatLevel(kFission));
    EXPECT_TRUE(PcCombatLevel(0x43e2da7a0c623a19ULL));
    EXPECT_FALSE(PcCombatLevel(kArenaMap));
}

TEST(VeilNetCore, DestClassServerAllOther) {
    EXPECT_STREQ(DestClass(7, 7), "server");
    EXPECT_STREQ(DestClass(kPeerAllPeers, 7), "all");
    EXPECT_STREQ(DestClass(kPeerSelf, 7), "other");
    EXPECT_STREQ(DestClass(9, 7), "other");
    EXPECT_STREQ(DestClass(kPeerSelf, kPeerSelf), "server");  // this process is the server: Server() == kSelf
}

TEST(VeilNetCore, NetGameLineCarriesEveryField) {
    NetSnap s;
    s.ng = s.handle = s.imp = s.lock = true;
    s.gatesCalled = true;
    s.server = 5;
    s.type = kPrivate;
    s.level = kFission;
    s.isCombat = 1;
    const std::string l = NetGameLine(3, s);
    EXPECT_TRUE(Has(l, "veilnet netgame #3 ng=yes handle=yes imp=yes lock=yes server=0x0000000000000005")) << l;
    EXPECT_TRUE(Has(l, "type=0x33bbf6842df97a3f level=0xdf5ca7b7dfa383d4 combat=yes")) << l;
    EXPECT_TRUE(Has(l, "(MatchIsCombat=1 pc_type=yes pc_level=yes)")) << l;
    s.level = kArenaMap;
    EXPECT_TRUE(Has(NetGameLine(4, s), "combat=no (MatchIsCombat=1 pc_type=yes pc_level=no)"));
    NetSnap none;
    none.ng = true;
    EXPECT_EQ(NetGameLine(1, none), "veilnet netgame #1 ng=yes handle=no imp=no lock=no gates=not-called");
}

TEST(VeilNetCore, SnapshotsCompareEveryField) {
    NetSnap a, b;
    EXPECT_TRUE(a == b);
    b.level = 1;
    EXPECT_TRUE(a != b);
    b = a;
    b.lock = true;
    EXPECT_TRUE(a != b);
}

TEST(VeilNetCore, DeliverSendOursSummaryHashLines) {
    EXPECT_EQ(DeliverTypeLine(2, 0xc57ec38913be8582ULL, 48, true, false),
              "veilnet deliver type #2 type=0xc57ec38913be8582 size=48 from_server=yes from_self=no");
    EXPECT_TRUE(Has(DeliverTypeLine(1, kVeilNetType, 16, true, false), "(VEILNET)"));
    EXPECT_EQ(SendLine(1, 0xd29e69cbb5e9f53aULL, 0, 24, "server", ~0ull, ~0ull, 1.0f),
              "veilnet send #1 type=0xd29e69cbb5e9f53a mode=0 size=24 dest=server channel=0xffffffffffffffff "
              "key=0xffffffffffffffff weight=1.000");
    const unsigned char head[20] = {0xde, 0xad, 0xbe, 0xef, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    EXPECT_EQ(OursLine(1, "deliver", 16, head, 20), "veilnet OURS deliver #1 size=16 head=deadbeef0102030405060708090a0b0c");
    EXPECT_EQ(OursLine(2, "send", 16, nullptr, 0), "veilnet OURS send #2 size=16 head=(unread)");
    EXPECT_EQ(OursLine(3, "send", 0, head, 0), "veilnet OURS send #3 size=0 head=(empty)");
    EXPECT_EQ(SummaryLine("deliver", 1000, 24, false, 2, 5),
              "veilnet deliver summary calls=1000 distinct=24 ours=2 other_instance=5");
    EXPECT_TRUE(Has(SummaryLine("send", 1, 256, true, 0, 0), "distinct=256+"));
    EXPECT_TRUE(Has(HashCheckLine(0xd29e69cbb5e9f53aULL), "MATCH"));
    EXPECT_TRUE(Has(HashCheckLine(0xbf9775599c6b76acULL), "DIFFERS"));
}

TEST(VeilNetCore, DistinctKeepsFirstSeenAndCaps) {
    Distinct d;
    EXPECT_EQ(d.Add(10), 0);
    EXPECT_EQ(d.Add(10), -1);
    EXPECT_EQ(d.Add(11), 1);
    for (uint64_t v = 100; v < 100 + kDistinctCap; ++v) d.Add(v);
    EXPECT_EQ(d.Count(), kDistinctCap);
    EXPECT_TRUE(d.Full());
    EXPECT_EQ(d.Add(99999), -1);
}

TEST(VeilNetCore, DistinctUnderEightThreadsCountsEachOnce) {
    Distinct d;
    std::vector<std::thread> th;
    std::atomic<int> news{0};
    for (int t = 0; t < 8; ++t)
        th.emplace_back([&] {
            for (int r = 0; r < 2000; ++r)
                if (d.Add(static_cast<uint64_t>(r % 50)) >= 0) ++news;
        });
    for (auto& x : th) x.join();
    EXPECT_EQ(d.Count(), 50);
    EXPECT_EQ(news.load(), 50);
}

TEST(VeilNetCore, BudgetStopsAtItsMax) {
    Budget b(kOursLines);
    int n = 0, taken = 0;
    for (int i = 0; i < 100; ++i)
        if (b.Take(&n)) ++taken;
    EXPECT_EQ(taken, 40);
}
