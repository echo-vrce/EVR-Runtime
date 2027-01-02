// The CDN terminal (cdn_terminal_pc.cpp) and the UPDATES panel (updates_pc.cpp) called from several threads at once, as
// the PC game does, over stand-ins for the runtime's core. Their listeners are the ones they register. evr::Log comes
// from tests/core/test_seh.cpp, the loader from tests/updates/fake_loader.cpp.
#include <gtest/gtest.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "cdn/cdn_store.h"
#include "evr/actors.h"
#include "evr/core.h"
#include "evr/events.h"
#include "evr/frame.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "evr/ui_text.h"
#include "updates/offer_art.h"
#include "updates/updates.h"

namespace {
std::vector<evr::FrameFn> g_frames;
std::vector<evr::EventListener> g_events;
std::vector<evr::EventGate> g_gates;
std::vector<evr::UiTextFilter> g_filters;
std::vector<evr::UiTextWatch> g_watches;
std::atomic<int> g_phase{0}, g_done{0}, g_canceled{0}, g_opened{0};
std::atomic<int> g_reasons{0};           // party reasons on the terminals
std::atomic<std::uint64_t> g_gone{0};    // a space whose level is gone
std::vector<std::uint64_t> g_redrawn;    // spaces told to draw again; the test's thread
std::mutex g_mutex;
std::map<std::uint64_t, std::string> g_posted;  // item -> text

constexpr std::uint64_t kCard = 0x27dfdb284b22a843ULL, kPopup = 0x777CF8CEEC9BFD21ULL, kOpenPanel = 0xFB75D76107E450D8ULL;
constexpr std::uint64_t kPicture = evr_offer_art::kPopupPicture;
constexpr std::uint64_t kButtonPress = 0x4ECA5FB430C28F17ULL;

/// A game space: only its id at +0x58 is read.
std::uint64_t Space(int n) {
  static std::uint64_t spaces[64][16] = {};
  return reinterpret_cast<std::uint64_t>(spaces[n]);
}

struct Sent {
  bool passed;
  std::uint64_t symbol;
};
/// Sends an event as events_pc.cpp does: the gates, then the listeners. The stand-in's sender is the sender word itself.
Sent Send(std::uint64_t space, std::uint64_t symbol, std::uint64_t sender) {
  std::uint64_t ev[5] = {symbol, 0, sender, ~0ULL, ~0ULL};
  const auto at = reinterpret_cast<std::uint64_t>(ev);
  for (const auto gate : g_gates)
    if (!gate(space, at)) return {false, ev[0]};
  for (const auto fn : g_events) fn(space, at);
  return {true, ev[0]};
}
/// The text the game ends up setting.
std::string Set(std::uint64_t item, const char* text) {
  for (const auto fn : g_filters)
    if (const char* r = fn(item, text)) text = r;
  return text;
}
void Frame() {
  for (const auto fn : g_frames) fn();
}
std::string Posted(std::uint64_t item) {
  const std::lock_guard lock(g_mutex);
  return g_posted[item];
}
void Install() {
  static const bool once = [] {
    LoadLibraryA(FAKE_LOADER_DIR "\\hid.dll");
    evr_cdn::InstallTerminal();
    evr_updates::Install();
    return true;
  }();
  (void)once;
}
/// The terminals look at the worker every 250 ms.
void WaitForPoll() {
  std::this_thread::sleep_for(std::chrono::milliseconds(280));
  Frame();
}
void Join(std::vector<std::thread>& threads) {
  for (std::thread& t : threads) t.join();
}
}  // namespace

