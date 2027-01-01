// The loading hook in Alloc of a real libr15.so; only the file's loading is ours. Not part of run_device.sh: the library is the game's.
// ./real_load FOLDER, which holds libr15.so and what it needs.
#include <dlfcn.h>
#include <link.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "features/effects/effect_load_quest.h"

using namespace evr::quest::effects;
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

namespace {
std::atomic<u32> lock{1};
std::atomic<int> given{0}, back{0}, inside{0};
std::atomic<bool> go{false};
std::atomic<u32> seen{7};
void* Give(void*, u64 n) { return ++given, calloc(1, n); }
void Back(void*, void* p) { ++back, free(p); }
void* table[16];
struct { void** vtable = table; } allocator;
u32 Load(u8*, u64 name) {
    ++inside, seen = lock.load();
    while (name == 9 && !go) usleep(100);
    return --inside, 0;
}
int bad = 0;
void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "BAD ", what), bad += !ok; }
}  // namespace

int main(int, char** a) {
    for (const char* n : {"c++_shared", "deviceconfigclient-jni", "openxr_loader", "vrapi", "ovrplatformloader"})
        if (dlopen((std::string(a[1]) + "/lib" + n + ".so").c_str(), RTLD_NOW | RTLD_GLOBAL) == nullptr)  // for a linker that does not look there
            printf("%s\n", dlerror());
    void* lib = dlopen((std::string(a[1]) + "/libr15.so").c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (lib == nullptr) return printf("%s\n", dlerror()), 1;
    void* at = dlsym(lib, "_ZN10NRadEngine22CParticleEffectManager5AllocENS_9CSymbol64E");
    const u64 bias = reinterpret_cast<u64>(at) - 0x25eeeec;
    Check(InstallLoad(lib, bias), "the code is the known one, and hooked");
    LoadGame g;
    g.load = &Load, g.ready = [](u64 name) { return name == 3; }, g.allocReturn = bias + 0x25ef038, g.waitMs = 50;
    SetLoadForTest(g);
    table[2] = reinterpret_cast<void*>(&Give), table[7] = reinterpret_cast<void*>(&Back);
    alignas(16) u8 manager[0x100] = {};
    *reinterpret_cast<void**>(manager + 0x10) = &lock, *reinterpret_cast<void**>(manager + 0x18) = &allocator;
    const auto alloc = reinterpret_cast<u8* (*)(u8*, u64)>(at);
    Check(alloc(manager, 1) != nullptr && seen == 0 && lock == 1, "a new effect loads with the lock free");
    Check(alloc(manager, 3) != nullptr && seen == 1 && lock == 1, "a loaded one keeps it");
    std::thread first([&] {
        Check(alloc(manager, 9) != nullptr, "the first loading ends");
        lock = 0;
    });
    while (inside == 0) usleep(100);
    for (u32 free = 0; !lock.compare_exchange_weak(free, 1); free = 0) {}
    const int gave = given, got = back;
    Check(alloc(manager, 2) == nullptr && given == gave + 1 && back == got + 1 && lock == 1, "a second one gives up by Alloc's own way out");
    lock = 0, go = true;
    first.join();
    printf("%s\n", bad == 0 ? "all right" : "FAILED");
    fflush(stdout);
    _exit(bad);
}
