// The APK's libvrapi.so: it never changes, and hands every VrApi call to the library that does the work.
//
//   1. libvrapi.so of the installed version or of a CDN pack in use (EchoCombat's), found by the loader (EvrFind)
//   2. else libevr_vrapi.so in the APK, the OpenXR shim (shim/)
//
// The game links to libvrapi.so, and this one links to libevr_loader.so: so the loader and the runtime start before
// libr15.so is there, without editing any of the game's libraries. gen_stage.py writes one jump per export and the table.
#include <android/log.h>
#include <dlfcn.h>
#include <jni.h>
#include <stddef.h>
#include <string.h>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "EVR", "[EVR.VRAPI] " __VA_ARGS__)

extern const char* const evr_stage_names[];  // generated
extern const int evr_stage_count;
__attribute__((visibility("hidden"))) extern void* evr_stage_table[];

size_t EvrFind(const char* name, char* buf, size_t cap);
void EvrSetJavaVm(void* vm);

static void* g_inner;

static long long Missing(void) {
    static int said;
    if (!said) said = 1, LOG("a VrApi function the library in use does not have was called");
    return 0;
}

// A library that lacks a function the game calls is not used at all.
static int Use(void* h, const char* what) {
    static const char* const kNeeded[] = {  // what libr15.so imports
        "vrapi_BeginFrame", "vrapi_CreateSystemVulkan", "vrapi_CreateTextureSwapChain3", "vrapi_DestroySystemVulkan",
        "vrapi_DestroyTextureSwapChain", "vrapi_EnterVrMode", "vrapi_EnumerateInputDevices",
        "vrapi_GetCurrentInputState", "vrapi_GetDeviceExtensionsVulkan", "vrapi_GetInputDeviceCapabilities",
        "vrapi_GetInputTrackingState", "vrapi_GetInstanceExtensionsVulkan", "vrapi_GetPredictedDisplayTime",
        "vrapi_GetPredictedTracking2", "vrapi_GetPropertyInt", "vrapi_GetSystemPropertyFloat",
        "vrapi_GetSystemPropertyFloatArray", "vrapi_GetSystemPropertyInt", "vrapi_GetSystemStatusInt",
        "vrapi_GetTextureSwapChainBufferFoveationVulkan", "vrapi_GetTextureSwapChainBufferVulkan",
        "vrapi_GetTextureSwapChainLength", "vrapi_GetTimeInSeconds", "vrapi_Initialize", "vrapi_LeaveVrMode",
        "vrapi_PollEvent", "vrapi_SetClockLevels", "vrapi_SetDisplayRefreshRate", "vrapi_SetExtraLatencyMode",
        "vrapi_SetHapticVibrationBuffer", "vrapi_SetPropertyInt", "vrapi_ShowSystemUI", "vrapi_Shutdown",
        "vrapi_SubmitFrame2", "vrapi_WaitFrame"};
    for (size_t i = 0; i < sizeof kNeeded / sizeof *kNeeded; ++i)
        if (!dlsym(h, kNeeded[i])) return LOG("%s has no %s: not used", what, kNeeded[i]), 0;
    int missing = 0;
    for (int i = 0; i < evr_stage_count; ++i) {
        void* f = dlsym(h, evr_stage_names[i]);
        evr_stage_table[i] = f ? f : (void*)&Missing;
        missing += !f;
    }
    LOG("%s: %d of %d functions", what, evr_stage_count - missing, evr_stage_count);
    g_inner = h;
    return 1;
}

__attribute__((constructor)) static void Start(void) {
    for (int i = 0; i < evr_stage_count; ++i) evr_stage_table[i] = (void*)&Missing;
    char path[1024];
    const size_t n = EvrFind("libvrapi.so", path, sizeof path);
    if (n > 0 && n < sizeof path) {
        // Global: EchoCombat's scripts find its shared page (re33_ec_page) with dlsym(RTLD_DEFAULT), which skips local ones.
        void* h = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
        if (h && Use(h, "libvrapi.so from outside the APK")) return;
        if (!h) LOG("libvrapi.so from outside the APK did not load: %s", dlerror());
    }
    void* h = dlopen("libevr_vrapi.so", RTLD_NOW | RTLD_LOCAL);
    if (h) Use(h, "libevr_vrapi.so");
    else LOG("libevr_vrapi.so did not load: %s", dlerror());
}

JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void* reserved) {
    EvrSetJavaVm(vm);
    jint (*inner)(JavaVM*, void*) = g_inner ? (jint(*)(JavaVM*, void*))dlsym(g_inner, "JNI_OnLoad") : NULL;
    if (inner && inner != &JNI_OnLoad) return inner(vm, reserved);
    return JNI_VERSION_1_6;
}
