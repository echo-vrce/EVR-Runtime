// The resources mechanism (resources_core.h). A port of runtime/src/core/resources_pc.cpp: the registry and its
// matching are the PC's; the hook is a chain through Ducky's slot instead of an inline detour (FOUND-F2 sec. 4 (b));
// a larger buffer comes from the allocator the request itself carries (FOUND-F2 sec. 2 "Builder rule").
#include "features/resources/resources_core.h"

#include <dlfcn.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

#include "evr/resources.h"
#include "evr/symbol.h"
#include "crash/guard.h"
#include "features/resources/resources_pins.h"
#include "log/log.h"

namespace evr::quest::resources {
namespace {

using ull = unsigned long long;
using IoFn = void (*)(void*);
using AllocAlignedFn = void* (*)(void* self, uint64_t align, uint64_t size);
using FreeAlignedFn = void (*)(void* self, const void* ptr);
using MemIsInFn = bool (*)(void* self, const void* ptr, uint64_t size);
constexpr uint64_t kVMemIsInAllocator = 0x70;  // CElephantAllocator::MemIsInAllocator(const void*, u64) const
std::atomic<uint64_t> g_stockFreed{0}, g_stockKept{0};  // stock buffers after a larger-buffer serve

constexpr uint64_t kObserveFirst = 20;

std::atomic<LineSink> g_sink{nullptr};

void Line(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Line(const char* fmt, ...) {
    char b[768];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (LineSink s = g_sink.load(std::memory_order_acquire)) s(b);
    else log::Log("%s", b);
}

// Reads that cannot fault: process_vm_readv on our own process (as cosmetics_quest.cpp does).
bool SafeRead(uint64_t addr, void* out, size_t n) {
    if (addr == 0 || n == 0) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(addr), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}
template <typename T>
bool ReadT(uint64_t addr, T* v) {
    return SafeRead(addr, v, sizeof(T));
}

// "libx.so+0x5e10" for an address inside a loaded module, else "0x...".
std::string Where(uint64_t p) {
    char s[320];
    Dl_info i{};
    if (p > 1 && dladdr(reinterpret_cast<void*>(p), &i) && i.dli_fname && i.dli_fbase) {
        const char* b = std::strrchr(i.dli_fname, '/');
        std::snprintf(s, sizeof s, "%s+0x%llx", b ? b + 1 : i.dli_fname,
                      static_cast<ull>(p - reinterpret_cast<uint64_t>(i.dli_fbase)));
    } else {
        std::snprintf(s, sizeof s, "0x%llx", static_cast<ull>(p));
    }
    return s;
}
std::string Classify(uint64_t v) { return v == 0 ? "0" : v == 1 ? "1" : Where(v); }

// The mapping that holds `addr` is writable (/proc/self/maps), so the one store cannot fault.
bool Writable(uint64_t addr) {
    FILE* f = std::fopen("/proc/self/maps", "r");
    if (!f) return false;
    char line[512];
    bool w = false;
    while (std::fgets(line, sizeof line, f)) {
        ull lo = 0, hi = 0;
        char perms[8] = {};
        if (std::sscanf(line, "%llx-%llx %7s", &lo, &hi, perms) == 3 && addr >= lo && addr + 8 <= hi) {
            w = perms[1] == 'w';
            break;
        }
    }
    std::fclose(f);
    return w;
}

// ---- state ----
std::mutex g_installMutex;
uint64_t* g_slot = nullptr;  // under g_installMutex
bool g_installed = false;
uint64_t g_restore = 0, g_slotAtInstall = 0;
std::atomic<int> g_level{static_cast<int>(Level::kCheck)};
std::atomic<uint64_t> g_prev{0};  // the function the handler calls first; 0 or 1 = none
std::atomic<void* const*> g_ctx{nullptr};
std::atomic<uint64_t> g_calls{0}, g_served{0}, g_notServed{0}, g_obsLines{0};

// ---- the registry (resources_pc.cpp's) ----
struct Entry {
    uint64_t type, name;
    ResourceTransform fn;  // transform, or null for an override
    void* user;
    const void* data;  // override
    size_t size;
    bool pending;  // override not yet served; claimed with an atomic exchange under the shared lock
    std::string label;
    int index = -1;  // -1: the PC keys (type at res+0x28 or its Win10/Win10GPU seeds); 0/1: Quest key (name + index)
};
std::atomic<bool> g_forceAlloc{false};  // test switch: serve every replacement through the allocator path
constexpr int kWatchMax = 8;
uint64_t g_watch[kWatchMax] = {};
std::atomic<int> g_watchN{0};
std::atomic<uint32_t> g_watchSeen[kWatchMax][2];
std::shared_mutex g_mutex;
std::vector<Entry> g_entries;

// Copies `bytes` into a buffer the game owns and puts it in the request. Same size or smaller: in place. Larger: a
// new buffer from the request's own allocator (cb+0x28, AllocAligned with cb+0x30), accepted only when that
// allocator is the memory context's for this buffer index (the equality FOUND-F2 sec. 2 INFERRED).
bool Serve(uint8_t* req, uint32_t index, const void* bytes, uint64_t n, const char** why) {
    void*& data = *reinterpret_cast<void**>(req + kReqData);
    uint64_t& size = *reinterpret_cast<uint64_t*>(req + kReqSize);
    if (n <= size && !(n != 0 && g_forceAlloc.load(std::memory_order_relaxed))) {
        if (n != 0) std::memmove(data, bytes, n);
        size = n;
        return true;
    }
    void* a = *reinterpret_cast<void**>(req + kReqAlloc);
    const uint64_t align = *reinterpret_cast<uint64_t*>(req + kReqAlign);
    if (a == nullptr) return *why = "the request carries no allocator", false;
    if (align == 0 || (align & (align - 1)) != 0) return *why = "the request's alignment is not a power of two", false;
    if (index > 1) return *why = "buffer index above 1", false;
    uint64_t ctx = 0, want = 0;
    void* const* mc = g_ctx.load(std::memory_order_acquire);
    if (!mc || !ReadT(reinterpret_cast<uint64_t>(mc), &ctx) || ctx == 0 ||
        !ReadT(ctx + (index == 0 ? kCtxAlloc0 : kCtxAlloc1), &want))
        return *why = "the memory context is unreadable", false;
    if (reinterpret_cast<uint64_t>(a) != want)
        return *why = "the request's allocator is not the memory context's for this buffer", false;
    uint64_t vt = 0, fn = 0;
    if (!ReadT(reinterpret_cast<uint64_t>(a), &vt) || !ReadT(vt + kVAllocAligned, &fn) || fn == 0)
        return *why = "the allocator's vtable is unreadable", false;
    void* fresh = reinterpret_cast<AllocAlignedFn>(fn)(a, align, n);  // PLANT-SITE (tests replace this line)
    if (fresh == nullptr) return *why = "AllocAligned returned null", false;
    std::memcpy(fresh, bytes, n);
    void* const stock = data;
    const uint64_t stockSize = size;
    data = fresh;
    size = n;
    // The stock buffer goes back through the same allocator's FreeAligned (lane B8). The allocator is confirmed: the
    // memory context's, class CElephantAllocator (lane B7, MEASURED in the game); its vtable has AllocAligned +0x30,
    // FreeAligned +0x40, MemIsInAllocator(ptr, size) +0x70 (READ from libr15's relocations at 0x362e148/158/188).
    // Freed only when the allocator says the whole stock range is its own (MemIsInAllocator is a pure range check,
    // READ 0x11ca5e8): a buffer another patch put in the request is never handed to it. Otherwise it stays leaked.
    uint64_t fin = 0, ffree = 0;
    if (stock != nullptr && stock != fresh && ReadT(vt + kVMemIsInAllocator, &fin) && fin != 0 &&
        ReadT(vt + kVFreeAligned, &ffree) && ffree != 0 &&
        reinterpret_cast<MemIsInFn>(fin)(a, stock, stockSize)) {
        reinterpret_cast<FreeAlignedFn>(ffree)(a, stock);
        ++g_stockFreed;
    } else {
        ++g_stockKept;
    }
    return true;
}

void Apply(uint8_t* req) {
    const uint32_t status = __atomic_load_n(reinterpret_cast<uint32_t*>(req + kReqStatus), __ATOMIC_ACQUIRE);
    const uint64_t res = *reinterpret_cast<uint64_t*>(req + kReqResource);
    const uint32_t index = *reinterpret_cast<uint32_t*>(req + kReqIndex);
    uint64_t type = 0, name = 0;
    if (status != kStatusReadOk || res == 0 || !ReadT(res + kResType, &type) || !ReadT(res + kResName, &name)) return;
    // The registry keys of evr/resources.h, unchanged: the class symbol, or it seeded with the PC platform tags.
    const uint64_t t0 = type, t1 = evr::Symbol64("Win10", type), tGpu = evr::Symbol64("Win10GPU", type);
    std::shared_lock<std::shared_mutex> lock(g_mutex);
    void* const stock = *reinterpret_cast<void**>(req + kReqData);
    const uint64_t stockSize = *reinterpret_cast<uint64_t*>(req + kReqSize);
    const void* cur = stock;
    uint64_t curSize = stockSize;
    std::string served;
    const char* why = "";
    uint64_t questType = 0;  // the packaging type of the last Quest-keyed entry that matched (for one log line)
    for (Entry& e : g_entries) {
        if (e.name != name) continue;
        const bool match = e.index >= 0 ? static_cast<uint32_t>(e.index) == index
                                        : (index == 0 ? (e.type == t0 || e.type == t1) : (index == 1 && e.type == tGpu));
        if (!match) continue;
        if (e.index >= 0) questType = e.type;
        if (e.fn != nullptr) {  // transforms of one resource chain in registration order
            const void* out = nullptr;
            uint64_t outSize = 0;
            if (e.fn(cur, curSize, &out, &outSize, e.user) && out != nullptr) {
                cur = out;
                curSize = outSize;
                served += served.empty() ? e.label : ", " + e.label;
            }
        } else if (__atomic_exchange_n(&e.pending, false, __ATOMIC_ACQ_REL)) {
            const bool ok = Serve(req, index, e.data, e.size, &why);
            if (!ok) __atomic_store_n(&e.pending, true, __ATOMIC_RELEASE);
            ++(ok ? g_served : g_notServed);
            Line("res override %s %s idx=%u bytes %llu -> %zu%s%s", e.label.c_str(), ok ? "served" : "NOT served",
                 index, static_cast<ull>(stockSize), e.size, ok ? "" : ": ", ok ? "" : why);
            return;
        }
    }
    if (cur != stock) {
        const bool ok = Serve(req, index, cur, curSize, &why);
        ++(ok ? g_served : g_notServed);
        if (ok && questType != 0)
            Line("res replaced type=0x%016llx name=0x%016llx size=%llu idx=%u%s", static_cast<ull>(questType),
                 static_cast<ull>(name), static_cast<ull>(curSize), index,
                 *reinterpret_cast<void**>(req + kReqData) != stock ? " (new buffer from the request's allocator)"
                                                                     : " (in place)");
        if (ok && *reinterpret_cast<void**>(req + kReqData) != stock)
            Line("res stock buffer after the new one: freed %llu, kept %llu (FreeAligned when the allocator owns it)",
                 static_cast<ull>(g_stockFreed.load()), static_cast<ull>(g_stockKept.load()));
        Line("res [%s] %s idx=%u bytes %llu -> %llu%s%s", served.c_str(), ok ? "served" : "NOT served", index,
             static_cast<ull>(stockSize), static_cast<ull>(curSize), ok ? "" : ": ", ok ? "" : why);
    }
}

// FOUND-F2 sec. 6 observations 2, 3 and 4 (observation 1 is the install line). Pointers and hashes only.
void Observe(uint8_t* req, uint64_t n) {
    uint32_t status = 0, index = 0;
    uint64_t res = 0, data = 0, size = 0, alloc = 0, align = 0, type = 0, name = 0, vt = 0, ctx = 0, c10 = 0, c18 = 0;
    const uint64_t r = reinterpret_cast<uint64_t>(req);
    ReadT(r + kReqStatus, &status);
    ReadT(r + kReqResource, &res);
    ReadT(r + kReqIndex, &index);
    ReadT(r + kReqData, &data);
    ReadT(r + kReqSize, &size);
    ReadT(r + kReqAlloc, &alloc);
    ReadT(r + kReqAlign, &align);
    if (res) ReadT(res + kResType, &type), ReadT(res + kResName, &name);
    if (alloc) ReadT(alloc, &vt);
    void* const* mc = g_ctx.load(std::memory_order_acquire);
    if (mc && ReadT(reinterpret_cast<uint64_t>(mc), &ctx) && ctx) ReadT(ctx + kCtxAlloc0, &c10), ReadT(ctx + kCtxAlloc1, &c18);
    const long tid = static_cast<long>(syscall(SYS_gettid));
    const char* is = alloc == 0 ? "null" : alloc == c10 ? "ctx10" : alloc == c18 ? "ctx18" : "other";
    Line("res io #%llu status=%u idx=%u type=0x%016llx name=0x%016llx size=%llu data=0x%llx tid=%ld main=%d",
         static_cast<ull>(n), status, index, static_cast<ull>(type), static_cast<ull>(name), static_cast<ull>(size),
         static_cast<ull>(data), tid, tid == static_cast<long>(getpid()) ? 1 : 0);
    Line("res io #%llu alloc=0x%llx vt=%s align=0x%llx ctx10=0x%llx ctx18=0x%llx alloc_is=%s", static_cast<ull>(n),
         static_cast<ull>(alloc), Classify(vt).c_str(), static_cast<ull>(align), static_cast<ull>(c10),
         static_cast<ull>(c18), is);
    g_obsLines += 2;
}

// A watched resource (SetWatch): its size, and for a descriptor (buffer 0, >= 248 bytes) the 14 u32 fields at 192..247
// (width, height, mips, format and the like: numbers only). Read before Apply, so these are the STOCK bytes.
void Watch(uint8_t* req) {
    uint32_t status = 0, index = 0;
    uint64_t res = 0, name = 0, data = 0, size = 0;
    const uint64_t r = reinterpret_cast<uint64_t>(req);
    if (!ReadT(r + kReqStatus, &status) || status != kStatusReadOk || !ReadT(r + kReqResource, &res) || res == 0 ||
        !ReadT(r + kReqIndex, &index) || index > 1 || !ReadT(res + kResName, &name))
        return;
    const int nw = g_watchN.load(std::memory_order_acquire);
    for (int i = 0; i < nw; ++i) {
        if (g_watch[i] != name) continue;
        const uint32_t k = g_watchSeen[i][index].fetch_add(1) + 1;
        if (k > 6) return;
        ReadT(r + kReqData, &data);
        ReadT(r + kReqSize, &size);
        uint64_t type = 0;
        ReadT(res + kResType, &type);
        char f[200] = "";
        uint32_t u[14] = {};
        if (index == 0 && size >= 248 && SafeRead(data + 192, u, sizeof u)) {
            int o = 0;
            for (int j = 0; j < 14 && o < static_cast<int>(sizeof f) - 12; ++j)
                o += std::snprintf(f + o, sizeof f - o, "%s%u", j ? " " : " desc[192..247]=", u[j]);
        }
        const long tid = static_cast<long>(syscall(SYS_gettid));
        Line("res watch name=0x%016llx #%u idx=%u type=0x%016llx size=%llu tid=%ld%s", static_cast<ull>(name), k, index,
             static_cast<ull>(type), static_cast<ull>(size), tid, f);
        return;
    }
}

// The stub's own resolve (FOUND-F2 sec. 1 item 2), done once by us when the slot still holds 0.
uint64_t Resolve(const Target& t) {
    void* h = dlopen(t.patch_path, RTLD_NOW);
    std::string e1;
    if (!h) {
        const char* e = dlerror();  // read once: a second dlerror() returns null
        e1 = e ? e : "?";
    }
    if (!h) h = dlopen(t.patch_soname, RTLD_NOW);
    if (!h) {
        const char* e2 = dlerror();
        Line("res resolve: dlopen %s failed and dlopen %s failed (%s): no previous function, restore value 1 (as the "
             "stub would store)",
             t.patch_path, t.patch_soname, e2 ? e2 : e1.c_str());
        return 1;
    }
    dlerror();
    void* f = dlsym(h, t.patch_symbol);
    if (!f) {
        const char* e = dlerror();
        Line("res resolve: dlsym %s failed (%s): no previous function, restore value 1", t.patch_symbol, e ? e : "?");
        return 1;
    }
    Line("res resolve: %s loaded the stub's way at %s", t.patch_symbol, Where(reinterpret_cast<uint64_t>(f)).c_str());
    return reinterpret_cast<uint64_t>(f);
}

bool Refuse(std::string* why, const std::string& w) {
    Line("res install refused: %s; nothing written", w.c_str());
    if (why) *why = w;
    return false;
}

}  // namespace

bool Install(const Target& t, Level level, std::string* why) {
    std::lock_guard<std::mutex> lk(g_installMutex);
    char b[160];
    if (g_installed) return Refuse(why, "already installed");
    if (!t.want_md5 || t.libr15_md5 != t.want_md5)
        return Refuse(why, "libr15 md5 " + t.libr15_md5 + " is not the known build");
    uint32_t w[4] = {};
    if (!t.stub || !SafeRead(reinterpret_cast<uint64_t>(t.stub), w, sizeof w)) return Refuse(why, "stub unreadable");
    for (int i = 0; i < 4; ++i) {
        if (w[i] != t.stub_want[i]) {
            std::snprintf(b, sizeof b, "stub word %d = 0x%08x, want 0x%08x", i, w[i], t.stub_want[i]);
            return Refuse(why, b);
        }
    }
    uint32_t c = 0;
    if (!t.callback || !ReadT(reinterpret_cast<uint64_t>(t.callback), &c)) return Refuse(why, "callback unreadable");
    if (c != t.callback_want) {
        std::snprintf(b, sizeof b, "callback first word = 0x%08x, want 0x%08x", c, t.callback_want);
        return Refuse(why, b);
    }
    const uint64_t s = reinterpret_cast<uint64_t>(t.slot);
    uint64_t v = 0, ctx = 0;
    if (s == 0 || (s & 7) != 0) return Refuse(why, "slot address missing or not 8-aligned");
    if (!ReadT(s, &v)) return Refuse(why, "slot unreadable");
    if (!Writable(s)) return Refuse(why, "slot is not in a writable mapping");
    if (v == reinterpret_cast<uint64_t>(&Handler)) return Refuse(why, "slot already holds this handler");
    if (!t.memory_context || !ReadT(reinterpret_cast<uint64_t>(t.memory_context), &ctx))
        return Refuse(why, "memory context unreadable");
    if (!t.patch_path || !t.patch_soname || !t.patch_symbol) return Refuse(why, "the stub's resolve names are missing");

    g_slotAtInstall = v;
    Line("res checks ok: md5, stub words %08x %08x %08x %08x, callback word %08x, slot writable", w[0], w[1], w[2], w[3], c);
    Line("res slot at install = %s", Classify(v).c_str());  // FOUND-F2 sec. 6 observation 1
    g_ctx.store(t.memory_context, std::memory_order_release);
    if (level == Level::kCheck) {
        g_level.store(static_cast<int>(Level::kCheck));
        Line("res level 0: slot not touched (no evr-observe-resources, no evr-on-resources)");
        return true;
    }
    const uint64_t mine = reinterpret_cast<uint64_t>(&Handler);
    for (int k = 0; k < 4; ++k) {
        const uint64_t prev = v == 0 ? Resolve(t) : v;  // 0: resolve as the stub would; 1: none; else keep it
        g_prev.store(prev, std::memory_order_release);
        g_level.store(static_cast<int>(level), std::memory_order_release);
        uint64_t expect = v;
        if (__atomic_compare_exchange_n(t.slot, &expect, mine, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            g_slot = t.slot;
            g_restore = prev;
            g_installed = true;
            Line("res chained at level %d: previous = %s (called first), restore = %s", static_cast<int>(level),
                 Classify(prev).c_str(), Classify(prev).c_str());
            return true;
        }
        v = expect;  // the stub resolved at the same moment: take its value and try again
        if (v == mine) break;
    }
    g_prev.store(0);
    g_level.store(static_cast<int>(Level::kCheck));
    return Refuse(why, "the slot kept changing under the compare-and-swap");
}

bool Remove(std::string* why) {
    std::lock_guard<std::mutex> lk(g_installMutex);
    if (!g_installed) {
        if (why) *why = "not installed";
        Line("res remove: not installed");
        return false;
    }
    uint64_t expect = reinterpret_cast<uint64_t>(&Handler);
    if (!__atomic_compare_exchange_n(g_slot, &expect, g_restore, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        if (why) *why = "the slot no longer holds this handler";
        Line("res remove refused: slot holds %s, not this handler; left alone", Classify(expect).c_str());
        return false;
    }
    g_installed = false;
    g_level.store(static_cast<int>(Level::kCheck));  // g_prev is kept: a call already in the handler still chains
    Line("res removed: slot = %s", Classify(g_restore).c_str());
    return true;
}

bool Installed() {
    std::lock_guard<std::mutex> lk(g_installMutex);
    return g_installed;
}
Level CurrentLevel() { return static_cast<Level>(g_level.load()); }

void Handler(void* request) {
    const uint64_t p = g_prev.load(std::memory_order_acquire);
    if (p > 1) reinterpret_cast<IoFn>(p)(request);  // Ducky's assetpatch first (in place), as the stub ran it
    if (request == nullptr) return;
    uint8_t* req = static_cast<uint8_t*>(request);
    const uint64_t n = ++g_calls;
    if (n <= kObserveFirst) Observe(req, n);
    if (g_watchN.load(std::memory_order_acquire) > 0) Watch(req);
    if (g_level.load(std::memory_order_acquire) != static_cast<int>(Level::kServe)) return;
    // Guard (lane CS1, crash/guard.h): Apply and Serve read and write the request's header (+0x00..+0x38) directly;
    // an unreadable header leaves the request as the stock callback left it.
    static guard::Site s_site("AsyncResourceIOCallback");
    if (guard::Probe(s_site, reinterpret_cast<uint64_t>(req), kReqAlign + 8)) Apply(req);
}

bool RegisterQuestTransform(uint64_t packaging_type, uint64_t name, uint32_t index, evr::ResourceTransform fn,
                            void* user, const char* label) {
    if (fn == nullptr || index > 1) return false;
    std::unique_lock<std::shared_mutex> lock(g_mutex);
    Entry e{packaging_type, name, fn, user, nullptr, 0, false, label ? label : "?"};
    e.index = static_cast<int>(index);
    g_entries.push_back(e);
    return true;
}

void SetForceAllocator(bool on) { g_forceAlloc.store(on); }

void SetWatch(const uint64_t* names, int n) {
    if (n > kWatchMax) n = kWatchMax;
    g_watchN.store(0, std::memory_order_release);
    for (int i = 0; i < n; ++i) {
        g_watch[i] = names[i];
        g_watchSeen[i][0] = 0;
        g_watchSeen[i][1] = 0;
    }
    g_watchN.store(n, std::memory_order_release);
}

int UnregisterResource(uint64_t type, uint64_t name) {
    std::unique_lock<std::shared_mutex> lock(g_mutex);
    int n = 0;
    for (size_t i = g_entries.size(); i-- > 0;) {
        if (g_entries[i].type == type && g_entries[i].name == name) {
            g_entries.erase(g_entries.begin() + static_cast<std::ptrdiff_t>(i));
            ++n;
        }
    }
    return n;
}

Stats GetStats() {
    Stats s;
    s.calls = g_calls.load();
    s.served = g_served.load();
    s.not_served = g_notServed.load();
    s.observed_lines = g_obsLines.load();
    s.stock_freed = g_stockFreed.load();
    s.stock_kept = g_stockKept.load();
    std::lock_guard<std::mutex> lk(g_installMutex);
    s.slot_at_install = g_slotAtInstall;
    s.previous = g_prev.load();
    s.restore = g_restore;
    return s;
}

void SetLineSinkForTest(LineSink sink) { g_sink.store(sink, std::memory_order_release); }

void ResetForTest() {
    {
        std::lock_guard<std::mutex> lk(g_installMutex);
        g_installed = false;
        g_slot = nullptr;
        g_restore = g_slotAtInstall = 0;
    }
    std::unique_lock<std::shared_mutex> lock(g_mutex);
    g_entries.clear();
    g_prev.store(0);
    g_ctx.store(nullptr);
    g_level.store(static_cast<int>(Level::kCheck));
    g_calls = g_served = g_notServed = g_obsLines = 0;
    g_stockFreed = g_stockKept = 0;
    g_forceAlloc = false;
    g_watchN = 0;
}

}  // namespace evr::quest::resources

// ---- the PC API (runtime/include/evr/resources.h), same names and meaning ----
namespace evr {

bool RegisterResourceTransform(std::uint64_t type, std::uint64_t name, ResourceTransform fn, void* user,
                               const char* label) {
    std::unique_lock<std::shared_mutex> lock(quest::resources::g_mutex);
    quest::resources::g_entries.push_back({type, name, fn, user, nullptr, 0, false, label ? label : "?"});
    return true;
}

bool RegisterResourceOverride(std::uint64_t type, std::uint64_t name, const void* data, std::size_t size,
                              const char* label) {
    std::unique_lock<std::shared_mutex> lock(quest::resources::g_mutex);
    for (auto& e : quest::resources::g_entries) {
        if (e.type == type && e.name == name && e.fn == nullptr) {
            e.data = data;
            e.size = size;
            e.pending = true;
            return true;
        }
    }
    quest::resources::g_entries.push_back({type, name, nullptr, nullptr, data, size, true, label ? label : "?"});
    return true;
}

// On Quest the chain needs libr15, so evr::quest::resources::Install (resources_quest.h) does the work when game.cpp
// has checked libr15; this reports whether the slot is chained now.
bool InstallResourceHook() { return quest::resources::Installed(); }

}  // namespace evr
