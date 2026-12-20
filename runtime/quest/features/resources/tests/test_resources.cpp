// The resources feature against the libr15 stand-in (standin_r15.S/.cpp) and the assetpatch stand-in, on arm64.
// Every case runs in its own forked child (a fresh slot, fresh state; an allocator abort fails that case only).
// Exit 0 only when every case passes. Usage: test_resources <folder holding libassetpatch.so>
#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "evr/packages.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "features/resources/packages_quest.h"
#include "features/resources/resources_core.h"
#include "features/resources/resources_quest.h"

namespace res = evr::quest::resources;

extern "C" {
struct Addrs {
    void* callback;
    void* stub;
    uint64_t* slot;
    void* const* memory_context;
};
void standin_addrs(Addrs* a);
void standin_set_paths(const char* path, const char* soname);
void standin_set_allocators(void* a0, void* a1);
int standin_resolve_calls();
int standin_boot_lines();
int standin_stock_calls();
const char* standin_order();
void standin_free_resource(uint8_t* res, uint32_t index);
}

namespace {

std::string g_dir;  // folder of the stand-in libassetpatch.so
Addrs A;
std::string g_fail;  // first failed expectation of the running case

#define EXPECT(c)                                                                                  \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            if (g_fail.empty()) g_fail = std::string("line ") + std::to_string(__LINE__) + ": " #c; \
            return false;                                                                          \
        }                                                                                          \
    } while (0)

// ---- encoders (checked against F2's real words in case 0) ----
uint32_t EncodeB(uint64_t from, uint64_t to) {
    return 0x14000000u | (static_cast<uint32_t>((static_cast<int64_t>(to - from)) >> 2) & 0x3ffffffu);
}
uint32_t EncodeAdrp(uint64_t pc, uint64_t target, uint32_t rd) {
    const int64_t pages = static_cast<int64_t>(target >> 12) - static_cast<int64_t>(pc >> 12);
    const uint32_t imm = static_cast<uint32_t>(pages) & 0x1fffff;
    return 0x90000000u | ((imm & 3) << 29) | ((imm >> 2) << 5) | rd;
}
uint32_t EncodeAddImm(uint32_t rd, uint32_t rn, uint32_t imm12) { return 0x91000000u | (imm12 << 10) | (rn << 5) | rd; }

// ---- the allocator stand-in: Itanium layout D1 +0, D0 +8, Alloc +0x10, ReAlloc +0x18, Calloc +0x20,
// ReCalloc +0x28, AllocAligned +0x30, Free +0x38, FreeAligned +0x40 (FOUND-F2 sec. 2) ----
struct TestAlloc {
    std::mutex m;
    std::set<const void*> handed;
    uint64_t lastAlign = 0, lastSize = 0;
    int allocs = 0, frees = 0;
    virtual ~TestAlloc() {}
    virtual void* Alloc(uint64_t) { std::fprintf(stderr, "Alloc called\n"), std::abort(); }
    virtual void* ReAlloc(void*, uint64_t) { std::fprintf(stderr, "ReAlloc called\n"), std::abort(); }
    virtual void* Calloc(uint64_t, uint64_t) { std::fprintf(stderr, "Calloc called\n"), std::abort(); }
    virtual void* ReCalloc(void*, uint64_t, uint64_t) { std::fprintf(stderr, "ReCalloc called\n"), std::abort(); }
    virtual void* AllocAligned(uint64_t align, uint64_t size) {
        std::lock_guard<std::mutex> l(m);
        void* p = std::aligned_alloc(align, (size + align - 1) / align * align);
        handed.insert(p);
        lastAlign = align, lastSize = size, ++allocs;
        return p;
    }
    virtual void Free(void*) { std::fprintf(stderr, "Free called\n"), std::abort(); }
    virtual void FreeAligned(const void* p) {
        std::lock_guard<std::mutex> l(m);
        if (!handed.count(p)) {
            std::fprintf(stderr, "FreeAligned: %p was not handed out by this allocator: abort\n", p);
            std::abort();
        }
        handed.erase(p);
        std::free(const_cast<void*>(p));
        ++frees;
    }
    // CElephantAllocator's next slots (READ from libr15's vtable relocations, lane B8): Used +0x48, Available +0x50,
    // Stats +0x58, WriteAllocations +0x60, AllocationSize +0x68, MemIsInAllocator(ptr, size) +0x70.
    virtual uint64_t Used() const { std::fprintf(stderr, "Used called\n"), std::abort(); }
    virtual uint64_t Available() const { std::fprintf(stderr, "Available called\n"), std::abort(); }
    virtual void Stats(void*) const { std::fprintf(stderr, "Stats called\n"), std::abort(); }
    virtual void WriteAllocations() const { std::fprintf(stderr, "WriteAllocations called\n"), std::abort(); }
    virtual uint64_t AllocationSize(const void*) const { std::fprintf(stderr, "AllocationSize called\n"), std::abort(); }
    virtual bool MemIsInAllocator(const void* p, uint64_t) const {
        std::lock_guard<std::mutex> l(const_cast<std::mutex&>(m));
        ++const_cast<int&>(isInCalls);
        return handed.count(p) != 0;
    }
    int isInCalls = 0;
};
TestAlloc* g_a0;
TestAlloc* g_a1;

