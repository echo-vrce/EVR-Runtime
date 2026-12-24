// QUIT closes the activity once and ends the process only when the game does not end by itself. Stand-ins, no game.
#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>

#include "features/quit/quit_quest.h"

namespace q = evr::quest::quit;

namespace {
int g_activity;  // only its address matters
struct App { std::uint64_t before[3]; void* activity; } g_app;
void* g_appNow;
int g_finished;
void* g_closed;
std::atomic<int> g_exits;

void* TheApp() { return g_appNow; }
void Finish(void* a) { ++g_finished; g_closed = a; }
void Exit() { ++g_exits; }

struct Quit : ::testing::Test {
    void SetUp() override {
        g_app = {{1, 2, 3}, &g_activity};
        g_appNow = &g_app;
        g_finished = 0;
        g_closed = nullptr;
        g_exits = 0;
        q::InstallAt({&TheApp, &Finish, &Exit, 50});
    }
};
}  // namespace

TEST_F(Quit, ClosesTheActivityOnceThenEndsAProcessThatStays) {
    q::OnQuit();
    q::OnQuit();  // clicked again while it closes
    EXPECT_EQ(g_finished, 1);
    EXPECT_EQ(g_closed, &g_activity);
    EXPECT_EQ(g_exits, 0);
    for (int i = 0; i < 100 && g_exits == 0; ++i) usleep(20 * 1000);
    EXPECT_EQ(g_exits, 1);
}

TEST_F(Quit, NoActivityNothingHappensAndTheNextClickTriesAgain) {
    g_app.activity = nullptr;
    q::OnQuit();
    g_appNow = nullptr;
    q::OnQuit();
    usleep(150 * 1000);
    EXPECT_EQ(g_finished, 0);
    EXPECT_EQ(g_exits, 0);
    g_appNow = &g_app;
    g_app.activity = &g_activity;
    q::OnQuit();
    EXPECT_EQ(g_finished, 1);
    for (int i = 0; i < 100 && g_exits == 0; ++i) usleep(20 * 1000);  // its thread ends before the test does
}

TEST_F(Quit, AnotherLibraryStaysAsItIs) {
    EXPECT_FALSE(q::Install(nullptr, 0, "/nowhere"));
}
