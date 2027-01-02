// Waits for the next frame's turn on a second thread while the game still works on this one. Pure logic, no game. README.md.
//
// The OpenXR rules kept here: xrWaitFrame for frame N+1 only after xrBeginFrame of frame N, never two at once, and each wait is
// followed by one begin, so a wait made ahead is always the next one the game gets.
#pragma once

#include <sys/resource.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace evr::quest::framewait {

struct FrameState {  // XrFrameState
    std::int32_t type = 44;
    void* next = nullptr;
    std::int64_t displayTime = 0;
    std::int64_t period = 0;
    std::uint32_t shouldRender = 0;
};
using WaitFn = std::int32_t (*)(std::uint64_t session, const void* info, FrameState* state);

/// Is the game too slow for the display's rhythm? Two slow frames turn it on; about a second without any turns it off.
class Need {
public:
    /// `work`: from one turn's start to the game's next wait. Both in ns.
    void Frame(std::int64_t work, std::int64_t period) {
        if (period <= 0 || work <= 0 || work > 100000000) return;  // a level loads
        heat_ = work * 100 > period * 85 ? (heat_ > 82 ? 90 : heat_ + 8) : heat_ > 0 ? heat_ - 1 : 0;
        on_ = heat_ >= 16 || (on_ && heat_ > 0);
    }
    bool On() const { return on_; }

private:
    int heat_ = 0;
    bool on_ = false;
};

struct Counts {
    std::uint64_t frames = 0, ahead = 0, ready = 0;  // all; waited for ahead; of those already over when the game came
};

class Ahead {
public:
    explicit Ahead(WaitFn wait) : wait_(wait) {}

    /// In place of xrWaitFrame.
    std::int32_t Wait(std::uint64_t session, const void* info, FrameState* state) {
        const std::int64_t came = Now();
        if (turn_ != 0) need_.Frame(came - turn_, period_);
        ++counts_.frames;
        FrameState got;
        std::int32_t result = 0;
        if (Take(session, &got, &result)) {
            if (result >= 0) {
                state->displayTime = got.displayTime, state->period = got.period, state->shouldRender = got.shouldRender;
                return Started(*state), result;
            }
            off_.store(true);  // the runtime does not like it: as before, from now on
        }
        result = wait_(session, info, state);
        if (result >= 0) Started(*state);
        else turn_ = 0;
        return result;
    }

    /// After an xrBeginFrame that worked. `allowed`: not in a place that stays as it is.
    void Begun(std::uint64_t session, bool allowed) {
        if (!allowed || !plain_ || !need_.On() || off_.load(std::memory_order_relaxed)) return;
        std::unique_lock<std::mutex> hold(lock_);
        if (phase_ != kNone) return;
        if (!thread_) thread_ = true, std::thread([this] { Run(); }).detach();
        session_ = session, phase_ = kAsked;
        hold.unlock();
        ask_.notify_one();
    }

    /// Before the session ends or goes: a wait still under way must be over. False: it did not end within a second.
    bool Drop() {
        std::unique_lock<std::mutex> hold(lock_);
        turn_ = 0;
        if (phase_ == kNone) return true;
        const bool over = done_.wait_for(hold, std::chrono::seconds(1), [this] { return phase_ != kAsked; });
        if (over) phase_ = kNone;
        else off_.store(true);
        return over;
    }

    bool Off() const { return off_.load(std::memory_order_relaxed); }
    const Counts& Seen() const { return counts_; }  // the game thread's

private:
    enum Phase { kNone, kAsked, kDone };

    static std::int64_t Now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    void Started(const FrameState& s) { turn_ = Now(), period_ = s.period, plain_ = s.next == nullptr; }

    bool Take(std::uint64_t session, FrameState* got, std::int32_t* result) {
        std::unique_lock<std::mutex> hold(lock_);
        if (phase_ == kNone) return false;
        const bool ready = phase_ == kDone;
        done_.wait(hold, [this] { return phase_ != kAsked; });
        if (phase_ == kNone) return false;  // CGS::FlushGPU waits too: another thread was first and has it
        phase_ = kNone;
        done_.notify_all();
        ++counts_.ahead, counts_.ready += ready;
        *got = state_, *result = session_ == session ? result_ : -1;
        return true;
    }

    void Run() {
        setpriority(PRIO_PROCESS, 0, -8);  // it only sleeps; the game should hear of its turn at once
        std::unique_lock<std::mutex> hold(lock_);
        for (;;) {
            ask_.wait(hold, [this] { return phase_ == kAsked; });
            const std::uint64_t session = session_;
            hold.unlock();
            FrameState s;
            const std::int32_t r = wait_(session, nullptr, &s);
            hold.lock();
            state_ = s, result_ = r, phase_ = kDone;
            done_.notify_all();
        }
    }

    const WaitFn wait_;
    // The game thread's.
    Need need_;
    Counts counts_;
    std::int64_t turn_ = 0, period_ = 0;
    bool plain_ = false;  // nothing chained to the game's XrFrameState: all of it can be handed over
    // Both threads', under lock_.
    std::mutex lock_;
    std::condition_variable ask_, done_;
    Phase phase_ = kNone;
    std::uint64_t session_ = 0;
    FrameState state_;
    std::int32_t result_ = 0;
    bool thread_ = false;
    std::atomic<bool> off_{false};
};

}  // namespace evr::quest::framewait
