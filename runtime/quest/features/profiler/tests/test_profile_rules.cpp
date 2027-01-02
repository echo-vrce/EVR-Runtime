// The profiler's rules (profile_rules.h), the redaction (log/redact.h) and the size limit (rotated_file.h).
#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <numeric>

#include "features/profiler/gpu_memory.h"
#include "features/profiler/profile_rules.h"
#include "features/profiler/rotated_file.h"
#include "log/redact.h"

using namespace evr::profile;
using evr::log::Redact;

static Pass Slow(std::uint32_t dur) {
    Pass p;
    p.dur = dur;
    return p;
}
static std::uint32_t Sum(const Lost& l) { return std::accumulate(l.begin(), l.end(), 0u); }
static const Context k90{11111, 3.5f, 1, false, false};

TEST(Attribute, OnTimeLosesNothing) {
    EXPECT_EQ(Sum(Attribute(Slow(11111), k90)), 0u);
    EXPECT_EQ(Sum(Attribute(Slow(12100), k90)), 0u);
}
TEST(Attribute, EachCauseIsNamed) {
    const auto worst = [](Pass p, Context c = k90) {
        const Lost l = Attribute(p, c);
        EXPECT_EQ(Sum(l), p.dur - c.period);
        return Worst(l);
    };
    Pass p = Slow(45000);
    p.cpu = 44000, p.pipeOther = 34000;
    EXPECT_EQ(worst(p), kPipeline);
    p = Slow(45000), p.cpu = 44000, p.ours = 30000;
    EXPECT_EQ(worst(p), kOurs);
    p = Slow(45000), p.cpu = 8000, p.read = 35000;
    EXPECT_EQ(worst(p), kFileRead);
    p = Slow(45000), p.cpu = 44000, p.log = 32000;
    EXPECT_EQ(worst(p), kLogging);
    p = Slow(45000), p.cpu = 8000, p.gpuWait = 35000;
    EXPECT_EQ(worst(p), kGpuWait);
    p = Slow(45000), p.cpu = 8000, p.gpuOther = 36000;  // the render thread waited, the game thread with it
    EXPECT_EQ(worst(p), kGpuWait);
    p = Slow(45000), p.cpu = 8000, p.runq = 35000;
    EXPECT_EQ(worst(p), kPreempted);
    p = Slow(45000), p.cpu = 8000, p.faults = 20;
    EXPECT_EQ(worst(p), kPageFault);
    p = Slow(45000), p.cpu = 44000;
    EXPECT_EQ(worst(p), kGameCpu);
    p = Slow(45000), p.cpu = 6000;
    EXPECT_EQ(worst(p), kThreadWait);
    p.vrOther = 38000;  // the render thread waited for the next frame
    EXPECT_EQ(worst(p), kDisplay);
    Context c = k90;
    c.levelLoading = true;
    p = Slow(45000), p.cpu = 44000;
    EXPECT_EQ(worst(p, c), kLevelLoad);
    c = k90, c.playerChange = true;
    EXPECT_EQ(worst(p, c), kPlayerJoin);
    c = k90, c.clockRatio = 0.2f;
    EXPECT_EQ(worst(p, c), kLowClock);
}
TEST(Attribute, ShortWorkLongWaitIsTheDisplayOrTheGpu) {
    Pass p = Slow(22222);
    p.cpu = 5000, p.vrWait = 17000;
    EXPECT_EQ(Worst(Attribute(p, k90)), kDisplay);
    Context c = k90;
    c.appGpuMs = 10.5f;
    EXPECT_EQ(Worst(Attribute(p, c)), kGpuWait);
}
TEST(Attribute, NeverMoreThanLost) {
    std::srand(7);
    for (int i = 0; i < 20000; ++i) {
        const auto r = [](int n) { return static_cast<std::uint32_t>(std::rand() % n); };
        Pass p = Slow(r(90000));
        p.cpu = r(90000), p.runq = r(30000), p.vrWait = r(90000), p.gpuWait = r(30000), p.gpuOther = r(90000), p.vrOther = r(90000);
        p.pipeGame = r(20000), p.pipeOther = r(90000), p.read = r(20000), p.log = r(9000), p.ours = r(9000);
        p.faults = static_cast<std::uint16_t>(r(3));
        Context c{11111, r(2) ? -1.f : 10.f, r(2) ? 0.5f : 1.f, r(2) == 0, r(2) == 0};
        ASSERT_EQ(Sum(Attribute(p, c)), LostTime(p, 11111));
    }
}

