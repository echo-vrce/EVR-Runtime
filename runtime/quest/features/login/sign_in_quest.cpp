// The browser is opened by the game's own CSysJava::OpenHyperlink: an ACTION_VIEW intent for an http(s) address, with
// Activity.startActivityIfNeeded. It attaches the calling thread to Java and leaves it attached, and Android ends the
// process when such a thread ends: ours is detached again here.
#include "features/login/sign_in_quest.h"

#include <jni.h>

#include "features/login/login_pins.h"
#include "features/login/login_quest.h"
#include "log/log.h"
#include "login/sign_in.h"
#include "login/sign_in_card.h"

namespace evr::quest::login {
namespace {

BrowserCalls g_calls;

bool Open(const char* address) { return OpenInBrowser(g_calls, address); }

}  // namespace

bool OpenInBrowser(const BrowserCalls& calls, const char* address) {
    if (calls.env == nullptr || calls.open == nullptr) return false;
    auto* env = static_cast<JNIEnv*>(calls.env());
    JavaVM* vm = nullptr;
    if (env == nullptr || env->GetJavaVM(&vm) != JNI_OK || vm == nullptr) return false;
    bool ok = calls.open(address) != 0;
    if (env->ExceptionCheck()) {  // no browser takes the address
        env->ExceptionClear();
        ok = false;
    }
    vm->DetachCurrentThread();
    return ok;
}

void InstallSignIn(void* libr15, std::uint64_t bias) {
    if (!Acts()) return;
    g_calls.env = reinterpret_cast<void* (*)()>(ResolvePin(libr15, bias, pins::kJniEnv));
    g_calls.open = reinterpret_cast<unsigned (*)(const char*)>(ResolvePin(libr15, bias, pins::kOpenHyperlink));
    if (g_calls.env == nullptr || g_calls.open == nullptr) return log::Log("login: no browser call: no SIGN IN button");
    evr_sign_in::InstallCard({true, &Open, nullptr});
    log::Log("login: SIGN IN button ready");
}

}  // namespace evr::quest::login
