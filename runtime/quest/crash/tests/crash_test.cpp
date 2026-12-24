// Lane CS1's tests for crash/ (arm64 Linux container; crash/tests/run_container.sh). One program, every rule:
//   C1_* the [EVR.CRASH] line (each fatal signal, pc/lr naming, no allocation, stack overflow on the alt stack)
//   C2_* the chain to the previous handler (SA_SIGINFO, plain, SIG_DFL, SIG_IGN, mask, once, replaced, twice)
//   C3_* the guard (fail closed, one line per fault, stop after N, page edges, pass-through through a real hook)
//   C5_* the switches (both off = nothing, each alone, the test-crash gate), C6 the start line
// Each crash case runs in a forked child (alarm 3 s: a hang is a failure). Prints PASS/FAIL per test and a bench line.
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "crash/crash.h"
#include "crash/guard.h"
#include "hook/hook.h"

namespace cr = evr::quest::crash;
namespace gd = evr::quest::guard;

// ---- allocation watch (shared with the parent; counts malloc/calloc/realloc while armed) ----
struct Shared {
    volatile int watch;
    volatile int allocs;
};
Shared* g_sh = nullptr;
volatile int g_watchHere = 0;  // this process only (the child that faults); the counter is shared
extern "C" void* __libc_malloc(size_t);
extern "C" void* __libc_calloc(size_t, size_t);
extern "C" void* __libc_realloc(void*, size_t);
extern "C" void* malloc(size_t n) {
    if (g_sh && g_watchHere) g_sh->allocs = g_sh->allocs + 1;
    return __libc_malloc(n);
}
extern "C" void* calloc(size_t a, size_t b) {
    if (g_sh && g_watchHere) g_sh->allocs = g_sh->allocs + 1;
    return __libc_calloc(a, b);
}
extern "C" void* realloc(void* p, size_t n) {
    if (g_sh && g_watchHere) g_sh->allocs = g_sh->allocs + 1;
    return __libc_realloc(p, n);
}

int g_fail = 0;
void Report(const char* name, bool ok, const std::string& why) {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name, ok ? "" : ": ", ok ? "" : why.c_str());
    if (!ok) ++g_fail;
}

std::string Slurp(const std::string& p) {
    std::string s;
    if (FILE* f = std::fopen(p.c_str(), "r")) {
        char b[4096];
        for (size_t k; (k = std::fread(b, 1, sizeof b, f)) > 0;) s.append(b, k);
        std::fclose(f);
    }
    return s;
}
int Count(const std::string& s, const char* what) {
    int n = 0;
    for (size_t p = s.find(what); p != std::string::npos; p = s.find(what, p + 1)) ++n;
    return n;
}
std::string Token(const std::string& s, const char* after) {  // the word following `after`
    size_t p = s.find(after);
    if (p == std::string::npos) return "";
    p += std::strlen(after);
    return s.substr(p, s.find_first_of(" \n", p) - p);
}

struct Child {
    int status = 0;
    std::string log, want;
    bool Signaled(int sig) const { return WIFSIGNALED(status) && WTERMSIG(status) == sig; }
    bool Exited(int code) const { return WIFEXITED(status) && WEXITSTATUS(status) == code; }
    std::string How() const {
        char b[64];
        if (WIFSIGNALED(status)) std::snprintf(b, sizeof b, "killed by signal %d", WTERMSIG(status));
        else std::snprintf(b, sizeof b, "exit %d", WEXITSTATUS(status));
        return b;
    }
};

std::string g_dir;  // per-run scratch folder
std::string g_path; // the current child's log file

Child Run(const char* name, void (*body)()) {
    Child c;
    g_path = g_dir + "/" + name + ".log";
    unlink(g_path.c_str());
    unlink((g_path + ".want").c_str());
    std::fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        alarm(3);
        body();
        _exit(99);
    }
    waitpid(pid, &c.status, 0);
    c.log = Slurp(g_path);
    c.want = Slurp(g_path + ".want");
    return c;
}

