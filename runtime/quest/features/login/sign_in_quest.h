// The SIGN IN button on the login-failed page, Quest half: the headset's browser. What the button is: login/sign_in.h;
// when it shows: login/sign_in_card.h; login_quest.cpp says which failure it is for.
#pragma once

#include <cstdint>

namespace evr::quest::login {

/// game.cpp, after the friends panel and the updates card. Nothing when the login feature does not act.
void InstallSignIn(void* libr15, std::uint64_t bias);

/// The game's own calls (sign_in_quest.cpp says what they do); for tests.
struct BrowserCalls {
    void* (*env)() = nullptr;                // CSysJava::JNI: this thread's JNIEnv, the thread attached to Java
    unsigned (*open)(const char*) = nullptr;  // CSysJava::OpenHyperlink
};
bool OpenInBrowser(const BrowserCalls& calls, const char* address);

}  // namespace evr::quest::login