// ---- requests and resources with F2's offsets ----
struct Io {
    alignas(16) uint8_t req[0x40] = {};
    alignas(16) uint8_t res[0x60] = {};
    void Set(uint32_t status, uint32_t index, uint64_t type, uint64_t name, void* data, uint64_t size, TestAlloc* a,
             uint64_t align) {
        std::memset(req, 0, sizeof req);
        *reinterpret_cast<uint32_t*>(req + 0x00) = status;
        *reinterpret_cast<uint8_t**>(req + 0x08) = res;
        *reinterpret_cast<uint32_t*>(req + 0x10) = index;
        *reinterpret_cast<void**>(req + 0x18) = data;
        *reinterpret_cast<uint64_t*>(req + 0x20) = size;
        *reinterpret_cast<void**>(req + 0x28) = a;
        *reinterpret_cast<uint64_t*>(req + 0x30) = align;
        *reinterpret_cast<uint64_t*>(res + 0x28) = type;
        *reinterpret_cast<uint64_t*>(res + 0x38) = name;
    }
    void* Data() { return *reinterpret_cast<void**>(req + 0x18); }
    uint64_t Size() { return *reinterpret_cast<uint64_t*>(req + 0x20); }
    void* ResBuf(int i) { return *reinterpret_cast<void**>(res + 0x40 + 8 * i); }
    uint64_t ResSize(int i) { return *reinterpret_cast<uint64_t*>(res + 0x50 + 8 * i); }
};

void Call(Io& io) { reinterpret_cast<void (*)(void*)>(A.callback)(io.req); }

constexpr uint64_t kType = 0x1111222233334444ULL, kName = 0xaaaabbbbccccddddULL, kOther = 0x0123456789abcdefULL;

std::mutex g_linesMutex;
std::vector<std::string> g_lines;
void Sink(const char* l) {
    std::lock_guard<std::mutex> k(g_linesMutex);
    g_lines.push_back(l);
    if (std::getenv("RES_VERBOSE")) std::fprintf(stderr, "  | %s\n", l);
}
int CountLines(const char* needle) {
    std::lock_guard<std::mutex> k(g_linesMutex);
    int n = 0;
    for (auto& l : g_lines) n += l.find(needle) != std::string::npos;
    return n;
}

std::string ApPath() { return g_dir + "/libassetpatch.so"; }
void PathsPresent() { standin_set_paths("/nonexistent/com.readyatdawn.r15/libassetpatch.so", "libassetpatch.so"); }
void PathsAbsent() { standin_set_paths("/nonexistent/com.readyatdawn.r15/libassetpatch.so", "libassetpatch_absent.so"); }

res::Target MakeTarget(bool present) {
    res::Target t;
    t.libr15_md5 = "standin-md5";
    t.want_md5 = "standin-md5";
    const uint64_t stub = reinterpret_cast<uint64_t>(A.stub), slot = reinterpret_cast<uint64_t>(A.slot);
    t.stub = static_cast<const uint32_t*>(A.stub);
    t.stub_want[0] = 0xa9bf7be0u;                       // stp x0,x30,[sp,#-16]!  (F2's word 0)
    t.stub_want[1] = EncodeAdrp(stub + 4, slot, 9);     // adrp x9, slot page
    t.stub_want[2] = EncodeAddImm(9, 9, slot & 0xfff);  // add x9,x9,#lo12(slot)
    t.stub_want[3] = 0xf940012au;                       // ldr x10,[x9]          (F2's word 3)
    t.callback = static_cast<const uint32_t*>(A.callback);
    t.callback_want = EncodeB(reinterpret_cast<uint64_t>(A.callback), stub);
    t.slot = A.slot;
    t.memory_context = A.memory_context;
    t.patch_path = "/nonexistent/com.readyatdawn.r15/libassetpatch.so";
    t.patch_soname = present ? "libassetpatch.so" : "libassetpatch_absent.so";
    t.patch_symbol = "assetpatch_on_io";
    return t;
}

uint64_t Slot() { return __atomic_load_n(A.slot, __ATOMIC_ACQUIRE); }
uint64_t Mine() { return reinterpret_cast<uint64_t>(&res::Handler); }
void* ApSym(const char* s) {
    void* h = dlopen(ApPath().c_str(), RTLD_NOW | RTLD_NOLOAD);
    return h ? dlsym(h, s) : nullptr;
}

// A stock buffer from the allocator, as CStreamingIOProcessor::Update makes it.
void* Stock(TestAlloc* a, uint64_t size, uint8_t fill) {
    void* p = a->AllocAligned(16, size);
    std::memset(p, fill, size);
    return p;
}
bool All(const void* p, uint64_t n, uint8_t v) {
    for (uint64_t i = 0; i < n; ++i)
        if (static_cast<const uint8_t*>(p)[i] != v) return false;
    return true;
}

