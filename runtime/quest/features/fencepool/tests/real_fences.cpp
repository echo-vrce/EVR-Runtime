// Several threads take and give back fences with the functions of a real libr15.so, first as they are, then changed by features/fencepool.
// Not part of run_device.sh: the library is the game's. ./real_fences FOLDER [seconds], the folder holds libr15.so and what it needs.
#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "features/fencepool/fencepool_quest.h"

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;
struct Fence {
    u64 vk;
    u32 signalled, refs;
};
Fence fences[128];
std::atomic<int> users[128];
std::atomic<u64> waits{0};  // on a fence this thread had marked as done: in the game each is up to 300 ms
int Reset(u64, u32, const u64*) { return 0; }
int Wait(u64, u32, const u64*, u32, u64) { return waits.fetch_add(1), 2; }

u64 bias;
Fence** Places() { return reinterpret_cast<Fence**>(bias + 0x379c068 + 0x470); }
u32& Count() { return *reinterpret_cast<u32*>(bias + 0x379b1ac); }

/// How often a thread was handed a fence that another one was using.
u64 Run(int threads, double seconds, u64* taken) {
    for (int i = 0; i < 128; ++i) Places()[i] = &(fences[i] = {static_cast<u64>(i + 1), 0, 0}), users[i] = 0;
    Count() = 128, waits = 0;
    const auto take = reinterpret_cast<Fence* (*)()>(bias + 0x1888e64);
    const auto give = reinterpret_cast<int (*)(Fence*, u32)>(bias + 0x1884d38);
    std::atomic<bool> stop{false};
    std::atomic<u64> twice{0}, all{0};
    std::vector<std::thread> t;
    for (int k = 0; k < threads; ++k)
        t.emplace_back([&, k] {
            u64 n = 0;
            for (u32 seed = 7919 * (k + 1); !stop; ++n) {
                Fence* mine[4];
                seed = seed * 1103515245 + 12345;
                int many = 1 + (seed >> 16) % 4;
                for (int i = 0; i < many; ++i) {
                    mine[i] = take();
                    if (mine[i] == nullptr) {  // all lost: the game crashes here
                        stop = true, many = i;
                        break;
                    }
                    if (users[mine[i] - fences].fetch_add(1) != 0) ++twice;
                }
                for (int i = 0; i < many; ++i) {
                    users[mine[i] - fences].fetch_sub(1);
                    mine[i]->signalled = 1, mine[i]->refs = 1;
                    give(mine[i], 1);
                }
            }
            all += n;
        });
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    stop = true;
    for (auto& x : t) x.join();
    *taken = all;
    return twice;
}
/// After a run every fence must lie in the stack once.
int Lost() {
    std::vector<int> seen(128);
    for (u32 i = 0; i < Count() && i < 128; ++i)
        if (Places()[i] != nullptr) ++seen[Places()[i] - fences];
    int lost = 0;
    for (int n : seen) lost += n != 1;
    return lost;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    const double seconds = argc > 2 ? std::atof(argv[2]) : 5;
    setvbuf(stdout, nullptr, _IONBF, 0);
    for (const char* name : {"libc++_shared.so", "libopenxr_loader.so", "libvrapi.so", "libovrplatformloader.so", "libdeviceconfigclient-jni.so"})
        if (dlopen((dir + "/" + name).c_str(), RTLD_NOW | RTLD_GLOBAL) == nullptr) std::printf("%s: %s\n", name, dlerror());
    void* lib = dlopen((dir + "/libr15.so").c_str(), RTLD_NOW);
    if (lib == nullptr) return std::printf("%s\n", dlerror()), 2;
    bias = reinterpret_cast<u64>(dlsym(lib, "_ZN10NRadEngine16CGRawInterfaceVK8GetFenceEv")) - 0x1888e64;
    // The functions find the table through a pointer at libr15+0x370f360.
    char* const table = *reinterpret_cast<char**>(bias + 0x370f360);
    *reinterpret_cast<void**>(table + 0x178) = reinterpret_cast<void*>(&Reset);
    *reinterpret_cast<void**>(table + 0x188) = reinterpret_cast<void*>(&Wait);
    u64 n = 0;
    for (int threads : {2, 4}) {
        const u64 twice = Run(threads, seconds, &n);
        std::printf("Echo as it is, %d threads: %llu rounds, %llu times a fence that was in use, %llu waits for nothing; %d of 128 fences lost or double\n", threads,
                    static_cast<unsigned long long>(n), static_cast<unsigned long long>(twice), static_cast<unsigned long long>(waits.load()), Lost());
    }
    for (int i = 0; i < 128; ++i) Places()[i] = nullptr;
    const std::string why = evr::quest::fencepool::Change(bias);
    if (!why.empty()) return std::printf("not changed: %s\n", why.c_str()), 2;
    bool good = true;
    for (int threads : {1, 2, 4, 8}) {
        const u64 twice = Run(threads, seconds, &n);
        const int lost = Lost();
        good = good && twice == 0 && lost == 0 && waits == 0;
        std::printf("changed, %d threads: %llu rounds, %llu times a fence that was in use, %llu waits for nothing; %d of 128 fences lost or double\n", threads,
                    static_cast<unsigned long long>(n), static_cast<unsigned long long>(twice), static_cast<unsigned long long>(waits.load()), lost);
    }
    std::printf(good ? "PASS\n" : "FAIL\n");
    _exit(good ? 0 : 1);
}
