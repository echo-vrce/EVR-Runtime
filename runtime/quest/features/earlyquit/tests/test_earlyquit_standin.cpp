// The early-quit hooks end to end on stand-ins of the game's three functions and its dispatcher: the real hook engine
// (runtime/quest/hook), InstallAt, the detours, the mask patch. The stand-ins mirror the stock Quest bodies as read in
// the disassembly (README, table): the setter's gate and its -1 expiry, the expression's hard-coded false, the mask.
// Tests run in order and share the installed hooks.
#include <gtest/gtest.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "features/earlyquit/earlyquit_core.h"
#include "features/earlyquit/earlyquit_pins.h"
#include "features/earlyquit/earlyquit_quest.h"

namespace eq = evr::quest::earlyquit;
namespace P = evr::quest::earlyquit::pins;

extern "C" void eq_standin_flags_cb(void* netGame, const void* msg);

namespace {
std::vector<std::uint8_t> g_ng(0x64900, 0);
std::uint64_t g_flags = 0;
int g_dispatches = 0;
std::uint64_t g_lastHash = 0;
const std::uint64_t g_eventWord = P::kPenaltyEvent;

std::int64_t Get64(std::size_t at) {
    std::int64_t v;
    std::memcpy(&v, &g_ng[at], 8);
    return v;
}
void Put64(std::size_t at, std::int64_t v) { std::memcpy(&g_ng[at], &v, 8); }
}  // namespace

extern "C" __attribute__((noinline)) void eq_standin_dispatch(void* /*netGame*/, std::uint64_t hash) {
    ++g_dispatches;
    g_lastHash = hash;
}

// Stock SetEarlyQuitPenaltyLevel on Quest (0x126ad54..0x126ae1c), in C++.
static inline __attribute__((always_inline)) void eq_standin_setter(std::uint8_t* ng, std::int64_t stamp, std::int64_t /*expiry*/,
                                                           std::uint32_t q, std::uint32_t s, std::uint32_t sq,
                                                           std::uint8_t lvl, std::uint8_t slvl) {
    std::int64_t held;
    std::memcpy(&held, ng + 0x64820, 8);
    if (!(held == -1 || held < stamp)) return;
    std::uint32_t oq, os, osq;
    std::memcpy(&oq, ng + 0x64830, 4);
    std::memcpy(&os, ng + 0x64834, 4);
    std::memcpy(&osq, ng + 0x64838, 4);
    const std::uint8_t olvl = ng[0x64844], oslvl = ng[0x64845];
    const std::int64_t none = -1;
    std::memcpy(ng + 0x64820, &stamp, 8);
    std::memcpy(ng + 0x64828, &none, 8);
    std::memcpy(ng + 0x64830, &q, 4);
    std::memcpy(ng + 0x64834, &s, 4);
    std::memcpy(ng + 0x64838, &sq, 4);
    ng[0x64844] = lvl;
    ng[0x64845] = slvl;
    if (oq == q && os == s && osq == sq && olvl == lvl && oslvl == slvl) return;
    std::uint64_t* f;
    std::memcpy(&f, ng + 0x2da0, 8);
    *f &= 0xffff9fffffffffffULL;  // bits 45 and 46
    eq_standin_dispatch(ng, P::kPenaltyEvent);
}

// As in the game: nothing calls the setter itself, its body is inside these two (always_inline above).
// Stock EarlyQuitUpdateCB (0x126ac50): the update without its expiry, then the event once more in any case.
extern "C" __attribute__((noinline)) void eq_standin_update_cb(std::uint8_t* ng, const void* msg) {
    const std::uint8_t* p;
    std::memcpy(&p, static_cast<const std::uint8_t*>(msg) + 8, 8);
    std::int64_t stamp;
    std::uint32_t c[3];
    std::memcpy(&stamp, p + 0x18, 8);
    std::memcpy(c, p + 0x28, 12);
    eq_standin_setter(ng, stamp, -1, c[0], c[1], c[2], p[0x34], p[0x35]);
    eq_standin_dispatch(ng, P::kPenaltyEvent);
}

// Stock LoadEarlyQuitPenalty (0x126c958): stamp and counters of the player's profile.
std::int64_t g_profileStamp = -1;
std::uint32_t g_profileQuits = 0;
extern "C" __attribute__((noinline)) void eq_standin_load(std::uint8_t* ng) {
    eq_standin_setter(ng, g_profileStamp, -1, g_profileQuits, 0, 0, 0, 0);
}

