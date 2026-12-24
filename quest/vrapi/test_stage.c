// The fixed libvrapi.so on a device or emulator (test_stage.sh): test_stage <kind>. The loader is a stand-in in this
// program's folder (FAKE_LOADER part), the libraries from outside are too (OUTSIDE part). Exit code: failed checks.
#include <stddef.h>
#include <string.h>
#ifdef FAKE_LOADER
#include <stdlib.h>
void* g_vm;
size_t EvrFind(const char* name, char* buf, size_t cap) {
    const char* p = strcmp(name, "libvrapi.so") == 0 ? getenv("OUTSIDE") : NULL;
    if (!p) return 0;
    if (strlen(p) < cap) strcpy(buf, p);
    return strlen(p);
}
void EvrSetJavaVm(void* vm) { g_vm = vm; }
#else
#include <dlfcn.h>
#include <stdio.h>
static int g_fail;
static void check(const char* what, int ok) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    g_fail += !ok;
}
int main(int argc, char** argv) {
    if (argc < 3) return printf("test_stage <kind> <folder>\n"), 2;
    const char* kind = argv[1];
    // By path first, as Android's app loader would find them by name: the emulator's arm64 linker takes no search path.
    static const char* const first[] = {"libevr_loader.so", "libopenxr_loader.so", "libevr_vrapi.so"};
    char at[256];
    for (int i = 0; i < 3; ++i) {
        snprintf(at, sizeof at, "%s/%s", argv[2], first[i]);
        if (!dlopen(at, RTLD_NOW | RTLD_GLOBAL)) return printf("FAIL %s\n", dlerror()), 1;
    }
    snprintf(at, sizeof at, "%s/libvrapi.so", argv[2]);
    void* h = dlopen(at, RTLD_NOW);
    if (!h) return printf("FAIL %s\n", dlerror()), 1;
    long long (*many)(long long, long long, long long, long long, long long, long long, long long, long long, long long) =
        (void*)dlsym(h, "vrapi_GetSystemStatusInt");
    double (*now)(void) = (void*)dlsym(h, "vrapi_GetTimeInSeconds");
    int (*onload)(void*, void*) = (void*)dlsym(h, "JNI_OnLoad");
    void** vm = dlsym(dlopen("libevr_loader.so", RTLD_NOW), "g_vm");
    check("symbols", many && now && onload && vm);
    if (g_fail) return g_fail;
    const int outside = strcmp(kind, "outside") == 0;
    if (outside) check("outside: every argument arrives", many(1, 2, 3, 4, 5, 6, 7, 8, 9) == 123456789);
    else check("baseline: the shim's clock", now() > 1.0);
    if (outside) {  // as EchoCombat's scripts do
        const char* page = dlsym(RTLD_DEFAULT, "re33_ec_page");
        check("outside: its shared page is found by any library", page && strcmp(page, "page") == 0);
    }
    check("onload", onload((void*)0x1230, NULL) >= 0x10001 && *vm == (void*)0x1230);
    printf("%s: %d failed\n", kind, g_fail);
    return g_fail;
}
#endif
