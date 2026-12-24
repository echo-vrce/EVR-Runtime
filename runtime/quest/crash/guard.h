// The fault guard for hook bodies that read game memory (the Quest counterpart of the PC's InstallFaultGuard, evr/seh.h).
//
// Mechanism: check-before-read. Every guarded read is ONE process_vm_readv on our own pid: the kernel copies the bytes
// or returns EFAULT, so a bad pointer from the game is a failed read, never a SIGSEGV. Why this and not sigsetjmp with
// a thread-local jump buffer honoured by the crash handler (crash.h):
//   * it needs no signal handler at all, so it keeps working when another module (the game, Ducky's runtime, ART's
//     libsigchain ordering) replaces or reorders our SIGSEGV handler later, and with evr-off-crashlog;
//   * nothing is unwound: a siglongjmp out of a fault inside a callee (strncmp under updates' g_mu, a feature holding a
//     std::mutex or a shared_lock) would leave that lock held for ever; a failed read here just returns false;
//   * it is what every feature already uses for its own reads (SafeRead in party, social, invite, cosmetics, ...), so
//     one rule holds in the whole runtime.
// Cost: one syscall per guarded read (MEASURED in the container by crash/tests/guard_test.cpp; the number is in
// README "Crash safety"). Hot hooks keep their cheap filters BEFORE any guarded read.
//
// What a guarded read promises: false = the bytes were not read (fail closed: the hook passes the call through to the
// original unchanged). A failed read is logged ONCE per fault as `guard: <label> bad read at 0x... (fault k/N)`; after N
// faults (file evr-guard-faults in the EVR folder, 1..1000, default 3) the site stops reading for the session and says
// so once; from then on every read of that site returns false without touching memory.
// With evr-off-guard (Configure(false, ..)) a guarded read is a plain memcpy that returns true: exactly the unguarded
// dereference the hook did before this lane (fd32378).
// Header-only (guard.cpp says why).
#pragma once

#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "log/log.h"