namespace evr {
bool IsReadable(const void* at, std::size_t) { return at != nullptr; }
void* ResolveVA(std::uint64_t) { return nullptr; }
bool CheckBytes(const void*, const std::uint8_t*, std::size_t) { return false; }
bool Hook(void*, void*, void**, const char*) { return false; }
std::string GameDir() { return FAKE_LOADER_DIR; }
HttpReply Http(const char*, const std::string&, const std::string&, const std::string&, std::size_t) { return {}; }
void OnFrame(FrameFn fn) { g_frames.push_back(fn); }
void OnComponentEvent(EventListener fn) { g_events.push_back(fn); }
void GateComponentEvents(EventGate fn) { g_gates.push_back(fn); }
std::uint64_t EventSender(std::uint64_t, std::uint64_t event) { return reinterpret_cast<const std::uint64_t*>(event)[2]; }
bool SendComponentEvent(std::uint64_t space, const void* event) {
  const auto* e = static_cast<const std::uint64_t*>(event);
  if (e[0] == evr_cdn::kCanceled) ++g_canceled;
  if (e[0] == kOpenPanel) ++g_opened;
  if (e[0] == evr_cdn::kRedraw) g_redrawn.push_back(space);
  Send(space, e[0], e[2]);  // comes back to the listeners on this thread: no lock may be held
  return true;
}
void OnUiTextSet(UiTextFilter fn) { g_filters.push_back(fn); }
void WatchUiText(std::uint64_t, UiTextWatch fn) { g_watches.push_back(fn); }
bool IsGameSpace(std::uint64_t space) { return space != g_gone.load(); }
void FollowUiText(bool (*)(const char*)) {}
int BlankFollowedUiText() { return g_reasons.exchange(0); }
UiTextResult PostUiText(std::uint64_t, std::uint64_t item, const std::string& text) {
  const std::lock_guard lock(g_mutex);
  g_posted[item] = text;
  return UiTextResult::Queued;
}
bool SetActorEnabled(std::uint64_t space, std::uint64_t, bool) {
  Send(space, 1, kCard);  // the game tells the listeners at once
  return true;
}
int ActorIndex(std::uint64_t, std::uint64_t) { return 1; }
bool RegisterResourceTransform(std::uint64_t, std::uint64_t, ResourceTransform, void*, const char*) { return true; }
}  // namespace evr

namespace evr_cdn {
Progress CurrentProgress() {
  Progress p;
  p.phase = static_cast<Phase>(g_phase.load());
  p.total = 100;
  p.done = static_cast<std::uint64_t>(g_done.load());
  return p;
}
}  // namespace evr_cdn

TEST(ListenerThreads, KeptTextIsEachThreadsOwn) {
  std::string text = "first";
  const char* mine = evr::KeepText(text);
  text = "second";
  std::thread([] { evr::KeepText("another thread's"); }).join();
  EXPECT_STREQ(mine, "first");
  EXPECT_EQ(std::strlen(evr::KeepText(std::string(1000, 'x'))), 255u);
}

TEST(ListenerThreads, TerminalIsHeldWhileContentDownloads) {
  Install();
  g_phase = 0;
  WaitForPoll();
  g_watches.at(0)(Space(1), 7, evr_cdn::kTerminalHeaderItem, evr_cdn::kStockHeader);
  EXPECT_TRUE(Send(Space(1), kButtonPress, 0).passed);
  EXPECT_EQ(Set(evr_cdn::kTerminalHeaderItem, evr_cdn::kStockHeader), evr_cdn::kStockHeader);
  g_phase = 1, g_done = 42;
  WaitForPoll();
  EXPECT_EQ(Posted(evr_cdn::kTerminalHeaderItem), "DOWNLOADING 42%");
  EXPECT_EQ(Set(evr_cdn::kTerminalHeaderItem, evr_cdn::kStockHeader), "DOWNLOADING 42%");
  EXPECT_FALSE(Send(Space(1), kButtonPress, 0).passed);
  EXPECT_TRUE(Send(Space(2), kButtonPress, 0).passed);  // not a terminal's space
  const int before = g_canceled;
  g_phase = 0;
  WaitForPoll();
  EXPECT_EQ(g_canceled, before + 1);
  EXPECT_EQ(Posted(evr_cdn::kTerminalHeaderItem), evr_cdn::kStockHeader);
  EXPECT_TRUE(Send(Space(1), kButtonPress, 0).passed);
}

// A player's crash on PC: the second visit to the lobby, then news from the party while a terminal names it.
TEST(ListenerThreads, TheLobbyBeforeIsNotTold) {
  Install();
  g_phase = 0;
  WaitForPoll();
  g_watches.at(0)(Space(40), 7, evr_cdn::kTerminalHeaderItem, evr_cdn::kStockHeader);
  g_gone = Space(40);  // to a match and back: a new level with the same terminal
  g_watches.at(0)(Space(41), 7, evr_cdn::kTerminalHeaderItem, evr_cdn::kStockHeader);
  g_redrawn.clear();
  g_reasons = 1;
  evr_cdn::g_partySmaller = true;
  WaitForPoll();
  EXPECT_EQ(std::count(g_redrawn.begin(), g_redrawn.end(), Space(40)), 0);
  EXPECT_EQ(std::count(g_redrawn.begin(), g_redrawn.end(), Space(41)), 1);
  g_gone = 0;
}

