// Loads evr-runtime.so the way libevr_loader.so does (dlopen + dlsym "EvrRuntimeStart") and calls it.
// Usage: runtime_start_test <path/to/evr-runtime.so>. Set EVR_LOG_STDERR=1 to see the [EVR] lines on stderr.
#include <dlfcn.h>

#include <cstdio>

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "./evr-runtime.so";
    void* h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        std::printf("dlopen failed: %s\n", dlerror());
        return 2;
    }
    auto start = reinterpret_cast<int (*)(const char*)>(dlsym(h, "EvrRuntimeStart"));
    if (!start) {
        std::printf("no EvrRuntimeStart\n");
        return 3;
    }
    const int rc = start(nullptr);
    std::printf("runtime_start_test: EvrRuntimeStart returned %d\n", rc);
    return rc;
}
