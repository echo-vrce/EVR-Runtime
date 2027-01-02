// The SIGN IN button on the Quest without the game: the shared card (login/sign_in_card.cpp) on the events of
// features/actors with a stand-in menu, and the browser call with a stand-in Java.
#include <gtest/gtest.h>
#include <jni.h>

#include <atomic>
#include <chrono>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "evr/core.h"
#include "evr/events.h"
#include "evr/resources.h"
#include "evr/ui_text.h"
#include "features/actors/actors_quest.h"
#include "features/actors/tests/fake_spaces.h"
#include "features/login/login_quest.h"
#include "features/login/sign_in_quest.h"
#include "login/sign_in.h"
#include "login/sign_in_card.h"

namespace si = evr_sign_in;
namespace a = evr::quest::actors;
namespace lq = evr::quest::login;
using u64 = std::uint64_t;

// ---- stand-ins ----
void evr::Log(LogLevel, const char*, ...) {}
static std::vector<u64> g_edited;
bool evr::RegisterResourceTransform(std::uint64_t, std::uint64_t name, ResourceTransform, void*, const char*) {
    g_edited.push_back(name);
    return true;
}
static std::map<u64, std::string> g_texts;
evr::UiTextResult evr::PostUiText(std::uint64_t actor, std::uint64_t item, const std::string& text) {
    EXPECT_EQ(actor, si::kCard);
    g_texts[item] = text;
    return {};
}
static bool g_acts = true;
static void* g_env = nullptr;
static void* g_open = nullptr;
bool lq::Acts() { return g_acts; }
void* lq::ResolvePin(void*, std::uint64_t, const evr::quest::game::Pin& pin) {
    return std::string(pin.label) == "JniEnv" ? g_env : g_open;
}

// ---- Java ----
static int g_detached;
static bool g_exception;
static jint GetVm(JNIEnv*, JavaVM** vm);
static jboolean Check(JNIEnv*) { return g_exception; }
static void Clear(JNIEnv*) { g_exception = false; }
static jint Detach(JavaVM*) { return ++g_detached, JNI_OK; }
struct Java {
    JNINativeInterface env{};
    JNIInvokeInterface vm{};
    JNIEnv e{};
    JavaVM v{};
    Java() {
        env.GetJavaVM = &GetVm, env.ExceptionCheck = &Check, env.ExceptionClear = &Clear;
        vm.DetachCurrentThread = &Detach;
        e.functions = &env, v.functions = &vm;
    }
};
static Java g_java;
static jint GetVm(JNIEnv*, JavaVM** vm) { return *vm = &g_java.v, JNI_OK; }
static void* Env() { return &g_java.e; }
static std::atomic<int> g_opened{0};
static std::string g_page;
static unsigned g_answer = 1;
static unsigned Open(const char* page) {
    g_page = page;
    ++g_opened;
    return g_answer;
}

// ---- the menu ----
static std::vector<std::string> g_switched;
static void Enable(void*, u64 ident) { g_switched.push_back("on " + std::to_string(ident & 0xFFFF)); }
static void Disable(void*, u64 ident) { g_switched.push_back("off " + std::to_string(ident & 0xFFFF)); }
static void Send(void*, const void*, std::uint32_t) {}

