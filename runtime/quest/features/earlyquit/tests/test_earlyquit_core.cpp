// earlyquit_core on a fake CR15NetGame (a zeroed buffer with the Quest field offsets) and an mmap'd code page.
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstring>
#include <vector>

#include "features/earlyquit/earlyquit_core.h"
#include "features/earlyquit/earlyquit_pins.h"

using namespace evr::quest::earlyquit;
using evr_earlyquit::WarningStep;

namespace {
struct FakeNetGame {
    std::vector<std::uint8_t> mem = std::vector<std::uint8_t>(0x64900, 0);
    void Put64(std::size_t at, std::int64_t v) { std::memcpy(&mem[at], &v, 8); }
    void Put32(std::size_t at, std::int32_t v) { std::memcpy(&mem[at], &v, 4); }
    std::int64_t Get64(std::size_t at) const {
        std::int64_t v;
        std::memcpy(&v, &mem[at], 8);
        return v;
    }
};
}  // namespace

TEST(EarlyQuitCore, ReadsHeldStampAndQuitsAtQuestOffsets) {
    FakeNetGame g;
    g.Put64(0x64820, 1234);
    g.Put32(0x64830, 7);
    const Before b = ReadBefore(g.mem.data());
    EXPECT_EQ(b.held, 1234);
    EXPECT_EQ(b.quitsBefore, 7);
}

TEST(EarlyQuitCore, FutureExpiryStartsTheCountdownAndSetsBit45) {
    FakeNetGame g;
    std::uint64_t flags = 0;
    const Outcome o = Decide({-1, 0}, 100, 1000, 0, 400);
    ASSERT_TRUE(ApplyOutcome(g.mem.data(), &flags, o));
    EXPECT_EQ(g.Get64(field::kExpiry), 1000);
    EXPECT_EQ(flags, field::kRunningBit);
}

TEST(EarlyQuitCore, PastExpiryClearsAndDropsBit45) {
    FakeNetGame g;
    std::uint64_t flags = field::kRunningBit | 1;
    ASSERT_TRUE(ApplyOutcome(g.mem.data(), &flags, Decide({50, 0}, 100, 399, 0, 400)));
    EXPECT_EQ(g.Get64(field::kExpiry), -1);
    EXPECT_EQ(flags, 1u);
}

TEST(EarlyQuitCore, DroppedUpdateWritesNothing) {
    FakeNetGame g;
    g.Put64(field::kExpiry, 77);
    std::uint64_t flags = 5;
    EXPECT_FALSE(ApplyOutcome(g.mem.data(), &flags, Decide({100, 0}, 100, 1000, 0, 400)));
    EXPECT_EQ(g.Get64(field::kExpiry), 77);
    EXPECT_EQ(flags, 5u);
}

TEST(EarlyQuitCore, NewQuitSetsBit46ButTheLoginCountDoesNot) {
    FakeNetGame g;
    std::uint64_t flags = 0;
    const Outcome login = Decide({-1, 0}, 100, 0, 10, 400);
    EXPECT_FALSE(login.newQuit);
    ApplyOutcome(g.mem.data(), &flags, login);
    EXPECT_EQ(flags & evr_earlyquit::kWarningBit, 0u);
    const Outcome quit = Decide({100, 10}, 101, 0, 11, 400);
    EXPECT_TRUE(quit.newQuit);
    EXPECT_TRUE(quit.noticeDue);
    ApplyOutcome(g.mem.data(), &flags, quit);
    EXPECT_NE(flags & evr_earlyquit::kWarningBit, 0u);
}

TEST(EarlyQuitCore, NullFlagsWritesOnlyTheExpiry) {
    FakeNetGame g;
    EXPECT_TRUE(ApplyOutcome(g.mem.data(), nullptr, Decide({-1, 0}, 1, 900, 0, 400)));
    EXPECT_EQ(g.Get64(field::kExpiry), 900);
}

TEST(EarlyQuitCore, ExpressionActiveFollowsSecondsLeft) {
    std::uint8_t out[0x30] = {};
    std::int64_t secs = 42;
    std::memcpy(out + field::kOutSeconds, &secs, 8);
    EXPECT_TRUE(FixExpressionOutput(out));
    EXPECT_EQ(out[0], 1);
    secs = 0;
    std::memcpy(out + field::kOutSeconds, &secs, 8);
    EXPECT_FALSE(FixExpressionOutput(out));
    EXPECT_EQ(out[0], 0);
}

TEST(EarlyQuitCore, WarningStepsMatchThePc) {
    std::uint64_t w = evr_earlyquit::kWarningBit;
    bool reported = false;
    EXPECT_EQ(StepWarning(w, reported), WarningStep::kClear);
    EXPECT_EQ(w, 0u);
    reported = true;
    EXPECT_EQ(StepWarning(w, reported), WarningStep::kAcknowledged);
    EXPECT_FALSE(reported);
    w = evr_earlyquit::kWarningBit;
    reported = true;
    EXPECT_EQ(StepWarning(w, reported), WarningStep::kNone);
    EXPECT_EQ(w, evr_earlyquit::kWarningBit);
}

TEST(EarlyQuitCore, MaskWordClassified) {
    namespace P = evr::quest::earlyquit::pins;
    EXPECT_EQ(ClassifyWord(P::kFlagsMaskStock, P::kFlagsMaskStock, P::kFlagsMaskOurs), WordState::kStock);
    EXPECT_EQ(ClassifyWord(P::kFlagsMaskOurs, P::kFlagsMaskStock, P::kFlagsMaskOurs), WordState::kOurs);
    EXPECT_EQ(ClassifyWord(0xd503201f, P::kFlagsMaskStock, P::kFlagsMaskOurs), WordState::kDiffers);
}

TEST(EarlyQuitCore, WriteCodeWordOnAReadExecPage) {
    const long ps = sysconf(_SC_PAGESIZE);
    void* page = mmap(nullptr, ps, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(page, MAP_FAILED);
    auto* w = static_cast<std::uint32_t*>(page);
    w[6] = 0x1202e908;
    ASSERT_EQ(mprotect(page, ps, PROT_READ | PROT_EXEC), 0);
    EXPECT_TRUE(WriteCodeWord(&w[6], 0x12001d08));
    EXPECT_EQ(w[6], 0x12001d08u);
    EXPECT_FALSE(WriteCodeWord(reinterpret_cast<char*>(&w[6]) + 1, 0));
    EXPECT_FALSE(WriteCodeWord(nullptr, 0));
    munmap(page, ps);
}
