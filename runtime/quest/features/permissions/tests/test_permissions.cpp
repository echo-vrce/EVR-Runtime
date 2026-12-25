#include <gtest/gtest.h>

#include <android/looper.h>
#include <android/native_activity.h>
#include <jni.h>

#include <chrono>
#include <cstring>
#include <string>
#include <vector>

#include "features/permissions/permission_wait.h"
#include "features/permissions/permissions_quest.h"

using namespace evr::quest::permissions;

TEST(PermissionWait, StartsOnAnyAnswerAndNotBefore) {
    Wait w;
    EXPECT_FALSE(w.Done({false, 1, true}, 1000));
    EXPECT_FALSE(w.Done({false, 1, false}, 2000));
    EXPECT_FALSE(w.Done({false, 1, false}, 900000));  // however long it takes
    EXPECT_FALSE(w.Done({true, 0, false}, 900200));   // not behind the question
    EXPECT_TRUE(w.Done({false, 0, true}, 900400));    // "no" is an answer
    EXPECT_TRUE(Wait().Done({true, -1, true}, 5));
}

TEST(PermissionWait, WithoutAndroidsOwnWord) {
    Wait w;
    EXPECT_FALSE(w.Done({false, -1, true}, 1000));
    EXPECT_FALSE(w.Done({false, -1, false}, 1200));
    EXPECT_FALSE(w.Done({false, -1, true}, 90000));
    EXPECT_TRUE(w.Done({false, -1, true}, 90000 + Wait::kSettledMs));
    Wait never;  // no question ever came
    EXPECT_FALSE(never.Done({false, -1, true}, 1000));
    EXPECT_TRUE(never.Done({false, -1, true}, 1000 + Wait::kNoQuestionMs));
}

// ---- the start itself, with a stand-in Java ----
static bool g_granted, g_asking, g_throws;
static std::vector<std::string> g_strings, g_asked, g_told;
static int g_id;
struct Java {
    JNINativeInterface f{};
    JNIEnv env{};
    Java() {
        f.ExceptionCheck = [](JNIEnv*) -> jboolean { return false; };
        f.ExceptionClear = [](JNIEnv*) {};
        f.PushLocalFrame = [](JNIEnv*, jint) -> jint { return 0; };
        f.PopLocalFrame = [](JNIEnv*, jobject) -> jobject { return nullptr; };
        f.GetObjectClass = [](JNIEnv*, jobject) -> jclass { return reinterpret_cast<jclass>(&g_id); };
        f.FindClass = [](JNIEnv*, const char*) -> jclass { return reinterpret_cast<jclass>(&g_id); };
        f.GetMethodID = [](JNIEnv*, jclass, const char* n, const char*) -> jmethodID {
            return g_throws && !std::strcmp(n, "requestPermissions") ? nullptr : reinterpret_cast<jmethodID>(&g_id);
        };
        f.GetFieldID = [](JNIEnv*, jclass, const char*, const char*) { return reinterpret_cast<jfieldID>(&g_id); };
        f.GetBooleanField = [](JNIEnv*, jobject, jfieldID) -> jboolean { return g_asking; };
        f.NewStringUTF = [](JNIEnv*, const char* s) -> jstring {
            g_strings.push_back(s);
            return reinterpret_cast<jstring>(g_strings.size());
        };
        f.CallIntMethodV = [](JNIEnv*, jobject, jmethodID, va_list) -> jint { return g_granted ? 0 : -1; };
        f.NewObjectArray = [](JNIEnv*, jsize, jclass, jobject) { return reinterpret_cast<jobjectArray>(&g_id); };
        f.SetObjectArrayElement = [](JNIEnv*, jobjectArray, jsize, jobject s) { g_asked.push_back(g_strings[reinterpret_cast<size_t>(s) - 1]); };
        f.CallVoidMethodV = [](JNIEnv*, jobject, jmethodID, va_list) { g_asking = true; };
        env.functions = &f;
    }
};

static void Game(ANativeActivity* a, void* saved, std::size_t n) {
    g_told.push_back("create " + std::string(static_cast<char*>(saved), n));
    a->callbacks->onStart = [](ANativeActivity*) { g_told.push_back("start"); };
    a->callbacks->onResume = [](ANativeActivity*) { g_told.push_back("resume"); };
    a->callbacks->onNativeWindowCreated = [](ANativeActivity*, ANativeWindow* w) { g_told.push_back(w == reinterpret_cast<ANativeWindow*>(8) ? "window" : "?"); };
    a->callbacks->onInputQueueCreated = [](ANativeActivity*, AInputQueue*) { g_told.push_back("input"); };
    a->callbacks->onWindowFocusChanged = [](ANativeActivity*, int has) { g_told.push_back(has ? "focus" : "?"); };
}

class GameStart : public ::testing::Test {
protected:
    Java java;
    ANativeActivityCallbacks calls{};
    ANativeActivity me{};
    void SetUp() override {
        ALooper_prepare(0);
        me.callbacks = &calls, me.env = &java.env, me.clazz = reinterpret_cast<jobject>(&g_id);
        g_granted = g_asking = g_throws = false;
        g_strings.clear(), g_asked.clear(), g_told.clear();
    }
    void Run(int ms) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end) ALooper_pollOnce(50, nullptr, nullptr, nullptr);
    }
    char saved[4] = "abc";
};

TEST_F(GameStart, AtOnceWhenAllIsGranted) {
    g_granted = true;
    OnCreate(&me, saved, 3, &Game);
    EXPECT_EQ(g_told, std::vector<std::string>{"create abc"});
    EXPECT_TRUE(g_asked.empty());
}

TEST_F(GameStart, WaitsForTheAnswerThenHearsWhatItMissed) {
    OnCreate(&me, saved, 3, &Game);
    EXPECT_EQ(g_asked.size(), 3u);
    calls.onStart(&me), calls.onResume(&me);
    calls.onNativeWindowCreated(&me, reinterpret_cast<ANativeWindow*>(4));
    calls.onPause(&me), calls.onNativeWindowDestroyed(&me, nullptr);  // the question covers it
    Run(500);
    EXPECT_TRUE(g_told.empty());
    g_asking = false, g_granted = true;
    calls.onResume(&me), calls.onInputQueueCreated(&me, reinterpret_cast<AInputQueue*>(4));
    calls.onNativeWindowCreated(&me, reinterpret_cast<ANativeWindow*>(8)), calls.onWindowFocusChanged(&me, 1);
    Run(500);
    EXPECT_EQ(g_told, (std::vector<std::string>{"create abc", "start", "resume", "input", "window", "focus"}));
}

TEST_F(GameStart, ClosedOverTheQuestionStartsNothing) {
    OnCreate(&me, saved, 3, &Game);
    calls.onDestroy(&me);
    g_granted = true;
    Run(400);
    EXPECT_TRUE(g_told.empty());
}

TEST_F(GameStart, StartsWhenAndroidCannotBeAsked) {
    g_throws = true;
    OnCreate(&me, saved, 3, &Game);
    EXPECT_EQ(g_told, std::vector<std::string>{"create abc"});
}
