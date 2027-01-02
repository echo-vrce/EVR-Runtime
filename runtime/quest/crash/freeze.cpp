#include "crash/freeze.h"

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "crash/crash.h"
#include "crash/freeze_rules.h"
#include "crash/guard.h"
#include "log/log.h"
#include "log/redact.h"

namespace evr::quest::freeze {
namespace {

using u64 = std::uint64_t;
constexpr std::size_t kStackBytes = 48 * 1024, kLogBytes = 24 * 1024;
constexpr int kCallers = 40;

std::atomic<u64> g_passes{0};
std::atomic<int> g_game{0};
std::atomic<bool> g_started{false};

// One running thread at a time notes its registers here.
std::atomic<int> g_asked{0};  // its tid; 0: nobody
std::atomic<bool> g_noted{false};
u64 g_pc = 0, g_lr = 0, g_sp = 0;

int Signal() { return SIGRTMAX - 3; }

void Note(int, siginfo_t*, void* context) {
    const int kept = errno;
    if (g_asked.load() == static_cast<int>(syscall(SYS_gettid)) && !g_noted.load()) {
#if defined(__aarch64__)
        const mcontext_t& m = static_cast<const ucontext_t*>(context)->uc_mcontext;
        g_pc = m.pc, g_lr = m.regs[30], g_sp = m.sp;
#else
        (void)context;
#endif
        g_noted.store(true);
    }
    errno = kept;
}

bool SignalReady() {
    static const bool ready = [] {
        struct sigaction was {}, ours {};
        if (sigaction(Signal(), nullptr, &was) != 0 || (was.sa_flags & SA_SIGINFO) || was.sa_handler != SIG_DFL) return false;
        ours.sa_sigaction = &Note;
        ours.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
        sigemptyset(&ours.sa_mask);
        return sigaction(Signal(), &ours, nullptr) == 0;
    }();
    return ready;
}

std::string Slurp(const std::string& path, std::size_t max = 4096) {
    std::string out;
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return out;
    char b[1024];
    for (ssize_t n; out.size() < max && (n = read(fd, b, sizeof b)) > 0;) out.append(b, static_cast<std::size_t>(n));
    close(fd);
    while (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

std::string Place(u64 a) {
    char b[96];
    crash::Where(a, b, sizeof b);
    return b;
}

void Callers(u64 sp, u64 lr, std::string* out) {
    int n = 0;
    const auto add = [&](u64 a) {
        const std::string at = Place(a);
        if (at == "?") return;
        *out += "    " + at + "\n";
        ++n;
    };
    if (lr != 0) add(lr);
    std::vector<u64> page(512);
    for (std::size_t off = 0; off < kStackBytes && n < kCallers;) {
        const std::size_t bytes = std::min<std::size_t>(4096 - ((sp + off) & 4095), kStackBytes - off);  // to the page's end
        if (!guard::TryRead(sp + off, page.data(), bytes)) break;  // the stack's end
        for (std::size_t i = 0; i < bytes / 8 && n < kCallers; ++i) {
            const u64 a = page[i] & 0x0000ffffffffffffull;
            std::uint32_t before = 0;
            if (a < 4096 || a % 4 != 0 || Place(a) == "?") continue;
            if (guard::TryRead(a - 4, &before, 4) && !IsCall(before)) continue;
            add(a);
        }
        off += bytes;
    }
}

void One(int tid, std::string* out) {
    const std::string dir = "/proc/self/task/" + std::to_string(tid);
    const std::string name = Slurp(dir + "/comm"), stat = Slurp(dir + "/stat"), call = Slurp(dir + "/syscall");
    const std::size_t end = stat.rfind(')');
    const char state = end != std::string::npos && end + 2 < stat.size() ? stat[end + 2] : '?';
    long nr = -1;
    u64 sp = 0, pc = 0, lr = 0;
    std::string how;
    if (ParseSyscall(call.c_str(), &nr, &sp, &pc)) {
        how = "waits in system call " + std::to_string(nr);
    } else if (SignalReady() && tid != static_cast<int>(syscall(SYS_gettid))) {
        g_noted.store(false), g_asked.store(tid);
        if (syscall(SYS_tgkill, getpid(), tid, Signal()) == 0)
            for (int i = 0; i < 100 && !g_noted.load(); ++i) usleep(1000);
        const bool noted = g_noted.exchange(true);  // a late signal finds it taken
        g_asked.store(0);
        if (noted) pc = g_pc, sp = g_sp, lr = g_lr;
        how = noted ? "runs" : "runs, did not answer";
    } else {
        how = "not looked at";
    }
    *out += "thread " + std::to_string(tid) + " " + name + " (" + state + ") " + how + (pc ? " at " + Place(pc) : "") + "\n";
    if (sp != 0) Callers(sp, lr, out);
}

u64 NowMs() {  // stands still while the headset sleeps
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<u64>(t.tv_sec) * 1000 + static_cast<u64>(t.tv_nsec) / 1000000;
}

std::string LogEnd(const std::string& path) {
    log::Flush(500);  // takes no lock and gives up by itself
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    const off_t size = lseek(fd, 0, SEEK_END), from = size > static_cast<off_t>(kLogBytes) ? size - static_cast<off_t>(kLogBytes) : 0;
    std::string s(static_cast<std::size_t>(size - from), '\0'), out;
    const ssize_t n = pread(fd, s.data(), s.size(), from);
    close(fd);
    s.resize(n > 0 ? static_cast<std::size_t>(n) : 0);
    std::size_t at = from != 0 ? s.find('\n') + 1 : 0;  // no newline: npos + 1 == 0
    while (at < s.size()) {
        std::size_t e = s.find('\n', at);
        if (e == std::string::npos) e = s.size();
        out += evr::log::Redact(s.substr(at, e - at)) + "\n";
        at = e + 1;
    }
    return out;
}

bool Save(const std::string& path, const std::string& text, int flags) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | flags, 0660);
    if (fd < 0) return false;
    std::size_t done = 0;
    for (ssize_t n; done < text.size() && (n = write(fd, text.data() + done, text.size() - done)) > 0;) done += static_cast<std::size_t>(n);
    close(fd);
    return done == text.size();
}

void Run(const std::string& path, const std::string& logPath) {
    Watch watch;
    for (;;) {
        sleep(2);
        switch (watch.Look(g_passes.load(std::memory_order_relaxed), NowMs())) {
            case Watch::Say::kNothing: break;
            case Watch::Say::kFrozen: {
                crash::RefreshModules();
                char when[32] = {};
                const time_t now = time(nullptr);
                tm local{};
                std::strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime_r(&now, &local));
                // On disk before our own log is touched: its lock may be what everybody waits for.
                const std::string all = Describe(g_game.load());
                bool saved = Save(path, std::string("The game stood still at ") + when + ". The game's thread comes first.\n\n" +
                                            all, O_TRUNC);
                saved = Save(path, "\n---- the end of the log ----\n" + LogEnd(logPath), O_APPEND) && saved;
                log::Log("freeze: no frame for %llu s; evr-freeze.txt %s", static_cast<unsigned long long>(Watch::kStillMs / 1000),
                         saved ? "written" : "NOT written");
                for (const std::string& line : Brief(all)) log::Log("freeze: %s", line.c_str());  // the file is not in what a player sends
                break;
            }
            case Watch::Say::kGoesOn:
                unlink(path.c_str());
                log::Log("freeze: the game goes on after %llu s", static_cast<unsigned long long>(watch.StoodMs() / 1000));
                break;
        }
    }
}

}  // namespace