class SignInCard : public ::testing::Test {
protected:
    enum { kOther, kCardAt, kBoxAt };
    fake::Space menu{{0x11, si::kCard, si::kTextBox}, 1};
    void SetUp() override {
        a::ResetForTests();
        a::InstallAt({&Enable, &Disable, &Send});
        si::ResetCardForTests(true);
        g_edited.clear(), g_texts.clear(), g_switched.clear();
        g_opened = 0, g_detached = 0, g_exception = false, g_answer = 1, g_acts = true;
        g_env = reinterpret_cast<void*>(&Env), g_open = reinterpret_cast<void*>(&Open);
        lq::InstallSignIn(nullptr, 0);
    }
    /// What the game would get: the event's actor word after the gates and listeners.
    u64 Event(u64 symbol, u64 actor) {
        u64 ev[5] = {symbol, 1, actor, ~0ULL, 0};
        EXPECT_TRUE(a::EventScope().Dispatch(menu.at(), reinterpret_cast<u64>(ev)));
        return ev[2];
    }
    u64 Event(u64 symbol, int at) { return Event(symbol, evr::SenderWord(static_cast<std::uint16_t>(at))); }
    static void Frames(int n) {
        while (n-- > 0) si::CardFrame();
    }
    static void WaitOpened(int n) {
        for (int i = 0; i < 400 && (g_opened < n || g_detached < n); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
};

TEST_F(SignInCard, OffOnEveryPageUntilALinkFailure) {
    EXPECT_EQ(g_edited.size(), si::kEdits.size());
    for (const u64 name : g_edited) EXPECT_TRUE(name == si::kQuestLevel || name == si::kCanvas);
    Event(si::kElementOff, kCardAt);  // the menu loads: all its pages close
    Frames(3);
    EXPECT_EQ(g_switched, std::vector<std::string>{"off 1"});
    si::CardFailed("");  // a ban
    Event(si::kElementOn, kCardAt);
    Frames(3);
    EXPECT_FALSE(si::CardShown());
    EXPECT_EQ(g_switched.back(), "off 1");
    EXPECT_TRUE(g_texts.empty());
}

TEST_F(SignInCard, ShowsTheCodeAndIsStillThereAfterTheBrowser) {
    Event(si::kElementOff, kCardAt);
    si::CardFailed("HSHD");
    Event(si::kElementOn, kCardAt);
    Frames(60);
    EXPECT_TRUE(si::CardShown());
    EXPECT_EQ(g_switched.back(), "on 1");
    EXPECT_EQ(g_texts[si::kCodeText], "This is your code: HSHD");
    Event(si::kClicked, kOther);
    Event(si::kClicked, kOther);  // a second click right away
    WaitOpened(1);
    EXPECT_EQ(g_opened, 1);
    EXPECT_EQ(g_page, "https://echovrce.com/device?code=HSHD");
    Frames(60);  // the game goes on when the headset gives it back
    EXPECT_TRUE(si::CardShown());
    EXPECT_EQ(g_texts[si::kCodeText], "This is your code: HSHD");
    EXPECT_EQ(g_texts[si::kNoteText], si::Note(si::Browser::kOpened, true));
    Event(si::kElementOff, kCardAt);  // RETRY
    Frames(3);
    EXPECT_FALSE(si::CardShown());
    Event(si::kClicked, kOther);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(g_opened, 1);
}

TEST_F(SignInCard, TheFailedLoginsErrorGoesToTheTextBoxOnly) {
    const u64 all = evr::SenderWord(evr::event_layout::kNoSender);
    EXPECT_EQ(Event(si::kErrorEvent, all), all);
    si::LoginFailed();
    EXPECT_EQ(Event(si::kErrorEvent, all), evr::SenderWord(kBoxAt));
    EXPECT_EQ(Event(si::kErrorEvent, all), all);  // the next one is another error
}

TEST_F(SignInCard, NoButtonWithoutTheGamesBrowserCall) {
    g_edited.clear();
    g_open = nullptr;
    lq::InstallSignIn(nullptr, 0);
    g_open = reinterpret_cast<void*>(&Open), g_acts = false;  // evr-off-login
    lq::InstallSignIn(nullptr, 0);
    EXPECT_TRUE(g_edited.empty());
}

TEST_F(SignInCard, TheBrowserCallLeavesJavaAsItWas) {
    EXPECT_TRUE(lq::OpenInBrowser({&Env, &Open}, si::kPage));
    EXPECT_EQ(g_detached, 1);  // a thread that ends attached ends the game
    g_answer = 0;
    EXPECT_FALSE(lq::OpenInBrowser({&Env, &Open}, si::kPage));
    g_answer = 1, g_exception = true;  // no browser on this headset
    EXPECT_FALSE(lq::OpenInBrowser({&Env, &Open}, si::kPage));
    EXPECT_FALSE(g_exception);
    EXPECT_EQ(g_detached, 3);
    EXPECT_FALSE(lq::OpenInBrowser({nullptr, &Open}, si::kPage));
}