// ================= cases =================

bool C0_EncodersMatchF2() {
    EXPECT(EncodeB(0x2543448, 0x1a84a10) == 0x17d50572u);        // the real callback word
    EXPECT(EncodeAdrp(0x1a84a14, 0x37d2560, 9) == 0xd000ea69u);  // the real stub word 1
    EXPECT(EncodeAddImm(9, 9, 0x560) == 0x91158129u);            // the real stub word 2
    const res::Target t = MakeTarget(true);
    for (int i = 0; i < 4; ++i) EXPECT(t.stub[i] == t.stub_want[i]);  // the stand-in has the same shape
    EXPECT(t.callback[0] == t.callback_want);
    return true;
}

bool C1_ChainDuckyPresentFirst() {
    PathsPresent();
    Io warm;
    void* w = Stock(g_a0, 8, 0);
    warm.Set(4, 0, kType, kOther, w, 8, g_a0, 16);
    Call(warm);  // the stub resolves the stand-in assetpatch itself: slot = its pointer
    void* ap = ApSym("assetpatch_on_io");
    EXPECT(ap != nullptr && Slot() == reinterpret_cast<uint64_t>(ap));
    std::string why;
    EXPECT(res::Install(MakeTarget(true), res::Level::kServe, &why));
    EXPECT(Slot() == Mine());
    EXPECT(res::GetStats().previous == reinterpret_cast<uint64_t>(ap));
    static const char ducky[] = "DUCKY";
    static const char evr[] = "EVR-REPLACEMENT";
    reinterpret_cast<void (*)(uint64_t, const void*, uint64_t)>(ApSym("assetpatch_set"))(kName, ducky, 5);
    evr::RegisterResourceOverride(kType, kName, evr, 15, "c1");
    Io io;
    io.Set(4, 0, kType, kName, Stock(g_a0, 64, 'z'), 64, g_a0, 16);
    Call(io);
    EXPECT(reinterpret_cast<int (*)()>(ApSym("assetpatch_calls"))() == 2);  // Ducky's ran (warm call + this)
    EXPECT(io.ResSize(0) == 15 && std::memcmp(io.ResBuf(0), evr, 15) == 0);  // ours ran after it, stock saw ours
    EXPECT(std::string(standin_order()) == "DSDS");
    EXPECT(standin_resolve_calls() == 1);
    return true;
}

bool C2_Slot0WeLoadTheStandin() {
    PathsPresent();
    EXPECT(Slot() == 0);
    std::string why;
    EXPECT(res::Install(MakeTarget(true), res::Level::kServe, &why));
    void* ap = ApSym("assetpatch_on_io");
    EXPECT(ap != nullptr);
    const res::Stats s = res::GetStats();
    EXPECT(s.slot_at_install == 0 && s.previous == reinterpret_cast<uint64_t>(ap) && s.restore == s.previous);
    Io io;
    io.Set(4, 0, kType, kName, Stock(g_a0, 32, 'z'), 32, g_a0, 16);
    Call(io);
    EXPECT(standin_resolve_calls() == 0 && standin_boot_lines() == 0);  // the stub never had to resolve
    EXPECT(std::string(standin_order()) == "DS");
    EXPECT(CountLines("loaded the stub's way") == 1);
    EXPECT(res::Remove(&why) && Slot() == reinterpret_cast<uint64_t>(ap));  // restore = the resolved pointer
    return true;
}

bool C3_Slot1DuckyAbsent() {
    PathsAbsent();
    Io warm;
    warm.Set(4, 0, kType, kOther, Stock(g_a0, 8, 0), 8, g_a0, 16);
    Call(warm);
    EXPECT(Slot() == 1 && standin_boot_lines() == 1);
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    EXPECT(res::GetStats().previous == 1 && res::GetStats().restore == 1);
    static const char evr[] = "EVR";
    evr::RegisterResourceOverride(kType, kName, evr, 3, "c3");
    Io io;
    io.Set(4, 0, kType, kName, Stock(g_a0, 16, 'z'), 16, g_a0, 16);
    Call(io);
    EXPECT(io.ResSize(0) == 3 && std::memcmp(io.ResBuf(0), evr, 3) == 0);
    EXPECT(standin_boot_lines() == 1 && standin_resolve_calls() == 1);  // no second attempt, by us or the stub
    EXPECT(res::Remove(&why) && Slot() == 1);
    return true;
}

bool C3b_Slot0LibraryAbsent() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    EXPECT(res::GetStats().previous == 1 && res::GetStats().restore == 1);
    EXPECT(CountLines("restore value 1") == 1);
    Io io;
    io.Set(4, 0, kType, kName, Stock(g_a0, 16, 'z'), 16, g_a0, 16);
    Call(io);
    EXPECT(res::GetStats().calls == 1 && standin_resolve_calls() == 0);
    EXPECT(res::Remove(&why) && Slot() == 1);  // what the stub itself would have stored
    return true;
}

