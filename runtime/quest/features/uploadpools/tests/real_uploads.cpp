// Several threads upload through the functions of a real libr15.so, with a stand-in for Vulkan that notices two threads in one command pool:
// first as Echo is, then with features/uploadpools. Not part of run_device.sh: the library is the game's.
// ./real_uploads FOLDER [seconds [threads of an unchanged Echo]], the folder holds libr15.so and what it needs.
#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "features/fencepool/fencepool_quest.h"
#include "features/uploadpools/uploadpools_quest.h"

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;
struct Pool {
    std::atomic<int> in{0};
};
struct Buffer {
    Pool* pool;
};
struct Fence {
    u64 vk;
    u32 signalled, refs;
};
std::atomic<u64> clashes{0}, uploads{0};
std::atomic<int> pools{0};
Fence fences[128];

int Use(Buffer* b) {
    if (b->pool->in.fetch_add(1) != 0) ++clashes;
    for (volatile int i = 0; i < 40; i = i + 1) {}
    b->pool->in.fetch_sub(1);
    return 0;
}
int Reset(Buffer* b, u32) { return Use(b); }
int Begin(Buffer* b, const void*) { return Use(b); }
int End(Buffer* b) { return Use(b); }
void Copy(Buffer* b, u64, u64, u32, const void*) { Use(b); }
void Barrier(Buffer* b, u32, u32, u32, u32, const void*, u32, const void*, u32, const void*) { Use(b); }
int Submit(u64, u32, const void*, u64) { return ++uploads, 0; }
int FenceOk(u64, u64) { return 0; }
int ResetFences(u64, u32, const u64*) { return 0; }
int Wait(u64, u32, const u64*, u32, u64) { return 0; }
int CreatePool(u64, const void*, const void*, Pool** out) { return *out = new Pool, ++pools, 0; }
void DestroyPool(u64, Pool* p, const void*) { delete p, --pools; }
struct Info {
    u32 type;
    const void* next;
    Pool* pool;
    u32 level, count;
};
int Allocate(u64, const Info* i, Buffer** out) {
    for (u32 k = 0; k < i->count; ++k) out[k] = new Buffer{i->pool};
    return 0;
}

