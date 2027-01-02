#include "features/framewait/framewait_quest.h"

#include <dlfcn.h>

#include "features/arena/in_arena.h"
#include "features/framewait/ahead.h"
#include "game/switches.h"
#include "hook/import_hook.h"
#include "hook/openxr_users.h"
#include "log/log.h"

namespace evr::quest::framewait {
namespace {

using i32 = std::int32_t;
using u64 = std::uint64_t;
using ull = unsigned long long;

bool g_on = false;
Ahead* g_ahead = nullptr;  // made before the first hook, never freed: its thread uses it
std::atomic<i32 (*)(u64, const void*)> g_begin{nullptr};
std::atomic<i32 (*)(u64)> g_endSession{nullptr}, g_destroySession{nullptr};

i32 DWaitFrame(u64 session, const void* info, FrameState* state) {
    const i32 r = g_ahead->Wait(session, info, state);
    const Counts& c = g_ahead->Seen();
    if (c.frames == 900 || c.frames % 9000 == 0)
        log::Log("framewait: %llu frames, %llu waited for ahead, %llu of them ready in time%s", static_cast<ull>(c.frames), static_cast<ull>(c.ahead),
                 static_cast<ull>(c.ready), g_ahead->Off() ? "; off: the headset refused it" : "");
    return r;
}

i32 DBeginFrame(u64 session, const void* info) {
    const i32 r = g_begin.load()(session, info);
    if (r >= 0) g_ahead->Begun(session, !arena::Here());  // Echo Arena waits as Echo does
    return r;
}

void Drop() {
    if (!g_ahead->Drop()) log::Log("framewait: off: a wait did not end before the session");
}
i32 DEndSession(u64 session) { return Drop(), g_endSession.load()(session); }
i32 DDestroySession(u64 session) { return Drop(), g_destroySession.load()(session); }

}  // namespace

void Prepare(const std::string& root) {
    g_on = switches::Decide(root, "framewait").stageB;
    if (!g_on) log::Log("framewait: off (evr-off-framewait or evr-look-framewait)");
}

void HookVrapi() {
    static bool done = false;
    if (!g_on || done) return;  // the loader calls again when more libraries are in; one library runs on OpenXR
    void* xr = dlopen("libopenxr_loader.so", RTLD_NOW | RTLD_NOLOAD);
    if (xr == nullptr) return log::Log("framewait: off: no OpenXR loader in this process");
    const auto wait = reinterpret_cast<WaitFn>(dlsym(xr, "xrWaitFrame"));
    g_begin.store(reinterpret_cast<i32 (*)(u64, const void*)>(dlsym(xr, "xrBeginFrame")));
    g_endSession.store(reinterpret_cast<i32 (*)(u64)>(dlsym(xr, "xrEndSession")));
    g_destroySession.store(reinterpret_cast<i32 (*)(u64)>(dlsym(xr, "xrDestroySession")));
    if (wait == nullptr || g_begin.load() == nullptr || g_endSession.load() == nullptr || g_destroySession.load() == nullptr)
        return log::Log("framewait: off: the OpenXR loader lacks a function");
    if (g_ahead == nullptr) g_ahead = new Ahead(wait);
    for (const std::string& lib : hook::VrapiLibraries()) {
        void* before = nullptr;
        const char* l = lib.c_str();
        // xrBeginFrame, which starts a wait ahead, goes last: without it the others pass every call on.
        if (!hook::HookImport(l, "xrWaitFrame", reinterpret_cast<void*>(&DWaitFrame), &before).ok) continue;
        done = true;
        hook::Result r = hook::ChainImport(l, "xrEndSession", reinterpret_cast<void*>(&DEndSession), &before);
        if (r.ok) g_endSession.store(reinterpret_cast<i32 (*)(u64)>(before)), r = hook::ChainImport(l, "xrDestroySession", reinterpret_cast<void*>(&DDestroySession), &before);
        if (r.ok) g_destroySession.store(reinterpret_cast<i32 (*)(u64)>(before)), r = hook::ChainImport(l, "xrBeginFrame", reinterpret_cast<void*>(&DBeginFrame), &before);
        if (r.ok) g_begin.store(reinterpret_cast<i32 (*)(u64, const void*)>(before));
        return log::Log("framewait: %s", r.ok ? "on" : r.reason.c_str());
    }
    log::Log("framewait: no VrApi library on OpenXR yet");
}

}  // namespace evr::quest::framewait
