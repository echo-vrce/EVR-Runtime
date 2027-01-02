// crash.h: the [EVR.CRASH] line and the chain to the previous handler. Written for EVR-Runtime (lane CS1).
#include "crash/crash.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <ucontext.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>

#include "crash/guard.h"
#include "log/log.h"

namespace evr::quest::crash {
namespace {

constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
constexpr int kMaxSig = 32;
constexpr int kMaxMods = 2048;
constexpr std::uint64_t kAddrMask = 0x0000ffffffffffffULL;  // drop a tag / pointer-auth code before the lookup

struct Mod {
    std::uint64_t start, end, bias;
    char name[48];
};

// Two tables; RefreshModules fills the one not in use and flips g_cur. The handler reads g_tab[g_cur] only.
Mod g_tab[2][kMaxMods];
int g_n[2] = {0, 0};
std::atomic<int> g_cur{0};
std::mutex g_refresh;

std::atomic<bool> g_installed{false};
std::atomic<bool> g_logged{false};
struct sigaction g_prev[kMaxSig];   // what we chain to (Reassert moves it to the handler that took over)
struct sigaction g_first[kMaxSig];  // what was there at Install (debuggerd's on Android): a second entry goes there
std::atomic<bool> g_reasserted{false};
int g_fd = -1;    // evr-runtime.log (evr::LogPath), O_APPEND
#if defined(__ANDROID__)
int g_logd = -1;   // /dev/socket/logdw
#endif
long g_gmtoff = 0; // local time offset at Install (the log file's times are local)

// ---- module table (normal context only) ----

void NameFrom(const char* path, char* out) {
    const char* base = path;
    for (const char* c = path; *c; ++c)
        if (*c == '/' || *c == '!') base = c + 1;
    std::size_t n = std::strlen(base);
    if (n > 3 && std::strcmp(base + n - 3, ".so") == 0) n -= 3;
    if (n > sizeof(Mod::name) - 1) n = sizeof(Mod::name) - 1;
    std::memcpy(out, base, n);
    out[n] = 0;
}

struct Fill {
    Mod* t;
    int n;
};

int OnPhdr(dl_phdr_info* info, size_t, void* data) {
    Fill* f = static_cast<Fill*>(data);
    if (!info->dlpi_name || !*info->dlpi_name) return 0;  // the main program: /proc/self/maps names it
    for (int i = 0; i < info->dlpi_phnum && f->n < kMaxMods; ++i) {
        const ElfW(Phdr)& p = info->dlpi_phdr[i];
        if (p.p_type != PT_LOAD || !(p.p_flags & PF_X)) continue;
        Mod& m = f->t[f->n++];
        m.start = info->dlpi_addr + p.p_vaddr;
        m.end = m.start + p.p_memsz;
        m.bias = info->dlpi_addr;
        NameFrom(info->dlpi_name, m.name);
    }
    return 0;
}

bool Covered(const Fill& f, std::uint64_t a) {
    for (int i = 0; i < f.n; ++i)
        if (a >= f.t[i].start && a < f.t[i].end) return true;
    return false;
}

// Executable file mappings the dynamic linker did not report (the main program, anything mapped by hand).
void AddFromMaps(Fill* f) {
    int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    std::string all;
    char b[4096];
    for (ssize_t k; (k = read(fd, b, sizeof b)) > 0;) all.append(b, static_cast<std::size_t>(k));
    close(fd);
    std::size_t pos = 0;
    while (pos < all.size() && f->n < kMaxMods) {
        std::size_t eol = all.find('\n', pos);
        if (eol == std::string::npos) eol = all.size();
        const std::string line = all.substr(pos, eol - pos);
        pos = eol + 1;
        unsigned long long s = 0, e = 0, off = 0;
        char perms[8] = {0};
        int nameAt = 0;
        if (std::sscanf(line.c_str(), "%llx-%llx %7s %llx %*s %*s %n", &s, &e, perms, &off, &nameAt) < 4) continue;
        if (std::strchr(perms, 'x') == nullptr || nameAt <= 0 || nameAt >= static_cast<int>(line.size())) continue;
        const char* path = line.c_str() + nameAt;
        if (path[0] != '/' || Covered(*f, s)) continue;
        Mod& m = f->t[f->n++];
        m.start = s;
        m.end = e;
        m.bias = s - off;
        NameFrom(path, m.name);
    }
}

// ---- async-signal-safe formatting ----

struct Out {
    char* p;
    std::size_t n, len = 0;
    void c(char ch) {
        if (len + 1 < n) p[len++] = ch;
        p[len] = 0;
    }
    void s(const char* t) {
        while (*t) c(*t++);
    }
    void hex(std::uint64_t v, int width) {  // width 0 = no leading zeros
        char d[16];
        int k = 0;
        do d[k++] = "0123456789abcdef"[v & 15], v >>= 4;
        while (v && k < 16);
        while (k < width) d[k++] = '0';
        while (k) c(d[--k]);
    }
    void dec(long long v) {
        if (v < 0) c('-'), v = -v;
        char d[24];
        int k = 0;
        do d[k++] = static_cast<char>('0' + v % 10), v /= 10;
        while (v && k < 24);
        while (k) c(d[--k]);
    }
    void two(long v) { c(static_cast<char>('0' + v / 10 % 10)), c(static_cast<char>('0' + v % 10)); }
};

const char* SigName(int sig) {
    switch (sig) {
        case SIGSEGV: return "SIGSEGV";
        case SIGBUS: return "SIGBUS";
        case SIGILL: return "SIGILL";
        case SIGFPE: return "SIGFPE";
        case SIGABRT: return "SIGABRT";
        default: return "SIG?";
    }
}

void WhereTo(Out& o, std::uint64_t addr) {
    const std::uint64_t a = addr & kAddrMask;
    const int t = g_cur.load(std::memory_order_acquire);
    const int n = g_n[t];
    for (int i = 0; i < n; ++i) {
        const Mod& m = g_tab[t][i];
        if (a >= m.start && a < m.end) {
            o.s(m.name);
            o.s("+0x");
            o.hex(a - m.bias, 0);
            return;
        }
    }
    o.c('?');
}

long Tid() { return syscall(SYS_gettid); }

void WriteLine(int sig, siginfo_t* si, void* ucv) {
    char msg[384];
    Out m{msg, sizeof msg};
    m.s("[EVR] [EVR.CRASH] ");
    m.s(SigName(sig));
    m.s(" (");
    m.dec(sig);
    m.s(") code ");
    m.dec(si ? si->si_code : 0);
    m.s(" addr 0x");
    m.hex(si ? reinterpret_cast<std::uint64_t>(si->si_addr) : 0, 16);
    std::uint64_t pc = 0, lr = 0;
    if (ucv) {
        const ucontext_t* uc = static_cast<const ucontext_t*>(ucv);
        pc = uc->uc_mcontext.pc;
        lr = uc->uc_mcontext.regs[30];
    }
    m.s(" pc ");
    WhereTo(m, pc);
    m.s(" lr ");
    WhereTo(m, lr);
    m.s(" tid ");
    m.dec(Tid());
    log::Flush(500);  // what led up to it comes first, and is not lost when the process ends here
    if (g_fd >= 0) {  // the log file's own format: "HH:MM:SS.mmm E <line>"
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        const long tod = static_cast<long>(((ts.tv_sec + g_gmtoff) % 86400 + 86400) % 86400);
        char line[440];
        Out f{line, sizeof line};
        f.two(tod / 3600), f.c(':'), f.two(tod / 60 % 60), f.c(':'), f.two(tod % 60), f.c('.');
        const long ms = ts.tv_nsec / 1000000;
        f.c(static_cast<char>('0' + ms / 100)), f.two(ms % 100);
        f.s(" E ");
        f.s(msg);
        f.c('\n');
        ssize_t w = write(g_fd, line, f.len);
        (void)w;
    }
#if defined(__ANDROID__)
    if (g_logd >= 0) {  // the logd datagram that liblog itself sends: id, tid, time, priority, tag, message
        struct __attribute__((packed)) {
            std::uint8_t id;
            std::uint16_t tid;
            std::uint32_t sec, nsec;
        } h{};
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        h.id = 0;  // LOG_ID_MAIN
        h.tid = static_cast<std::uint16_t>(Tid());
        h.sec = static_cast<std::uint32_t>(ts.tv_sec);
        h.nsec = static_cast<std::uint32_t>(ts.tv_nsec);
        std::uint8_t prio = 6;  // ANDROID_LOG_ERROR
        char tag[] = "EVR";
        iovec v[4] = {{&h, sizeof h}, {&prio, 1}, {tag, sizeof tag}, {msg, m.len + 1}};
        ssize_t w = writev(g_logd, v, 4);
        (void)w;
    }
#else
    char nl = '\n';
    iovec v[3] = {{const_cast<char*>("EVR E "), 6}, {msg, m.len}, {&nl, 1}};
    ssize_t w = writev(2, v, 3);
    (void)w;
#endif
}

void SetDefault(int sig) {
    struct sigaction d {};
    d.sa_handler = SIG_DFL;
    sigemptyset(&d.sa_mask);
    sigaction(sig, &d, nullptr);
}

// The previous handler, as the kernel would have run it.
void Chain(int sig, siginfo_t* si, void* uc, const struct sigaction* table) {
    const struct sigaction prev = table[sig];
    const bool sent = si == nullptr || si->si_code <= 0;  // SI_USER, SI_QUEUE, SI_TKILL: not a fault of this thread
    const bool info = (prev.sa_flags & SA_SIGINFO) != 0;
    const void* h = info ? reinterpret_cast<const void*>(prev.sa_sigaction) : reinterpret_cast<const void*>(prev.sa_handler);
    if (h == reinterpret_cast<const void*>(SIG_DFL)) {
        SetDefault(sig);  // a fault re-executes and takes the default action; a sent signal is sent again (pending
        if (sent) syscall(SYS_tgkill, getpid(), Tid(), sig);  // until this handler returns)
        return;
    }
    if (h == reinterpret_cast<const void*>(SIG_IGN)) {
        if (!sent) SetDefault(sig);  // an ignored synchronous fault still kills (the kernel forces the default)
        return;
    }
    sigset_t add = prev.sa_mask, old;
    if (!(prev.sa_flags & SA_NODEFER)) sigaddset(&add, sig);
    if (prev.sa_flags & SA_RESETHAND) SetDefault(sig);
    sigprocmask(SIG_BLOCK, &add, &old);
    if (info) prev.sa_sigaction(sig, si, uc);
    else prev.sa_handler(sig);
    sigprocmask(SIG_SETMASK, &old, nullptr);
}

bool IgnoredSent(int sig, const siginfo_t* si) {  // a sent signal the previous disposition ignores: no crash
    const struct sigaction& p = g_prev[sig];
    const void* h = (p.sa_flags & SA_SIGINFO) ? reinterpret_cast<const void*>(p.sa_sigaction)
                                              : reinterpret_cast<const void*>(p.sa_handler);
    return (si == nullptr || si->si_code <= 0) && h == reinterpret_cast<const void*>(SIG_IGN);
}

void OnSignal(int sig, siginfo_t* si, void* uc) {
    const int saved = errno;
    const bool ignored = IgnoredSent(sig, si);
    const bool again = !ignored && g_logged.exchange(true);
    if (!ignored && !again) WriteLine(sig, si, uc);  // ONE line per process
    // A second entry after a Reassert goes to the Install-time handler: if the handler that took over (the game's
    // breakpad) declined and put ours back, chaining to it again would loop on the same fault forever.
    Chain(sig, si, uc, (again && g_reasserted.load()) ? g_first : g_prev);
    errno = saved;
}

}  // namespace

void RefreshModules() {
    std::lock_guard<std::mutex> lk(g_refresh);
    const int next = 1 - g_cur.load();
    Fill f{g_tab[next], 0};
    dl_iterate_phdr(&OnPhdr, &f);
    AddFromMaps(&f);
    g_n[next] = f.n;
    g_cur.store(next, std::memory_order_release);
}

int ModuleCount() { return g_n[g_cur.load()]; }

std::size_t Where(std::uint64_t addr, char* out, std::size_t n) {
    if (n == 0) return 0;
    Out o{out, n};
    o.p[0] = 0;
    WhereTo(o, addr);
    return o.len;
}

bool EnsureAltStack() {
    stack_t cur{};
    if (sigaltstack(nullptr, &cur) == 0 && !(cur.ss_flags & SS_DISABLE)) return true;
    const std::size_t size = 64 * 1024, guardPage = 4096;
    void* p = mmap(nullptr, size + guardPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return false;
    mprotect(p, guardPage, PROT_NONE);  // an overflow of the signal stack itself faults instead of writing below it
    stack_t s{};
    s.ss_sp = static_cast<char*>(p) + guardPage;
    s.ss_size = size;
    return sigaltstack(&s, nullptr) == 0;
}

bool Install(const char* logPath, std::string* why) {
    if (g_installed.exchange(true)) return *why = "already installed (refused)", false;
    RefreshModules();
    const time_t now = time(nullptr);
    tm t{};
    localtime_r(&now, &t);
    g_gmtoff = t.tm_gmtoff;
    if (logPath && *logPath) g_fd = open(logPath, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
#if defined(__ANDROID__)
    g_logd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (g_logd >= 0) {
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::strncpy(a.sun_path, "/dev/socket/logdw", sizeof a.sun_path - 1);
        if (connect(g_logd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) close(g_logd), g_logd = -1;
    }
#endif
    EnsureAltStack();
    struct sigaction sa {};
    sa.sa_sigaction = &OnSignal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
    sigemptyset(&sa.sa_mask);
    int ok = 0;
    for (int sig : kSignals) {
        if (sigaction(sig, nullptr, &g_prev[sig]) != 0) continue;  // the previous one first: never a gap
        g_first[sig] = g_prev[sig];
        if (sigaction(sig, &sa, nullptr) == 0) ++ok;
    }
    if (ok == 0) {
        g_installed.store(false);
        return *why = "sigaction failed for every signal", false;
    }
    if (ok != static_cast<int>(sizeof kSignals / sizeof kSignals[0])) *why = "some signals not taken";
    return true;
}

bool Installed() { return g_installed.load(); }

void Reassert() {
    if (!g_installed.load() || g_reasserted.load()) return;
    static std::mutex one;  // the start's watcher and the game's first frame
    const std::lock_guard<std::mutex> hold(one);
    if (g_reasserted.load()) return;
    struct sigaction cur {};
    if (sigaction(SIGSEGV, nullptr, &cur) != 0) return;
    const auto handlerOf = [](const struct sigaction& a) {
        return (a.sa_flags & SA_SIGINFO) ? reinterpret_cast<const void*>(a.sa_sigaction)
                                         : reinterpret_cast<const void*>(a.sa_handler);
    };
    if (handlerOf(cur) == reinterpret_cast<const void*>(&OnSignal)) return;  // still ours: nothing to do
    g_reasserted.store(true);  // once per process: never a tug of war with another module
    RefreshModules();
    char where[96];
    Where(reinterpret_cast<std::uint64_t>(handlerOf(cur)), where, sizeof where);
    struct sigaction sa {};
    sa.sa_sigaction = &OnSignal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
    sigemptyset(&sa.sa_mask);
    int ok = 0, kept = 0;
    for (int sig : kSignals) {
        struct sigaction c {};
        if (sigaction(sig, nullptr, &c) != 0) continue;
        if (handlerOf(c) == reinterpret_cast<const void*>(&OnSignal)) { ++kept; continue; }
        g_prev[sig] = c;  // chain to the handler that took over (it still runs, as if we were not there)
        if (sigaction(sig, &sa, nullptr) == 0) ++ok;
    }
    log::Log("crash log: SIGSEGV had been taken over by %s; ours put back in front of it (%d signals, %d still ours), "
             "it still runs after our line", where, ok, kept);
}

void StartSafety(const std::string& root, const std::string& logPath) {
    const bool offCrash = access((root + "/evr-off-crashlog").c_str(), F_OK) == 0;
    const bool offGuard = access((root + "/evr-off-guard").c_str(), F_OK) == 0;
    guard::Configure(!offGuard, guard::MaxFaultsFromFile(root.c_str()));
    if (offCrash && offGuard) return;  // both off: nothing installed, no line (the runtime as it was at fd32378)
    std::string why;
    std::string crash = "crash log off (evr-off-crashlog)";
    if (!offCrash) crash = Install(logPath.c_str(), &why) ? (why.empty() ? "crash log on" : "crash log on (" + why + ")")
                                                          : "crash log FAILED (" + why + ")";
    char g[64] = "guard off (evr-off-guard)";
    if (!offGuard) {
        if (guard::MaxFaults() == guard::kDefaultMaxFaults) std::snprintf(g, sizeof g, "guard on");
        else std::snprintf(g, sizeof g, "guard on (stops a hook after %d faults)", guard::MaxFaults());
    }
    log::Log("%s, %s", crash.c_str(), g);
    // The game's own handler comes seconds before its first frame, and a crash between the two left no line at all
    // (Quest 3, 2026-12-22: three starts died there). So it is looked for from now on.
    if (Installed()) std::thread([] {
        for (int i = 0; i < 1200 && !g_reasserted.load(); ++i) {
            usleep(50 * 1000);
            struct sigaction cur {};
            if (sigaction(SIGSEGV, nullptr, &cur) != 0) return;
            if ((cur.sa_flags & SA_SIGINFO) != 0 && cur.sa_sigaction == &OnSignal) continue;
            usleep(20 * 1000);  // it takes several signals: let it finish
            Reassert();
        }
    }).detach();
}

bool MaybeTestCrash(const std::string& root, int delayMs) {
    if (access((root + "/evr-test-crash").c_str(), F_OK) != 0 || access((root + "/evr-test-ok").c_str(), F_OK) != 0)
        return false;
    std::thread([delayMs] {
        usleep(static_cast<useconds_t>(delayMs) * 1000);
        static guard::Site site("test-crash");
        std::uint64_t v = 0;
        guard::Read(site, 0x10, &v, sizeof v);  // the guard line (fails closed)
        // Who holds SIGSEGV now (a module loaded after us may have replaced our handler without chaining to it), and
        // what we chain to: module+offset only (lane B16: on the headset neither our line nor a tombstone appeared).
        struct sigaction cur {};
        sigaction(SIGSEGV, nullptr, &cur);
        const void* h = (cur.sa_flags & SA_SIGINFO) ? reinterpret_cast<const void*>(cur.sa_sigaction)
                                                    : reinterpret_cast<const void*>(cur.sa_handler);
        const struct sigaction& pv = g_prev[SIGSEGV];
        const void* ph = (pv.sa_flags & SA_SIGINFO) ? reinterpret_cast<const void*>(pv.sa_sigaction)
                                                    : reinterpret_cast<const void*>(pv.sa_handler);
        RefreshModules();
        char now[96], prev[96];
        Where(reinterpret_cast<std::uint64_t>(h), now, sizeof now);
        Where(reinterpret_cast<std::uint64_t>(ph), prev, sizeof prev);
        log::Log("test-crash: SIGSEGV handler now %s (%s, flags 0x%x); ours chains to %s; crash log %s",
                 h == reinterpret_cast<const void*>(&OnSignal) ? "OURS" : "NOT ours", now, static_cast<unsigned>(cur.sa_flags),
                 prev, Installed() ? "installed" : "not installed");
        log::Log("test-crash: faulting now on purpose (evr-test-crash + evr-test-ok present)");
        volatile std::uintptr_t bad = 0x10;
        *reinterpret_cast<volatile std::uint32_t*>(bad) = 1;
    }).detach();
    return true;
}

}  // namespace evr::quest::crash