bool ServeCase(uint64_t stock, uint64_t n) {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    std::vector<uint8_t> rep(n, 0x5a);
    evr::RegisterResourceOverride(kType, kName, rep.data(), n, "serve");
    Io io;
    void* sb = Stock(g_a0, stock, 'z');
    io.Set(4, 0, kType, kName, sb, stock, g_a0, 16);
    const int allocs = g_a0->allocs;
    Call(io);
    EXPECT(io.ResBuf(0) == sb && io.Data() == sb);  // in place
    EXPECT(io.ResSize(0) == n && All(sb, n, 0x5a));
    EXPECT(g_a0->allocs == allocs);
    EXPECT(res::GetStats().served == 1);
    standin_free_resource(io.res, 0);
    EXPECT(g_a0->frees == 1);
    return true;
}
bool C4_SameSize() { return ServeCase(64, 64); }
bool C5_Smaller() { return ServeCase(64, 20); }

bool C6_LargerUsesTheRequestsAllocator() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    std::vector<uint8_t> big(300, 0x6b), gpu(5000, 0x7c);
    evr::RegisterResourceOverride(kType, kName, big.data(), big.size(), "big");
    evr::RegisterResourceOverride(evr::Symbol64("Win10GPU", kType), kName, gpu.data(), gpu.size(), "gpu");
    for (uint32_t idx = 0; idx < 2; ++idx) {
        TestAlloc* a = idx == 0 ? g_a0 : g_a1;
        const uint64_t align = idx == 0 ? 64 : 256, n = idx == 0 ? 300 : 5000;
        Io io;
        void* sb = Stock(a, 64, 'z');
        io.Set(4, idx, kType, kName, sb, 64, a, align);
        Call(io);
        EXPECT(io.ResBuf(idx) != sb && io.ResSize(idx) == n);
        EXPECT(All(io.ResBuf(idx), n, idx == 0 ? 0x6b : 0x7c));
        // Lane B8: the stock buffer went back through the same allocator's FreeAligned, after MemIsInAllocator.
        EXPECT(a->handed.count(sb) == 0 && a->frees == 1 && a->isInCalls == 1);
        const uint64_t got = reinterpret_cast<uint64_t>(io.ResBuf(idx));
        standin_free_resource(io.res, idx);  // the game frees it as its own: FreeAligned must accept it (else abort)
        EXPECT(a->frees == 2);
        EXPECT(a->lastAlign == align && a->lastSize == n);  // the request's own alignment, the new size
        EXPECT(got % align == 0);
    }
    EXPECT(res::GetStats().served == 2 && res::GetStats().stock_freed == 2 && res::GetStats().stock_kept == 0);
    return true;
}

bool C6b_LargerRefusedOnForeignAllocator() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    std::vector<uint8_t> big(300, 0x6b);
    evr::RegisterResourceOverride(kType, kName, big.data(), big.size(), "big");
    TestAlloc foreign;
    Io io;
    void* sb = Stock(&foreign, 64, 'z');
    io.Set(4, 0, kType, kName, sb, 64, &foreign, 64);
    Call(io);
    EXPECT(io.ResBuf(0) == sb && io.ResSize(0) == 64 && All(sb, 64, 'z'));
    EXPECT(foreign.allocs == 1 && g_a0->allocs == 0);
    EXPECT(CountLines("not the memory context's") == 1 && res::GetStats().not_served == 1);
    return true;
}

bool C7_NoEntryUntouched() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    static const char x[] = "XX";
    evr::RegisterResourceOverride(kType, kOther, x, 2, "other");
    evr::RegisterResourceOverride(evr::Symbol64("Win10GPU", kType), kName, x, 2, "gpu only");  // index 1 only
    Io io;
    void* sb = Stock(g_a0, 48, 'z');
    io.Set(4, 0, kType, kName, sb, 48, g_a0, 16);
    Call(io);
    EXPECT(io.ResBuf(0) == sb && io.ResSize(0) == 48 && All(sb, 48, 'z'));
    io.Set(3, 0, kType, kOther, sb, 48, g_a0, 16);  // status != 4: nothing either
    Call(io);
    EXPECT(All(sb, 48, 'z') && io.Size() == 48);
    EXPECT(res::GetStats().served == 0 && res::GetStats().calls == 2);
    return true;
}