void Beat() {
    if (g_passes.fetch_add(1, std::memory_order_relaxed) == 0) g_game.store(static_cast<int>(syscall(SYS_gettid)));
}

std::string Describe(int first) {
    std::vector<int> tids;
    if (DIR* d = opendir("/proc/self/task")) {
        while (const dirent* e = readdir(d))
            if (const int t = std::atoi(e->d_name); t > 0) tids.push_back(t);
        closedir(d);
    }
    std::sort(tids.begin(), tids.end(), [&](int a, int b) { return (a == first) != (b == first) ? a == first : a < b; });
    std::string out;
    for (const int t : tids) One(t, &out);
    return out;
}

void Start(const std::string& root, const std::string& logPath) {
    if (g_started.exchange(true)) return;
    if (access((root + "/evr-off-freezelog").c_str(), F_OK) == 0) return log::Log("freeze log off (evr-off-freezelog)");
    const std::string path = root + "/evr-freeze.txt";
    if (access(path.c_str(), F_OK) == 0) {
        std::rename(path.c_str(), (root + "/evr-freeze.previous.txt").c_str());
        log::Log("freeze: the last run froze: evr-freeze.previous.txt says where");
    }
    std::thread([path, logPath] {
        pthread_setname_np(pthread_self(), "evr-freeze");
        Run(path, logPath);
    }).detach();
}

}  // namespace evr::quest::freeze