namespace evr::quest::guard {

struct Site {
    const char* label;
    std::atomic<int> faults{0};
    std::atomic<bool> stopped{false};
    explicit constexpr Site(const char* l) : label(l) {}
};

constexpr int kDefaultMaxFaults = 3;
using LogSink = void (*)(const char* line);

namespace detail {
inline std::atomic<bool> on{true};
inline std::atomic<int> max{kDefaultMaxFaults};
inline std::atomic<bool> broken{false};  // the kernel refused process_vm_readv on the probe: every read fails closed
inline std::atomic<LogSink> sink{nullptr};
inline std::atomic<pid_t> pid{0};

inline pid_t Pid() {
    pid_t p = pid.load(std::memory_order_relaxed);
    if (p == 0) pid.store(p = getpid());
    return p;
}
// One syscall: true when all n bytes were copied.
inline bool Copy(std::uint64_t addr, void* out, std::size_t n) {
    iovec l{out, n}, r{reinterpret_cast<void*>(addr), n};
    return process_vm_readv(Pid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}
inline void Emit(const char* line) {
    if (LogSink s = sink.load()) s(line);
    else log::Log("%s", line);
}
inline void Fault(Site& s, std::uint64_t addr) {
    const int k = s.faults.fetch_add(1) + 1;
    const int n = max.load(std::memory_order_relaxed);
    char b[200];
    if (k <= n) {
        std::snprintf(b, sizeof b, "guard: %s bad read at 0x%llx (fault %d/%d); the call passes through unchanged",
                      s.label, static_cast<unsigned long long>(addr), k, n);
        Emit(b);
    }
    if (k >= n && !s.stopped.exchange(true)) {
        std::snprintf(b, sizeof b, "guard: %s stops reading for this session (%d faults)", s.label, n);
        Emit(b);
    }
}
// The shared front of every guarded read: false when the site must not read at all.
inline bool MayRead(Site& s) {
    return !s.stopped.load(std::memory_order_relaxed) && !broken.load(std::memory_order_relaxed);
}
}  // namespace detail

// on = false: evr-off-guard. maxFaults outside 1..1000 means the default. Probes process_vm_readv once (a read of
// our own stack); if the kernel refuses it (seccomp, ENOSYS) every guarded read fails closed, said once.
inline void Configure(bool on, int maxFaults) {
    detail::on.store(on);
    detail::max.store(maxFaults >= 1 && maxFaults <= 1000 ? maxFaults : kDefaultMaxFaults);
    detail::pid.store(getpid());
    if (!on) return;
    volatile std::uint64_t here = 0x5a5a5a5a5a5a5a5aULL;
    std::uint64_t got = 0;
    if (!detail::Copy(reinterpret_cast<std::uint64_t>(&here), &got, sizeof got) || got != here) {
        detail::broken.store(true);
        char b[120];
        std::snprintf(b, sizeof b, "guard: process_vm_readv refused (errno %d): every guarded read fails closed", errno);
        detail::Emit(b);
    }
}
inline bool On() { return detail::on.load(std::memory_order_relaxed); }
inline int MaxFaults() { return detail::max.load(std::memory_order_relaxed); }

// Reads <root>/evr-guard-faults (a decimal number); kDefaultMaxFaults when absent or out of range.
inline int MaxFaultsFromFile(const char* root) {
    char path[512];
    std::snprintf(path, sizeof path, "%s/evr-guard-faults", root ? root : "");
    FILE* f = std::fopen(path, "r");
    if (!f) return kDefaultMaxFaults;
    char b[16] = {0};
    const size_t n = std::fread(b, 1, sizeof b - 1, f);
    std::fclose(f);
    b[n] = 0;
    char* end = nullptr;
    const long v = std::strtol(b, &end, 10);
    return (end != b && v >= 1 && v <= 1000) ? static_cast<int>(v) : kDefaultMaxFaults;
}

// n bytes at addr into out. False: nothing usable was read (null address, unreadable, or the site has stopped).
inline bool Read(Site& s, std::uint64_t addr, void* out, std::size_t n) {
    if (addr == 0) return false;
    if (!On()) return std::memcpy(out, reinterpret_cast<const void*>(addr), n), true;
    if (!detail::MayRead(s)) return false;
    if (detail::Copy(addr, out, n)) return true;
    detail::Fault(s, addr);
    return false;
}

// Prefers `want` bytes; if they are not all readable, reads `need` (need <= want). Returns the bytes read (want or
// need), 0 on failure (a counted fault). The tail beyond what was read is left as the caller set it.
inline std::size_t ReadPrefer(Site& s, std::uint64_t addr, void* out, std::size_t want, std::size_t need) {
    if (addr == 0) return 0;
    if (need > want) need = want;
    if (!On()) return std::memcpy(out, reinterpret_cast<const void*>(addr), need), need;
    if (!detail::MayRead(s)) return 0;
    if (detail::Copy(addr, out, want)) return want;
    if (need < want && detail::Copy(addr, out, need)) return need;
    detail::Fault(s, addr);
    return 0;
}

// The bytes [addr, addr+n) are readable now (check-before-read for code that then reads them itself).
inline bool Probe(Site& s, std::uint64_t addr, std::size_t n) {
    if (addr == 0) return false;
    if (!On()) return true;
    if (!detail::MayRead(s)) return false;
    unsigned char buf[256];
    for (std::size_t done = 0; done < n;) {  // one syscall per 256 bytes; hook bodies probe a few words
        const std::size_t k = n - done < sizeof buf ? n - done : sizeof buf;
        if (!detail::Copy(addr + done, buf, k)) return detail::Fault(s, addr + done), false;
        done += k;
    }
    return true;
}

// A NUL-terminated string at p, readable up to and including its NUL within max bytes. A string longer than max
// fails closed (counted like a fault).
inline bool Str(Site& s, const char* p, std::size_t max) {
    if (p == nullptr) return false;
    if (!On()) return true;
    if (!detail::MayRead(s)) return false;
    char buf[256];
    const std::uint64_t a = reinterpret_cast<std::uint64_t>(p);
    for (std::size_t got = 0; got < max;) {
        std::size_t k = 4096 - ((a + got) & 4095);  // never across a page: a short string near a page end still reads
        if (k > sizeof buf) k = sizeof buf;
        if (k > max - got) k = max - got;
        if (!detail::Copy(a + got, buf, k)) return detail::Fault(s, a + got), false;
        if (std::memchr(buf, 0, k)) return true;
        got += k;
    }
    detail::Fault(s, a);  // no NUL within max: fail closed
    return false;
}

// Not counted, not logged, ignores the switch: true when the bytes were copied (for optional extra words).
inline bool TryRead(std::uint64_t addr, void* out, std::size_t n) {
    return addr != 0 && !detail::broken.load() && detail::Copy(addr, out, n);
}

// Tests.
inline void ResetSiteForTest(Site& s) {
    s.faults.store(0);
    s.stopped.store(false);
}
inline void SetLogSinkForTest(LogSink sink) { detail::sink.store(sink); }  // nullptr: log::Log

}  // namespace evr::quest::guard
