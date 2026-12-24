#include <gtest/gtest.h>

#include "features/profiler/draw_census.h"

using namespace evr::quest::profiler::census;

namespace {
Range R(std::uint64_t from, std::uint64_t to, std::uint64_t mesh, std::uint64_t scene, std::uint64_t name, char kind, std::uint32_t index = 0) {
    Range r;
    r.from = from, r.to = to, r.mesh = mesh, r.scene = scene, r.name = name, r.kind = kind, r.index = index;
    r.at[0] = 1.5f;
    return r;
}
}  // namespace

TEST(DrawCensus, SaysWhichModelTheDrawsBelongTo) {
    const std::vector<Range> ranges = {R(300, 400, 7, 50, 0xabc, 'L', 12), R(100, 200, 1, 10, 0x77, 'A'), R(200, 300, 2, 11, 0x77, 'A'), R(900, 950, 7, 50, 0xabc, 'L', 12)};
    const std::vector<Draw> draws = {{100, 5000}, {199, 1000}, {200, 3000}, {300, 20000}, {900, 10000}, {99, 2000}, {400, 4000}, {5000, 1000}};
    const std::string s = Report(3.0, ranges, draws, 2);
    EXPECT_EQ(s, "W t=3.0 draws=8 us=46 meshes=3 unknown=3 unknownus=7 lost=2\n"
                 "w L 0000000000000abc draws=2 us=30 meshes=1 copies=1\n"
                 "w A 0000000000000077 draws=3 us=9 meshes=2 copies=2\n"
                 "w l 12 draws=2 us=30 at=1.5,0.0,0.0\n");
}

TEST(DrawCensus, NothingDrawnAndNothingKnown) {
    EXPECT_EQ(Report(1, {}, {}, 0), "");
    EXPECT_EQ(Report(1, {}, {{5, 1000}}, 0), "W t=1.0 draws=1 us=1 meshes=0 unknown=1 unknownus=1 lost=0\n");
}

TEST(DrawCensus, NotInstalledItDoesNothing) {
    OnPass(1), OnPass(5000000000ull);
    EXPECT_EQ(Take(1), "");
}
