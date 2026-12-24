// Runs CGDrawData::RenderPS of a real libr15.so (0x1837198, the build game/ identifies) over a Vulkan that only writes down what it is
// asked to bind, once as it is and once with features/drawset, and compares every bind and draw. Not part of run_device.sh: the
// library is the game's. ./real_render FOLDER, which holds libr15.so and the libraries it needs.
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include <string>
#include <vector>

#include "features/drawset/drawset_quest.h"

namespace {

using u8 = unsigned char;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using evr::quest::drawset::Input;

u64 bias;
template <class T>
T& At(u64 at) { return *reinterpret_cast<T*>(at); }
template <class T>
T& At(const void* p, u64 at) { return *reinterpret_cast<T*>(reinterpret_cast<u64>(p) + at); }

constexpr u64 kContext = 0x3775488, kFrame = kContext + 0xb70, kHalf = 0x3797080, kCache = 0x379d128, kLayout = 0x379b2e8, kMemory = 0x37688c0, kThreadSlot = 0x3761200;

// The game's allocator, over malloc.
long blocks;
void* Alloc(void*, u64 n) { return ++blocks, std::calloc(1, n + 16); }
void* AllocAligned(void*, u64 n, u64 a) {
    void* p = nullptr;
    posix_memalign(&p, a < 16 ? 16 : a, n + 16);
    return ++blocks, p;
}
void* Realloc(void*, void* p, u64 n) {
    if (n == 0) { if (p != nullptr && p != reinterpret_cast<void*>(~0ull)) --blocks, std::free(p); return nullptr; }
    if (p == reinterpret_cast<void*>(~0ull)) p = nullptr;
    blocks += p == nullptr;
    return std::realloc(p, n + 16);
}
void Free(void*, void* p) { if (p != nullptr && p != reinterpret_cast<void*>(~0ull)) --blocks, std::free(p); }
void* table[16];
void* allocator[64] = {table};

// Vulkan.
std::vector<u64> said;
bool listening;
u64 handles;
int AllocSets(void*, const void* info, u64* out) {
    for (u32 i = 0, n = At<u32>(info, 24); i < n; ++i) out[i] = ++handles;
    return 0;
}
void FreeSets(void*, void*, u32 n, const u64*) { if (listening) said.push_back(0xf0000 + n); }
void Update(void*, u32, const void*, u32, const void*) {}
void BindPipeline(void*, u32, u64) {}
void BindSets(void*, u32, u64 layout, u32, u32 n, const u64* sets, u32 offsets, const u32* offset) {
    if (!listening) return;
    said.push_back(layout), said.insert(said.end(), sets, sets + n), said.push_back(offsets);
    said.insert(said.end(), offset, offset + offsets);
}
void Draw(void*, u32 vertices, u32 instances, u32, u32) { if (listening) said.push_back(vertices * 1000ull + instances); }

struct Run {
    std::vector<u64> said;
    double ns = 0;
    long left = 0;
};
Run Go(void* lib, int frames, int draws, bool listen) {
    const auto render = reinterpret_cast<void (*)(const void*, void*, u32, u32)>(dlsym(lib, "_ZNK10NRadEngine10CGDrawData8RenderPSERNS_15SGThreadContextEjj"));
    const auto make = reinterpret_cast<void (*)(void*)>(dlsym(lib, "_ZN10NRadEngine12CGStateCacheC1Ev"));
    const auto drop = reinterpret_cast<void (*)(void*)>(dlsym(lib, "_ZN10NRadEngine12CGStateCache24InvalidateDescriptorSetsEv"));
    std::vector<u64> cache(0x200000 / 8), context(0x400 / 8), data(0x800 / 8);
    make(cache.data());
    static u64 layouts[] = {11, 12, 13}, pipelines[] = {21}, one[] = {31, 31};
    At<void*>(cache.data(), 0xe0) = layouts, At<void*>(cache.data(), 0x100220) = pipelines;
    At<void*>(bias + kCache) = cache.data(), At<u64>(bias + kLayout) = 77;
    // The draw keeps its own two sets, with offsets of their own.
    u64 own[2][8] = {};
    u32 offsets[2][4] = {{256, 512}, {768}};
    for (int i = 0; i < 2; ++i) {
        own[i][1] = own[i][2] = one[i] + i, At<u32>(own[i], 0x1c) = 1;
        for (int half = 0; half < 2; ++half) At<void*>(data.data(), 0x608 + i * 0x80 + half * 0x38) = offsets[i], At<u64>(data.data(), 0x638 + i * 0x80 + half * 0x38) = 2 - i;
        At<void*>(data.data(), 0x600 + i * 0x80) = own[i];
    }
    At<u32>(data.data(), 0x2f0) = 36;
    Input* in = &At<Input>(context.data(), 0x38);
    std::mt19937 rnd(5);
    Run r;
    said.clear(), listening = listen, handles = 100;
    At<u64>(bias + kFrame) = 1000;
    const long before = blocks;
    timespec a{}, b{};
    for (int f = 0; f < frames; ++f) {
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &a);
        for (int d = 0; d < draws; ++d) {
            // Every draw has a place of its own in one buffer; now and then something else changes too.
            in[0] = {1, u64(d) * 256, u64(d) * 256 + 128, 8, 256, 41, 0};
            if (listen && rnd() % 6 == 0) in[1 + rnd() % 7] = {rnd() % 2, (rnd() % 3) * 64, (rnd() % 3) * 64, rnd() % 2 ? 8u : 7u, 64, rnd() % 4 + 50, 0};
            render(data.data(), context.data(), 0, 1);
        }
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &b);
        r.ns += (b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec);
        ++At<u64>(bias + kFrame), ++At<u64>(bias + kHalf);
        drop(cache.data());
    }
    r.said = said, r.left = blocks - before, r.ns /= double(frames) * draws;
    return r;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    for (const char* name : {"libc++_shared.so", "libvrapi.so", "libovrplatformloader.so", "libdeviceconfigclient-jni.so"})
        if (dlopen((dir + "/" + name).c_str(), RTLD_NOW | RTLD_GLOBAL) == nullptr) std::printf("%s: %s\n", name, dlerror());
    void* lib = dlopen((dir + "/libr15.so").c_str(), RTLD_NOW);
    if (lib == nullptr) return std::printf("%s\n", dlerror()), 2;
    bias = reinterpret_cast<u64>(dlsym(lib, "_ZNK10NRadEngine10CGDrawData8RenderPSERNS_15SGThreadContextEjj")) - 0x1837198;
    std::printf("loaded; the game's allocator: %p\n", At<void*>(bias + kMemory));
    std::fflush(stdout);
    for (int i = 0; i < 16; ++i) table[i] = reinterpret_cast<void*>(&Free);
    table[2] = reinterpret_cast<void*>(&Alloc), table[3] = reinterpret_cast<void*>(&Realloc), table[6] = reinterpret_cast<void*>(&AllocAligned);
    if (At<void*>(bias + kMemory) == nullptr) {
        static void* memory[128] = {allocator};
        for (auto& m : memory) m = allocator;
        At<void*>(bias + kMemory) = memory;
    }
    pthread_key_t slot;  // where the thread's current allocator is
    pthread_key_create(&slot, nullptr);
    At<u32>(bias + kThreadSlot) = slot;
    reinterpret_cast<void* (*)(void*)>(dlsym(lib, "_ZN10NRadEngine14CMemoryContext10SetCurrentEPNS_10CAllocatorE"))(allocator);
    const u64 vk = bias + kContext;
    At<void*>(vk + 0x2b8) = reinterpret_cast<void*>(&AllocSets), At<void*>(vk + 0x2c0) = reinterpret_cast<void*>(&FreeSets);
    At<void*>(vk + 0x2c8) = reinterpret_cast<void*>(&Update), At<void*>(vk + 0x340) = reinterpret_cast<void*>(&BindPipeline);
    At<void*>(vk + 0x390) = reinterpret_cast<void*>(&BindSets), At<void*>(vk + 0x3a8) = reinterpret_cast<void*>(&Draw);

    const Run was = Go(lib, 200, 500, true);
    double nsWas = 1e9, nsNow = 1e9;
    for (int i = 0; i < 5; ++i) nsWas = std::min(nsWas, Go(lib, 40, 800, false).ns);
    evr::quest::drawset::Install(lib, bias, "/nonexistent");
    const Run now = Go(lib, 200, 500, true);
    const auto counts = evr::quest::drawset::CountsForTest();
    for (int i = 0; i < 5; ++i) nsNow = std::min(nsNow, Go(lib, 40, 800, false).ns);
    const bool same = was.said == now.said && !was.said.empty();
    std::printf("%zu words said to Vulkan, %s; sets shared by %llu of %llu draws, %llu wrong; blocks left %ld and %ld\n", was.said.size(), same ? "the same" : "NOT THE SAME",
                static_cast<unsigned long long>(counts.reused), static_cast<unsigned long long>(counts.draws), static_cast<unsigned long long>(counts.wrong), was.left, now.left);
    std::printf("one draw: %.0f ns as it was, %.0f ns now\n", nsWas, nsNow);
    std::fflush(stdout);
    _exit(same && counts.reused != 0 && counts.wrong == 0 ? 0 : 1);
}
