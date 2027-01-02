// evr::Log on Quest: a drive that does not answer holds nobody, and a crash line comes after the lines before it.
#include <fcntl.h>
#include <gtest/gtest.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "crash/crash.h"
#include "evr/core.h"
#include "platform/platform.h"

namespace {

std::string NewDir(const char* name) {
    const char* t = std::getenv("TMPDIR");
    std::string d = std::string(t ? t : "/tmp") + "/log-" + name + "-" + std::to_string(getpid());
    mkdir(d.c_str(), 0770);
    return d;
}

std::size_t Count(const std::string& s, const std::string& what) {
    std::size_t n = 0;
    for (std::size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
    return n;
}

// First: the child needs a process in which nothing has logged yet.
TEST(LogFile, ACrashKeepsTheLinesBeforeItEvenAfterTheOldOnesWent) {
    const std::string dir = NewDir("crash"), path = dir + "/evr-runtime.log";
    ASSERT_TRUE(evr::WriteFileAtomic(path, std::string(9 * 1024 * 1024, 'o') + "\n"));
    const pid_t pid = fork();
    if (pid == 0) {
        alarm(10);
        evr::SetDataDir(dir);
        evr::Log(evr::LogLevel::Info, "first");
        evr::FlushLog(5000);
        std::string why;
        if (!evr::quest::crash::Install(path.c_str(), &why)) _exit(98);
        for (int i = 0; i < 500; ++i) evr::Log(evr::LogLevel::Info, "before %d.", i);
        *reinterpret_cast<volatile int*>(8) = 1;
        _exit(99);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV) << status;
    const std::string log = evr::ReadFile(path);
    EXPECT_LT(log.size(), 1024u * 1024);  // what was there is gone
    EXPECT_EQ(Count(log, "before "), 500u);
    const std::size_t crash = log.find("[EVR.CRASH]");
    ASSERT_NE(crash, std::string::npos);
    EXPECT_LT(log.find("before 499."), crash);
}

// The log is cut while the game runs, and the crash handler's descriptor, opened before that, still writes into the same file.
TEST(LogFile, ItStaysSmallWhileTheGameRunsAndACrashIsStillInIt) {
    const std::string dir = NewDir("cut"), path = dir + "/evr-runtime.log";
    ASSERT_TRUE(evr::WriteFileAtomic(dir + "/evr-runtime.1.log", "old"));
    const pid_t pid = fork();
    if (pid == 0) {
        alarm(60);
        evr::SetDataDir(dir);
        evr::Log(evr::LogLevel::Info, "first");
        evr::FlushLog(5000);
        std::string why;
        if (!evr::quest::crash::Install(path.c_str(), &why)) _exit(98);
        const std::string fill(1000, 'x');
        for (int i = 0; i < 14000; ++i) {
            evr::Log(evr::LogLevel::Info, "line %d. %s", i, fill.c_str());
            if (i % 500 == 0) evr::FlushLog(5000);
        }
        *reinterpret_cast<volatile int*>(8) = 1;
        _exit(99);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV) << status;
    const std::string log = evr::ReadFile(path);
    EXPECT_LT(log.size(), 10u * 1024 * 1024);
    EXPECT_GT(log.size(), 5u * 1024 * 1024);
    EXPECT_EQ(log.substr(2, 1), ":") << "begins with a whole line";
    EXPECT_NE(log.find("line 13999."), std::string::npos);
    EXPECT_GT(log.find("[EVR.CRASH]"), log.find("line 13999."));
    EXPECT_NE(log.find("[EVR.CRASH]"), std::string::npos);
    EXPECT_NE(access((dir + "/evr-runtime.1.log").c_str(), F_OK), 0) << "an older version's second file";
}

TEST(LogFile, AnExitKeepsTheLastLines) {
    const std::string dir = NewDir("exit");
    const pid_t pid = fork();
    if (pid == 0) {
        evr::SetDataDir(dir);
        for (int i = 0; i < 500; ++i) evr::Log(evr::LogLevel::Info, "line %d.", i);
        std::exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    EXPECT_EQ(status, 0);
    EXPECT_EQ(Count(evr::ReadFile(dir + "/evr-runtime.log"), "line "), 500u);
}

TEST(LogFile, InTheEvrFolderPrivateValuesAreHidden) {
    const std::string data = NewDir("data"), root = NewDir("root");
    const pid_t pid = fork();
    if (pid == 0) {
        evr::SetDataDir(data);
        if (evr::SetLogDir(root + "/missing") || evr::LogPath() != data + "/evr-runtime.log") _exit(97);
        if (!evr::SetLogDir(root) || evr::LogPath() != root + "/evr-runtime.log") _exit(98);
        // More than the writer's 1 MB ring: some line comes in two pieces.
        for (int i = 0; i < 30000; ++i) {
            evr::Log(evr::LogLevel::Info, "line %d. token=abcSECRETdef at https://example.com/SECRET", i);
            if (i % 1000 == 0) evr::FlushLog(5000);
        }
        std::exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    EXPECT_EQ(status, 0);
    const std::string log = evr::ReadFile(root + "/evr-runtime.log");
    EXPECT_EQ(Count(log, "line "), 30000u);
    EXPECT_EQ(Count(log, "\n"), 30000u);
    EXPECT_EQ(Count(log, "SECRET"), 0u);
    EXPECT_TRUE(evr::ReadFile(data + "/evr-runtime.log").empty());
}

TEST(LogFile, ThreadsMayLogWhileTheProcessExits) {
    const std::string dir = NewDir("late");
    const pid_t pid = fork();
    if (pid == 0) {
        evr::SetDataDir(dir);
        // Registered first, so it runs after the log's own handler and after its file's statics are gone.
        std::atexit([] {
            std::thread([] {
                for (int i = 0; i < 100; ++i) evr::Log(evr::LogLevel::Info, "late %d.", i);
            }).join();
        });
        evr::Log(evr::LogLevel::Info, "up");
        std::exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    EXPECT_EQ(status, 0);
    EXPECT_EQ(Count(evr::ReadFile(dir + "/evr-runtime.log"), "late "), 100u);
}

TEST(LogFile, ADriveThatDoesNotAnswerHoldsNobody) {
    const std::string dir = NewDir("stuck"), path = dir + "/evr-runtime.log";
    if (mkfifo(path.c_str(), 0660) != 0) GTEST_SKIP() << "no pipes here";  // opening it to write waits for a reader
    evr::SetDataDir(dir);
    using Clock = std::chrono::steady_clock;
    const auto t = Clock::now();
    auto worst = Clock::duration::zero();
    for (int i = 0; i < 300; ++i) {
        const auto one = Clock::now();
        evr::Log(evr::LogLevel::Info, "stuck %d.", i);
        worst = std::max(worst, Clock::now() - one);
    }
    const auto ms = [](Clock::duration d) { return std::chrono::duration_cast<std::chrono::milliseconds>(d).count(); };
    std::printf("300 lines in %lld ms, the slowest %lld ms\n", static_cast<long long>(ms(Clock::now() - t)),
                static_cast<long long>(ms(worst)));
    EXPECT_LT(ms(Clock::now() - t), 2000);
    const auto f = Clock::now();
    evr::FlushLog(100);  // gives up
    EXPECT_LT(ms(Clock::now() - f), 1000);

    const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK);  // the drive answers again
    ASSERT_GE(fd, 0);
    std::string got;
    char b[4096];
    for (int i = 0; i < 300 && Count(got, "stuck 299.") == 0; ++i) {
        for (ssize_t n; (n = read(fd, b, sizeof b)) > 0;) got.append(b, static_cast<std::size_t>(n));
        usleep(10000);
    }
    EXPECT_EQ(Count(got, "stuck "), 300u);
    close(fd);
}

}  // namespace
