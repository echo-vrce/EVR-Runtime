#include "cdn/cdn_progress.h"

#include <gtest/gtest.h>

#include "evr/symbol.h"

namespace {

using namespace evr_cdn;

Progress Downloading(std::uint64_t done, std::uint64_t total, int file, int files, std::uint64_t rate = 0) {
  Progress p;
  p.phase = Phase::Downloading;
  p.done = done;
  p.total = total;
  p.file = file;
  p.files = files;
  p.rate = rate;
  return p;
}

TEST(CdnProgress, IdleHoldsNothingAndShowsNothing) {
  const Progress p;
  EXPECT_FALSE(HoldsMatchmaking(p));
  EXPECT_EQ(TerminalHeader(p), "");
}

TEST(CdnProgress, APartyMembersDownloadHoldsToo) {
  Progress p;
  p.party = 43;
  EXPECT_TRUE(HoldsMatchmaking(p));
  EXPECT_EQ(TerminalHeader(p), "PARTY DOWNLOADING 43%");
  EXPECT_TRUE(LabelChanged(Progress{}, p));
  Progress own = Downloading(370, 1000, 2, 4);
  own.party = 43;
  EXPECT_EQ(TerminalHeader(own), "DOWNLOADING 37% 2/4");  // ours first
}

TEST(CdnProgress, AFullDiskIsSaidAndHoldsNothing) {
  Progress p;
  p.shortBytes = 1166ull << 20;
  EXPECT_FALSE(HoldsMatchmaking(p));
  EXPECT_EQ(TerminalHeader(p), "STORAGE FULL: FREE 2 GB");
  EXPECT_TRUE(LabelChanged(Progress{}, p));
  EXPECT_TRUE(LabelChanged(p, Progress{}));
  p.shortBytes = 1;
  EXPECT_EQ(TerminalHeader(p), "STORAGE FULL: FREE 1 GB");
  p.shortBytes = 12ull << 30;
  EXPECT_LE(TerminalHeader(p).size(), 24u);
  p.party = 43;  // that one does hold, so it is the one to say
  EXPECT_EQ(TerminalHeader(p), "PARTY DOWNLOADING 43%");
}

TEST(CdnProgress, PercentByBytesThenByFiles) {
  EXPECT_EQ(Percent(Downloading(250, 1000, 1, 1)), 25);
  EXPECT_EQ(Percent(Downloading(1200, 1000, 1, 1)), 100);  // a server that sent more than it said
  EXPECT_EQ(Percent(Downloading(0, 0, 3, 4)), 50);         // no sizes known: two of four behind us
  EXPECT_EQ(Percent(Downloading(0, 0, 0, 0)), 0);
}

TEST(CdnProgress, HeaderFitsTheTerminal) {
  EXPECT_EQ(TerminalHeader(Downloading(370, 1000, 2, 4)), "DOWNLOADING 37% 2/4");
  EXPECT_EQ(TerminalHeader(Downloading(999, 1000, 1, 1)), "DOWNLOADING 99%");
  Progress p = Downloading(1000, 1000, 3, 4);
  p.phase = Phase::Installing;
  EXPECT_EQ(TerminalHeader(p), "INSTALLING 3/4");
  for (const std::string& s : {TerminalHeader(Downloading(100, 100, 10, 10)), TerminalHeader(p)}) {
    EXPECT_LE(s.size(), 24u);  // about the width of the stock headers
    for (char c : s) EXPECT_TRUE(c >= 0x20 && c <= 0x7e);
  }
}

TEST(CdnProgress, StatusDecodesAsTheGameDoes) {
  const StatusFlags grey = DecodeStatus(kGreyStatus);
  EXPECT_EQ(grey.b[1], 1);
  EXPECT_EQ(grey.b[2], 1);
  const StatusFlags idle = DecodeStatus(-1);
  for (std::uint8_t v : idle.b) EXPECT_EQ(v, 0);
  EXPECT_EQ(DecodeStatus(14).b[7], 1);
  EXPECT_EQ(DecodeStatus(3).b[0], 1);
}

TEST(CdnProgress, ReleaseEventsAreTheGamesOwn) {
  EXPECT_EQ(kCanceled, evr::Symbol64("delegate_onmatchmakingcanceled"));
  EXPECT_EQ(kRedraw, evr::Symbol64("evt_dbg_update_podium_ui"));
}

TEST(CdnProgress, EveryTerminalPressIsDropped) {
  for (const char* n : {"left_button_press", "right_button_press", "single_button_press", "button_press"})
    EXPECT_TRUE(IsButtonPress(evr::Symbol64(n))) << n;
  EXPECT_FALSE(IsButtonPress(evr::Symbol64("delegate_onmatchmakingcanceled")));
  EXPECT_TRUE(IsLockReason("Matchmaking Lockout"));
  EXPECT_FALSE(IsLockReason("PUBLIC MATCH"));
}

TEST(CdnProgress, OnlyReasonsAboutThePartyGoWithAMember) {
  for (const char* yes : {"Party Member In Match", "Party Member Needs Combat", "Party Too Big: 5/4"}) EXPECT_TRUE(IsPartyReason(yes)) << yes;
  for (const char* no : {"Matchmaking Lockout", "PUBLIC MATCH", "Combat Unavailable on Quest", ""}) EXPECT_FALSE(IsPartyReason(no)) << no;
  EXPECT_FALSE(IsPartyReason(nullptr));
}

// The second visit to the lobby: the first one's terminal was still told, in a level that was gone (PC crash 0x4d9ed1).
TEST(CdnProgress, ATerminalGoesWithItsLevel) {
  std::set<std::pair<std::uint64_t, std::uint64_t>> terminals = {{0x1000, 7}, {0x2000, 7}, {0x2000, 8}, {0x3000, 7}};
  const auto alive = [](std::uint64_t space) { return space == 0x2000; };
  EXPECT_EQ(LiveSpaces(terminals, alive), std::set<std::uint64_t>{0x2000});
  EXPECT_EQ(terminals.size(), 2u);
  EXPECT_TRUE(LiveSpaces(terminals, [](std::uint64_t) { return false; }).empty());
  EXPECT_TRUE(terminals.empty());
}

TEST(CdnProgress, TerminalsToldOnlyWhenTheLabelMoves) {
  const Progress a = Downloading(100, 1000, 1, 2), b = Downloading(105, 1000, 1, 2), c = Downloading(200, 1000, 1, 2);
  EXPECT_FALSE(LabelChanged(a, b));
  EXPECT_TRUE(LabelChanged(a, c));
  EXPECT_TRUE(LabelChanged(Progress{}, a));
  EXPECT_TRUE(LabelChanged(a, Progress{}));
}

}  // namespace
