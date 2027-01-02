// Inline hook engine: see hook.h for the patch layout, the X17 rule, BTI/PAC and the concurrency guarantee.
#include "hook/hook.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

#include "hook/arm64_reloc.h"

namespace evr::quest::hook {
namespace {

using namespace evr::quest::arm64;

struct Mapping {
    uint64_t start, end;
    int prot;
};

struct Entry {
    uint64_t target = 0;
    Info info;
    std::vector<uint32_t> saved;  // original words at patch_at
    bool first_replaced = false;  // target's first word was swapped for BTI jc
    bool guarded = false;         // target page is BTI-guarded (PROT_BTI kept through every write)
    uint32_t saved_first = 0;
};

std::mutex g_mu;
std::map<uint64_t, Entry> g_hooks;
Options g_opt;

constexpr int64_t kBRange = (128ll << 20) - (64 << 10);  // a margin under +-128 MiB
constexpr int kProtBti = 0x10;                            // PROT_BTI, arm64 Linux uapi (asm/mman.h)

std::vector<Mapping> ReadMaps() {
    std::vector<Mapping> v;
    FILE* f = std::fopen("/proc/self/maps", "r");
    if (!f) return v;
    char line[640];
    while (std::fgets(line, sizeof line, f)) {
        unsigned long long s = 0, e = 0;
        char perms[8] = {0};
        if (std::sscanf(line, "%llx-%llx %7s", &s, &e, perms) != 3) continue;
        const int p = (perms[0] == 'r' ? PROT_READ : 0) | (perms[1] == 'w' ? PROT_WRITE : 0) |
                      (perms[2] == 'x' ? PROT_EXEC : 0);
        v.push_back({s, e, p});
    }
    std::fclose(f);
    return v;
}

const Mapping* Find(const std::vector<Mapping>& maps, uint64_t a) {
    for (const Mapping& m : maps)
        if (a >= m.start && a < m.end) return &m;
    return nullptr;
}

// smaps VmFlags "bt" = the mapping is BTI-guarded (arm64, Linux 5.8+).
bool BtiGuarded(uint64_t a) {
    FILE* f = std::fopen("/proc/self/smaps", "r");
    if (!f) return false;
    char line[640];
    bool in = false, guarded = false;
    while (std::fgets(line, sizeof line, f)) {
        unsigned long long s = 0, e = 0;
        char c = 0;
        if (std::sscanf(line, "%llx-%llx %c", &s, &e, &c) == 3 && std::strchr(line, '-') < std::strchr(line, ' ')) {
            in = a >= s && a < e;
            continue;
        }
        if (in && std::strncmp(line, "VmFlags:", 8) == 0) {
            guarded = std::strstr(line, " bt") != nullptr;
            break;
        }
    }
    std::fclose(f);
    return guarded;
}

uint64_t Dist(uint64_t a, uint64_t b) { return a > b ? a - b : b - a; }

void* MapAt(uint64_t hint, size_t ps) {
    void* p = mmap(reinterpret_cast<void*>(hint), ps, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? nullptr : p;
}

// One fresh page per hook: a page is never written again once it is executable, so no thread can ever run code
// on a page that is being changed.
uint64_t AllocPage(uint64_t near_to, size_t ps) {
    if (g_opt.allow_near) {
        std::vector<Mapping> maps = ReadMaps();
        std::sort(maps.begin(), maps.end(), [](const Mapping& x, const Mapping& y) { return x.start < y.start; });
        std::vector<uint64_t> cands;
        uint64_t prev_end = ps * 16;
        for (size_t k = 0; k <= maps.size(); ++k) {
            const uint64_t gs = prev_end, ge = k < maps.size() ? maps[k].start : (1ull << 39);
            if (ge > gs && ge - gs >= ps) {
                uint64_t c = std::min(std::max(near_to & ~(ps - 1), gs), ge - ps);
                if (Dist(c, near_to) < static_cast<uint64_t>(kBRange)) cands.push_back(c);
            }
            if (k < maps.size()) prev_end = std::max(prev_end, maps[k].end);
        }
        std::sort(cands.begin(), cands.end(), [&](uint64_t x, uint64_t y) { return Dist(x, near_to) < Dist(y, near_to); });
        for (size_t k = 0; k < cands.size() && k < 32; ++k) {
            void* p = MapAt(cands[k], ps);
            if (!p) continue;
            if (Dist(reinterpret_cast<uint64_t>(p), near_to) < static_cast<uint64_t>(kBRange))
                return reinterpret_cast<uint64_t>(p);
            munmap(p, ps);
        }
    }
    if (!g_opt.allow_near && g_opt.far_hint) {
        for (uint64_t k = 1; k <= 8; ++k) {
            const uint64_t h = (near_to & ~(ps - 1)) + k * (8ull << 30);
            void* p = MapAt(h, ps);
            if (!p) continue;
            if (Dist(reinterpret_cast<uint64_t>(p), near_to) > (4ull << 30) + ps) return reinterpret_cast<uint64_t>(p);
            munmap(p, ps);
        }
        return 0;
    }
    void* p = MapAt(0, ps);
    return reinterpret_cast<uint64_t>(p);
}

// Writes words[1..n-1] and then words[0] at `addr`, each as one aligned 32-bit store, then flushes the I-cache.
// `guarded`: the target page is BTI-guarded; PROT_BTI is kept through the change (a plain mprotect would drop it and
// silently turn the guard off for the whole page).
bool Poke(uint64_t addr, const std::vector<uint32_t>& words, bool guarded, bool* used_mem, std::string* why) {
    const int bti = guarded ? kProtBti : 0;
    const size_t ps = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    const uint64_t end = addr + 4 * words.size();
    const uint64_t lo = addr & ~(ps - 1), hi = (end + ps - 1) & ~(ps - 1);
    std::vector<size_t> order;
    for (size_t k = 1; k < words.size(); ++k) order.push_back(k);
    order.push_back(0);
    bool mem = g_opt.force_proc_mem;
    std::vector<Mapping> maps = ReadMaps();
    if (!mem) {
        // Keep EXEC while writing: other threads may be running other code on the same page.
        if (mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_READ | PROT_WRITE | PROT_EXEC | bti) != 0) mem = true;
    }
    if (!mem) {
        for (size_t k : order) __atomic_store_n(reinterpret_cast<uint32_t*>(addr + 4 * k), words[k], __ATOMIC_RELEASE);
        for (const Mapping& m : maps) {  // restore each overlapping mapping's own protection
            const uint64_t s = std::max(m.start, lo), e = std::min(m.end, hi);
            if (s < e) mprotect(reinterpret_cast<void*>(s), e - s, m.prot | ((m.prot & PROT_EXEC) ? bti : 0));
        }
    } else {
        const int fd = open("/proc/self/mem", O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            if (why) *why = "mprotect refused and /proc/self/mem cannot be opened";
            return false;
        }
        for (size_t k : order) {
            if (pwrite(fd, &words[k], 4, static_cast<off_t>(addr + 4 * k)) != 4) {
                close(fd);
                if (why) *why = "write through /proc/self/mem failed";
                return false;
            }
        }
        close(fd);
    }
    if (used_mem) *used_mem = mem;
    __builtin___clear_cache(reinterpret_cast<char*>(addr), reinterpret_cast<char*>(end));
    return true;
}

bool IsBti(uint32_t w) { return (w & 0xFFFFFF3Fu) == 0xD503241Fu; }

// Unconditional exits that mean the function may end inside the far patch: BR*/RET*/ERET, or B far away.
bool EndsFlow(uint32_t w, uint64_t pc) {
    if ((w & 0xFE000000u) == 0xD6000000u && ((w >> 21) & 0xFu) != 1) return true;
    if (Classify(w) == Kind::B) {
        const uint64_t t = TargetOf(w, pc);
        return !(t > pc && t <= pc + 256);
    }
    return false;
}

Result Fail(const std::string& s) { return Result{false, s}; }

}  // namespace

void SetOptions(const Options& o) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_opt = o;
}

