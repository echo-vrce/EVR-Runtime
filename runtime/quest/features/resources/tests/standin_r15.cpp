// The C half of the libr15 stand-in (libstandin_r15.so): the slot, the stub's resolve, the stock body, the memory
// context and a FreeResourceMemory that frees as the game does (FOUND-F2 sec. 2): buffer 0 through
// ctx[+0x10]->vptr[+0x40] FreeAligned, buffer 1 through ctx[+0x18]->vptr[+0x40].
#include <dlfcn.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#define HIDDEN __attribute__((visibility("hidden")))
#define EXPORT __attribute__((visibility("default")))

extern "C" {

HIDDEN alignas(8) uint64_t standin_slot = 0;  // in .bss, zero at load, like libr15+0x37d2560

struct MemCtx {
    void* pad[2];
    void* alloc0;  // +0x10
    void* alloc1;  // +0x18
};
static MemCtx g_ctxData;
EXPORT MemCtx* standin_memory_context = &g_ctxData;  // like the exported OBJECT CMemoryContext::context

static char g_path[512] = "/nonexistent/libassetpatch.so";
static char g_soname[256] = "libassetpatch.so";
static std::atomic<int> g_resolveCalls{0}, g_bootLines{0}, g_stockCalls{0};
static char g_order[256];
static std::atomic<int> g_orderLen{0};

void standin_callback(void* req);
void standin_stub();

EXPORT void standin_order_push(char c) {
    const int i = g_orderLen.fetch_add(1);
    if (i < static_cast<int>(sizeof g_order) - 1) g_order[i] = c;
}

// The stub's resolve, as F2 sec. 1 item 2 reads it: path, then soname, then dlsym; failure logs once and stores 1.
HIDDEN uint64_t standin_resolve() {
    ++g_resolveCalls;
    void* h = dlopen(g_path, RTLD_NOW);
    if (!h) h = dlopen(g_soname, RTLD_NOW);
    void* f = h ? dlsym(h, "assetpatch_on_io") : nullptr;
    uint64_t v = f ? reinterpret_cast<uint64_t>(f) : 1;
    if (!f) {
        ++g_bootLines;
        std::fprintf(stderr, "AssetPatchBoot: dlopen/dlsym of libassetpatch.so failed\n");
    }
    __atomic_store_n(&standin_slot, v, __ATOMIC_RELEASE);
    return v;
}

// The stock body's effect that matters here (F2 sec. 3: callback stores data at res+0x40+8*index, size at
// res+0x50+8*index), after the stub has run.
HIDDEN void standin_stock(uint8_t* req) {
    ++g_stockCalls;
    standin_order_push('S');
    const uint32_t status = *reinterpret_cast<uint32_t*>(req);
    uint8_t* res = *reinterpret_cast<uint8_t**>(req + 8);
    const uint32_t index = *reinterpret_cast<uint32_t*>(req + 0x10);
    if (status != 4 || !res || index > 1) return;
    *reinterpret_cast<void**>(res + 0x40 + 8 * index) = *reinterpret_cast<void**>(req + 0x18);
    *reinterpret_cast<uint64_t*>(res + 0x50 + 8 * index) = *reinterpret_cast<uint64_t*>(req + 0x20);
}

struct Addrs {
    void* callback;
    void* stub;
    uint64_t* slot;
    void* const* memory_context;
};
EXPORT void standin_addrs(Addrs* a) {
    a->callback = reinterpret_cast<void*>(&standin_callback);
    a->stub = reinterpret_cast<void*>(&standin_stub);
    a->slot = &standin_slot;
    a->memory_context = reinterpret_cast<void* const*>(&standin_memory_context);
}
EXPORT void standin_set_paths(const char* path, const char* soname) {
    std::snprintf(g_path, sizeof g_path, "%s", path);
    std::snprintf(g_soname, sizeof g_soname, "%s", soname);
}
EXPORT void standin_set_allocators(void* a0, void* a1) {
    g_ctxData.alloc0 = a0;
    g_ctxData.alloc1 = a1;
}
EXPORT int standin_resolve_calls() { return g_resolveCalls.load(); }
EXPORT int standin_boot_lines() { return g_bootLines.load(); }
EXPORT int standin_stock_calls() { return g_stockCalls.load(); }
EXPORT const char* standin_order() {
    const int n = g_orderLen.load();
    g_order[n < static_cast<int>(sizeof g_order) ? n : sizeof g_order - 1] = 0;
    return g_order;
}

// FreeResourceMemory's frees: through the context's allocator for that buffer, virtual slot +0x40.
EXPORT void standin_free_resource(uint8_t* res, uint32_t index) {
    void* a = index == 0 ? standin_memory_context->alloc0 : standin_memory_context->alloc1;
    void* p = *reinterpret_cast<void**>(res + 0x40 + 8 * index);
    using FreeFn = void (*)(void*, const void*);
    reinterpret_cast<FreeFn>((*reinterpret_cast<void***>(a))[0x40 / 8])(a, p);
    *reinterpret_cast<void**>(res + 0x40 + 8 * index) = nullptr;
}

}  // extern "C"
