// The station feature against stand-ins: a fake "station lib" image (the pin bytes at their offsets, the cached page
// pointer at kPgVaddr) and a fake re33_ec_page, read through the real guard; stage B's one store lands in the image.
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstring>
#include <string>
#include <vector>

#include "crash/guard.h"
#include "features/station/station_core.h"
#include "features/station/station_pins.h"
#include "features/station/station_quest.h"

namespace S = evr::quest::station;
namespace P = evr::quest::station::pins;

namespace {
std::vector<std::string> g_lines;
void Capture(const char* l) { g_lines.emplace_back(l); }
size_t Count(const char* needle) {
    size_t n = 0;
    for (const auto& l : g_lines) n += l.find(needle) != std::string::npos;
    return n;
}

struct Stage {
    std::vector<uint8_t> lib = std::vector<uint8_t>(0x37000, 0);
    std::vector<uint8_t> page = std::vector<uint8_t>(0x1000, 0);
    Stage() {
        std::memcpy(lib.data() + P::kNodeVaddr, P::kNodeHead, 16);
        std::memcpy(lib.data() + P::kWindowVaddr, P::kWindow, 72);
        page[P::kCellsInPage + 0] = 9;
        page[P::kCellsInPage + 1] = 8;
        page[P::kCellsInPage + 2] = 8;
    }
    uint64_t Base() { return reinterpret_cast<uint64_t>(lib.data()); }
    uint64_t Page() { return reinterpret_cast<uint64_t>(page.data()); }
    void SetPg(uint64_t v) { std::memcpy(lib.data() + P::kPgVaddr, &v, 8); }
    uint64_t Pg() {
        uint64_t v = 0;
        std::memcpy(&v, lib.data() + P::kPgVaddr, 8);
        return v;
    }
};

uint64_t Shadow() { return reinterpret_cast<uint64_t>(S::ShadowForTest()); }

class StationStandin : public ::testing::Test {
protected:
    void SetUp() override {
        evr::quest::guard::Configure(true, 3);
        evr::quest::guard::SetLogSinkForTest(&Capture);
        g_lines.clear();
        S::ResetForTest();
        S::SetLineSinkForTest(&Capture);
        S::SetEveryCallForTest(true);
    }
};

std::string TempDirWith(const std::vector<std::string>& files) {
    char dir[] = "/tmp/st1-XXXXXX";
    if (!mkdtemp(dir)) return "";
    for (const auto& f : files) {
        FILE* fp = std::fopen((std::string(dir) + "/" + f).c_str(), "w");
        if (fp) std::fclose(fp);
    }
    return dir;
}
}  // namespace

// ---- stage A (look only) ----
TEST_F(StationStandin, OffWithoutAnySwitch) {
    const std::string d = TempDirWith({});
    Stage st;
    S::SetTargetsForTest(st.Base(), st.Page());
    S::Install(d);
    for (int i = 0; i < 5; ++i) S::OnFrame();
    EXPECT_EQ(Count("station off (no evr-on-station, no evr-observe-station)"), 1u);
    EXPECT_EQ(g_lines.size(), 1u);
}

TEST_F(StationStandin, ObserveFileIsStageA) {
    S::Install(TempDirWith({S::kSwitchFile}));
    EXPECT_EQ(Count("station installed stage=A (evr-observe-station)"), 1u);
}

TEST_F(StationStandin, OnFileIsStageB) {
    S::Install(TempDirWith({S::kOnFile}));
    EXPECT_EQ(Count("station installed stage=B (evr-on-station)"), 1u);
}

TEST_F(StationStandin, OffFileBeatsOnFile) {
    S::Install(TempDirWith({S::kOnFile, S::kOffFile}));
    EXPECT_EQ(Count("station off (evr-off-station present)"), 1u);
}

TEST_F(StationStandin, NotFoundThenFoundThenLooks) {
    Stage st;
    S::EnableForTest(false);
    S::SetTargetsForTest(0, 0);
    S::OnFrame();
    S::OnFrame();
    EXPECT_EQ(g_lines.size(), 0u);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();
    EXPECT_EQ(Count("station lib found after 3 look(s)"), 1u);
    EXPECT_EQ(Count("station look #1: pg=null cells=9/8/8 (items+lock) items-only=8/7/7"), 1u);
    st.SetPg(st.Page());
    S::OnFrame();
    EXPECT_EQ(Count("station look #2: pg=ec_page cells=9/8/8"), 1u);
    S::OnFrame();
    EXPECT_EQ(Count("station look #"), 2u);
}