Result Install(void* target_p, void* detour_p, void** original) {
    std::lock_guard<std::mutex> lk(g_mu);
    const uint64_t target = reinterpret_cast<uint64_t>(target_p), detour = reinterpret_cast<uint64_t>(detour_p);
    if (!target || !detour || !original) return Fail("null argument");
    if (target & 3) return Fail("target is not 4-byte aligned");
    if (g_hooks.count(target)) return Fail("target is already hooked");
    const size_t ps = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    const std::vector<Mapping> maps = ReadMaps();
    const Mapping* m = Find(maps, target);
    if (!m || !(m->prot & PROT_EXEC)) return Fail("target is not in an executable mapping");

    Entry e;
    e.target = target;
    uint64_t at = target;
    uint32_t pac = 0;
    const uint32_t w0 = *reinterpret_cast<const uint32_t*>(target);
    e.guarded = BtiGuarded(target);
    if (g_opt.force_bti_layout || e.guarded) {
        if (IsBti(w0)) {
            at = target + 4;
        } else if (w0 == kPaciasp || w0 == kPacibsp) {
            at = target + 4;
            pac = w0;
            e.first_replaced = true;
            e.saved_first = w0;
        }
    }
    const uint64_t page = AllocPage(at, ps);
    if (!page) return Fail("cannot allocate a trampoline page");
    const bool near = g_opt.allow_near && EncodeB(at, page) != 0;
    const size_t n = near ? 1 : 4;
    if (at + 4 * n > m->end) return Fail("the patch would run past the end of the target's mapping");
    std::vector<uint32_t> insns(n);
    std::memcpy(insns.data(), reinterpret_cast<const void*>(at), 4 * n);
    for (size_t k = 0; k + 1 < n; ++k)
        if (EndsFlow(insns[k], at + 4 * k))
            return Fail("function may be shorter than the 16-byte patch (instruction " + std::to_string(k) +
                        " leaves it)");
    // A later branch back into the overwritten range would land inside the patch.
    for (uint64_t pc = at + 4 * n; pc < at + 4 * n + 256 && pc + 4 <= m->end; pc += 4) {
        const uint32_t w = *reinterpret_cast<const uint32_t*>(pc);
        const Kind k = Classify(w);
        if (k == Kind::B || k == Kind::BCond || k == Kind::CB || k == Kind::TB) {
            const uint64_t t = TargetOf(w, pc);
            if (t > at && t < at + 4 * n) return Fail("a branch at +" + std::to_string(pc - target) +
                                                      " targets the overwritten range");
        }
    }
    Code code(page);
    EmitAbsJump(code, detour);  // thunk for the near patch
    const uint64_t tramp = code.pc();
    if (pac) code.Put(pac);
    std::string why;
    if (!RelocateBlock(insns.data(), n, at, code, &why)) return Fail("cannot relocate: " + why);
    if (code.words.size() * 4 > ps) return Fail("trampoline larger than a page");
    std::memcpy(reinterpret_cast<void*>(page), code.words.data(), code.words.size() * 4);
    if (mprotect(reinterpret_cast<void*>(page), ps, PROT_READ | PROT_EXEC) != 0)
        return Fail("cannot make the trampoline page executable");
    __builtin___clear_cache(reinterpret_cast<char*>(page), reinterpret_cast<char*>(page + ps));

    Code patch(at);
    if (near) patch.Put(EncodeB(at, page));
    else EmitAbsJump(patch, detour);
    e.saved = insns;
    // Publish the trampoline BEFORE the patch goes live: another thread may enter the target (and so the detour)
    // the moment the first patch word lands, and the detour calls *original (found by lane B3 for game functions
    // that run on other threads, e.g. a per-frame update).
    *original = reinterpret_cast<void*>(tramp);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (!Poke(at, patch.words, e.guarded, &e.info.used_proc_mem, &why)) {
        *original = nullptr;
        return Fail(why);
    }
    if (e.first_replaced && !Poke(target, {kBtiJc}, e.guarded, nullptr, &why)) {
        Poke(at, e.saved, e.guarded, nullptr, nullptr);
        *original = nullptr;
        return Fail(why);
    }
    e.info.near = near;
    e.info.patch_at = at;
    e.info.patch_bytes = 4 * n;
    e.info.trampoline = tramp;
    g_hooks[target] = e;
    return Result{true, ""};
}

