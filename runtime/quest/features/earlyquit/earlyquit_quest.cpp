// The early-quit lockout on Quest: install, the four detours, the frame step. Logic: earlyquit_core.cpp.
#include "features/earlyquit/earlyquit_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <ctime>

#include "features/earlyquit/earlyquit_core.h"
#include "features/earlyquit/earlyquit_pins.h"
#include "evr/actors.h"
#include "evr/events.h"
#include "features/actors/actors_quest.h"
#include "features/scripts/script_patches.h"
#include "crash/guard.h"
#include "hook/hook.h"
#include "log/log.h"
#include "game/switches.h"

namespace evr::quest::earlyquit {
namespace {

using ull = unsigned long long;
namespace P = evr::quest::earlyquit::pins;


struct Ret {
    uint64_t x0, x1;
};
using Fn = Ret (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
#define EVR_EQ_ARGS uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7
#define EVR_EQ_PASS a0, a1, a2, a3, a4, a5, a6, a7

void* volatile g_orig[P::kPinCount] = {};
std::atomic<uint64_t> g_calls[P::kPinCount];
std::atomic<bool> g_stageB{false};
std::atomic<void*> g_netGame{nullptr};
std::atomic<bool> g_atlasReported{false};
std::atomic<int> g_lastActive{-1};
using DispatchFn = void (*)(void*, uint64_t);
std::atomic<DispatchFn> g_dispatch{nullptr};

// The tablet notice and the FIND MATCH bar (lockout_rules.h); only with evr-on-scriptpatches.
std::atomic<bool> g_noticePending{false}, g_lockoutSeen{false}, g_barRestoring{false};
std::atomic<uint64_t> g_barOnAt{0}, g_barSpace{0};

uint64_t NowMs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<uint64_t>(t.tv_sec) * 1000 + static_cast<uint64_t>(t.tv_nsec) / 1000000;
}

void OnButton(uint64_t, uint64_t event) {
    const auto* w = reinterpret_cast<const uint64_t*>(event);
    if (!IsNoticeButton(w[evr::event_layout::kSymbolOffset / 8], w[evr::event_layout::kComponentOffset / 8]) ||
        !g_noticePending.exchange(false))
        return;
    scriptpatches::SetNoticePending(false);  // before the game runs the button's own step home
    log::Log("earlyquit notice dismissed");
}

void OnBarActor(uint64_t space, uint64_t actor, bool on) {
    if (actor != kBarActor || g_barRestoring.load()) return;
    if (on) return g_barOnAt.store(NowMs());
    if (BarBounced(g_lockoutSeen.load(), g_barOnAt.exchange(0), NowMs())) g_barSpace.store(space);
}

void RedrawBar() {
    const uint64_t space = g_barSpace.exchange(0);
    if (space == 0 || !actors::SpaceLoaded(space)) return;
    g_barRestoring = true;
    int on = 0;
    for (const uint64_t a : kBarActors) on += evr::SetActorEnabled(space, a, true) ? 1 : 0;
    g_barRestoring = false;
    log::Log("earlyquit: the find-match bar went off right after it came on: %d of 3 actors back on", on);
}

inline Ret Orig(int id, EVR_EQ_ARGS) {
    void* f;
    while ((f = g_orig[id]) == nullptr) {
    }
    return reinterpret_cast<Fn>(f)(EVR_EQ_PASS);
}

bool SafeRead(uint64_t address, void* out, size_t n) {
    if (address == 0) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(address), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

uint64_t* FlagsOf(void* netGame) {
    uint64_t p = 0, probe = 0;
    if (!SafeRead(reinterpret_cast<uint64_t>(netGame) + field::kFlagsPtr, &p, 8)) return nullptr;
    return SafeRead(p, &probe, 8) ? reinterpret_cast<uint64_t*>(p) : nullptr;
}

// What the PC's setter hook does, after the game took (or dropped) an update.
void AfterStock(uint8_t* netGame, const Before& before, const Update& u, const char* from) {
    static std::atomic<uint64_t> s_updates{0};
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    const Outcome o = Decide(before, u.stamp, u.expiry, u.earlyQuits, now);
    g_netGame.store(netGame);
    const bool b = g_stageB.load();
    const uint64_t n = ++s_updates;
    if (n <= 64)
        log::Log("earlyquit %s #%llu stamp=%lld held=%lld expiry=%lld now=%lld level=%u early_quits=%d taken=%d "
                 "lockout_s=%lld new_quit=%d stage=%s",
                 from, static_cast<ull>(n), static_cast<long long>(u.stamp), static_cast<long long>(before.held),
                 static_cast<long long>(u.expiry), static_cast<long long>(now), static_cast<unsigned>(u.penaltyLevel),
                 u.earlyQuits, o.lockout.take ? 1 : 0,
                 static_cast<long long>(o.lockout.running ? o.lockout.expiry - now : 0), o.newQuit ? 1 : 0, b ? "B" : "A");
    if (!b || !o.lockout.take) return;
    uint64_t* flags = FlagsOf(netGame);
    ApplyOutcome(netGame, flags, o);
    if (o.noticeDue && scriptpatches::On() && !g_noticePending.exchange(true)) {
        scriptpatches::SetNoticePending(true);
        log::Log("earlyquit notice pending (%s)", o.lockout.running ? "lockout" : "early quit");
    }
    if (o.newQuit && flags != nullptr) {
        g_atlasReported.store(true);
        log::Log("earlyquit warning from Atlas (%d -> %d)", before.quitsBefore, u.earlyQuits);
    }
    // The game raised the event before the expiry was in place: raise it again.
    if (DispatchFn d = g_dispatch.load()) d(netGame, P::kPenaltyEvent);
}

// The fields ReadBefore needs, readable.
bool Readable(guard::Site& site, uint64_t netGame) {
    return netGame != 0 &&
           guard::Probe(site, netGame + field::kHeldStamp, field::kEarlyQuits + 4 - field::kHeldStamp);
}

// EarlyQuitUpdateCB(this, msg): msg+8 -> the update.
Ret DUpdate(EVR_EQ_ARGS) {
    ++g_calls[P::kUpdate];
    static guard::Site s_site("EarlyQuitUpdateCB");
    uint64_t payload = 0;
    uint8_t bytes[kUpdateBytes];
    Update u;
    // Read before the game's code: the message is not ours to keep.
    const bool ok = Readable(s_site, a0) && SafeRead(a1 + 8, &payload, 8) && SafeRead(payload, bytes, sizeof bytes) &&
                    ReadUpdate(bytes, sizeof bytes, u);
    if (!ok) return Orig(P::kUpdate, EVR_EQ_PASS);
    auto* netGame = reinterpret_cast<uint8_t*>(a0);
    const Before before = ReadBefore(netGame);
    const Ret r = Orig(P::kUpdate, EVR_EQ_PASS);
    AfterStock(netGame, before, u, "update");
    return r;
}

// LoadEarlyQuitPenalty(this): the counters come from the profile, so they are read back from the game's fields.
Ret DLoad(EVR_EQ_ARGS) {
    ++g_calls[P::kLoad];
    static guard::Site s_site("LoadEarlyQuitPenalty");
    if (!Readable(s_site, a0)) return Orig(P::kLoad, EVR_EQ_PASS);
    auto* netGame = reinterpret_cast<uint8_t*>(a0);
    const Before before = ReadBefore(netGame);
    const Ret r = Orig(P::kLoad, EVR_EQ_PASS);
    const Before after = ReadBefore(netGame);
    g_netGame.store(netGame);
    if (after.held == before.held) return r;  // the profile has nothing newer: the game kept its state, so do we
    Update u;
    u.stamp = after.held;
    u.expiry = -1;
    u.earlyQuits = after.quitsBefore;
    AfterStock(netGame, before, u, "profile");
    return r;
}

// operator()(this, SOutput& out, SScriptThread&).
Ret DExpression(EVR_EQ_ARGS) {
    ++g_calls[P::kExpression];
    const Ret r = Orig(P::kExpression, EVR_EQ_PASS);
    auto* out = reinterpret_cast<uint8_t*>(a1);
    if (out == nullptr) return r;
    // Guard (lane CS1): out+kOutActive (written in stage B) .. out+kOutSeconds+8 (read); unreadable = stock result.
    static guard::Site s_site("EarlyQuitExpression");
    if (!guard::Probe(s_site, a1 + field::kOutActive, field::kOutSeconds + 8 - field::kOutActive)) return r;
    int64_t secs = 0;
    std::memcpy(&secs, out + field::kOutSeconds, 8);
    const bool active = g_stageB.load() ? FixExpressionOutput(out) : CountdownActive(secs);
    if (active) g_lockoutSeen = true;
    if (g_lastActive.exchange(active ? 1 : 0) != (active ? 1 : 0))
        log::Log("earlyquit countdown %s (%lld s left)%s", active ? "on" : "off", static_cast<long long>(secs),
                 g_stageB.load() ? "" : " [stage A: the stock output stays false]");
    return r;
}

// EarlyQuitFeatureFlagsCB(this, msg): msg+8 -> payload, its first byte = the flags sent.
Ret DFlagsCallback(EVR_EQ_ARGS) {
    const uint64_t n = ++g_calls[P::kFlagsCallback];
    uint64_t payload = 0;
    uint8_t sent = 0, kept = 0;
    const bool haveSent = SafeRead(a1 + 8, &payload, 8) && SafeRead(payload, &sent, 1);
    const Ret r = Orig(P::kFlagsCallback, EVR_EQ_PASS);
    const bool haveKept = SafeRead(a0 + field::kFlagsByte, &kept, 1);
    if (n <= 16)
        log::Log("earlyquit flags #%llu sent=%s0x%02x kept=%s0x%02x", static_cast<ull>(n), haveSent ? "" : "?", sent,
                 haveKept ? "" : "?", kept);
    return r;
}

constexpr Fn kDetours[P::kPinCount] = {DUpdate, DLoad, DExpression, DFlagsCallback};

bool Hook(int id, void* target) {
    const hook::Result r = hook::Install(target, reinterpret_cast<void*>(kDetours[id]), const_cast<void**>(&g_orig[id]));
    if (!r.ok) log::Log("earlyquit hook %s refused: %s", P::kPins[id].label, r.reason.c_str());
    return r.ok;
}

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

void PatchMask(uint32_t* word, InstallResult& out) {
    uint32_t cur = 0;
    if (word == nullptr || !SafeRead(reinterpret_cast<uint64_t>(word), &cur, 4)) {
        log::Log("earlyquit flags mask: word unreadable, left stock");
        return;
    }
    switch (ClassifyWord(cur, P::kFlagsMaskStock, P::kFlagsMaskOurs)) {
        case WordState::kOurs:
            out.flagsPatched = true;
            log::Log("earlyquit flags mask already 0xff");
            return;
        case WordState::kDiffers:
            log::Log("earlyquit flags mask: word 0x%08x is neither stock nor ours, left alone", cur);
            return;
        case WordState::kStock:
            break;
    }
    bool proc = false;
    out.flagsPatched = WriteCodeWord(word, P::kFlagsMaskOurs, &proc);
    log::Log("earlyquit flags mask %s (0x%08x -> 0x%08x%s)", out.flagsPatched ? "patched" : "NOT patched", cur,
             P::kFlagsMaskOurs, proc ? ", via /proc/self/mem" : "");
}

}  // namespace

InstallResult InstallAt(const Targets& t, bool stageB) {
    InstallResult out;
    void* targets[P::kPinCount] = {t.update, t.load, t.expression, t.flagsCallback};
    for (int i = 0; i < P::kPinCount; ++i)
        if (targets[i] != nullptr && Hook(i, targets[i])) ++out.observers;
    uint64_t ev = 0;
    if (t.dispatch != nullptr && t.eventWord != nullptr && SafeRead(reinterpret_cast<uint64_t>(t.eventWord), &ev, 8) &&
        ev == P::kPenaltyEvent) {
        g_dispatch.store(reinterpret_cast<DispatchFn>(t.dispatch));
        out.redispatch = true;
    } else {
        log::Log("earlyquit penalty event will not be re-raised (dispatcher or event word differ)");
    }
    out.stageB = stageB;
    g_stageB.store(stageB);
    if (stageB) PatchMask(t.maskWord, out);
    if (stageB && scriptpatches::On()) {
        evr::OnComponentEvent(&OnButton);
        evr::OnActorEnabled(&OnBarActor);
    }
    log::Log("earlyquit installed observers=%d/%d stage=%s flags_mask=%d redispatch=%d", out.observers,
             static_cast<int>(P::kPinCount), stageB ? "B" : "A", out.flagsPatched ? 1 : 0, out.redispatch ? 1 : 0);
    return out;
}

InstallResult Install(void* libr15, uint64_t bias, const std::string& root) {
    Targets t;
    void** slots[P::kPinCount] = {&t.update, &t.load, &t.expression, &t.flagsCallback};
    for (int i = 0; i < P::kPinCount; ++i) {
        const auto& pin = P::kPins[i];
        void* p = libr15 ? dlsym(libr15, pin.mangled) : nullptr;
        const uint64_t want = bias + pin.vaddr;
        uint32_t w = 0;
        if (!p || reinterpret_cast<uint64_t>(p) != want) {
            log::Log("earlyquit pin %s %s (want libr15+0x%llx): not used", pin.label, p ? "at another address" : "NOT FOUND",
                     static_cast<ull>(pin.vaddr));
        } else if (!SafeRead(want, &w, 4) || w != pin.first) {
            log::Log("earlyquit pin %s first word 0x%08x, want 0x%08x: not used", pin.label, w, pin.first);
        } else if (FileExists(root + "/evr-nohook-" + pin.label)) {
            log::Log("earlyquit hook %s skipped (evr-nohook-%s present)", pin.label, pin.label);
        } else {
            *slots[i] = p;
        }
    }
    void* d = libr15 ? dlsym(libr15, P::kDispatchMangled) : nullptr;
    if (d && reinterpret_cast<uint64_t>(d) == bias + P::kDispatchVaddr) t.dispatch = d;
    t.eventWord = reinterpret_cast<const uint64_t*>(bias + P::kPenaltyEventVaddr);
    if (t.flagsCallback) t.maskWord = reinterpret_cast<uint32_t*>(bias + P::kPins[P::kFlagsCallback].vaddr + P::kFlagsMaskAt);
    void* ws = libr15 ? dlsym(libr15, P::kWarningShownMangled) : nullptr;
    uint32_t wsw = 0;
    const bool wsOk = ws && reinterpret_cast<uint64_t>(ws) == bias + P::kWarningShownVaddr &&
                      SafeRead(bias + P::kWarningShownVaddr, &wsw, 4) && wsw == P::kWarningShownFirst;
    log::Log("earlyquit check SetEarlyQuitWarningShown %s", wsOk ? "ok" : "DIFFERS");
    const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "earlyquit");  // default B (game/switches.h)
    const bool stageB = sw.stageB;
    log::Log("earlyquit stage %s%s", evr::quest::switches::StageText("earlyquit", sw).c_str(), stageB ? "" : ": observers only");
    return InstallAt(t, stageB);
}

void OnFrame() {
    if (!g_stageB.load()) return;
    RedrawBar();
    scriptpatches::SetQuitReported(g_atlasReported.load());
    void* netGame = g_netGame.load();
    if (netGame == nullptr) return;
    uint64_t* flags = FlagsOf(netGame);
    if (flags == nullptr) return;
    uint64_t word = *flags;
    bool reported = g_atlasReported.load();
    const WarningStep s = StepWarning(word, reported);
    if (s == WarningStep::kClear) {
        *flags &= ~kWarningBit;
        log::Log("earlyquit warning set by the client without an early quit from Atlas: cleared");
    } else if (s == WarningStep::kAcknowledged) {
        g_atlasReported.store(false);
        log::Log("earlyquit warning acknowledged");
    }
}

void* NetGame() { return g_netGame.load(); }

void SetStageBForTest(bool on) { g_stageB.store(on); }

}  // namespace evr::quest::earlyquit