TEST(VrApi, ReadsTheLine) {
    VrApi v;
    ASSERT_TRUE(ParseVrApi("FPS=47/90,Prd=45ms,Tear=0,Early=0,Stale=43,Stale2/5/10/max=1/0/0/2,VSnc=0,Lat=-1,Fov=0D,CPU4/GPU=3/2,"
                           "2361/492MHz,OC=FF,TA=0/0/0,SP=N/N/N,Mem=2736MHz,Free=3248MB,PLS=0,Temp=41.5C/0.0C,TW=1.41ms,App=3.52ms,"
                           "GD=0.00ms,CPU&GPU=7.54ms,LCnt=1,GPU%=0.54,CPU%=0.31(W0.62),DSF=1.00", &v));
    EXPECT_EQ(v.fps, 47);
    EXPECT_EQ(v.hz, 90);
    EXPECT_EQ(v.stale, 43);
    EXPECT_EQ(v.cpuLevel, 3);
    EXPECT_EQ(v.gpuLevel, 2);
    EXPECT_EQ(v.cpuMhz, 2361);
    EXPECT_EQ(v.gpuMhz, 492);
    EXPECT_EQ(v.freeMb, 3248);
    EXPECT_FLOAT_EQ(v.app, 3.52f);
    EXPECT_FLOAT_EQ(v.tempC, 41.5f);
    EXPECT_FLOAT_EQ(v.gpu, 0.54f);
    EXPECT_FLOAT_EQ(v.worstCpu, 0.62f);
    EXPECT_FALSE(ParseVrApi("some other line", &v));
    EXPECT_FALSE(ParseVrApi("FPS=nonsense App=", &v));
}
TEST(Logs, KindsByFormatOnly) {
    EXPECT_EQ(ClassifyLog("[LEVELLOAD] Loading level '%s'"), LogKind::kLevelLoad);
    EXPECT_EQ(ClassifyLog("[LEVELLOAD] Finished loading level '%s' in %llu ms"), LogKind::kLevelLoaded);
    EXPECT_EQ(ClassifyLog("[LEVELLOAD] Unloading level '%s'"), LogKind::kLevelUnload);
    EXPECT_EQ(ClassifyLog("[NET SOCIAL] User %s joined - local player all ghosted %s"), LogKind::kJoin);
    EXPECT_EQ(ClassifyLog("[NETGAME] User '%s' disconnected"), LogKind::kLeave);
    EXPECT_EQ(ClassifyLog("%s"), LogKind::kOther);
}
TEST(Place, MapWinsOverLobbyOverMenu) {
    const std::uint64_t all[] = {0xac360e41e4ede056, 0x5763ceff4e96bc48, 0x43e2da7914642604};
    EXPECT_EQ(PlaceOf(all, 3), kPlaceCombat);
    EXPECT_EQ(PlaceOf(all, 2), kPlaceLobby);
    EXPECT_EQ(PlaceOf(all, 1), kPlaceMenu);
    EXPECT_EQ(PlaceOf(all, 0), kPlaceNone);
}
TEST(Period, SnapsToARefreshRate) {
    EXPECT_EQ(PeriodFrom(std::vector<std::uint32_t>(100, 11100), 1), 11111u);
    EXPECT_EQ(PeriodFrom(std::vector<std::uint32_t>(100, 40000), 13889), 13889u);
    EXPECT_EQ(PeriodFrom({}, 13889), 13889u);
}
TEST(Phase, RanksAndKeepsTheLongest) {
    Phase p;
    p.place = kPlaceLobby;
    for (int i = 0; i < 100; ++i) {
        Pass s = Slow(20000 + static_cast<std::uint32_t>(i) * 1000);
        s.cpu = s.dur, s.pipeGame = i % 2 ? s.dur - 11111 : 0;
        p.Add(s, Attribute(s, k90), i);
    }
    EXPECT_EQ(p.worst.size(), 8u);
    EXPECT_EQ(p.worst[0].ms, 119u);
    const std::string t = PhaseText(p);
    EXPECT_LT(t.find("shader-compile"), t.find("game-cpu"));
    EXPECT_NE(t.find("100 of 100 frames late"), std::string::npos);
}