Result Remove(void* target_p) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_hooks.find(reinterpret_cast<uint64_t>(target_p));
    if (it == g_hooks.end()) return Fail("target is not hooked");
    const Entry& e = it->second;
    std::string why;
    if (e.first_replaced && !Poke(e.target, {e.saved_first}, e.guarded, nullptr, &why)) return Fail(why);
    if (!Poke(e.info.patch_at, e.saved, e.guarded, nullptr, &why)) return Fail(why);
    g_hooks.erase(it);  // the trampoline page stays mapped on purpose (hook.h)
    return Result{true, ""};
}

Result Replace(void* at_p, const std::vector<uint32_t>& code) {
    std::lock_guard<std::mutex> lk(g_mu);
    const uint64_t at = reinterpret_cast<uint64_t>(at_p);
    const size_t ps = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    if (code.empty() || code.size() * 4 + 4 > ps) return Fail("no code, or more than a page");
    const uint64_t page = AllocPage(at, ps);
    if (!page) return Fail("cannot allocate a page");
    const uint64_t end = page + 4 * code.size();
    const uint32_t there = EncodeB(at, page), back = EncodeB(end, at + 4);
    if (there == 0 || back == 0) return Fail("no page near enough");
    std::memcpy(reinterpret_cast<void*>(page), code.data(), 4 * code.size());
    std::memcpy(reinterpret_cast<void*>(end), &back, 4);
    if (mprotect(reinterpret_cast<void*>(page), ps, PROT_READ | PROT_EXEC) != 0) return Fail("cannot make the page executable");
    __builtin___clear_cache(reinterpret_cast<char*>(page), reinterpret_cast<char*>(page + ps));
    std::string why;
    if (!Poke(at, {there}, BtiGuarded(at), nullptr, &why)) return Fail(why);
    return Result{true, ""};
}

bool GetInfo(void* target, Info* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_hooks.find(reinterpret_cast<uint64_t>(target));
    if (it == g_hooks.end()) return false;
    if (out) *out = it->second.info;
    return true;
}

}  // namespace evr::quest::hook
