// The freeze recorder: when it speaks (freeze_rules.h), and what it finds of a waiting and of a running thread.
#include <gtest/gtest.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "crash/crash.h"
#include "crash/freeze.h"
#include "crash/freeze_rules.h"

namespace fz = evr::quest::freeze;
using Say = fz::Watch::Say;

TEST(FreezeWatch, SaysAFreezeOnceAndWhenItIsOver) {
    fz::Watch w;
    EXPECT_EQ(w.Look(1000, 10000), Say::kNothing);
    EXPECT_EQ(w.Look(1000, 17999), Say::kNothing);
    EXPECT_EQ(w.Look(1000, 18000), Say::kFrozen);
    EXPECT_EQ(w.Look(1000, 60000), Say::kNothing);
    EXPECT_EQ(w.Look(1001, 70000), Say::kGoesOn);
    EXPECT_EQ(w.StoodMs(), 60000u);
    EXPECT_EQ(w.Look(1001, 77999), Say::kNothing);
    EXPECT_EQ(w.Look(1001, 78000), Say::kFrozen);
}
TEST(FreezeWatch, TheStartIsNoFreeze) {
    fz::Watch w;
    EXPECT_EQ(w.Look(0, 100000), Say::kNothing);
    EXPECT_EQ(w.Look(599, 100000), Say::kNothing);
    EXPECT_EQ(w.Look(599, 900000), Say::kNothing);
}
TEST(FreezeRules, KnowsCalls) {
    EXPECT_TRUE(fz::IsCall(0x94000001));   // bl
    EXPECT_TRUE(fz::IsCall(0xd63f0100));   // blr x8
    EXPECT_TRUE(fz::IsCall(0xd63f0900));   // blraaz x8
    EXPECT_FALSE(fz::IsCall(0x14000001));  // b
    EXPECT_FALSE(fz::IsCall(0xd65f03c0));  // ret
    EXPECT_FALSE(fz::IsCall(0xd503201f));  // nop
}
TEST(FreezeRules, ReadsTheKernelsLine) {
    long nr = 0;
    std::uint64_t sp = 0, pc = 0;
    ASSERT_TRUE(fz::ParseSyscall("98 0x7b 0x80 0x2 0x0 0x0 0xffffffff 0x7febd0aa40 0x777b5211c8", &nr, &sp, &pc));
    EXPECT_EQ(nr, 98); EXPECT_EQ(sp, 0x7febd0aa40u); EXPECT_EQ(pc, 0x777b5211c8u);
    ASSERT_TRUE(fz::ParseSyscall("-1 0x10 0x20", &nr, &sp, &pc));
    EXPECT_EQ(nr, -1); EXPECT_EQ(sp, 0x10u); EXPECT_EQ(pc, 0x20u);
    EXPECT_FALSE(fz::ParseSyscall("running", &nr, &sp, &pc));
    EXPECT_FALSE(fz::ParseSyscall("", &nr, &sp, &pc));
    EXPECT_FALSE(fz::ParseSyscall("98 0x7b", &nr, &sp, &pc));
}

TEST(FreezeRules, BriefNamesTheThreadsThatMatter) {
    const auto b = fz::Brief("thread 7 Game (S) runs at libc+0x1\n    libr15+0x2\n    libr15+0x3\nthread 8 Idle (S) runs at libc+0x4\n    libc+0x5\n"
                             "thread 9 Busy (R) runs at libart+0x6\nthread 10 Upload (S) waits in system call 98 at libc+0x7\n    vulkan+0x8\n    libr15+0x9\n");
    ASSERT_EQ(b.size(), 3u);
    EXPECT_EQ(b[0], "thread 7 Game (S) runs at libc+0x1 from libr15+0x2 < libr15+0x3");
    EXPECT_EQ(b[1], "thread 9 Busy (R) runs at libart+0x6");
    EXPECT_EQ(b[2], "thread 10 Upload (S) waits in system call 98 at libc+0x7 from vulkan+0x8 < libr15+0x9");
    EXPECT_TRUE(fz::Brief("").empty());
    EXPECT_EQ(fz::Brief("thread 1 a (R) x\nthread 2 b (R) x\nthread 3 c (R) x\n", 2).size(), 2u);
}

namespace {
std::mutex g_held;
std::atomic<bool> g_stop{false};
__attribute__((noinline)) void WaitHere(std::atomic<int>* tid) {
    tid->store(static_cast<int>(syscall(SYS_gettid)));
    std::lock_guard<std::mutex> l(g_held);
}
__attribute__((noinline)) void SpinHere(std::atomic<int>* tid) {
    tid->store(static_cast<int>(syscall(SYS_gettid)));
    while (!g_stop.load()) {
    }
}
std::string Part(const std::string& all, int tid) {
    const std::size_t a = all.find("thread " + std::to_string(tid) + " ");
    if (a == std::string::npos) return "";
    return all.substr(a, all.find("\nthread ", a) - a);
}
}  // namespace

TEST(FreezeReport, FindsAWaitingAndARunningThread) {
    evr::quest::crash::RefreshModules();
    std::atomic<int> waits{0}, spins{0};
    g_held.lock();
    std::thread a(WaitHere, &waits), b(SpinHere, &spins);
    while (waits == 0 || spins == 0) usleep(1000);
    usleep(50000);
    const std::string all = fz::Describe(spins);
    g_stop = true;
    g_held.unlock();
    a.join(), b.join();
    std::printf("%s\n", all.c_str());
    EXPECT_EQ(all.rfind("thread " + std::to_string(spins) + " ", 0), 0u);  // the one asked for comes first
    const std::string w = Part(all, waits), s = Part(all, spins);
    EXPECT_NE(w.find("waits in system call "), std::string::npos) << w;
    if (w.find("system call 98 ") == std::string::npos) return;      // an emulator's translator: the stack is the host's
    EXPECT_NE(w.find("    freeze.bin+0x"), std::string::npos) << w;  // our own function among the callers
    EXPECT_NE(s.find("runs at freeze.bin+0x"), std::string::npos) << s;
}