bool C8_FailedChecksWriteNothing() {
    PathsPresent();
    uint32_t stubBefore[4], cbBefore;
    std::memcpy(stubBefore, A.stub, 16);
    std::memcpy(&cbBefore, A.callback, 4);
    struct Bad {
        const char* what;
        void (*edit)(res::Target*);
    };
    static uint64_t misaligned[2];
    const Bad bad[] = {
        {"md5", [](res::Target* t) { t->libr15_md5 = "2b58d424-other"; }},
        {"stub word 1", [](res::Target* t) { t->stub_want[1] ^= 0x20; }},
        {"stub word 3", [](res::Target* t) { t->stub_want[3] = 0xf940012bu; }},
        {"callback word", [](res::Target* t) { t->callback_want = 0xd101c3ffu; }},
        {"slot misaligned", [](res::Target* t) { t->slot = reinterpret_cast<uint64_t*>(reinterpret_cast<uint8_t*>(misaligned) + 4); }},
        {"slot read-only", [](res::Target* t) { t->slot = reinterpret_cast<uint64_t*>(const_cast<uint32_t*>(t->stub)); }},
        {"memory context", [](res::Target* t) { t->memory_context = nullptr; }},
        {"no resolve names", [](res::Target* t) { t->patch_symbol = nullptr; }},
    };
    for (const Bad& b : bad) {
        res::Target t = MakeTarget(true);
        b.edit(&t);
        std::string why;
        const bool ok = res::Install(t, res::Level::kServe, &why);
        if (ok || res::Installed() || Slot() != 0) {
            g_fail = std::string("check '") + b.what + "' did not refuse";
            return false;
        }
        EXPECT(std::memcmp(stubBefore, A.stub, 16) == 0 && std::memcmp(&cbBefore, A.callback, 4) == 0);
    }
    EXPECT(CountLines("install refused") == 8 && CountLines("nothing written") == 8);
    EXPECT(dlopen(ApPath().c_str(), RTLD_NOW | RTLD_NOLOAD) == nullptr);  // no resolve ran either
    return true;
}

bool C9_Removal() {
    PathsAbsent();
    std::string why;
    EXPECT(!res::Remove(&why));  // nothing to remove
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why) && Slot() == Mine());
    EXPECT(res::Remove(&why) && Slot() == 1 && !res::Installed());
    Io io;
    io.Set(4, 0, kType, kName, Stock(g_a0, 16, 'z'), 16, g_a0, 16);
    Call(io);
    EXPECT(res::GetStats().calls == 0);  // the handler is out of the chain
    EXPECT(!res::Remove(&why));
    // Someone chained over us: Remove must not clobber their value.
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    __atomic_store_n(A.slot, 0x1234560ULL, __ATOMIC_RELEASE);
    EXPECT(!res::Remove(&why) && Slot() == 0x1234560ULL);
    EXPECT(CountLines("not this handler; left alone") == 1);
    return true;
}

bool C10_Level0TouchesNothing() {
    PathsPresent();
    std::string why;
    EXPECT(res::Install(MakeTarget(true), res::Level::kCheck, &why));
    EXPECT(Slot() == 0 && !res::Installed());
    EXPECT(CountLines("res checks ok") == 1 && CountLines("res slot at install = 0") == 1 &&
           CountLines("level 0: slot not touched") == 1);
    EXPECT(dlopen(ApPath().c_str(), RTLD_NOW | RTLD_NOLOAD) == nullptr);  // level 0 does not even resolve
    return true;
}

bool C11_Level1ObservesOnly() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kObserve, &why) && Slot() == Mine());
    static const char x[] = "XX";
    evr::RegisterResourceOverride(kType, kName, x, 2, "x");
    Io io;
    void* sb = Stock(g_a0, 24, 'z');
    for (int i = 0; i < 25; ++i) {
        io.Set(4, i & 1, kType, kName, sb, 24, (i & 1) ? g_a1 : g_a0, 16);
        Call(io);
    }
    EXPECT(All(sb, 24, 'z') && io.Size() == 24 && res::GetStats().served == 0);
    EXPECT(res::GetStats().calls == 25 && res::GetStats().observed_lines == 40);
    EXPECT(CountLines("res io #") == 40 && CountLines("res io #21 ") == 0);
    EXPECT(CountLines("alloc_is=ctx10") == 10 && CountLines("alloc_is=ctx18") == 10);
    EXPECT(CountLines("main=1") == 20);
    char nm[64];
    std::snprintf(nm, sizeof nm, "name=0x%016llx", static_cast<unsigned long long>(kName));
    EXPECT(CountLines(nm) == 20);
    return true;
}

// PC semantics kept: transforms chain in registration order; Win10-seeded type matches buffer 0.
const void* g_t1Out;
bool T1(const void*, uint64_t size, const void** out, uint64_t* outSize, void*) {
    static std::vector<uint8_t> b;
    b.assign(size + 100, 0x31);
    *out = b.data(), *outSize = b.size(), g_t1Out = b.data();
    return true;
}
bool T2(const void* in, uint64_t size, const void** out, uint64_t* outSize, void*) {
    static std::vector<uint8_t> b;
    if (in != g_t1Out) return false;  // must see T1's output
    b.assign(size + 1, 0x32);
    *out = b.data(), *outSize = b.size();
    return true;
}
bool C12_TransformsChainAsOnPc() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    evr::RegisterResourceTransform(kType, kName, &T1, nullptr, "t1");
    evr::RegisterResourceTransform(evr::Symbol64("Win10", kType), kName, &T2, nullptr, "t2");
    Io io;
    io.Set(4, 0, kType, kName, Stock(g_a0, 40, 'z'), 40, g_a0, 16);
    Call(io);
    EXPECT(io.ResSize(0) == 141 && All(io.ResBuf(0), 141, 0x32));
    EXPECT(CountLines("res [t1, t2] served") == 1);
    return true;
}

