// features/framewait against a stand-in for the headset's OpenXR: a display that ticks, and the rules of xrWaitFrame.
#include <gtest/gtest.h>

#include <ctime>

#include "features/framewait/ahead.h"

using namespace evr::quest::framewait;
using Clock = std::chrono::steady_clock;

namespace {

constexpr std::int64_t kTick = 11111111;
struct Headset {
    std::mutex lock;
    std::atomic<int> inWait{0};
    int waits = 0, begins = 0, broken = 0, refuseFrom = -1;
    std::int64_t last = 0;
    bool open = true;
} H;

std::int64_t Now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }
std::int32_t Wait(std::uint64_t, const void*, FrameState* s) {  // the next tick, never the same one twice
    std::int64_t tick;
    {
        std::lock_guard<std::mutex> hold(H.lock);
        H.broken += H.inWait.fetch_add(1) != 0 || H.waits != H.begins || !H.open;
        if (H.refuseFrom >= 0 && H.waits >= H.refuseFrom) {
            H.refuseFrom = -1, --H.inWait;
            return -37;
        }
        ++H.waits;
        tick = std::max(H.last + 1, Now() / kTick + 1);
        H.last = tick;
    }
    std::this_thread::sleep_until(Clock::time_point(std::chrono::nanoseconds(tick * kTick)));
    s->displayTime = (tick + 2) * kTick, s->period = kTick, s->shouldRender = 1;
    --H.inWait;
    return 0;
}
void Work(double ms) {
    const auto end = Clock::now() + std::chrono::microseconds(static_cast<int>(ms * 1000));
    while (Clock::now() < end) {}
}
struct Game {
    Ahead& ahead = *new Ahead(&Wait);  // its thread lives on
    std::int64_t shown = 0;
    bool forward = true;
    ~Game() { EXPECT_TRUE(ahead.Drop()); }  // no wait of this test reaches into the next one
    double Run(int frames, double ms, bool allowed = true) {  // ms a frame
        const auto from = Clock::now();
        for (int i = 0; i < frames; ++i) {
            FrameState s;
            EXPECT_EQ(ahead.Wait(1, nullptr, &s), 0);
            forward &= s.displayTime > shown && s.period == kTick && s.shouldRender == 1;
            shown = s.displayTime;
            {
                std::lock_guard<std::mutex> hold(H.lock);
                ++H.begins;
                H.broken += H.begins != H.waits;
            }
            ahead.Begun(1, allowed);
            Work(ms);
        }
        return std::chrono::duration<double, std::milli>(Clock::now() - from).count() / frames;
    }
};
void Fresh() { H.waits = H.begins = H.broken = 0, H.last = 0, H.refuseFrom = -1, H.open = true; }

}  // namespace

TEST(FrameWait, NeedComesQuicklyAndGoesSlowly) {
    Need n;
    n.Frame(12000000, kTick), n.Frame(12000000, kTick);
    EXPECT_TRUE(n.On());
    for (int i = 0; i < 10; ++i) n.Frame(5000000, kTick);
    EXPECT_TRUE(n.On());
    for (int i = 0; i < 10; ++i) n.Frame(5000000, kTick);
    EXPECT_FALSE(n.On());
    n.Frame(12000000, kTick);
    EXPECT_FALSE(n.On());  // one slow frame is not enough
    for (int i = 0; i < 9; ++i) n.Frame(400000000, kTick), n.Frame(12000000, 0);
    EXPECT_FALSE(n.On());  // a level loads; no period known
    for (int i = 0; i < 1000; ++i) n.Frame(12000000, kTick);
    int off = 0;
    while (n.On() && off < 1000) n.Frame(5000000, kTick), ++off;
    EXPECT_EQ(off, 90);
}