TEST(Redact, HidesWhatIsPrivate) {
    const char* const secret[] = {
        "connect to https://relay.example.net:443/rpc?http_key=abc now", "peer 203.0.113.7:6792 joined", "peer 2001:db8::17 joined",
        "user OVR-ORG-1234567890123456 ready", "display name=\"Some Player\"", "username 'someone'", "token=abcdef", "session: q9f",
        "id 123e4567-e89b-12d3-a456-426614174000", "Bearer eyJhbGciOiJIUzI1NiJ9.x.y", "party code=ABCD", "user=someone"};
    const char* const parts[] = {"example", "203.0", "db8", "123456789", "Some Player", "someone", "abcdef", "q9f", "426614174000",
                                 "eyJ", "ABCD", "someone"};
    for (std::size_t i = 0; i < std::size(secret); ++i) EXPECT_EQ(Redact(secret[i]).find(parts[i]), std::string::npos) << Redact(secret[i]);
}
TEST(Redact, KeepsWhatHelps) {
    for (const char* s : {"hook SetText ok at libr15+0x139111c (near); 14 table entries", "frames s=3 passes=90/s",
                          "event X distinct #4 first-word=0x43e2da7914642604 flags=0x1", "profiler: on, 7 of 7 hooks"})
        EXPECT_EQ(Redact(s), s);
}
TEST(Redact, OurOwnLoginLinesKeepTheirWords) {
    for (const char* s : {"login: SIGN IN button ready", "login: config is from the player", "[EVR] login: connection to the login service has no session", "2026-12-29 13:42:07 login: connection to it",
                          "social token by the game's login: HTTP status=0", "channel after login: beta, saved for the next start"})
        EXPECT_EQ(Redact(s), s);
    for (const char* s : {"user login: someone", "[X] login: someone", "login: some1", "login=someone", "login someone name=someone",
                          "login: name: someone", "login: token: someone"})
        EXPECT_NE(Redact(s).find("<hidden>"), std::string::npos) << Redact(s);
}
TEST(Redact, NeverGrowsWithoutEndOnOddInput) {
    std::srand(3);
    for (int i = 0; i < 20000; ++i) {
        std::string s;
        for (int n = std::rand() % 60; n > 0; --n) s += "0a:.'\"=- \nx/()f"[std::rand() % 15];
        EXPECT_LE(Redact(s).size(), s.size() * 9 + 32);
    }
}

TEST(RotatedFile, StaysWithinItsLimits) {
    const char* t = std::getenv("TMPDIR");
    std::string dir = std::string(t ? t : "/tmp") + "/evrprof.XXXXXX";
    ASSERT_NE(mkdtemp(&dir[0]), nullptr);
    {
        evr::quest::profiler::RotatedFile f;
        ASSERT_TRUE(f.Open(dir, "frames", 1000, 3));
        for (int i = 0; i < 100; ++i) ASSERT_TRUE(f.Write(std::string(99, 'a' + i % 26) + "\n"));
    }
    long total = 0;
    int files = 0;
    for (const char* n : {"/frames.log", "/frames.1.log", "/frames.2.log", "/frames.3.log"}) {
        struct stat st {};
        if (stat((dir + n).c_str(), &st) == 0) ++files, total += st.st_size, unlink((dir + n).c_str());
    }
    EXPECT_EQ(files, 3);
    EXPECT_LE(total, 3000);
    rmdir(dir.c_str());
}

TEST(GpuMemory, SumsByKindAndForgetsWhatIsGone) {
    evr::profile::GpuMemory m;
    m.Add(1, "a", 5000000), m.Add(2, "a", 5000000), m.Add(3, "b", 20000000);
    m.Remove(99);
    EXPECT_EQ(m.Total(), 30000000u);
    EXPECT_EQ(m.Report(9), "G 20.0 MB in 1: b\nG 10.0 MB in 2: a\n");
    EXPECT_EQ(m.Report(1), "G 20.0 MB in 1: b\n");
    m.Remove(3), m.Remove(3);
    m.Add(1, "c", 1000000);  // the driver gives a handle again
    EXPECT_EQ(m.Total(), 6000000u);
    EXPECT_EQ(m.Report(9), "G 5.0 MB in 1: a\nG 1.0 MB in 1: c\n");
}