// Two threads run the chain while a third registers and removes entries; every result must be whole.
struct Pat {
    uint8_t bytes[400];
    uint64_t n;
};
Pat g_pats[256];
bool PatT(const void*, uint64_t, const void** out, uint64_t* outSize, void* user) {
    const Pat* p = static_cast<const Pat*>(user);
    *out = p->bytes, *outSize = p->n;
    return true;
}
bool C13_ThreadsNoTornRead() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    for (int k = 0; k < 256; ++k) {
        g_pats[k].n = 100 + static_cast<uint64_t>(k);
        std::memset(g_pats[k].bytes, k, sizeof g_pats[k].bytes);
    }
    constexpr int kRounds = 2000;
    std::atomic<int> bad{0}, done{0};
    std::atomic<long> served{0};
    auto worker = [&](uint64_t name) {
        Io io;
        void* sb = std::aligned_alloc(16, 512);
        for (int r = 0; r < kRounds; ++r) {
            std::memset(sb, 0xEE, 512);
            io.Set(4, 0, kType, name, sb, 512, g_a0, 16);
            Call(io);
            const uint64_t n = io.ResSize(0);
            if (io.ResBuf(0) != sb) ++bad;
            else if (n == 512) { if (!All(sb, 512, 0xEE)) ++bad; }
            else if (n < 100 || n > 355 || !All(sb, n, static_cast<uint8_t>(n - 100))) ++bad;
            else ++served;
        }
        ++done;
    };
    std::thread a(worker, kName), b(worker, kOther);
    int rounds = 0;
    while (done.load() < 2 || rounds < kRounds) {
        const int k = rounds % 256;
        const uint64_t name = (rounds & 1) ? kName : kOther;
        if (rounds % 3 == 0) evr::RegisterResourceTransform(kType, name, &PatT, &g_pats[k], "pat");
        else evr::RegisterResourceOverride(kType, name, g_pats[k].bytes, g_pats[k].n, "patov");
        if (rounds % 2 == 0) res::UnregisterResource(kType, (rounds & 2) ? kName : kOther);
        ++rounds;
    }
    a.join(), b.join();
    std::printf("    threads: %d registry rounds, %ld whole replacements, %d torn\n", rounds, served.load(), bad.load());
    EXPECT(bad.load() == 0);
    EXPECT(served.load() > 0);
    EXPECT(res::GetStats().calls == 2 * kRounds);
    return true;
}

// The package side: observer by default; callbacks only after the LAST stock call and only with evr-on-packages.
int g_cb = 0;
uint32_t FakeAddPackage(void*, uint64_t, const char* root) { return root ? 7u : 0u; }
bool C14_PackagesObserver() {
    static void* manager = reinterpret_cast<void*>(0x5000);
    res::packages::PkgTarget t;
    t.manager_global = &manager;
    t.last_stock_ret = 0x2aa9040;
    t.add_package = reinterpret_cast<void*>(&FakeAddPackage);
    t.active = false;
    res::packages::InitForTarget(t);
    manager = nullptr;  // InitGlobals has not run yet
    EXPECT(evr::OnStockPackagesAdded([](void*, const char*) { ++g_cb; }));
    manager = reinterpret_cast<void*>(0x5000);
    res::packages::After(manager, 1, nullptr, 0x2aa8fe8, 0);
    res::packages::After(manager, 2, nullptr, 0x2aa9040, 0);
    EXPECT(g_cb == 0);  // observer: never runs
    EXPECT(evr::AddPackage(manager, 3, nullptr) == 0xFFFFFFFFu);
    res::packages::ResetForTest();
    t.active = true;
    res::packages::InitForTarget(t);
    manager = nullptr;
    evr::OnStockPackagesAdded([](void*, const char* when) { g_cb += std::strcmp(when, "after_stock_sets") == 0; });
    manager = reinterpret_cast<void*>(0x5000);
    res::packages::After(manager, 1, nullptr, 0x2aa8fe8, 0);
    EXPECT(g_cb == 0);  // not the last stock call
    res::packages::After(manager, 2, nullptr, 0x2aa9040, 0);
    res::packages::After(manager, 2, nullptr, 0x2aa9040, 0);
    EXPECT(g_cb == 1);  // once
    EXPECT(evr::AddPackage(manager, 3, "/sdcard/x") == 0xFFFFFFFFu);  // a non-null root is refused
    EXPECT(evr::AddPackage(manager, 3, nullptr) == 0u);
    return true;
}

