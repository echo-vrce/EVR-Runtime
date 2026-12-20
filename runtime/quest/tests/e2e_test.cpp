// End-to-end hook test: hooks the assembly functions in e2e_funcs.S (each begins with one PC-relative kind), calls
// them before, during and after the hook, and calls the trampoline directly, in five modes. Plain executable; runs
// on AArch64 Linux and Android (it touches nothing but its own code).
#include <array>
#include <atomic>
#include <utility>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "hook/hook.h"

extern "C" {
int64_t evr_call(void* fn, int64_t x, uint64_t nzcv);
void f_plain(), f_b(), f_bl(), f_bcond(), f_cbz(), f_tbnz(), f_adr(), f_adrp(), f_ldr_w(), f_ldr_x(), f_ldrsw(),
    f_ldr_d(), f_ldr_q(), f_prfm(), f_bti(), f_pac(), f_x17(), f_short(), f_internal(), f_bc();
}

using namespace evr::quest;

namespace {

constexpr uint64_t kZ = 1ull << 30;

struct Call {
    int64_t x;
    uint64_t nzcv;
    int64_t want;
};
struct Fn {
    const char* name;
    void (*fn)();
    std::vector<Call> calls;
    bool far_refused;     // the 16-byte patch must refuse it
    bool always_refused;  // every mode must refuse it
};

const std::vector<Fn> kFns = {
    {"plain", f_plain, {{5, 0, 6}}, false, false},
    {"b", f_b, {{5, 0, 7}}, false, false},
    {"bl", f_bl, {{5, 0, 18}}, false, false},
    {"b.cond", f_bcond, {{5, kZ, 26}, {5, 0, 25}}, false, false},
    {"cbz", f_cbz, {{0, 0, 77}, {5, 0, 35}}, false, false},
    {"tbnz", f_tbnz, {{5, 0, 45}, {-3, 0, 3}}, false, false},
    {"adr", f_adr, {{5, 0, 55}}, false, false},
    {"adrp", f_adrp, {{5, 0, 65}}, false, false},
    {"ldr w lit", f_ldr_w, {{5, 0, 75}}, false, false},
    {"ldr x lit", f_ldr_x, {{5, 0, 85}}, false, false},
    {"ldrsw lit", f_ldrsw, {{5, 0, 0}}, false, false},
    {"ldr d lit", f_ldr_d, {{5, 0, 90}}, false, false},
    {"ldr q lit", f_ldr_q, {{5, 0, 104}}, false, false},
    {"prfm lit", f_prfm, {{5, 0, 93}}, false, false},
    {"bti c", f_bti, {{5, 0, 10}}, false, false},
    {"paciasp", f_pac, {{5, 0, 12}}, false, false},
    {"uses x17", f_x17, {{5, 0, 8}}, true, false},
    {"short", f_short, {{5, 0, 14}}, true, false},
    {"internal branch", f_internal, {{0, 0, 1}, {5, 0, 6}}, true, false},
    {"bc.cond", f_bc, {}, true, true},
};

std::atomic<void*> g_orig[32];
std::atomic<int> g_runs[32];
uint64_t g_nzcv = 0;
int g_pass = 0, g_fail = 0;

template <int I>
int64_t Det(int64_t x) {
    g_runs[I]++;
    return evr_call(g_orig[I].load(), x, g_nzcv) + 1000;
}
using DetFn = int64_t (*)(int64_t);
template <int... I>
constexpr std::array<DetFn, sizeof...(I)> MakeDets(std::integer_sequence<int, I...>) {
    return {&Det<I>...};
}
const auto kDets = MakeDets(std::make_integer_sequence<int, 20>{});

void Check(bool ok, const std::string& what) {
    if (ok) ++g_pass;
    else {
        ++g_fail;
        std::printf("FAIL %s\n", what.c_str());
    }
}

void RunMode(const char* mode, const hook::Options& opt, bool far, bool only_landing_pads) {
    hook::SetOptions(opt);
    int installed = 0, refused = 0;
    for (size_t i = 0; i < kFns.size(); ++i) {
        const Fn& f = kFns[i];
        if (only_landing_pads && f.fn != f_bti && f.fn != f_pac && f.fn != f_plain) continue;
        void* target = reinterpret_cast<void*>(f.fn);
        const std::string tag = std::string(mode) + " " + f.name;
        unsigned char before[20];
        std::memcpy(before, target, sizeof before);
        for (const Call& c : f.calls) Check(evr_call(target, c.x, c.nzcv) == c.want, tag + " before");
        void* orig = nullptr;
        const hook::Result r = hook::Install(target, reinterpret_cast<void*>(kDets[i]), &orig);
        const bool expect_refuse = f.always_refused || (far && f.far_refused);
        if (expect_refuse) {
            Check(!r.ok && std::memcmp(before, target, sizeof before) == 0, tag + " refused, bytes untouched");
            std::printf("  %-6s refused %-16s %s\n", mode, f.name, r.reason.c_str());
            ++refused;
            continue;
        }
        Check(r.ok, tag + " install: " + r.reason);
        if (!r.ok) continue;
        ++installed;
        g_orig[i] = orig;
        hook::Info info;
        Check(hook::GetInfo(target, &info) && info.near == !far && info.patch_bytes == (far ? 16u : 4u),
              tag + " patch form");
        if (opt.far_hint) {
            const uint64_t d = info.trampoline > info.patch_at ? info.trampoline - info.patch_at
                                                              : info.patch_at - info.trampoline;
            Check(d > (4ull << 30), tag + " trampoline more than 4 GiB away");
        }
        if (opt.force_proc_mem) Check(info.used_proc_mem, tag + " used /proc/self/mem");
        if (opt.force_bti_layout && (f.fn == f_bti || f.fn == f_pac)) {
            const uint32_t w0 = *reinterpret_cast<const uint32_t*>(target);
            Check(info.patch_at == reinterpret_cast<uint64_t>(target) + 4 && w0 == 0xD50324DFu - (f.fn == f_bti ? 0x80u : 0u),
                  tag + " landing pad kept at the entry");
        }
        const int runs0 = g_runs[i];
        for (const Call& c : f.calls) {
            g_nzcv = c.nzcv;
            Check(evr_call(target, c.x, c.nzcv) == c.want + 1000, tag + " hooked (detour + original)");
            Check(evr_call(orig, c.x, c.nzcv) == c.want, tag + " trampoline alone");
        }
        Check(g_runs[i] - runs0 == static_cast<int>(f.calls.size()), tag + " detour ran once per call");
        const hook::Result rr = hook::Remove(target);
        Check(rr.ok && std::memcmp(before, target, sizeof before) == 0, tag + " remove restores bytes " + rr.reason);
        for (const Call& c : f.calls) Check(evr_call(target, c.x, c.nzcv) == c.want, tag + " after");
    }
    std::printf("mode %-10s installed %d refused %d\n", mode, installed, refused);
}

// Near patch only (one word): a second thread keeps calling f_plain while the hook goes on and off.
void ConcurrentToggle(int rounds) {
    hook::SetOptions(hook::Options{});
    std::atomic<bool> stop{false};
    std::atomic<long> calls{0}, bad{0};
    std::thread t([&] {
        while (!stop) {
            const int64_t v = evr_call(reinterpret_cast<void*>(f_plain), 5, 0);
            if (v != 6 && v != 1006) bad++;
            calls++;
        }
    });
    int ok = 0;
    for (int k = 0; k < rounds; ++k) {
        void* orig = nullptr;
        if (!hook::Install(reinterpret_cast<void*>(f_plain), reinterpret_cast<void*>(kDets[0]), &orig).ok) break;
        g_orig[0] = orig;
        std::this_thread::yield();
        if (!hook::Remove(reinterpret_cast<void*>(f_plain)).ok) break;
        ++ok;
    }
    stop = true;
    t.join();
    Check(ok == rounds && bad == 0, "concurrent toggle");
    std::printf("concurrent: %d install/remove rounds, %ld calls on the other thread, %ld bad results\n", ok,
                calls.load(), bad.load());
}

}  // namespace

int main() {
    hook::Options near, far, mem, bti_near, bti_far;
    far.allow_near = false;
    far.far_hint = true;
    mem.allow_near = false;
    mem.force_proc_mem = true;
    bti_near.force_bti_layout = true;
    bti_far = far;
    bti_far.force_bti_layout = true;
    RunMode("near", near, false, false);
    RunMode("far", far, true, false);
    RunMode("procmem", mem, true, false);
    RunMode("bti-near", bti_near, false, true);
    RunMode("bti-far", bti_far, true, true);
    ConcurrentToggle(2000);
    std::printf("e2e_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
