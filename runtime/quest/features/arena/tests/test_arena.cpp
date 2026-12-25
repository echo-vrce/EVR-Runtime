// The boost in Echo Arena, with a stand-in for OpenXR. One process is one start, so the tests build on each other.
#include <gtest/gtest.h>

#include <cstring>
#include <tuple>
#include <vector>

#include "features/arena/arena_quest.h"
#include "features/arena/in_arena.h"
#include "features/profiler/profile_rules.h"

using namespace evr::quest;
using Call = std::tuple<std::uint64_t, int, int>;

namespace {
std::vector<Call> g_calls;
std::int32_t Level(std::uint64_t session, int domain, int level) { return g_calls.emplace_back(session, domain, level), 0; }
std::vector<Call> Taken() { return std::exchange(g_calls, {}); }
constexpr int kCpu = 1, kGpu = 2;
}  // namespace

TEST(Arena, BoostWhileThereAndWhatTheLibraryWantsAfter) {
    void *f = reinterpret_cast<void*>(&Level), *other = f;
    arena::SeeFunction("xrPerfSettingsSetPerformanceLevelEXT", &f);
    EXPECT_EQ(f, reinterpret_cast<void*>(&Level));  // off
    arena::Prepare("/nowhere");
    EXPECT_TRUE(arena::WantsOpenXr());
    arena::Tick(true, 100), arena::Tick(false, 200);  // no OpenXR: nothing to call
    arena::SeeFunction("xrSomethingElse", &other);
    EXPECT_EQ(other, reinterpret_cast<void*>(&Level));
    arena::SeeFunction("xrPerfSettingsSetPerformanceLevelEXT", &f);
    ASSERT_NE(f, reinterpret_cast<void*>(&Level));
    void* again = f;
    arena::SeeFunction("xrPerfSettingsSetPerformanceLevelEXT", &again);
    EXPECT_EQ(again, f);
    const auto library = reinterpret_cast<decltype(&Level)>(f);
    arena::SetSession(42);

    library(42, kCpu, 75), library(42, kGpu, 75);  // the lobby
    EXPECT_EQ(Taken(), (std::vector<Call>{{42, kCpu, 75}, {42, kGpu, 75}}));
    arena::Tick(true, 1000);
    EXPECT_EQ(Taken(), (std::vector<Call>{{42, kCpu, 75}, {42, kGpu, 75}}));
    library(42, kCpu, 50), library(42, kGpu, 50);  // it lowers them in Echo Arena
    EXPECT_EQ(Taken(), (std::vector<Call>{{42, kCpu, 75}, {42, kGpu, 75}}));
    arena::Tick(true, 15999);
    EXPECT_TRUE(Taken().empty());
    arena::Tick(true, 16000);
    EXPECT_EQ(Taken(), (std::vector<Call>{{42, kCpu, 75}}));
    arena::Tick(false, 17000);
    EXPECT_EQ(Taken(), (std::vector<Call>{{42, kCpu, 50}, {42, kGpu, 50}}));
    arena::Tick(false, 90000);
    EXPECT_TRUE(Taken().empty());

    arena::Tick(true, 100000), Taken();
    library(42, kCpu, 75), library(42, kGpu, 75);  // the lobby again, seen by the library first
    Taken();
    arena::Tick(false, 100500);
    EXPECT_EQ(Taken(), (std::vector<Call>{{42, kCpu, 75}, {42, kGpu, 75}}));
    arena::SetSession(0);  // the session has ended
    arena::Tick(true, 200000);
    EXPECT_TRUE(Taken().empty());
}

TEST(Arena, TheDrawingHooksAreTold) {
    arena::Tick(true, 300000);
    EXPECT_TRUE(arena::Here());
    arena::Tick(false, 300500);
    EXPECT_FALSE(arena::Here());
}

TEST(Arena, OnlyWithoutALobbyBesideIt) {
    constexpr std::uint64_t kArena = 0x7691d78d414c5701, kLobby = 0x05361c73bb73db19, kWing = 0xcb9977f7fc2b4526, kOther = 5, kFission = 0xdf5ca7b7dfa383d4;
    const auto only = [](std::vector<std::uint64_t> l) { return evr::profile::OnlyArena(l.data(), l.size()); };
    EXPECT_TRUE(only({kArena}));
    EXPECT_TRUE(only({kOther, kArena}));
    EXPECT_FALSE(only({kArena, kLobby}));
    EXPECT_FALSE(only({kWing, kArena}));
    EXPECT_FALSE(only({kFission}));
    EXPECT_FALSE(only({}));
}