void Must(bool ok) {
    if (!ok) _exit(98);
}
void InstallOrDie() {
    std::string why;
    Must(cr::Install(g_path.c_str(), &why));
}
void WriteWant(const char* text) {
    int fd = open((g_path + ".want").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ssize_t w = write(fd, text, std::strlen(text));
    (void)w;
    close(fd);
}
void SetPrev(int sig, void (*plain)(int), void (*info)(int, siginfo_t*, void*), int extraFlags = 0,
             int maskSig = 0) {
    struct sigaction sa {};
    sigemptyset(&sa.sa_mask);
    if (maskSig) sigaddset(&sa.sa_mask, maskSig);
    if (info) sa.sa_sigaction = info, sa.sa_flags = SA_SIGINFO | extraFlags;
    else sa.sa_handler = plain, sa.sa_flags = extraFlags;
    sigaction(sig, &sa, nullptr);
}

extern "C" __attribute__((noinline)) void FaultHere() {
    volatile std::uintptr_t bad = 0x10;
    *reinterpret_cast<volatile std::uint32_t*>(bad) = 1;
    asm volatile("" ::: "memory");
}
__attribute__((noinline)) int Recurse(int d) {
    volatile char buf[2048];
    buf[0] = static_cast<char>(d);
    if (d == -1) return 0;  // never: keeps the compiler's infinite-recursion warning quiet
    return Recurse(d + 1) + buf[0];
}

// ---- C1 ----
void BodySegv() {
    InstallOrDie();
    char w[96];
    cr::Where(reinterpret_cast<std::uint64_t>(&FaultHere), w, sizeof w);
    WriteWant(w);
    FaultHere();
}
void BodyBus() {
    InstallOrDie();
    const std::string f = g_path + ".bus";
    int fd = open(f.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
    void* p = mmap(nullptr, 4096, PROT_READ, MAP_SHARED, fd, 0);  // a file of 0 bytes: the page is beyond its end
    volatile char c = *static_cast<volatile char*>(p);
    (void)c;
}
void BodyIll() {
    InstallOrDie();
    asm volatile(".inst 0x00000000");  // UDF #0
}
void BodyFpe() {
    InstallOrDie();
    raise(SIGFPE);
}
void BodyAbrt() {
    InstallOrDie();
    abort();
}
void BodyLibc() {
    InstallOrDie();
    volatile std::uintptr_t bad = 0x10;
    std::printf("%zu", std::strlen(reinterpret_cast<const char*>(bad)));
}
void BodyUnknownPc() {
    InstallOrDie();
    volatile std::uintptr_t bad = 0x1000;
    reinterpret_cast<void (*)()>(bad)();
}
void BodyNoAlloc() {
    InstallOrDie();
    g_watchHere = 1;
    FaultHere();
}
void BodyOverflow() {
    InstallOrDie();
    std::printf("%d", Recurse(0));
}

bool LineOk(const Child& c, const char* sig, std::string* why) {
    if (Count(c.log, "[EVR.CRASH]") != 1) return *why = "want 1 [EVR.CRASH] line, log: " + c.log, false;
    if (c.log.find(sig) == std::string::npos) return *why = std::string("no ") + sig + " in: " + c.log, false;
    if (Token(c.log, " pc ").empty() || Token(c.log, " lr ").empty()) return *why = "no pc/lr: " + c.log, false;
    return true;
}

void TestsC1() {
    std::string why;
    Child c = Run("c1segv", BodySegv);
    bool ok = LineOk(c, "SIGSEGV (11)", &why) && c.log.find("addr 0x0000000000000010") != std::string::npos;
    if (ok) {  // pc = FaultHere's module and an offset inside its first 64 bytes; lr in the same program
        const std::string pc = Token(c.log, " pc "), want = c.want;
        const size_t pp = pc.find("+0x"), wp = want.find("+0x");
        ok = pp != std::string::npos && wp != std::string::npos && pc.substr(0, pp) == want.substr(0, wp);
        if (ok) {
            const unsigned long long a = std::strtoull(pc.c_str() + pp + 3, nullptr, 16),
                                     b = std::strtoull(want.c_str() + wp + 3, nullptr, 16);
            ok = a >= b && a < b + 64;
        }
        ok = ok && Token(c.log, " lr ").rfind(want.substr(0, wp) + "+0x", 0) == 0;
        if (!ok) why = "pc/lr not named as FaultHere's module (want " + want + "): " + c.log;
    }
    if (ok && c.log.compare(12, 3, " E ") != 0) ok = false, why = "not the log file format HH:MM:SS.mmm E: " + c.log;
    Report("C1_segv_line_names_pc_and_lr", ok, why);

    struct {
        const char* name;
        void (*body)();
        const char* sig;
    } sigs[] = {{"c1bus", BodyBus, "SIGBUS (7)"}, {"c1ill", BodyIll, "SIGILL (4)"}, {"c1fpe", BodyFpe, "SIGFPE (8)"},
                {"c1abrt", BodyAbrt, "SIGABRT (6)"}};
    for (auto& s : sigs) {
        c = Run(s.name, s.body);
        why.clear();
        Report((std::string("C1_line_") + (s.name + 2)).c_str(), LineOk(c, s.sig, &why), why);
    }
    c = Run("c1libc", BodyLibc);
    why.clear();
    ok = LineOk(c, "SIGSEGV", &why) && Token(c.log, " pc ").rfind("libc", 0) == 0;
    Report("C1_pc_inside_libc_named", ok, ok ? "" : "pc not libc*: " + c.log);
    c = Run("c1unk", BodyUnknownPc);
    why.clear();
    ok = LineOk(c, "SIGSEGV", &why) && Token(c.log, " pc ") == "?";
    Report("C1_unknown_pc_is_question_mark", ok, ok ? "" : why + c.log);
    g_sh->watch = 0, g_sh->allocs = 0;
    c = Run("c1alloc", BodyNoAlloc);
    why.clear();
    ok = LineOk(c, "SIGSEGV", &why) && g_sh->allocs == 0;
    Report("C1_handler_allocates_nothing", ok, ok ? "" : why + " allocs=" + std::to_string(g_sh->allocs));
    c = Run("c1ovf", BodyOverflow);
    why.clear();
    Report("C1_stack_overflow_logged_on_alt_stack", LineOk(c, "SIGSEGV", &why), why + " (" + c.How() + ")");
}

// ---- C2 ----
void PrevInfo(int sig, siginfo_t* si, void* uc) {
    _exit(sig == SIGSEGV && si && reinterpret_cast<std::uintptr_t>(si->si_addr) == 0x10 && uc ? 42 : 40);
}
void PrevPlain(int sig) { _exit(sig == SIGSEGV ? 43 : 41); }
void PrevReplaced(int) { _exit(44); }
void PrevMask(int, siginfo_t*, void*) {
    sigset_t now;
    sigprocmask(SIG_BLOCK, nullptr, &now);
    _exit(sigismember(&now, SIGUSR1) && sigismember(&now, SIGSEGV) ? 45 : 46);
}
int g_prevRuns = 0;
void PrevCount(int, siginfo_t*, void*) { ++g_prevRuns; }

void BodyInfo() { SetPrev(SIGSEGV, nullptr, PrevInfo, SA_ONSTACK); InstallOrDie(); FaultHere(); }
void BodyPlain() { SetPrev(SIGSEGV, PrevPlain, nullptr); InstallOrDie(); FaultHere(); }
void BodyDflSent() { InstallOrDie(); raise(SIGSEGV); _exit(97); }
void BodyIgnFault() { SetPrev(SIGSEGV, SIG_IGN, nullptr); InstallOrDie(); FaultHere(); }
void BodyIgnSent() { SetPrev(SIGSEGV, SIG_IGN, nullptr); InstallOrDie(); raise(SIGSEGV); _exit(0); }
void BodyMask() { SetPrev(SIGSEGV, nullptr, PrevMask, 0, SIGUSR1); InstallOrDie(); FaultHere(); }
void BodyOnce() {
    SetPrev(SIGFPE, nullptr, PrevCount);
    InstallOrDie();
    raise(SIGFPE);
    raise(SIGFPE);
    _exit(g_prevRuns == 2 ? 0 : 50 + g_prevRuns);
}
void BodyTwice() {
    InstallOrDie();
    std::string why;
    _exit(!cr::Install(g_path.c_str(), &why) && why.find("already") != std::string::npos && cr::Installed() ? 0 : 1);
}
void BodyReplaced() {
    InstallOrDie();
    SetPrev(SIGSEGV, PrevReplaced, nullptr);  // another module takes SIGSEGV after us
    static gd::Site s("replaced");
    std::uint64_t v = 0;
    if (gd::Read(s, 0x10, &v, 8)) _exit(47);  // the guard needs no handler: still fails closed
    cr::RefreshModules();
    FaultHere();
}

void TestsC2() {
    Child c = Run("c2info", BodyInfo);
    Report("C2_chains_to_siginfo_handler", c.Exited(42) && Count(c.log, "[EVR.CRASH]") == 1, c.How() + " " + c.log);
    c = Run("c2plain", BodyPlain);
    Report("C2_chains_to_plain_handler", c.Exited(43) && Count(c.log, "[EVR.CRASH]") == 1, c.How() + " " + c.log);
    c = Run("c2dflfault", BodySegv);
    Report("C2_sig_dfl_fault_dies_by_sigsegv", c.Signaled(SIGSEGV), c.How());
    c = Run("c2dflsent", BodyDflSent);
    Report("C2_sig_dfl_sent_signal_sent_again", c.Signaled(SIGSEGV) && Count(c.log, "[EVR.CRASH]") == 1, c.How());
    c = Run("c2dflabrt", BodyAbrt);
    Report("C2_sig_dfl_abort_dies_by_sigabrt", c.Signaled(SIGABRT), c.How());
    c = Run("c2ignfault", BodyIgnFault);
    Report("C2_sig_ign_fault_still_kills", c.Signaled(SIGSEGV) && Count(c.log, "[EVR.CRASH]") == 1, c.How());
    c = Run("c2ignsent", BodyIgnSent);
    Report("C2_sig_ign_sent_stays_ignored", c.Exited(0) && Count(c.log, "[EVR.CRASH]") == 0, c.How() + " " + c.log);
    c = Run("c2mask", BodyMask);
    Report("C2_previous_sa_mask_honoured", c.Exited(45), c.How());
    c = Run("c2once", BodyOnce);
    Report("C2_prev_runs_every_time_one_line", c.Exited(0) && Count(c.log, "[EVR.CRASH]") == 1, c.How() + " " + c.log);
    c = Run("c2twice", BodyTwice);
    Report("C2_install_twice_refused", c.Exited(0), c.How());
    c = Run("c2replaced", BodyReplaced);
    Report("C2_replaced_handler_nothing_breaks", c.Exited(44) && Count(c.log, "[EVR.CRASH]") == 0, c.How() + " " + c.log);
    c = Run("c2fpestat", BodyFpe);
    Report("C2_sig_dfl_sigfpe_dies_by_sigfpe", c.Signaled(SIGFPE), c.How());
}

// ---- C3 ----
std::vector<std::string> g_lines;
void Sink(const char* l) { g_lines.push_back(l); }

void* g_orig = nullptr;
gd::Site g_hookSite("GameFn");
int g_origCalls = 0;
extern "C" __attribute__((noinline)) std::uint64_t GameFn(std::uint64_t p, std::uint64_t x) {
    std::uint64_t r = 0;
    for (volatile int i = 0; i < 2; ++i) r += x;
    asm volatile("" ::"r"(p));
    return r;
}
std::uint64_t Detour(std::uint64_t p, std::uint64_t x) {  // the shape every converted hook body has
    std::uint64_t w = 0;
    if (!gd::Read(g_hookSite, p, &w, sizeof w)) {  // fail closed: the original, same arguments, its result
        ++g_origCalls;
        return reinterpret_cast<std::uint64_t (*)(std::uint64_t, std::uint64_t)>(g_orig)(p, x);
    }
    ++g_origCalls;
    return reinterpret_cast<std::uint64_t (*)(std::uint64_t, std::uint64_t)>(g_orig)(p, x);
}

void TestsC3() {
    gd::SetLogSinkForTest(&Sink);
    gd::Configure(true, 3);
    gd::Site s("lbl");
    std::uint64_t good = 0x1122334455667788ULL, v = 0;
    bool ok = gd::Read(s, reinterpret_cast<std::uint64_t>(&good), &v, 8) && v == good && g_lines.empty();
    Report("C3_good_read_copies", ok, "");
    g_lines.clear();
    ok = !gd::Read(s, 0x10, &v, 8) && g_lines.size() == 1 &&
         g_lines[0] == "guard: lbl bad read at 0x10 (fault 1/3); the call passes through unchanged";
    Report("C3_bad_read_fails_closed_one_line", ok, g_lines.empty() ? "no line" : g_lines.back());
    gd::Read(s, 0x20, &v, 8);
    gd::Read(s, 0x30, &v, 8);
    const size_t after3 = g_lines.size();
    v = 0;
    const bool stoppedRead = gd::Read(s, reinterpret_cast<std::uint64_t>(&good), &v, 8);
    ok = after3 == 4 && g_lines[3] == "guard: lbl stops reading for this session (3 faults)" && !stoppedRead && v == 0 &&
         g_lines.size() == 4 && s.stopped.load();
    Report("C3_stops_reading_after_N_faults_says_once", ok, std::to_string(g_lines.size()) + " lines, last: " + g_lines.back());
    g_lines.clear();
    gd::Configure(true, 5);
    gd::Site s5("five");
    for (int i = 0; i < 6; ++i) gd::Read(s5, 0x10, &v, 8);
    ok = g_lines.size() == 6 && g_lines[5].find("(5 faults)") != std::string::npos;
    {
        const std::string root = g_dir + "/cfg";
        mkdir(root.c_str(), 0755);
        FILE* f = std::fopen((root + "/evr-guard-faults").c_str(), "w");
        std::fputs("7\n", f);
        std::fclose(f);
        ok = ok && gd::MaxFaultsFromFile(root.c_str()) == 7 && gd::MaxFaultsFromFile("/nonexistent") == 3;
        f = std::fopen((root + "/evr-guard-faults").c_str(), "w");
        std::fputs("0", f);
        std::fclose(f);
        ok = ok && gd::MaxFaultsFromFile(root.c_str()) == 3;
    }
    Report("C3_fault_count_from_config_default_3", ok, std::to_string(g_lines.size()));
    gd::Configure(true, 3);
    // Page edges: a string ending at a page's last byte before a PROT_NONE page; an unterminated one; 8 of 32 bytes.
    char* pg = static_cast<char*>(mmap(nullptr, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    mprotect(pg + 4096, 4096, PROT_NONE);
    std::memset(pg, 'a', 4096);
    pg[4095] = 0;
    gd::Site se("edge");
    g_lines.clear();
    ok = gd::Str(se, pg + 4000, 4096) && g_lines.empty();
    pg[4095] = 'a';
    ok = ok && !gd::Str(se, pg + 4000, 4096) && g_lines.size() == 1;
    std::uint64_t four[4] = {9, 9, 9, 9};
    gd::ResetSiteForTest(se);
    g_lines.clear();
    ok = ok && gd::ReadPrefer(se, reinterpret_cast<std::uint64_t>(pg + 4088), four, 32, 8) == 8 && four[1] == 9 &&
         g_lines.empty() && gd::ReadPrefer(se, reinterpret_cast<std::uint64_t>(pg + 4096), four, 32, 8) == 0 &&
         g_lines.size() == 1 && !gd::Probe(se, reinterpret_cast<std::uint64_t>(pg + 4000), 200) &&
         gd::Probe(se, reinterpret_cast<std::uint64_t>(pg), 4096);
    Report("C3_page_edges_str_prefer_probe", ok, std::to_string(g_lines.size()) + " lines");
    // Through a real inline hook (the runtime's engine): a bad pointer reaches the original unchanged.
    evr::quest::hook::Result r = evr::quest::hook::Install(reinterpret_cast<void*>(&GameFn),
                                                           reinterpret_cast<void*>(&Detour), &g_orig);
    std::uint64_t (*volatile fn)(std::uint64_t, std::uint64_t) = &GameFn;
    g_lines.clear();
    const std::uint64_t bad = fn(0x10, 21), fine = fn(reinterpret_cast<std::uint64_t>(&good), 21);
    ok = r.ok && bad == 42 && fine == 42 && g_origCalls == 2 && g_lines.size() == 1 &&
         g_lines[0].find("guard: GameFn bad read at 0x10") == 0;
    Report("C3_hooked_call_passes_through_on_bad_read", ok, r.ok ? std::to_string(bad) + "/" + std::to_string(fine) : r.reason);
    evr::quest::hook::Remove(reinterpret_cast<void*>(&GameFn));
    gd::SetLogSinkForTest(nullptr);  // later children log to their stderr again
}

inline void Barrier() { asm volatile("" ::: "memory"); }

// The alternative mechanism's fixed cost per guarded region (sigsetjmp without the signal mask), for comparison.
__attribute__((noinline)) double SetjmpLoop(const std::uint64_t* src, std::uint64_t* dst, int n) {
    static sigjmp_buf jb;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) {
        if (sigsetjmp(jb, 0) == 0) std::memcpy(dst, src, 8);
        Barrier();
    }
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / n;
}

void Bench() {
    gd::Configure(true, 3);
    gd::Site s("bench");
    std::uint64_t src[4] = {1, 2, 3, 4}, dst[4];
    const char* str = "Open the hyperlink 12345";
    constexpr int kN = 1000000;
    auto ns = [](auto t0) {
        return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / kN;
    };
    auto t = std::chrono::steady_clock::now();
    for (int i = 0; i < kN; ++i) gd::Read(s, reinterpret_cast<std::uint64_t>(src), dst, 8), Barrier();
    const double r8 = ns(t);
    t = std::chrono::steady_clock::now();
    for (int i = 0; i < kN; ++i) gd::ReadPrefer(s, reinterpret_cast<std::uint64_t>(src), dst, 32, 8), Barrier();
    const double r32 = ns(t);
    t = std::chrono::steady_clock::now();
    for (int i = 0; i < kN; ++i) gd::Str(s, str, 4096), Barrier();
    const double rs = ns(t);
    gd::Configure(false, 3);
    t = std::chrono::steady_clock::now();
    for (int i = 0; i < kN; ++i) gd::Read(s, reinterpret_cast<std::uint64_t>(src), dst, 8), Barrier();
    const double off = ns(t);
    const double sj = SetjmpLoop(src, dst, kN);
    gd::Configure(true, 3);
    std::printf("ns per guarded read: 8 bytes %.0f, 32 bytes %.0f, 24-char string %.0f; guard off (memcpy) %.1f; "
                "for comparison sigsetjmp(,0)+memcpy %.1f\n", r8, r32, rs, off, sj);
}

// ---- C5 / C6 ----
std::string g_root;
void Files(std::initializer_list<const char*> names) {
    for (const char* n : {"evr-off-crashlog", "evr-off-guard", "evr-test-crash", "evr-test-ok", "evr-guard-faults"})
        unlink((g_root + "/" + n).c_str());
    for (const char* n : names) close(open((g_root + "/" + n).c_str(), O_WRONLY | O_CREAT, 0644));
}
void ToFile() {  // the child's stderr (where log::Log writes off Android) into its log file
    int fd = open(g_path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
    dup2(fd, 2);
    close(fd);
}
void BodyStart() {
    ToFile();
    cr::StartSafety(g_root, g_path);
    struct sigaction now {};
    sigaction(SIGSEGV, nullptr, &now);
    const bool ours = (now.sa_flags & SA_SIGINFO) != 0;
    std::uint64_t good = 7, v = 0;
    static gd::Site s("start");
    const bool read = gd::Read(s, reinterpret_cast<std::uint64_t>(&good), &v, 8) && v == 7;
    _exit((cr::Installed() ? 1 : 0) | (ours ? 2 : 0) | (gd::On() ? 4 : 0) | (read ? 8 : 0));
}
void BodyTestCrash() {
    ToFile();
    cr::StartSafety(g_root, g_path);
    if (!cr::MaybeTestCrash(g_root, 0)) _exit(60);
    sleep(2);
    _exit(61);
}
void BodyTestCrashGate() {
    _exit(cr::MaybeTestCrash(g_root, 0) ? 62 : 0);
}

void TestsC5() {
    g_root = g_dir + "/root";
    mkdir(g_root.c_str(), 0755);
    Files({"evr-off-crashlog", "evr-off-guard"});
    Child c = Run("c5both", BodyStart);
    Report("C5_both_off_nothing_installed_no_line", c.Exited(8) && c.log.empty(), c.How() + " log: " + c.log);
    Files({"evr-off-crashlog"});
    c = Run("c5crashoff", BodyStart);
    Report("C5_crashlog_off_alone", c.Exited(4 | 8) && c.log == "[EVR] crash log off (evr-off-crashlog), guard on\n",
           c.How() + " log: " + c.log);
    Files({"evr-off-guard"});
    c = Run("c5guardoff", BodyStart);
    Report("C5_guard_off_alone", c.Exited(1 | 2 | 8) && c.log == "[EVR] crash log on, guard off (evr-off-guard)\n",
           c.How() + " log: " + c.log);
    Files({});
    c = Run("c6default", BodyStart);
    Report("C6_default_one_start_line", c.Exited(1 | 2 | 4 | 8) && c.log == "[EVR] crash log on, guard on\n",
           c.How() + " log: " + c.log);
    Files({"evr-test-crash"});
    c = Run("c5gate", BodyTestCrashGate);
    Report("C5_test_crash_needs_evr_test_ok", c.Exited(0), c.How());
    Files({"evr-test-crash", "evr-test-ok"});
    c = Run("c5testcrash", BodyTestCrash);
    Report("C5_test_crash_logs_guard_then_crash_line",
           Count(c.log, "guard: test-crash bad read at 0x10") == 1 && Count(c.log, "[EVR.CRASH] SIGSEGV") >= 1 &&
               Count(c.log, "test-crash: faulting now") == 1,
           c.How() + " log: " + c.log);
    Report("C2_test_crash_then_kills_process", c.Signaled(SIGSEGV), c.How());  // the chain: the game dies as without us
    Files({});
}

int main(int argc, char** argv) {
    g_dir = argc > 1 ? argv[1] : "/tmp/cs1-crash";
    mkdir(g_dir.c_str(), 0755);
    g_sh = static_cast<Shared*>(mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
    const std::string only = argc > 2 ? argv[2] : "";
    if (only.empty() || only == "C1") TestsC1();
    if (only.empty() || only == "C2") TestsC2();
    if (only.empty() || only == "C3") TestsC3();
    if (only.empty() || only == "C5") TestsC5();
    if (only.empty() || only == "bench") Bench();
    std::printf("crash_test: %d failed\n", g_fail);
    return g_fail ? 1 : 0;
}
