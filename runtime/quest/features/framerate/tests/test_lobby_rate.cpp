#include <gtest/gtest.h>

#include "features/framerate/lobby_rate.h"

using evr::quest::framerate::LobbyRate;
using evr::quest::framerate::Minute;
namespace {
constexpr std::uint64_t kMs = 1'000'000;
struct Play {
    LobbyRate r;
    Minute m;
    std::uint64_t now = 1, cpu = 0;
    int said = 0;
    void Go(int frames, std::uint64_t ms, std::uint64_t work, bool lobby = true) {
        for (int i = 0; i < frames; ++i) now += ms * kMs, cpu += work * kMs, said += r.Frame(lobby, now, cpu, &m);
    }
};
}  // namespace

TEST(LobbyRate, SaysOneMinute) {
    Play p;
    p.Go(700, 10, 7);  // the first 5 s are not counted
    EXPECT_EQ(p.said, 0);
    p.Go(6000, 10, 7);
    ASSERT_EQ(p.said, 1);
    EXPECT_NEAR(p.m.fps, 100, 0.5);
    EXPECT_NEAR(p.m.workMs, 7, 0.05);
    EXPECT_NEAR(p.m.slowest, 100, 1);
    EXPECT_EQ(p.m.seconds, 60u);
}
TEST(LobbyRate, FindsTheSlowestSecond) {
    Play p;
    p.Go(1500, 10, 7), p.Go(100, 25, 24), p.Go(6000, 10, 7);
    ASSERT_EQ(p.said, 1);
    EXPECT_NEAR(p.m.slowest, 40, 1);
}
TEST(LobbyRate, SaysAShorterVisitWhenLeft) {
    Play p;
    p.Go(2500, 10, 5), p.Go(3, 10, 5, false);
    ASSERT_EQ(p.said, 1);
    EXPECT_NEAR(p.m.fps, 100, 1);
    EXPECT_NEAR(p.m.seconds, 19, 1);
}
TEST(LobbyRate, SaysNothingOfAGlimpseOrElsewhere) {
    Play p;
    p.Go(900, 10, 5), p.Go(9000, 10, 5, false);
    EXPECT_EQ(p.said, 0);
}