// ---- lane B8: lane B7's Quest keys, test switches and local files (resources_quest.cpp ConfigureServeLevel) ----
constexpr uint64_t kQDesc = 0xe2efe7289d5985b8ULL, kQPay = 0x489bb35d53ca50e9ULL, kWhite = 0x4ae6b4f073d88ae9ULL;
bool FromVector(const void*, uint64_t, const void** out, uint64_t* n, void* u) {
    const auto* v = static_cast<const std::vector<uint8_t>*>(u);
    *out = v->data();
    *n = v->size();
    return true;
}
// One request for (name, idx) with a 64-byte stock buffer of `fill`; returns the request after the handler ran.
struct Served {
    void* stock;
    void* data;
    uint64_t size;
    bool stockAlive;
};
Served Request(uint64_t runtimeType, uint64_t name, uint32_t idx, uint8_t fill) {
    TestAlloc* a = idx == 0 ? g_a0 : g_a1;
    Io io;
    void* sb = Stock(a, 64, fill);
    io.Set(4, idx, runtimeType, name, sb, 64, a, 16);
    Call(io);
    Served s{sb, io.Data(), io.Size(), a->handed.count(sb) != 0};
    return s;
}
bool WriteFile(const std::string& p, size_t n, uint8_t v) {
    FILE* f = std::fopen(p.c_str(), "wb");
    if (!f) return false;
    std::vector<uint8_t> b(n, v);
    const bool ok = n == 0 || std::fwrite(b.data(), 1, n, f) == n;
    std::fclose(f);
    return ok;
}

bool C15_QuestKeyNameAndIndex() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    std::vector<uint8_t> rep(16, 0x33);
    EXPECT(res::RegisterQuestTransform(kQDesc, kName, 0, FromVector, &rep, "qk"));
    for (int round = 0; round < 2; ++round) {  // any runtime type; served on EVERY load (a transform)
        const Served s = Request(kOther, kName, 0, 'z');
        EXPECT(s.data == s.stock && s.size == 16 && All(s.data, 16, 0x33));
    }
    EXPECT(CountLines("res replaced type=0xe2efe7289d5985b8 name=0xaaaabbbbccccdddd size=16 idx=0 (in place)") == 2);
    const Served s1 = Request(kOther, kName, 1, 'y');  // the other buffer index: untouched
    EXPECT(s1.data == s1.stock && s1.size == 64 && All(s1.data, 64, 'y'));
    const Served s2 = Request(kOther, kOther, 0, 'x');  // another name: untouched
    EXPECT(s2.data == s2.stock && s2.size == 64 && All(s2.data, 64, 'x'));
    EXPECT(res::GetStats().served == 2 && res::GetStats().stock_freed == 0);
    return true;
}

bool C16_TestSwitchesSameBytesThroughTheAllocator() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    char tmpl[] = "/tmp/evr-b8-sw-XXXXXX";
    const char* d = mkdtemp(tmpl);
    EXPECT(d != nullptr);
    EXPECT(WriteFile(std::string(d) + "/evr-test-res-same", 0, 0) && WriteFile(std::string(d) + "/evr-test-res-alloc", 0, 0));
    const std::vector<uint64_t> watch = res::ConfigureServeLevel(d);
    EXPECT(watch.size() == 2);  // common_white and evr_lobby_poster only (no local file)
    for (uint32_t idx = 0; idx < 2; ++idx) {
        const Served s = Request(kOther, kWhite, idx, idx == 0 ? 'w' : 'v');
        EXPECT(s.data != s.stock && s.size == 64 && All(s.data, 64, idx == 0 ? 'w' : 'v'));  // same bytes, new buffer
        EXPECT(!s.stockAlive);  // the stock buffer went back through FreeAligned
    }
    EXPECT(CountLines("(new buffer from the request's allocator)") == 2 && res::GetStats().stock_freed == 2);
    return true;
}

bool C17_LocalFilesRegisteredByNameAndIndex() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    char tmpl[] = "/tmp/evr-b8-lf-XXXXXX";
    const char* d = mkdtemp(tmpl);
    EXPECT(d != nullptr);
    const std::string D = d;
    EXPECT(WriteFile(D + "/res-e2efe7289d5985b8-aaaabbbbccccdddd.bin", 24, 0x44));   // descriptor -> idx 0
    EXPECT(WriteFile(D + "/res-489bb35d53ca50e9-aaaabbbbccccdddd.bin", 200, 0x55));  // payload -> idx 1, larger
    EXPECT(WriteFile(D + "/res-0123456789abcdef-aaaabbbbccccdddd.bin", 8, 1));        // not a Quest type: not used
    EXPECT(WriteFile(D + "/res-e2efe7289d5985b8-0123456789abcdef.bin", 0, 0));        // empty: not used
    EXPECT(WriteFile(D + "/res-E2EFE7289D5985B8-0123456789abcdef.bin", 8, 1));        // upper case: not a match
    const std::vector<uint64_t> watch = res::ConfigureServeLevel(D);
    EXPECT(watch.size() == 4 && watch[2] == kName && watch[3] == kName);  // one entry per registered file
    const Served s0 = Request(kOther, kName, 0, 'z');
    EXPECT(s0.data == s0.stock && s0.size == 24 && All(s0.data, 24, 0x44));
    const Served s1 = Request(kOther, kName, 1, 'z');
    EXPECT(s1.data != s1.stock && s1.size == 200 && All(s1.data, 200, 0x55) && !s1.stockAlive);
    const Served s2 = Request(kOther, 0x0123456789abcdefULL, 0, 'q');  // the empty file's name: untouched
    EXPECT(s2.data == s2.stock && s2.size == 64);
    EXPECT(res::GetStats().served == 2 && res::GetStats().stock_freed == 1);
    return true;
}

