// Where one thread's own CPU time goes: a timer that only counts while that thread runs interrupts it every few
// milliseconds, and the handler notes the place in the code and the return addresses on its stack.
// runtime/tools/quest_samples.py turns the file into functions and callers.
//
// The handler reads two registers and the thread's own stack and writes one slot of a ring: no lock, no allocation, no call.
// The timer stands still while the thread sleeps, so a wait is not cut short by it.
#pragma once

#include <pthread.h>
#include <signal.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

#ifndef sigev_notify_thread_id
#define sigev_notify_thread_id _sigev_un._tid
#endif

namespace evr::quest::profiler {

class Sampler {
public:
    static constexpr std::uint32_t kRing = 1024, kWords = 96;  // a second at 200 a second, five times over
    static constexpr std::uint64_t kLook = 6 * 1024;           // bytes of stack looked at
    struct Sample {                                            // little endian in the file, `count` words of `found`
        std::uint32_t magic = 0x31535645;                      // "EVS1"
        std::uint32_t ms = 0;                                  // since the profiler's start
        std::uint32_t count = 0, stack = 0;                    // stack: 1 = the stack was the thread's own
        std::uint64_t pc = 0, lr = 0;
        std::uint64_t found[kWords] = {};  // code addresses on the stack: (offset from sp / 8) << 48 | address
    };
    static constexpr std::size_t kHead = offsetof(Sample, found);

    /// On the thread to watch, once a process. `lo`..`hi`: the code whose return addresses are kept.
    static bool Start(std::uint64_t lo, std::uint64_t hi, std::uint64_t startNs, long everyNs = 5000000) {
#if defined(__aarch64__)
        Sampler& s = Self();
        if (s.ring_ != nullptr) return false;
        struct sigaction was {};
        if (sigaction(SIGPROF, nullptr, &was) != 0 || (was.sa_flags & SA_SIGINFO) || was.sa_handler != SIG_DFL) return false;
        pthread_attr_t at;
        void* base = nullptr;
        std::size_t size = 0;
        if (pthread_getattr_np(pthread_self(), &at) != 0) return false;
        pthread_attr_getstack(&at, &base, &size);
        pthread_attr_destroy(&at);
        s.lo_ = lo, s.hi_ = hi, s.start_ = startNs;
        s.bottom_ = reinterpret_cast<std::uint64_t>(base), s.top_ = s.bottom_ + size;
        s.ring_.reset(new Sample[kRing]);
        struct sigaction h {};
        h.sa_sigaction = &Handle;
        h.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
        sigemptyset(&h.sa_mask);
        sigevent ev{};
        ev.sigev_notify = SIGEV_THREAD_ID, ev.sigev_signo = SIGPROF, ev.sigev_notify_thread_id = gettid();
        timer_t t{};
        itimerspec every{};
        every.it_interval.tv_nsec = every.it_value.tv_nsec = everyNs;
        if (sigaction(SIGPROF, &h, nullptr) != 0) return false;
        if (timer_create(CLOCK_THREAD_CPUTIME_ID, &ev, &t) != 0) return false;  // the handler stays: a late signal must not kill
        return timer_settime(t, 0, &every, nullptr) == 0;
#else
        (void)lo, (void)hi, (void)startNs, (void)everyNs;
        return false;
#endif
    }

    /// What came in since the last call, ready to be written. One other thread.
    static std::string Take() {
        Sampler& s = Self();
        std::string out;
        const std::uint32_t h = s.head_.load(std::memory_order_acquire);
        std::uint32_t t = s.tail_.load(std::memory_order_relaxed);
        for (; t != h; ++t) {
            const Sample& x = s.ring_[t % kRing];
            out.append(reinterpret_cast<const char*>(&x), kHead + x.count * sizeof x.found[0]);
        }
        s.tail_.store(t, std::memory_order_release);
        return out;
    }

private:
    static Sampler& Self() {
        static Sampler s;
        return s;
    }
#if defined(__aarch64__)
    static void Handle(int, siginfo_t* si, void* context) {
        const int kept = errno;
        Sampler& s = Self();  // made long before: one load here
        const std::uint32_t h = s.head_.load(std::memory_order_relaxed);
        if (si != nullptr && si->si_code == SI_TIMER && h - s.tail_.load(std::memory_order_acquire) < kRing) {
            const mcontext_t& m = static_cast<const ucontext_t*>(context)->uc_mcontext;
            timespec now{};
            clock_gettime(CLOCK_MONOTONIC, &now);
            Sample& x = s.ring_[h % kRing];
            x.ms = static_cast<std::uint32_t>((static_cast<std::uint64_t>(now.tv_sec) * 1000000000ull +
                                               static_cast<std::uint64_t>(now.tv_nsec) - s.start_) / 1000000);
            x.pc = m.pc, x.lr = m.regs[30], x.count = 0;
            const std::uint64_t sp = m.sp;
            x.stack = sp >= s.bottom_ && sp < s.top_ && sp % 8 == 0;  // the engine's fibres have stacks of their own
            const std::uint64_t end = x.stack ? (s.top_ - sp > kLook ? sp + kLook : s.top_) : sp;
            for (std::uint64_t p = sp; p + 8 <= end && x.count < kWords; p += 8) {
                std::uint64_t v;
                std::memcpy(&v, reinterpret_cast<const void*>(p), 8);
                if (v >= s.lo_ && v < s.hi_) x.found[x.count++] = (p - sp) / 8 << 48 | (v & 0xffffffffffffull);
            }
            s.head_.store(h + 1, std::memory_order_release);
        }
        errno = kept;
    }
#endif

    std::unique_ptr<Sample[]> ring_;
    std::atomic<std::uint32_t> head_{0}, tail_{0};
    std::uint64_t lo_ = 0, hi_ = 0, start_ = 0, bottom_ = 0, top_ = 0;
};

}  // namespace evr::quest::profiler