u64 bias;
struct Context {  // SGUploadBufferContext
    u64 slot, buffer, regions, max, heap, count;
};
/// The slot comes back through x8, as the game asks for it.
void Take(Context* c, u64 size) {
    register u64 x0 asm("x0") = 1;
    register u64 x1 asm("x1") = size;
    register u64 x2 asm("x2") = 0;
    register void* x8 asm("x8") = c;
    register u64 x9 asm("x9") = bias + 0x18ebef4;
    asm volatile("blr x9" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x8), "+r"(x9)
                 :: "x3", "x4", "x5", "x6", "x7", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "x30", "memory", "cc",
                    "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23");
}
/// UINT64_MAX: for 2 s no thread got any further.
u64 Run(int threads, double seconds, u64* done) {
    clashes = 0, uploads = 0;
    static std::atomic<bool> stop;
    stop = false;
    std::vector<std::thread> t;
    for (int k = 0; k < threads; ++k)
        t.emplace_back([k] {
            const auto end = reinterpret_cast<void (*)(Context*, void*, u32, u64, u64)>(bias + 0x18eb89c);
            for (u32 seed = 7919 * (k + 1); !stop;) {
                seed = seed * 1103515245 + 12345;
                Context c{};
                Take(&c, 256 + (seed >> 16) % 65536);
                end(&c, nullptr, 7, 0, 256);
                if (seed % 512 == 0) reinterpret_cast<void (*)()>(bias + 0x1888a28)();  // CGUploader::Flush
            }
        });
    u64 last = 0;
    int still = 0;
    for (double at = 0; at < seconds || still > 0; at += 0.1) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        still = uploads == last ? still + 1 : 0;
        last = uploads;
        if (still >= 20) {
            for (auto& x : t) x.detach();
            return *done = last, UINT64_MAX;
        }
    }
    stop = true;
    for (auto& x : t) x.join();
    *done = uploads;
    return clashes;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    const double seconds = argc > 2 ? std::atof(argv[2]) : 4;
    setvbuf(stdout, nullptr, _IONBF, 0);
    for (const char* name : {"libc++_shared.so", "libopenxr_loader.so", "libvrapi.so", "libovrplatformloader.so", "libdeviceconfigclient-jni.so"})
        if (dlopen((dir + "/" + name).c_str(), RTLD_NOW | RTLD_GLOBAL) == nullptr) std::printf("%s: %s\n", name, dlerror());
    void* lib = dlopen((dir + "/libr15.so").c_str(), RTLD_NOW);
    if (lib == nullptr) return std::printf("%s\n", dlerror()), 2;
    bias = reinterpret_cast<u64>(dlsym(lib, "_ZN10NRadEngine16CGRawInterfaceVK8GetFenceEv")) - 0x1888e64;
    char* const table = *reinterpret_cast<char**>(bias + 0x370f360);
    const auto set = [&](unsigned at, auto* f) { *reinterpret_cast<void**>(table + at) = reinterpret_cast<void*>(f); };
    set(0xe8, &Submit), set(0x178, &ResetFences), set(0x180, &FenceOk), set(0x188, &Wait), set(0x2f8, &CreatePool), set(0x300, &DestroyPool);
    set(0x318, &Allocate), set(0x328, &Begin), set(0x330, &End), set(0x338, &Reset), set(0x3d8, &Copy), set(0x448, &Barrier);
    *reinterpret_cast<u32*>(table + 0xb48) = 7, *reinterpret_cast<u64*>(table + 0xb50) = 1;
    // No double fences, or they would be counted too.
    if (const std::string why = evr::quest::fencepool::Change(bias); !why.empty()) return std::printf("fencepool: %s\n", why.c_str()), 2;
    for (int i = 0; i < 128; ++i) reinterpret_cast<Fence**>(bias + 0x379c4d8)[i] = &(fences[i] = {static_cast<u64>(i + 1), 0, 0});
    *reinterpret_cast<u32*>(bias + 0x379b1ac) = 128;
    // As CGUploader::Initialize: one pool, 32 command buffers.
    Pool echo;
    Buffer* was[32];
    const auto slot = [&](int i) -> Buffer*& { return *reinterpret_cast<Buffer**>(bias + 0x379c8d8 + i * 0x38); };
    for (int i = 0; i < 32; ++i) slot(i) = was[i] = new Buffer{&echo};

    u64 n = 0;
    bool good = true;
    const auto say = [&](const char* how, int threads, u64 c) {
        if (c == UINT64_MAX) return (void)std::printf("%s, %d threads: STOOD STILL after %llu uploads\n", how, threads, (unsigned long long)n);
        std::printf("%s, %d threads: %llu uploads, %llu times two threads in one command pool\n", how, threads, (unsigned long long)n, (unsigned long long)c);
    };
    if (argc > 3) {  // Echo as it is, with this many threads; it stands still, so a start of its own
        const u64 c = Run(std::atoi(argv[3]), seconds, &n);
        say("Echo as it is", std::atoi(argv[3]), c);
        _exit(0);
    }
    if (const std::string why = evr::quest::uploadpools::Untangle(bias); !why.empty()) return std::printf("waits: %s\n", why.c_str()), 2;
    u64 c = Run(2, seconds, &n);
    say("only the waits changed", 2, c);
    good = good && c != 0 && c != UINT64_MAX;  // the test must see the shared pool
    good = good && evr::quest::uploadpools::Split(bias) && pools == 32;
    for (int threads : {1, 2, 4, 8}) {
        c = Run(threads, seconds, &n);
        say("all changed", threads, c);
        good = good && c == 0 && n > 1000;
    }
    evr::quest::uploadpools::Join(bias);
    for (int i = 0; i < 32; ++i) good = good && slot(i) == was[i];
    evr::quest::uploadpools::DropPools(bias);
    good = good && pools == 0;
    std::printf("Echo's own command buffers are back, %d pools left\n%s\n", pools.load(), good ? "PASS" : "FAIL");
    _exit(good ? 0 : 1);
}