bool C18_StockKeptWhenTheAllocatorDoesNotOwnIt() {
    PathsAbsent();
    std::string why;
    EXPECT(res::Install(MakeTarget(false), res::Level::kServe, &why));
    std::vector<uint8_t> big(300, 0x6b);
    EXPECT(res::RegisterQuestTransform(kQDesc, kName, 0, FromVector, &big, "big"));
    Io io;
    std::vector<uint8_t> foreignStock(64, 'f');  // a buffer the allocator never handed out (another patch's)
    io.Set(4, 0, kOther, kName, foreignStock.data(), 64, g_a0, 16);
    Call(io);
    EXPECT(io.Data() != foreignStock.data() && io.Size() == 300 && g_a0->frees == 0 && g_a0->isInCalls == 1);
    EXPECT(res::GetStats().stock_kept == 1 && res::GetStats().stock_freed == 0);
    return true;
}

struct Case {
    const char* name;
    bool (*fn)();
};
const Case kCases[] = {
    {"0 encoders reproduce F2's real words", C0_EncodersMatchF2},
    {"1 slot holds Ducky's pointer: both run, Ducky first", C1_ChainDuckyPresentFirst},
    {"2 slot 0: we load the stand-in the stub's way, then chain", C2_Slot0WeLoadTheStandin},
    {"3 slot 1 (Ducky absent): no previous, restore 1", C3_Slot1DuckyAbsent},
    {"3b slot 0 and library absent: restore 1", C3b_Slot0LibraryAbsent},
    {"4 same-size replacement in place", C4_SameSize},
    {"5 smaller replacement in place", C5_Smaller},
    {"6 larger: request's allocator, FreeAligned accepts", C6_LargerUsesTheRequestsAllocator},
    {"6b larger with a foreign allocator: not served", C6b_LargerRefusedOnForeignAllocator},
    {"7 no registry entry: bytes untouched", C7_NoEntryUntouched},
    {"8 each failed check writes nothing", C8_FailedChecksWriteNothing},
    {"9 removal restores with one store", C9_Removal},
    {"10 level 0 touches nothing", C10_Level0TouchesNothing},
    {"11 level 1 observes only, 20 calls", C11_Level1ObservesOnly},
    {"12 transforms chain as on PC", C12_TransformsChainAsOnPc},
    {"13 2 handler threads + 1 registry thread, 2000 rounds", C13_ThreadsNoTornRead},
    {"14 package side: observer by default", C14_PackagesObserver},
    {"15 Quest key: name + buffer index, any runtime type, every load", C15_QuestKeyNameAndIndex},
    {"16 test switches: same bytes through the allocator, stock freed", C16_TestSwitchesSameBytesThroughTheAllocator},
    {"17 local files: descriptor/payload by name, bad files skipped", C17_LocalFilesRegisteredByNameAndIndex},
    {"18 stock not owned by the allocator: kept, not freed", C18_StockKeptWhenTheAllocatorDoesNotOwnIt},
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return std::fprintf(stderr, "usage: %s <folder of libassetpatch.so>\n", argv[0]), 2;
    g_dir = argv[1];
    standin_addrs(&A);
    int pass = 0, fail = 0;
    for (const Case& c : kCases) {
        std::fflush(stdout);
        const pid_t pid = fork();
        if (pid == 0) {
            g_a0 = new TestAlloc;
            g_a1 = new TestAlloc;
            standin_set_allocators(g_a0, g_a1);
            res::ResetForTest();
            res::SetLineSinkForTest(&Sink);
            const bool ok = c.fn();
            if (!ok) std::printf("    %s\n", g_fail.c_str());
            std::fflush(stdout);
            _exit(ok ? 0 : 1);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        const bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
        if (WIFSIGNALED(st)) std::printf("    (child killed by signal %d)\n", WTERMSIG(st));
        std::printf("%s  %s\n", ok ? "PASS" : "FAIL", c.name);
        (ok ? pass : fail)++;
    }
    std::printf("%d passed, %d failed\n", pass, fail);
    return fail == 0 ? 0 : 1;
}
