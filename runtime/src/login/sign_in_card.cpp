#include "login/sign_in_card.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#include "evr/actors.h"
#include "evr/core.h"
#include "evr/events.h"
#include "evr/resources.h"
#include "evr/ui_text.h"
#include "login/sign_in.h"

namespace evr_sign_in {
namespace {

constexpr int kWriteFrames = 10;

struct Resource {
  Bytes served;
  std::atomic<bool> ok{false};
};
std::array<Resource, kEdits.size()> g_resources;

bool Transform(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void* user) {
  const auto i = static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(user));
  const auto* p = static_cast<const std::uint8_t*>(original);
  Bytes result;
  std::string why;
  const bool ok = kEdits[i].run(Bytes(p, p + size), &result, &why);
  g_resources[i].ok = ok;
  if (!ok) {
    evr::Log(evr::LogLevel::Warning, "[EVR.SIGNIN] %s not edited: %s", kEdits[i].label, why.c_str());
    return false;
  }
  g_resources[i].served = std::move(result);
  *out = g_resources[i].served.data();
  *outSize = g_resources[i].served.size();
  return true;
}

// The click comes from the game's worker threads (PC), what the browser did from ours. The lock is never held while the
// game is called: its actor switches come back to Actor() on the same thread.
std::mutex g_mutex;
Card g_card;
ClickGuard g_clicks;
FailedLoginEvent g_error;
std::uint64_t g_space = 0;  // the menu's, from the card's own events
int g_wait = 0;             // frames until the lines may be written again
int g_switched = -1;        // the actor as we left it: 1 on, 0 off, -1 a menu we have not touched
Platform g_platform;
std::atomic<bool> g_look{false};  // CardFrame has something to do
std::atomic<bool> g_shown{false};

std::uint64_t NowMs() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void OpenPage(const std::string& address) {
  const bool ok = g_platform.open != nullptr && g_platform.open(address.c_str());
  // The log never has the code: players post their logs.
  evr::Log(ok ? evr::LogLevel::Info : evr::LogLevel::Warning, "[EVR.SIGNIN] %s %s", kPage, ok ? "opened in the browser" : "NOT opened");
  std::lock_guard<std::mutex> lock(g_mutex);
  g_card.SetBrowser(ok ? Browser::kOpened : Browser::kFailed);
  g_wait = 0;
  g_look = true;
}

std::uint64_t Symbol(std::uint64_t event) {
  const auto readable = g_platform.readable;
  if (event == 0 || (readable != nullptr && !readable(reinterpret_cast<const void*>(event), evr::event_layout::kEventBytes))) return 0;
  std::uint64_t symbol = 0;
  std::memcpy(&symbol, reinterpret_cast<const void*>(event), sizeof(symbol));
  return symbol;
}

bool Gate(std::uint64_t space, std::uint64_t event) {
  if (Symbol(event) != kErrorEvent) return true;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_error.Take(NowMs())) return true;
  }
  const int box = evr::ActorIndex(space, kTextBox);
  if (box < 0) return true;  // not the menu
  const std::uint64_t to = evr::SenderWord(static_cast<std::uint16_t>(box));  // sent to one actor instead of to all
  std::memcpy(reinterpret_cast<char*>(event) + evr::event_layout::kSenderOffset, &to, sizeof(to));
  return true;
}

void Event(std::uint64_t space, std::uint64_t event) {
  const std::uint64_t symbol = Symbol(event);
  if (symbol == kElementOn || symbol == kElementOff) {
    if (evr::EventSender(space, event) != kCard) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    // A menu that loads closes all its pages first; after a match it can be a new one at the old address.
    if (symbol == kElementOff || g_space != space) g_switched = -1;
    g_space = space;
    g_card.Page(symbol == kElementOn);
    g_look = true;
    return;
  }
  if (symbol != kClicked) return;
  std::string address;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_card.Visible() || !g_clicks.Take(NowMs())) return;
    address = PageAddress(g_card.Code());
    g_card.SetBrowser(Browser::kOpening);
    g_wait = 0;
    g_look = true;
  }
  evr::Log(evr::LogLevel::Info, "[EVR.SIGNIN] SIGN IN clicked");
  std::thread(&OpenPage, address).detach();
}

}  // namespace

void InstallCard(const Platform& platform) {
  g_platform = platform;
  const std::uint64_t level = platform.quest ? kQuestLevel : kLevel;
  for (std::size_t i = 0; i < kEdits.size(); ++i)
    if (!evr::RegisterResourceTransform(kEdits[i].type, kEdits[i].canvas ? kCanvas : level, &Transform, reinterpret_cast<void*>(i),
                                        kEdits[i].label))
      evr::Log(evr::LogLevel::Warning, "[EVR.SIGNIN] %s: transform not registered", kEdits[i].label);
  evr::OnComponentEvent(&Event);
  evr::GateComponentEvents(&Gate);
}

bool CardReady() {
  for (const Resource& r : g_resources)
    if (!r.ok) return false;
  return true;
}

void CardFailed(const std::string& code) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_card.Failed(code);
  g_look = true;
}

void LoginFailed() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_error.LoginFailed(NowMs());
}

bool CardShown() { return g_shown; }

void CardFrame() {
  if (!g_look.load(std::memory_order_relaxed)) return;
  const bool ready = CardReady();
  bool visible, write, on, change;
  std::uint64_t space;
  std::string code;
  Browser browser;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    visible = g_card.Visible() && ready;
    on = g_card.Wanted() && ready;
    change = g_space != 0 && g_switched != (on ? 1 : 0);
    if (change) g_switched = on ? 1 : 0;
    write = visible && --g_wait <= 0 && g_card.TakeWrite();
    if (write) g_wait = kWriteFrames;
    space = g_space;
    code = g_card.Code();
    browser = g_card.Where();
    if (!change && !(visible && g_card.Writes())) g_look = false;
  }
  if (change && !evr::SetActorEnabled(space, kCard, on)) evr::Log(evr::LogLevel::Warning, "[EVR.SIGNIN] the card is not in the menu");
  if (write) {
    evr::PostUiText(kCard, kCodeText, CodeLine(code));
    evr::PostUiText(kCard, kNoteText, Note(browser, g_platform.quest));
  }
  if (g_shown.exchange(visible) != visible) evr::Log(evr::LogLevel::Info, "[EVR.SIGNIN] button %s", visible ? "shown" : "hidden");
}

void ResetCardForTests(bool ready) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (Resource& r : g_resources) r.ok = ready;
  g_card = Card{};
  g_clicks = ClickGuard{};
  g_error = FailedLoginEvent{};
  g_space = 0;
  g_switched = -1;
  g_wait = 0;
  g_look = g_shown = false;
}

}  // namespace evr_sign_in
