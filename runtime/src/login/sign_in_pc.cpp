// The game (our reading of echovr.exe): CR15NetGame's login-failed callback 0x14017F070 (net game, user, code, text, json)
// shows the server's text with SetDelimitedErrorMessage 0x1401AE100 (net game, text: up to four lines) and goes to state
// -0x5E, the first word of the net game. The page's RETRY logs in again without a restart.
#include "login/sign_in_pc.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <atomic>
#include <cstdint>

#include "evr/core.h"
#include "evr/frame.h"
#include "login/sign_in.h"
#include "login/sign_in_card.h"

namespace evr_sign_in {
namespace {

using FailedFn = void (*)(void* netgame, void* user, std::uint32_t code, const char* text, void* json);
using SetErrorFn = void (*)(void* netgame, const char* text);

constexpr std::uint64_t kFailedVA = 0x14017F070, kSetErrorVA = 0x1401AE100, kLogInVA = 0x14017EF10;
constexpr std::uint8_t kFailedPrologue[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x4C, 0x89, 0x4C, 0x24, 0x20, 0x48,
                                            0x89, 0x4C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54};
constexpr std::uint8_t kSetErrorPrologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89,
                                              0x74, 0x24, 0x20, 0x57, 0x48, 0x81, 0xEC, 0xA0, 0x00, 0x00, 0x00};
constexpr std::uint8_t kLogInPrologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89,
                                           0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8B, 0xF1};
constexpr std::int32_t kLoginFailedState = -0x5E, kLoggingInState = 2;

FailedFn g_failed = nullptr;
SetErrorFn g_setError = nullptr;
std::string g_testText;
void (*g_logIn)(void* netgame) = nullptr;  // hooked for test_login_failure only
std::atomic<void*> g_testGame{nullptr};

void LogIn(void* netgame) {
  // The first login is not sent: had the server said yes to it, RETRY would have nothing to send and wait for ever.
  if (g_testGame.exchange(netgame) != nullptr) g_logIn(netgame);
}

std::atomic<void*> g_netgame{nullptr};
std::atomic<bool> g_waiting{false};  // the page still has the server's text: the menu was not loaded when the login failed

bool OpenPage(const char* address) {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  const auto r = reinterpret_cast<INT_PTR>(ShellExecuteA(nullptr, "open", address, nullptr, nullptr, SW_SHOWNORMAL));
  if (SUCCEEDED(com)) CoUninitialize();
  return r > 32;
}

std::string ReadText(const char* text) {
  std::string out;
  while (out.size() < 2048 && text != nullptr && evr::IsReadable(text + out.size(), 1) && text[out.size()] != 0) out += text[out.size()];
  return out;
}

std::int32_t State(const void* netgame) {
  return netgame != nullptr && evr::IsReadable(netgame, 4) ? *static_cast<const std::int32_t*>(netgame) : 0;
}

void Failed(void* netgame, void* user, std::uint32_t code, const char* text, void* json) {
  const std::string server = g_testText.empty() ? ReadText(text) : g_testText;
  // Only a login that fails while it is on the way in opens the page with RETRY and our button. Later the game shows its
  // plain ERROR page (BACK, no button): the server's text stays there.
  const std::string link = State(netgame) == kLoggingInState ? LinkCode(server) : std::string();
  const bool ours = !link.empty() && CardReady();
  evr::Log(evr::LogLevel::Info, "[EVR.SIGNIN] login failed: code %u, %s%s%s", code,
           link.empty() ? "no link code, or not on the way in" : "the account is not linked",
           link.empty() || ours ? "" : "; no button yet, the server's text stays", g_testText.empty() ? "" : " (test text)");
  g_netgame = netgame;
  g_waiting = !link.empty() && !ours;
  CardFailed(link);
  if (State(netgame) == kLoggingInState) LoginFailed();
  g_failed(netgame, user, code, ours ? kPageText : g_testText.empty() ? text : g_testText.c_str(), json);
}

/// test_login_failure on an account that is linked: the first login "fails" through the game's own callback, after it
/// has begun (it is not sent, LogIn), and about as late as a server's answer. RETRY then logs in for real.
void TestFailure() {
  static bool done = false;
  static int frames = 0;
  if (done || g_testText.empty()) return;
  void* game = g_testGame;
  if (State(game) != kLoggingInState || ++frames < 90) return;
  done = true;
  Failed(game, nullptr, 401, g_testText.c_str(), nullptr);
}

void Frame() {
  TestFailure();
  CardFrame();
  if (!g_waiting.load(std::memory_order_relaxed) || !CardShown()) return;
  g_waiting = false;
  void* game = g_netgame;
  if (g_setError != nullptr && State(game) == kLoginFailedState)
    g_setError(game, kPageText);
}

}  // namespace

void Install(const std::string& testText) {
  g_testText = testText;
  void* set = evr::ResolveVA(kSetErrorVA);
  if (set != nullptr && evr::CheckBytes(set, kSetErrorPrologue, sizeof(kSetErrorPrologue))) g_setError = reinterpret_cast<SetErrorFn>(set);
  if (!evr::HookVA(kFailedVA, kFailedPrologue, reinterpret_cast<void*>(&Failed), reinterpret_cast<void**>(&g_failed), "Login failed"))
    return;  // the server's own text stays
  InstallCard({false, &OpenPage, &evr::IsReadable});
  evr::OnFrame(&Frame);
  if (!g_testText.empty())
    evr::HookVA(kLogInVA, kLogInPrologue, reinterpret_cast<void*>(&LogIn), reinterpret_cast<void**>(&g_logIn), "Log in (test)");
  evr::Log(evr::LogLevel::Info, "[EVR.SIGNIN] ready%s", g_testText.empty() ? "" : " (test_login_failure is set)");
}

}  // namespace evr_sign_in
