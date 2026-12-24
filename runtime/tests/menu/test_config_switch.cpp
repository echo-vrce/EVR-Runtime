// config_switch.cpp called from several threads at once, as the PC game does while it loads its menu, over a stand-in
// platform. evr::Log comes from tests/core/test_seh.cpp.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "menu/config_switch.h"
#include "menu/config_switch_platform.h"
#include "social/social.h"

namespace {
constexpr std::uint64_t kPopup = 0xd5a6defebc9d0340ULL, kInfo = 0x0fb32c3be4168307ULL, kAbout = 0xc5f04bccddcc74b6ULL,
                        kButton = 0x66257b519be74b46ULL, kClicked = 0xf111358b713670cbULL;
std::mutex g_mutex;
std::map<void*, int> g_writes;
std::atomic<bool> g_showsBack{false};

void* Canvas(std::uintptr_t n) { return reinterpret_cast<void*>(n * 16); }
int Writes(void* canvas) {
  const std::lock_guard lock(g_mutex);
  return g_writes[canvas];
}
/// True: the game gets the click.
bool Click() {
  std::uint64_t event[5] = {kClicked, 0, ~0ull, 0, ~0ull};
  evr_config_switch::OnEvent(0, reinterpret_cast<std::uint64_t>(event));
  return event[0] == kClicked;
}
void Forget() {
  for (std::uintptr_t n = 1; n < 1000; ++n) evr_config_switch::OnCanvasGone(Canvas(n));
}
}  // namespace

namespace evr_social {
RpcReply CallRpc(const std::string&, const std::string&) { return {}; }
}  // namespace evr_social

namespace evr_config_switch::platform {
std::string ConfigPath() { return {}; }
std::string PreviousPath() { return {}; }
std::string CachePath() { return {}; }
std::string AddedPath() { return {}; }
std::string ReadText(const std::string&) { return {}; }
bool WriteText(const std::string&, const std::string&) { return false; }
bool Read(std::uint64_t, void*, std::size_t) { return false; }
bool SetText(void* canvas, std::uint32_t, const char*) {
  if (g_showsBack) OnElementVisible(canvas, kPopup, 0, 1);  // a write may show an element: no lock may be held here
  const std::lock_guard lock(g_mutex);
  ++g_writes[canvas];
  return true;
}
bool RestartGame() { return false; }
}  // namespace evr_config_switch::platform

using namespace evr_config_switch;

TEST(ConfigSwitch, CanvasesShownFromManyThreadsAtOnce) {
  std::atomic<bool> stop{false};
  std::vector<std::thread> threads;
  for (std::uintptr_t t = 0; t < 6; ++t)
    threads.emplace_back([t, &stop] {
      const std::uint64_t assets[] = {kButton, kInfo, kPopup, kAbout};
      for (std::uintptr_t i = 0; i < 60000 && !stop; ++i) {
        void* c = Canvas(1 + (i * 7 + t * 131) % 900);
        OnElementVisible(c, assets[i % 4], 13 + i % 50, i % 3 != 0);
        if (i % 5 == 0) OnCanvasGone(c);
        if (i % 11 == 0) Click();
      }
    });
  for (int i = 0; i < 2000; ++i) Frame();
  for (std::thread& t : threads) t.join();
  Forget();
}

TEST(ConfigSwitch, AWriteMayShowAnElement) {
  g_showsBack = true;
  OnElementVisible(Canvas(1), kPopup, 25, 1);  // the second row picked
  Frame();
  g_showsBack = false;
  EXPECT_GT(Writes(Canvas(1)), 0);
  Forget();
}

TEST(ConfigSwitch, OkOnAnotherRowIsKeptFromTheGameOnAnyThread) {
  OnElementVisible(Canvas(2), kPopup, 13, 1);  // the first row picked
  OnElementVisible(Canvas(2), kPopup, 54, 1);  // the pointer is on OK
  OnElementVisible(Canvas(2), kPopup, 25, 1);  // the second row picked
  Frame();
  bool got = true;
  std::thread([&got] { got = Click(); }).join();
  EXPECT_FALSE(got);
  OnElementVisible(Canvas(2), kPopup, 54, 0);
  EXPECT_TRUE(Click());
  Forget();
  EXPECT_TRUE(Click());
}

TEST(ConfigSwitch, TheInfoPageIsWrittenAfterAClickOnInfo) {
  OnElementVisible(Canvas(3), kInfo, 1, 1);
  OnElementVisible(Canvas(4), kPopup, 16, 1);  // the pointer is on the first row's INFO
  EXPECT_TRUE(Click());
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  Frame();
  EXPECT_GT(Writes(Canvas(3)), 0);
  Forget();
}