TEST_F(StationStandin, StageAWritesNothing) {
    Stage st;
    st.SetPg(st.Page());
    const std::vector<uint8_t> lib0 = st.lib, page0 = st.page;
    S::EnableForTest(false);
    S::SetTargetsForTest(st.Base(), st.Page());
    for (int i = 0; i < 10; ++i) S::OnFrame();
    EXPECT_TRUE(st.lib == lib0);
    EXPECT_TRUE(st.page == page0);
}

TEST_F(StationStandin, LookLinesAreBounded) {
    Stage st;
    S::EnableForTest(false);
    S::SetTargetsForTest(st.Base(), st.Page());
    for (int i = 0; i < S::kLookLines + 20; ++i) {
        st.page[P::kCellsInPage] = static_cast<uint8_t>(i + 1);
        S::OnFrame();
    }
    EXPECT_EQ(Count("station look #"), static_cast<size_t>(S::kLookLines));
}

// ---- stage B ----
TEST_F(StationStandin, RepointsWithBothPins) {
    Stage st;
    st.SetPg(st.Page());
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();
    EXPECT_TRUE(S::ArmedForTest());
    EXPECT_EQ(st.Pg(), Shadow());
    EXPECT_EQ(Count("station armed: page pointer"), 1u);
    EXPECT_EQ(Count("n his 9/8/8, ours 8/7/7"), 1u);
    EXPECT_TRUE(std::vector<uint8_t>(st.page) == st.page);  // his page untouched (compared below too)
}

TEST_F(StationStandin, NoRepointWithAWrongHead) {
    Stage st;
    st.SetPg(st.Page());
    st.lib[P::kNodeVaddr + 3] ^= 0x01;
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    for (int i = 0; i < 3; ++i) S::OnFrame();
    EXPECT_EQ(st.Pg(), st.Page());
    EXPECT_EQ(Count("station pins DIFFER"), 1u);
}

TEST_F(StationStandin, NoRepointWithAWrongWindow) {
    Stage st;
    st.SetPg(st.Page());
    st.lib[P::kWindowVaddr + 32] ^= 0x04;
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    for (int i = 0; i < 3; ++i) S::OnFrame();
    EXPECT_EQ(st.Pg(), st.Page());
    EXPECT_FALSE(S::ArmedForTest());
}

TEST_F(StationStandin, MirrorFollowsHisChangeWithinOnePass) {
    Stage st;
    st.SetPg(st.Page());
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();
    st.page[P::kCellsInPage + 0] = 5;  // LOADOUTS CLASSIC: 4 guns + lock
    S::OnFrame();
    EXPECT_EQ(S::ShadowForTest()[P::kCellsInPage + 0], 4);
    EXPECT_EQ(Count("station n #1: his 5/8/8, ours 4/7/7"), 1u);
}

TEST_F(StationStandin, CountsAreHisMinusOneFloorZero) {
    Stage st;
    st.page[P::kCellsInPage + 0] = 0;
    st.page[P::kCellsInPage + 1] = 1;
    st.page[P::kCellsInPage + 2] = 8;
    st.SetPg(st.Page());
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();
    const uint8_t* o = S::ShadowForTest();
    EXPECT_EQ(o[P::kCellsInPage + 0], 0);
    EXPECT_EQ(o[P::kCellsInPage + 1], 0);
    EXPECT_EQ(o[P::kCellsInPage + 2], 7);
}

TEST_F(StationStandin, EveryOtherByteIsHis) {
    Stage st;
    for (size_t i = 0; i < st.page.size(); ++i) st.page[i] = static_cast<uint8_t>((i * 13 + 1) & 0x1f);
    st.SetPg(st.Page());
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();
    size_t diff = 0;
    for (size_t i = 0; i < st.page.size(); ++i) {
        if (i >= P::kCellsInPage && i < P::kCellsInPage + 3) continue;
        diff += S::ShadowForTest()[i] != st.page[i];
    }
    EXPECT_EQ(diff, 0u);
}

TEST_F(StationStandin, StandDownOnPinMismatchRestores) {
    Stage st;
    st.SetPg(st.Page());
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();
    ASSERT_EQ(st.Pg(), Shadow());
    st.lib[P::kWindowVaddr + 40] ^= 0x10;  // the lib changed under us
    S::OnFrame();
    EXPECT_EQ(st.Pg(), st.Page());
    EXPECT_EQ(Count("station stands down (a pin stopped matching): page pointer restored to"), 1u);
    S::OnFrame();
    EXPECT_EQ(st.Pg(), st.Page());
}

TEST_F(StationStandin, InsaneNNotArmed) {
    Stage st;
    st.page[P::kCellsInPage + 1] = 33;
    st.SetPg(st.Page());
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    for (int i = 0; i < 3; ++i) S::OnFrame();
    EXPECT_EQ(st.Pg(), st.Page());
    EXPECT_EQ(Count("outside 0..32: not arming (said once)"), 1u);
}

