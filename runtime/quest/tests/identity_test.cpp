// The unknown-build rule, tested off the game. Loads <dir>/libr15.so (tests/fake_libr15.cpp: a library with the
// game library's NAME but another md5 and build id), then evr-runtime.so the way the loader does, calls
// EvrRuntimeStart and waits for the game thread. Expected on stderr (EVR_LOG_STDERR=1, EVR_ROOT=<dir>):
//   [EVR] libr15 base=... md5=<not 2b58d424...> ...
//   [EVR] libr15 is not the known build (...); installing nothing
// and NO "symbols", "hook <label> ok", "friends pins" or "hooks n/m installed" line. The program also checks that the
// fake library's first instruction is unchanged afterwards (nothing was patched there).
// Usage: identity_test <dir>   (dir holds libr15.so and evr-runtime.so)
#include <dlfcn.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    void* fake = dlopen((dir + "/libr15.so").c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!fake) return std::printf("dlopen fake libr15 failed: %s\n", dlerror()), 2;
    void* marker = dlsym(fake, "evr_fake_r15_marker");
    uint32_t before = 0, after = 0;
    if (marker) std::memcpy(&before, marker, 4);
    void* h = dlopen((dir + "/evr-runtime.so").c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) return std::printf("dlopen runtime failed: %s\n", dlerror()), 3;
    auto start = reinterpret_cast<int (*)(const char*)>(dlsym(h, "EvrRuntimeStart"));
    if (!start) return std::printf("no EvrRuntimeStart\n"), 4;
    const int rc = start(nullptr);
    sleep(3);  // the game thread finds libr15.so at once (it is already loaded) and decides
    if (marker) std::memcpy(&after, marker, 4);
    std::printf("identity_test: EvrRuntimeStart returned %d; fake libr15 first word before=%08x after=%08x %s\n", rc,
                before, after, before == after ? "unchanged" : "CHANGED");
    return rc == 0 && before == after ? 0 : 1;
}