// Stock CR15NetEarlyQuitPenaltyExpression::operator() on Quest (0x2321ba0..0x2321d1c), the fields it writes.
extern "C" __attribute__((noinline)) void eq_standin_expression(void* /*self*/, std::uint8_t* out, void* /*thread*/) {
    const std::int64_t expiry = Get64(0x64828), now = static_cast<std::int64_t>(std::time(nullptr));
    const std::int64_t secs = (expiry - now > 0 && expiry != -1) ? expiry - now : 0;
    out[0] = 0;
    out[1] = (g_flags >> 46) & 1;
    std::memcpy(out + 8, &expiry, 8);
    std::memcpy(out + 0x10, &secs, 8);
}

namespace {
using UpdateFn = void (*)(std::uint8_t*, const void*);
using LoadFn = void (*)(std::uint8_t*);
using ExprFn = void (*)(void*, std::uint8_t*, void*);
using FlagsFn = void (*)(void*, const void*);
UpdateFn volatile g_updateCb = eq_standin_update_cb;
LoadFn volatile g_load = eq_standin_load;
ExprFn volatile g_expr = eq_standin_expression;
FlagsFn volatile g_flagsCb = eq_standin_flags_cb;

// One message as Atlas sends it, 0x38 bytes.
void Send(std::int64_t stamp, std::int64_t expiry, std::uint32_t quits) {
    std::uint8_t p[0x38] = {};
    std::memcpy(p + 0x18, &stamp, 8);
    std::memcpy(p + 0x20, &expiry, 8);
    std::memcpy(p + 0x28, &quits, 4);
    struct {
        std::uint64_t pad;
        std::uint8_t* p;
    } msg{0, p};
    g_updateCb(g_ng.data(), &msg);
}
void LoadProfile(std::int64_t stamp, std::uint32_t quits) {
    g_profileStamp = stamp;
    g_profileQuits = quits;
    g_load(g_ng.data());
}
std::uint8_t RunExpression(std::int64_t* secs) {
    std::uint8_t out[0x30] = {};
    g_expr(nullptr, out, nullptr);
    std::memcpy(secs, out + 0x10, 8);
    return out[0];
}
std::uint8_t RunFlags(std::uint8_t sent) {
    std::uint8_t payload[8] = {sent};
    struct {
        std::uint64_t pad;
        std::uint8_t* p;
    } msg{0, payload};
    g_flagsCb(g_ng.data(), &msg);
    return g_ng[0x64847];
}
std::uint32_t* MaskWord() {
    return reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uint8_t*>(&eq_standin_flags_cb) + P::kFlagsMaskAt);
}
}  // namespace

TEST(EarlyQuitStandIn, StageAObservesAndChangesNothing) {
    std::uint64_t* fp = &g_flags;
    std::memcpy(&g_ng[0x2da0], &fp, 8);
    Put64(0x64820, -1);
    ASSERT_EQ(*MaskWord(), P::kFlagsMaskStock);  // positive control: the stand-in carries the game's mask word
    eq::Targets t;
    t.update = reinterpret_cast<void*>(&eq_standin_update_cb);
    t.load = reinterpret_cast<void*>(&eq_standin_load);
    t.expression = reinterpret_cast<void*>(&eq_standin_expression);
    t.flagsCallback = reinterpret_cast<void*>(&eq_standin_flags_cb);
    t.dispatch = reinterpret_cast<void*>(&eq_standin_dispatch);
    t.eventWord = &g_eventWord;
    t.maskWord = MaskWord();
    const eq::InstallResult r = eq::InstallAt(t, false);
    EXPECT_EQ(r.observers, 4);
    EXPECT_TRUE(r.redispatch);
    EXPECT_FALSE(r.flagsPatched);
    const std::int64_t now = std::time(nullptr);
    Send(100, now + 600, 0);
    EXPECT_EQ(Get64(0x64820), 100);
    EXPECT_EQ(Get64(0x64828), -1);  // stock: no countdown
    EXPECT_EQ(g_flags, 0u);
    EXPECT_EQ(g_dispatches, 1);  // the callback's own
    std::int64_t secs = -1;
    EXPECT_EQ(RunExpression(&secs), 0);
    EXPECT_EQ(secs, 0);
    EXPECT_EQ(RunFlags(0x23), 0x01);  // stock mask 0xdd drops bits 1 and 5
    EXPECT_EQ(*MaskWord(), P::kFlagsMaskStock);
    EXPECT_EQ(eq::NetGame(), g_ng.data());
}