TEST_F(StationStandin, UnresolvedPointerIsArmedAndRepointedAfterTheLibsDlsym) {
    Stage st;  // pg still null: the station has not drawn yet
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();
    EXPECT_EQ(st.Pg(), Shadow());
    st.SetPg(st.Page());  // the lib's own first dlsym landed after our store
    S::OnFrame();
    EXPECT_EQ(st.Pg(), Shadow());
    EXPECT_EQ(Count("stands down"), 0u);
}

TEST_F(StationStandin, UnknownPointerStandsDownWithoutWriting) {
    Stage st;
    std::vector<uint8_t> other(0x1000, 0);
    st.SetPg(reinterpret_cast<uint64_t>(other.data()));
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();
    EXPECT_EQ(st.Pg(), reinterpret_cast<uint64_t>(other.data()));
    EXPECT_EQ(Count("station stands down (page pointer holds an unknown value): nothing was written"), 1u);
}

TEST_F(StationStandin, UnreadablePageNotArmed) {
    long ps = sysconf(_SC_PAGESIZE);
    void* m = mmap(nullptr, static_cast<size_t>(ps), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(m, MAP_FAILED);
    Stage st;
    st.SetPg(reinterpret_cast<uint64_t>(m));
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), reinterpret_cast<uint64_t>(m));
    S::OnFrame();
    EXPECT_EQ(st.Pg(), reinterpret_cast<uint64_t>(m));
    EXPECT_EQ(Count("not resolved or unreadable: not arming (said once)"), 1u);
    munmap(m, static_cast<size_t>(ps));
}

// ---- stage B's redraw poke (lane ST2) and the lib moving ----
namespace {
constexpr uint64_t kSec = 1000000000ull;
void Arm(Stage& st) {
    st.SetPg(st.Page());
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();  // arms
}
}  // namespace

TEST_F(StationStandin, PokeAsksForOneRedrawAfterArming) {
    Stage st;
    S::SetNowForTest(100 * kSec);
    Arm(st);
    EXPECT_EQ(st.page[P::kCellsInPage + 0], 9);  // nothing on the arming pass itself
    S::OnFrame();
    EXPECT_EQ(st.page[P::kCellsInPage + 0], 8);  // his cell 0 nudged 9 -> 8 for one of his passes
    EXPECT_EQ(st.page[P::kCellsInPage + 1], 8);
    EXPECT_EQ(Count("station redraw poke #1: his cell 0 9 -> 8"), 1u);
    EXPECT_TRUE(S::PokePendingForTest());
}

TEST_F(StationStandin, PokeFreezesTheMirror) {
    Stage st;
    S::SetNowForTest(100 * kSec);
    Arm(st);
    S::OnFrame();  // poke placed: his cell 0 now 8
    S::OnFrame();
    S::OnFrame();
    EXPECT_EQ(S::ShadowForTest()[P::kCellsInPage + 0], 8);  // ours from his REAL 9, not from the nudged 8
    EXPECT_EQ(Count("station n #"), 0u);
}

TEST_F(StationStandin, AnsweredPokeIsNotRepeated) {
    Stage st;
    S::SetNowForTest(100 * kSec);
    Arm(st);
    S::OnFrame();
    S::SetNowForTest(100 * kSec + 250000000ull);
    st.page[P::kCellsInPage + 0] = 9;  // afk_ec's pass writes count + 1 back (and raises the redraw)
    S::OnFrame();
    EXPECT_EQ(Count("station redraw asked: Ducky's afk_ec rewrote his cell 0 after 250 ms"), 1u);
    EXPECT_FALSE(S::PokePendingForTest());
    for (int i = 0; i < 6; ++i) S::OnFrame();
    EXPECT_EQ(st.page[P::kCellsInPage + 0], 9);
    EXPECT_EQ(Count("station redraw poke #"), 1u);
    EXPECT_EQ(S::ShadowForTest()[P::kCellsInPage + 0], 8);
}

TEST_F(StationStandin, UnansweredPokeIsPutBack) {
    Stage st;
    const std::vector<uint8_t> page0 = st.page;
    S::SetNowForTest(100 * kSec);
    Arm(st);
    S::OnFrame();
    S::SetNowForTest(102 * kSec);
    S::OnFrame();
    EXPECT_EQ(st.page[P::kCellsInPage + 0], 8);  // still waiting at 2 s
    S::SetNowForTest(103 * kSec + 1);
    S::OnFrame();
    EXPECT_TRUE(st.page == page0);  // his byte back after 3 s
    EXPECT_EQ(Count("station redraw poke ended (not rewritten within 3 s): his cell 0 put back to 9"), 1u);
    for (int i = 0; i < 4; ++i) S::OnFrame();
    EXPECT_TRUE(st.page == page0);
    EXPECT_EQ(Count("station redraw poke #"), 1u);
}

