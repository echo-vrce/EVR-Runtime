// The leader waits while a member downloads assets (party/party_download.h): what is shared, who waits.
#include <gtest/gtest.h>

#include "evr/symbol.h"
#include "party/party_download.h"

using namespace evr_party;

TEST(PartyDownload, ProgressTravelsInTheMembersData) {
  const std::string sent = ForSending("{\"headsettype\":3}", 5, 37);
  const Received got = FromParty(sent);
  EXPECT_EQ(got.download, 37);
  EXPECT_EQ(got.account, 5u);
  EXPECT_EQ(got.json, "{\"headsettype\":3}");  // the game never sees it
  EXPECT_EQ(FromParty(ForSending(sent, 5)).download, -1);  // done: gone from the data
  EXPECT_EQ(FromParty("{\"evr|download\":\"x\"}").download, -1);
  EXPECT_EQ(FromParty("{\"evr|download\":-5}").download, -1);
  EXPECT_EQ(FromParty("{\"evr|download\":1e300}").download, -1);
  EXPECT_EQ(FromParty("{\"evr|download\":62.0}").download, 62);  // a relay that keeps doubles
}

TEST(PartyDownload, OurOwnProgress) {
  evr_cdn::Progress p;
  EXPECT_EQ(DownloadPercent(p), kNoDownload);
  p.phase = evr_cdn::Phase::Downloading, p.done = 50, p.total = 200;
  EXPECT_EQ(DownloadPercent(p), 25);
  p.done = 200;
  EXPECT_EQ(DownloadPercent(p), 99);  // not yet unpacked
  p.phase = evr_cdn::Phase::Installing;
  EXPECT_EQ(DownloadPercent(p), 100);
}

TEST(PartyDownload, SharesStartEndStepsAndSignsOfLife) {
  DownloadShare s;
  EXPECT_FALSE(s.Due(-1, 100000));
  EXPECT_TRUE(s.Due(0, 100000));
  EXPECT_FALSE(s.Due(50, 101000));  // too soon after the last
  EXPECT_TRUE(s.Due(50, 103000));
  EXPECT_FALSE(s.Due(52, 110000));  // too small a step
  EXPECT_TRUE(s.Due(52, 133000));   // still alive
  EXPECT_TRUE(s.Due(-1, 133001));   // done: at once
  EXPECT_FALSE(s.Due(-1, 999999));
}

TEST(PartyDownload, TheLeaderWaitsForTheSlowest) {
  DownloadWait w;
  EXPECT_EQ(w.Percent(true, 1000), kNoDownload);
  w.Said(1, 80, 1000);
  w.Said(2, 20, 1000);
  EXPECT_EQ(w.Percent(true, 2000), 20);
  EXPECT_EQ(w.Percent(false, 2000), kNoDownload);  // a member waits for nobody
  w.Gone(2);
  EXPECT_EQ(w.Percent(true, 2000), 80);
  EXPECT_EQ(w.Percent(true, 91000), kNoDownload);  // silent too long: nobody stays locked out
  w.Said(99, 5, 1000);                             // no such member
}

TEST(PartyDownload, OnlyMatchesWait) {
  EXPECT_TRUE(WaitsForDownload(evr::Symbol64("echo_arena"), 0));
  EXPECT_TRUE(WaitsForDownload(evr::Symbol64("echo_combat"), 100));
  EXPECT_FALSE(WaitsForDownload(evr::Symbol64("echo_arena"), kNoDownload));
  EXPECT_FALSE(WaitsForDownload(evr::Symbol64("social_2.0"), 50));  // the way back to a lobby
  EXPECT_FALSE(WaitsForDownload(~0ULL, 50));
}