TEST(FrameWait, ASlowFrameTakesItsOwnTime) {
    Fresh();
    Game g;
    double was = 0, now = 0;
    for (int i = 0; i < 3 && (i == 0 || now > 15.5); ++i)  // again when something else kept the machine busy
        was = g.Run(100, 13.4, false), g.Run(10, 13.4), now = g.Run(100, 13.4);
    std::printf("13.4 ms of work: %.1f ms a frame as Echo waits, %.1f ms with this\n", was, now);
    EXPECT_GT(was, 19.0);
    EXPECT_LT(now, 15.5);
    EXPECT_TRUE(g.ahead.Drop());
    EXPECT_EQ(H.broken, 0);
    EXPECT_TRUE(g.forward);
}

TEST(FrameWait, AFastFrameStaysAsItIs) {
    for (int i = 0; i < 4; ++i) {
        Fresh();
        Game g;
        const double ms = g.Run(100, 6);
        EXPECT_EQ(H.broken, 0);
        if (i < 3 && ms > 11.5) continue;  // something else kept the machine busy
        EXPECT_NEAR(ms, 11.1, 0.6);
        EXPECT_EQ(g.ahead.Seen().ahead, 0u);
        return;
    }
}

TEST(FrameWait, ChangingPlacesAndSessions) {
    Fresh();
    Game g;
    for (int round = 0; round < 6; ++round) {
        g.Run(12, 12.5);
        g.Run(3, 12.5, false);  // Echo Arena
        g.Run(6, 3);
        EXPECT_TRUE(g.ahead.Drop());  // the headset is taken off: the session ends
        EXPECT_EQ(H.inWait.load(), 0);
        H.waits = H.begins = 0;  // and a new one starts
    }
    EXPECT_GT(g.ahead.Seen().ahead, 20u);
    EXPECT_EQ(H.broken, 0);
}

TEST(FrameWait, ArenaNeverWaitsAhead) {
    Fresh();
    Game g;
    g.Run(40, 13, false);
    EXPECT_EQ(g.ahead.Seen().ahead, 0u);
}

TEST(FrameWait, RefusedMeansAsBefore) {
    Fresh();
    Game g;
    g.Run(10, 13);
    H.refuseFrom = H.waits + 1;
    g.Run(10, 13);  // each of the game's waits still works
    EXPECT_TRUE(g.ahead.Off());
    const auto had = g.ahead.Seen().ahead;
    g.Run(20, 13);
    EXPECT_EQ(g.ahead.Seen().ahead, had);
    EXPECT_EQ(H.broken, 0);
}

TEST(FrameWait, TwoThreadsThatWaitBothReturn) {
    Fresh();
    for (int round = 0; round < 40; ++round) {
        static std::atomic<int> calls;
        calls = 0;
        Ahead& a = *new Ahead([](std::uint64_t, const void*, FrameState* s) {  // its thread lives on
            ++calls;
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            return s->period = kTick, 0;
        });
        FrameState s;
        for (int i = 0; i < 4; ++i) a.Wait(1, nullptr, &s), Work(12);
        a.Begun(1, true);
        std::atomic<int> back{0};
        std::thread other([&] { FrameState o; a.Wait(1, nullptr, &o), ++back; });
        a.Wait(1, nullptr, &s), ++back;
        other.join();
        EXPECT_EQ(back.load(), 2);
        EXPECT_EQ(calls.load(), 6);  // one ahead, one of its own
    }
}

TEST(FrameWait, RulesHoldWhateverHappens) {  // frames of every length, places and sessions changing at random
    Fresh();
    Game g;
    unsigned n = 7;
    const auto random = [&](unsigned below) { return n = n * 1103515245 + 12345, (n >> 16) % below; };
    for (int i = 0; i < 400; ++i) {
        g.Run(1, random(4) == 0 ? 1 : 10 + random(12), random(5) != 0);
        if (random(12) != 0) continue;
        EXPECT_TRUE(g.ahead.Drop());
        EXPECT_EQ(H.inWait.load(), 0);
        std::lock_guard<std::mutex> hold(H.lock);
        H.waits = H.begins = 0;
    }
    EXPECT_GT(g.ahead.Seen().ahead, 50u);
    EXPECT_FALSE(g.ahead.Off());
    EXPECT_EQ(H.broken, 0);
    EXPECT_TRUE(g.forward);
}