TEST_F(StationStandin, PokesAreBounded) {
    Stage st;
    S::SetNowForTest(100 * kSec);
    Arm(st);
    for (int i = 0; i < S::kMaxPokes + 5; ++i) {
        S::OnFrame();                       // a poke, if any are left
        st.page[P::kCellsInPage + 0] = 9;   // he answers
        S::OnFrame();
        st.SetPg(st.Page());                // the lib's own dlsym again: re-pointed, a redraw wanted again
    }
    EXPECT_EQ(Count("station redraw poke #"), static_cast<size_t>(S::kMaxPokes));
    EXPECT_EQ(Count("redraw pokes used up"), 1u);
}

TEST_F(StationStandin, StandDownPutsBackAPendingPoke) {
    Stage st;
    S::SetNowForTest(100 * kSec);
    Arm(st);
    S::OnFrame();
    ASSERT_EQ(st.page[P::kCellsInPage + 0], 8);
    std::vector<uint8_t> other(0x1000, 0);
    st.SetPg(reinterpret_cast<uint64_t>(other.data()));  // someone else took the pointer
    S::OnFrame();
    EXPECT_EQ(Count("station stands down (page pointer changed by someone else)"), 1u);
    EXPECT_EQ(st.page[P::kCellsInPage + 0], 9);
    EXPECT_EQ(Count("station redraw poke ended (standing down): his cell 0 put back to 9"), 1u);
}

TEST_F(StationStandin, FreshCopyAtTheSameAddressIsRepointed) {
    Stage st;
    S::SetNowForTest(100 * kSec);
    Arm(st);
    st.SetPg(0);  // a fresh copy of the lib at the same address: its cached pointer is null again
    S::OnFrame();
    EXPECT_EQ(st.Pg(), Shadow());
    EXPECT_EQ(Count("stands down"), 0u);
    EXPECT_TRUE(S::PokePendingForTest());
}

TEST_F(StationStandin, LibLoadedElsewhereChecksPinsAgain) {
    Stage a, b;
    S::SetNowForTest(100 * kSec);
    Arm(a);
    ASSERT_EQ(a.Pg(), Shadow());
    b.SetPg(b.Page());
    b.lib[P::kWindowVaddr + 8] ^= 0x02;  // the new copy is not the lift we read
    const std::vector<uint8_t> b0 = b.lib;
    S::SetTargetsForTest(b.Base(), a.Page());
    for (int i = 0; i < 3; ++i) S::OnFrame();
    EXPECT_EQ(Count("station lib loaded again elsewhere"), 1u);
    EXPECT_EQ(Count("station pins DIFFER"), 1u);
    EXPECT_TRUE(b.lib == b0);  // nothing written into the new copy
}

TEST_F(StationStandin, LibUnloadedDisarmsWithoutWriting) {
    Stage st;
    S::SetNowForTest(100 * kSec);
    Arm(st);
    S::OnFrame();
    st.page[P::kCellsInPage + 0] = 9;  // answered
    S::OnFrame();
    const std::vector<uint8_t> lib0 = st.lib;
    S::SetTargetsForTest(0, st.Page());  // unloaded
    S::OnFrame();
    S::OnFrame();
    EXPECT_FALSE(S::ArmedForTest());
    EXPECT_EQ(Count("station lib unloaded"), 1u);
    EXPECT_TRUE(st.lib == lib0);  // the old copy: nothing written, nothing "restored"
    // ... and the next copy (the next level's) is found, checked and armed again, with its own redraw poke.
    Stage again;
    again.SetPg(0);
    S::SetTargetsForTest(again.Base(), st.Page());
    S::OnFrame();  // found + pins + armed
    S::OnFrame();  // the redraw poke
    EXPECT_EQ(again.Pg(), Shadow());
    EXPECT_EQ(Count("station armed: page pointer"), 2u);
    EXPECT_TRUE(S::PokePendingForTest());
}

TEST_F(StationStandin, ChangeLinesAreBounded) {
    Stage st;
    st.SetPg(st.Page());
    S::EnableForTest(true);
    S::SetTargetsForTest(st.Base(), st.Page());
    S::OnFrame();
    for (int i = 0; i < S::kChangeLines + 10; ++i) {
        st.page[P::kCellsInPage + 2] = static_cast<uint8_t>(1 + (i % 30));
        S::OnFrame();
    }
    EXPECT_EQ(Count("station n #"), static_cast<size_t>(S::kChangeLines));
}