TEST(ListenerThreads, TerminalFromManyThreadsAtOnce) {
  Install();
  std::atomic<bool> stop{false};
  std::atomic<int> wrong{0}, ready{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 6; ++t)
    threads.emplace_back([t, &stop, &wrong, &ready] {
      ++ready;
      while (ready < 6) {  // all at once: the lists grow at the start
      }
      for (int i = 0; !stop; ++i) {
        g_watches.at(0)(Space(1 + (i + t) % 60), static_cast<std::uint64_t>(i < 400 ? 100 + t * 400 + i : i % 7), evr_cdn::kTerminalHeaderItem, evr_cdn::kStockHeader);
        Send(Space(1 + i % 60), kButtonPress, 0);
        const std::string s = Set(evr_cdn::kTerminalHeaderItem, evr_cdn::kStockHeader);
        if (s != evr_cdn::kStockHeader && s.rfind("DOWNLOADING ", 0) != 0) ++wrong;
      }
    });
  for (int i = 0; i < 6; ++i) {
    g_phase = i % 3 == 2 ? 0 : 1;
    g_done = i * 10;
    WaitForPoll();
  }
  stop = true;
  Join(threads);
  g_phase = 0;
  WaitForPoll();
  EXPECT_EQ(wrong, 0);
}

TEST(ListenerThreads, UpdatesPanelClicks) {
  Install();
  const HMODULE loader = GetModuleHandleA(FAKE_LOADER_DIR "\\hid.dll");
  ASSERT_NE(loader, nullptr);
  const auto skips = reinterpret_cast<int (*)()>(GetProcAddress(loader, "FakeSkips"));
  const auto starts = reinterpret_cast<int (*)()>(GetProcAddress(loader, "FakeStarts"));
  for (int i = 0; i < 12; ++i) Frame();
  const std::uint64_t header = evr::Symbol64("headertext"), left = evr::Symbol64("lefttext");
  EXPECT_EQ(Set(header, "SELF-GOALING PATCH").rfind("UPDATE 9.", 0), 0u);
  EXPECT_EQ(Set(header, "SOMETHING ELSE"), "SOMETHING ELSE");
  EXPECT_EQ(Set(left, "LEARN MORE"), "LEARN MORE");  // the panel is not open
  EXPECT_EQ(evr_updates::PictureFor(kPicture, 7), 7u);
  Send(Space(1), 1, kCard);                          // the menu shows
  for (int i = 0; i < 200; ++i) Frame();
  EXPECT_EQ(g_opened, 1);  // opened by itself, once
  EXPECT_EQ(Set(left, "LEARN MORE"), "SKIP");
  EXPECT_EQ(evr_updates::PictureFor(kPicture, 7), evr_offer_art::kStockTexture);  // the stand-in offer has no poster
  EXPECT_EQ(evr_updates::PictureFor(8, 7), 7u);
  const int s0 = skips(), r0 = starts();
  EXPECT_NE(Send(Space(1), evr::Symbol64("evt_right_btn_clicked"), kPopup).symbol, evr::Symbol64("evt_right_btn_clicked"));
  Sent click{};
  std::thread([&click] { click = Send(Space(1), evr::Symbol64("evt_left_btn_clicked"), kPopup); }).join();
  EXPECT_EQ(click.symbol, evr::Symbol64("evt_right_btn_clicked"));  // the panel closes, no link opens
  for (int i = 0; i < 100 && (skips() == s0 || starts() == r0); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_EQ(skips(), s0 + 1);
  EXPECT_EQ(starts(), r0 + 1);
}

TEST(ListenerThreads, UpdatesPanelFromManyThreadsAtOnce) {
  Install();
  for (int i = 0; i < 12; ++i) Frame();
  std::atomic<bool> stop{false};
  std::atomic<int> wrong{0};
  const std::uint64_t header = evr::Symbol64("headertext"), body = evr::Symbol64("bodytext1");
  std::vector<std::thread> threads;
  for (int t = 0; t < 6; ++t)
    threads.emplace_back([&, t] {
      for (int i = 0; !stop; ++i) {
        if (Set(header, "SELF-GOALING PATCH").rfind("UPDATE 9.", 0) != 0) ++wrong;
        if (Set(body, "Check out the Echo VR Mission Logs").rfind("A NOTE", 0) != 0) ++wrong;
        Send(Space(1 + (i + t) % 8), 1, kCard);
        if (i % 64 == 0) Send(Space(1), kOpenPanel, 0);
      }
    });
  for (int i = 0; i < 20000; ++i) Frame();
  stop = true;
  Join(threads);
  EXPECT_EQ(wrong, 0);
}
