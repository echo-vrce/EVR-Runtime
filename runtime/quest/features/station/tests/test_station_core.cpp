// Pure logic of the station feature (station_core.h): ours-from-his, the mirror, the sane range, the pins, the lines.
#include <gtest/gtest.h>

#include <cstring>
#include <vector>

#include "features/station/station_core.h"
#include "features/station/station_pins.h"

using namespace evr::quest::station;
namespace P = evr::quest::station::pins;

TEST(StationCore, OursIsHisMinusOne) {
    EXPECT_EQ(OursFromHis(9), 8);  // 8 weapons + lock
    EXPECT_EQ(OursFromHis(8), 7);  // 7 tac mods / 7 ordnances + lock
    EXPECT_EQ(OursFromHis(5), 4);  // a stock column + lock
    EXPECT_EQ(OursFromHis(32), 31);
}

TEST(StationCore, HisZeroStaysZero) {
    EXPECT_EQ(OursFromHis(0), 0);  // his "not published" stays "not published" (1 -> 0: the stand-in suite's own test)
}

TEST(StationCore, PickPokeFirstColumnAboveZero) {
    uint8_t v = 0xee;
    const uint8_t a[3] = {9, 8, 8}, b[3] = {0, 1, 8}, c[3] = {0, 0, 0};
    EXPECT_EQ(PickPoke(a, &v), 0);
    EXPECT_EQ(v, 8);
    EXPECT_EQ(PickPoke(b, &v), 1);
    EXPECT_EQ(v, 0);
    v = 0xee;
    EXPECT_EQ(PickPoke(c, &v), -1);
    EXPECT_EQ(v, 0xee);
}

TEST(StationCore, SaneRange) {
    const uint8_t ok[3] = {9, 8, 32}, zero[3] = {0, 0, 0}, bad[3] = {9, 33, 8};
    EXPECT_TRUE(SaneCounts(ok));
    EXPECT_TRUE(SaneCounts(zero));
    EXPECT_FALSE(SaneCounts(bad));
}

TEST(StationCore, MirrorCopiesEveryOtherByte) {
    std::vector<uint8_t> his(kPageSize), ours(kPageSize, 0xAA);
    for (size_t i = 0; i < kPageSize; ++i) his[i] = static_cast<uint8_t>((i * 7 + 3) & 0x1f);
    BuildMirror(his.data(), ours.data());
    size_t diff = 0;
    for (size_t i = 0; i < kPageSize; ++i) {
        if (i >= P::kCellsInPage && i < P::kCellsInPage + 3) continue;
        diff += his[i] != ours[i];
    }
    EXPECT_EQ(diff, 0u);
    EXPECT_EQ(ours[P::kLayoutInPage], his[P::kLayoutInPage]);
}

TEST(StationCore, MirrorCellsAreOurs) {
    std::vector<uint8_t> his(kPageSize, 0), ours(kPageSize, 0);
    his[P::kCellsInPage + 0] = 9;
    his[P::kCellsInPage + 1] = 8;
    his[P::kCellsInPage + 2] = 8;
    BuildMirror(his.data(), ours.data());
    EXPECT_EQ(ours[P::kCellsInPage + 0], 8);
    EXPECT_EQ(ours[P::kCellsInPage + 1], 7);
    EXPECT_EQ(ours[P::kCellsInPage + 2], 7);
}

TEST(StationCore, PinsMatchOnlyTheExactBytes) {
    uint8_t head[16], window[72];
    std::memcpy(head, P::kNodeHead, 16);
    std::memcpy(window, P::kWindow, 72);
    EXPECT_TRUE(PinsMatch(head, window));
    window[34] ^= 1;  // the `add #0xed4` word
    EXPECT_FALSE(PinsMatch(head, window));
    window[34] ^= 1;
    head[15] ^= 0x80;
    EXPECT_FALSE(PinsMatch(head, window));
}

TEST(StationCore, WindowNamesTheCacheAndTheCellsOffset) {
    uint32_t add1 = 0, add2 = 0;
    std::memcpy(&add1, P::kWindow + 16, 4);
    std::memcpy(&add2, P::kWindow + 32, 4);
    EXPECT_EQ((add1 >> 10) & 0xfff, P::kPgVaddr & 0xfff);
    EXPECT_EQ((add2 >> 10) & 0xfff, P::kCellsInPage);
}

TEST(StationCore, LineTexts) {
    Snap s;
    s.pg = PgState::kEcPage;
    s.page = true;
    s.cells[0] = 9;
    s.cells[1] = 8;
    s.cells[2] = 8;
    s.layout[0] = 4;
    s.layout[3] = 1;
    EXPECT_EQ(LookLine(3, s),
              "station look #3: pg=ec_page cells=9/8/8 (items+lock) items-only=8/7/7 layout y=4/0/0 centre=1/0/0");
    Snap u;
    EXPECT_EQ(LookLine(1, u), "station look #1: pg=null page=unresolved");
    const uint8_t his[3] = {9, 8, 8};
    EXPECT_EQ(ArmedLine(0x10, 0x20, his), "station armed: page pointer 0x10 -> 0x20 (ours); n his 9/8/8, ours 8/7/7");
    EXPECT_EQ(ChangeLine(2, his), "station n #2: his 9/8/8, ours 8/7/7");
}

TEST(StationCore, SnapCompare) {
    Snap a, b;
    EXPECT_EQ(a, b);
    b.cells[2] = 1;
    EXPECT_NE(a, b);
    b = a;
    b.layout[5] = 1;
    EXPECT_NE(a, b);
}

TEST(StationCore, BudgetIsBounded) {
    Budget k(2);
    int n = 0;
    EXPECT_TRUE(k.Take(&n));
    EXPECT_EQ(n, 1);
    EXPECT_TRUE(k.Take(&n));
    EXPECT_EQ(n, 2);
    EXPECT_FALSE(k.Take(&n));
}
