#include "features/permissions/permissions_quest.h"

#include <android/looper.h>
#include <android/native_activity.h>
#include <jni.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <vector>

#include "features/permissions/permission_wait.h"
#include "hook/hook.h"
#include "log/log.h"

namespace evr::quest::permissions {
namespace {

constexpr std::uint64_t kOnCreateAt = 0xf78cb4;  // ANativeActivity_onCreate, 512 bytes
constexpr std::uint32_t kOnCreateFirst = 0xd10203ff;
constexpr const char* kWanted[] = {"android.permission.RECORD_AUDIO", "android.permission.READ_EXTERNAL_STORAGE",
                                   "android.permission.WRITE_EXTERNAL_STORAGE"};

Create g_game = nullptr;

/// Everything below runs on the app's main thread.
struct Held {
    ANativeActivity* activity;
    Create game;
    std::vector<char> saved;
    Wait wait;
    int timer = -1;
    bool started = false, resumed = false, focus = false;
    ANativeWindow* window = nullptr;
    AInputQueue* input = nullptr;
};
Held* g_held = nullptr;

std::uint64_t NowMs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<std::uint64_t>(t.tv_sec) * 1000 + static_cast<std::uint64_t>(t.tv_nsec) / 1000000;
}

bool Threw(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

std::vector<const char*> Missing(JNIEnv* env, jobject activity) {
    std::vector<const char*> out;
    if (env->PushLocalFrame(16) != 0) return Threw(env), out;
    const jmethodID check = env->GetMethodID(env->GetObjectClass(activity), "checkSelfPermission", "(Ljava/lang/String;)I");
    if (!Threw(env) && check != nullptr)
        for (const char* name : kWanted) {
            const jint granted = env->CallIntMethod(activity, check, env->NewStringUTF(name));
            if (!Threw(env) && granted != 0) out.push_back(name);
        }
    env->PopLocalFrame(nullptr);
    return out;
}

bool Ask(JNIEnv* env, jobject activity, const std::vector<const char*>& names) {
    if (env->PushLocalFrame(16) != 0) return Threw(env), false;
    const jmethodID ask = env->GetMethodID(env->GetObjectClass(activity), "requestPermissions", "([Ljava/lang/String;I)V");
    bool ok = !Threw(env) && ask != nullptr;
    jobjectArray list = ok ? env->NewObjectArray(static_cast<jsize>(names.size()), env->FindClass("java/lang/String"), nullptr) : nullptr;
    ok = !Threw(env) && list != nullptr;
    for (std::size_t i = 0; ok && i < names.size(); ++i)
        env->SetObjectArrayElement(list, static_cast<jsize>(i), env->NewStringUTF(names[i]));
    if (ok) env->CallVoidMethod(activity, ask, list, 1);
    ok = !Threw(env) && ok;
    env->PopLocalFrame(nullptr);
    return ok;
}

/// Activity.mHasCurrentPermissionsRequest; -1 where Android does not have or show it.
int Asking(JNIEnv* env, jobject activity) {
    if (env->PushLocalFrame(8) != 0) return Threw(env), -1;
    int r = -1;
    const jclass c = env->FindClass("android/app/Activity");
    if (!Threw(env) && c != nullptr) {
        const jfieldID f = env->GetFieldID(c, "mHasCurrentPermissionsRequest", "Z");
        if (!Threw(env) && f != nullptr) r = env->GetBooleanField(activity, f) ? 1 : 0;
    }
    env->PopLocalFrame(nullptr);
    return r;
}

void LetGo() {
    if (g_held->timer >= 0) {
        if (ALooper* l = ALooper_forThread()) ALooper_removeFd(l, g_held->timer);
        close(g_held->timer);
    }
    delete g_held;
    g_held = nullptr;
}

/// The game, and everything Android told its window while it waited, in Android's order.
void StartGame() {
    const Held h = *g_held;
    LetGo();
    ANativeActivityCallbacks* const c = h.activity->callbacks;
    std::memset(c, 0, sizeof *c);
    h.game(h.activity, h.saved.empty() ? nullptr : const_cast<char*>(h.saved.data()), h.saved.size());
    if (h.started && c->onStart != nullptr) c->onStart(h.activity);
    if (h.resumed && c->onResume != nullptr) c->onResume(h.activity);
    if (h.input != nullptr && c->onInputQueueCreated != nullptr) c->onInputQueueCreated(h.activity, h.input);
    if (h.window != nullptr && c->onNativeWindowCreated != nullptr) c->onNativeWindowCreated(h.activity, h.window);
    if (h.focus && c->onWindowFocusChanged != nullptr) c->onWindowFocusChanged(h.activity, 1);
}

int Tick(int fd, int, void*) {
    std::uint64_t times;
    if (read(fd, &times, sizeof times) < 0 || g_held == nullptr) return g_held != nullptr;
    JNIEnv* const env = g_held->activity->env;
    const jobject me = g_held->activity->clazz;
    const std::size_t missing = Missing(env, me).size();
    if (!g_held->wait.Done({missing == 0, Asking(env, me), g_held->resumed}, NowMs())) return 1;
    log::Log("permissions: answered, %zu not granted; the game starts", missing);
    StartGame();
    return 0;
}

}  // namespace

void OnCreate(ANativeActivity* activity, void* saved, std::size_t size, Create game) {
    if (g_held != nullptr) LetGo();  // an activity that is gone
    const std::vector<const char*> missing = Missing(activity->env, activity->clazz);
    if (missing.empty()) return game(activity, saved, size);
    ALooper* const looper = ALooper_forThread();
    const int timer = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    const itimerspec every{{0, 200000000}, {0, 200000000}};
    if (looper == nullptr || timer < 0 || timerfd_settime(timer, 0, &every, nullptr) != 0 ||
        ALooper_addFd(looper, timer, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, &Tick, nullptr) != 1) {
        if (timer >= 0) close(timer);
        log::Log("permissions: cannot wait for an answer: not asked");
        return game(activity, saved, size);
    }
    g_held = new Held;
    g_held->activity = activity;
    g_held->game = game;
    g_held->timer = timer;
    if (saved != nullptr) g_held->saved.assign(static_cast<char*>(saved), static_cast<char*>(saved) + size);
    ANativeActivityCallbacks* const c = activity->callbacks;
    c->onStart = [](ANativeActivity*) { if (g_held) g_held->started = true; };
    c->onResume = [](ANativeActivity*) { if (g_held) g_held->resumed = true; };
    c->onPause = [](ANativeActivity*) { if (g_held) g_held->resumed = false; };
    c->onStop = [](ANativeActivity*) { if (g_held) g_held->started = false; };
    c->onDestroy = [](ANativeActivity*) { if (g_held) LetGo(); };
    c->onWindowFocusChanged = [](ANativeActivity*, int has) { if (g_held) g_held->focus = has != 0; };
    c->onNativeWindowCreated = [](ANativeActivity*, ANativeWindow* w) { if (g_held) g_held->window = w; };
    c->onNativeWindowDestroyed = [](ANativeActivity*, ANativeWindow*) { if (g_held) g_held->window = nullptr; };
    c->onInputQueueCreated = [](ANativeActivity*, AInputQueue* q) { if (g_held) g_held->input = q; };
    c->onInputQueueDestroyed = [](ANativeActivity*, AInputQueue*) { if (g_held) g_held->input = nullptr; };
    if (!Ask(activity->env, activity->clazz, missing)) {
        log::Log("permissions: Android cannot be asked; the game starts");
        return StartGame();
    }
    log::Log("permissions: %zu missing, Android asks; the game waits", missing.size());
}

void Hook(const std::string& root, std::uint64_t bias) {
    if (g_game != nullptr) return;
    if (access((root + "/evr-off-permissions").c_str(), F_OK) == 0) return log::Log("permissions: off by file");
    void* const at = reinterpret_cast<void*>(bias + kOnCreateAt);
    std::uint32_t first = 0;
    std::memcpy(&first, at, sizeof first);
    if (first != kOnCreateFirst) return log::Log("permissions: not the known game library: not asked");
    void (*const detour)(ANativeActivity*, void*, std::size_t) = [](ANativeActivity* a, void* s, std::size_t n) { OnCreate(a, s, n, g_game); };
    void* before = nullptr;
    const hook::Result r = hook::Install(at, reinterpret_cast<void*>(detour), &before);
    g_game = reinterpret_cast<Create>(before);
    log::Log("permissions: %s", r.ok ? "looked at before the game starts" : ("not asked: " + r.reason).c_str());
}

}  // namespace evr::quest::permissions
