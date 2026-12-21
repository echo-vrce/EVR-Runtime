// earlyquit_core.h: the PC's SetterHook / ExpressionHook / ApplyWarning bodies on plain pointers.
#include "features/earlyquit/earlyquit_core.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <cstring>

namespace evr::quest::earlyquit {
namespace {

std::int64_t Read64(const std::uint8_t* base, std::size_t at) {
    std::int64_t v;
    std::memcpy(&v, base + at, 8);
    return v;
}

}  // namespace

Before ReadBefore(const std::uint8_t* netGame) {
    Before b;
    b.held = Read64(netGame, field::kHeldStamp);
    std::memcpy(&b.quitsBefore, netGame + field::kEarlyQuits, 4);
    return b;
}

Outcome Decide(const Before& b, std::int64_t stamp, std::int64_t expiry, std::int32_t earlyQuits, std::int64_t now) {
    Outcome o;
    o.lockout = AfterUpdate(b.held, stamp, expiry, now);
    if (!o.lockout.take) return o;
    o.newQuit = NewEarlyQuit(b.held, b.quitsBefore, earlyQuits);
    o.noticeDue = NoticeDue(o.lockout.take, o.lockout.running, o.newQuit);
    return o;
}

bool ApplyOutcome(std::uint8_t* netGame, std::uint64_t* flags, const Outcome& o) {
    if (!o.lockout.take) return false;
    std::memcpy(netGame + field::kExpiry, &o.lockout.expiry, 8);
    if (flags != nullptr) {
        *flags = o.lockout.running ? (*flags | field::kRunningBit) : (*flags & ~field::kRunningBit);
        if (o.newQuit) *flags |= kWarningBit;
    }
    return true;
}

bool FixExpressionOutput(std::uint8_t* out) {
    const bool active = CountdownActive(Read64(out, field::kOutSeconds));
    out[field::kOutActive] = active ? 1 : 0;
    return active;
}

WarningStep StepWarning(std::uint64_t& flagsWord, bool& atlasReported) {
    const WarningStep s = NextWarningStep((flagsWord & kWarningBit) != 0, atlasReported);
    if (s == WarningStep::kClear) flagsWord &= ~kWarningBit;
    if (s == WarningStep::kAcknowledged) atlasReported = false;
    return s;
}

WordState ClassifyWord(std::uint32_t current, std::uint32_t stock, std::uint32_t ours) {
    if (current == ours) return WordState::kOurs;
    if (current == stock) return WordState::kStock;
    return WordState::kDiffers;
}

bool WriteCodeWord(void* at, std::uint32_t value, bool* viaProcMem) {
    const auto a = reinterpret_cast<std::uintptr_t>(at);
    if (a == 0 || (a & 3) != 0) return false;
    const long pageSize = sysconf(_SC_PAGESIZE);
    const std::uintptr_t page = a & ~static_cast<std::uintptr_t>(pageSize - 1);
    bool ok = false, proc = false;
    if (mprotect(reinterpret_cast<void*>(page), static_cast<std::size_t>(pageSize), PROT_READ | PROT_WRITE | PROT_EXEC) ==
        0) {
        reinterpret_cast<std::atomic<std::uint32_t>*>(at)->store(value);  // one aligned store: old or new, never half
        mprotect(reinterpret_cast<void*>(page), static_cast<std::size_t>(pageSize), PROT_READ | PROT_EXEC);
        ok = true;
    } else {
        const int fd = open("/proc/self/mem", O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            ok = pwrite(fd, &value, 4, static_cast<off_t>(a)) == 4;
            close(fd);
            proc = ok;
        }
    }
    if (ok) __builtin___clear_cache(reinterpret_cast<char*>(at), reinterpret_cast<char*>(at) + 4);
    if (viaProcMem != nullptr) *viaProcMem = proc;
    return ok;
}

}  // namespace evr::quest::earlyquit