TEST(EarlyQuitStandIn, StageBCountdownRedispatchAndMask) {
    eq::Targets t;  // no hook targets: only the dispatcher check and the mask patch run again
    t.dispatch = reinterpret_cast<void*>(&eq_standin_dispatch);
    t.eventWord = &g_eventWord;
    t.maskWord = MaskWord();
    const eq::InstallResult r = eq::InstallAt(t, true);
    EXPECT_TRUE(r.flagsPatched);
    EXPECT_EQ(*MaskWord(), P::kFlagsMaskOurs);
    const std::int64_t now = std::time(nullptr);
    Send(200, now + 600, 0);
    EXPECT_GE(Get64(0x64828), now + 600);
    EXPECT_NE(g_flags & eq::field::kRunningBit, 0u);
    EXPECT_EQ(g_dispatches, 3);  // one of stage A's update, the callback's own, ours
    EXPECT_EQ(g_lastHash, P::kPenaltyEvent);
    std::int64_t secs = 0;
    EXPECT_EQ(RunExpression(&secs), 1);
    EXPECT_GT(secs, 590);
    EXPECT_LE(secs, 600);
    EXPECT_EQ(RunFlags(0x23), 0x23);  // every flag kept
    // A second install finds the word already ours.
    EXPECT_TRUE(eq::InstallAt(t, true).flagsPatched);
}

TEST(EarlyQuitStandIn, StageBClearAndDroppedUpdate) {
    Send(300, 0, 0);
    EXPECT_EQ(Get64(0x64828), -1);
    EXPECT_EQ(g_flags & eq::field::kRunningBit, 0u);
    std::int64_t secs = 1;
    EXPECT_EQ(RunExpression(&secs), 0);
    const int before = g_dispatches;
    Put64(0x64828, 12345);
    Send(250, std::time(nullptr) + 600, 3);  // older stamp: the game drops it
    EXPECT_EQ(Get64(0x64828), 12345);
    EXPECT_EQ(g_dispatches, before + 1);  // the callback's own, none of ours
    Put64(0x64828, -1);
}

TEST(EarlyQuitStandIn, NewQuitKeepsTheWarningUntilContinue) {
    const int before = g_dispatches;
    Send(400, 0, 1);  // 0 -> 1, held 300: a new early quit
    EXPECT_EQ(g_dispatches, before + 3);         // the counters changed, the callback's own, ours
    EXPECT_NE(g_flags & evr_earlyquit::kWarningBit, 0u);
    eq::OnFrame();
    EXPECT_NE(g_flags & evr_earlyquit::kWarningBit, 0u);  // reported: stays
    g_flags &= ~evr_earlyquit::kWarningBit;               // Continue (SetEarlyQuitWarningShown)
    eq::OnFrame();
    g_flags |= evr_earlyquit::kWarningBit;  // the client sets it by itself
    eq::OnFrame();
    EXPECT_EQ(g_flags & evr_earlyquit::kWarningBit, 0u);
}

TEST(EarlyQuitStandIn, LoginCountIsNotANewQuit) {
    Put64(0x64820, -1);
    Send(500, 0, 10);
    EXPECT_EQ(g_flags & evr_earlyquit::kWarningBit, 0u);
}

// The login: the profile first (no expiry), then the message with the lockout still running.
TEST(EarlyQuitStandIn, ALockoutRunningAtLoginShows) {
    Put64(0x64820, -1);
    Put64(0x64828, -1);
    g_flags = 0;
    LoadProfile(600, 79);
    std::int64_t secs = 1;
    EXPECT_EQ(RunExpression(&secs), 0);
    EXPECT_EQ(g_flags & evr_earlyquit::kWarningBit, 0u);  // 79 old quits are no new one
    Send(601, std::time(nullptr) + 619, 79);
    EXPECT_EQ(RunExpression(&secs), 1);
    EXPECT_GT(secs, 609);
    EXPECT_LE(secs, 619);
    LoadProfile(600, 79);  // the profile again, older than what is held: the countdown stays
    EXPECT_EQ(RunExpression(&secs), 1);
    Send(602, 0, 79);  // over
    EXPECT_EQ(RunExpression(&secs), 0);
}

TEST(EarlyQuitStandIn, InstallGateFollowsTheSwitchFile) {
    char dir[] = "tmp/eqXXXXXX";
    ASSERT_NE(mkdtemp(dir), nullptr);
    EXPECT_TRUE(eq::Install(nullptr, 0, dir).stageB);  // no file: stage B (game/switches.h, 2026-12-21)
    const std::string look = std::string(dir) + "/evr-look-earlyquit";  // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A
    std::FILE* lf = std::fopen(look.c_str(), "w");
    ASSERT_NE(lf, nullptr);
    std::fclose(lf);
    EXPECT_FALSE(eq::Install(nullptr, 0, dir).stageB);
    std::remove(look.c_str());
    const std::string sw = std::string(dir) + "/evr-on-earlyquit";
    std::FILE* f = std::fopen(sw.c_str(), "w");
    ASSERT_NE(f, nullptr);
    std::fclose(f);
    const eq::InstallResult r = eq::Install(nullptr, 0, dir);
    EXPECT_TRUE(r.stageB);
    EXPECT_EQ(r.observers, 0);  // no libr15 handle: nothing resolved, nothing hooked, nothing patched
    EXPECT_FALSE(r.flagsPatched);
    std::remove(sw.c_str());
    rmdir(dir);
}
