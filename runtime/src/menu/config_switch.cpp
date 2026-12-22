// menu/config_switch.cpp: see config_switch.h. PC and Quest; what differs is in config_switch_platform.h.
//
// The popup is the stock SELECT SOCIAL LOBBY (canvas d5a6defebc9d0340), with its texts rewritten (menu/config_list.h
// lays out the rows). Its rows are read from the canvas's own visibility: a row's hover sprite shows while the
// pointer is on it and its selected marker shows once it is picked. Clicks all come from the tablet's pointer, so a
// click is OK's when OK's hover sprite is up. OK on a row other than the first never reaches the game (it would
// switch the social lobby): the config is written to config.json and Echo restarts on it.
#include "menu/config_switch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "evr/core.h"
#include "evr/events.h"
#include "menu/config_list.h"
#include "menu/config_switch_platform.h"
#include "social/social.h"

namespace evr_config_switch {
namespace {

// The popup canvas and its elements.
constexpr std::uint64_t kPopupCanvas = 0xd5a6defebc9d0340ULL;
constexpr std::uint32_t kTitle = 2, kFirstHeader = 9, kOthersHeader = 21, kOk = 56, kOkHover = 54;
constexpr std::array<std::uint32_t, kRows> kNames = {19, 31, 41, 51};
constexpr std::array<std::uint32_t, kRows> kSelected = {13, 25, 35, 45};
// Each row's INFO button: its hover sprite, and the top INFO's (by the canvas's layout, 12 elements a row).
constexpr std::array<std::uint32_t, kRows> kInfoHover = {16, 28, 38, 48};
constexpr std::uint32_t kTopInfoHover = 5;
// The INFO page (two copies of it: the plain one and the moderated lobby's, with ACCEPT RULES).
constexpr std::uint64_t kInfoCanvas = 0x0fb32c3be4168307ULL;
constexpr std::uint32_t kInfoTitle = 2, kInfoHead1 = 5, kInfoText1 = 6, kInfoHead2 = 9, kInfoText2 = 10, kInfoOk = 25,
                        kInfoNote = 26;
// The top INFO's page: the stock moderated lobby disclosure (title, then four paragraphs top to bottom).
constexpr std::uint64_t kAboutCanvas = 0xc5f04bccddcc74b6ULL;
constexpr std::uint32_t kAboutTitle = 10, kAboutSubtitle = 11;
constexpr std::array<std::uint32_t, 4> kAboutParagraphs = {26, 27, 25, 28};
// Each fits its stock paragraph's room (3, 6, 4 and 3 lines of about 30 characters).
constexpr std::array<const char*, 4> kAboutTexts = {
    "WHAT: Echo's config.json sets the servers it connects to. Switch them here.",
    "SAVE: In the Atlas Discord bot run /echo-config, name it and paste your whole config.json. Up to 4. "
    "Remove one with /echo-config remove:<name>.",
    "SWITCH: The top row is the running config. Pick another, then RESTART. PREVIOUS is the last one used.",
    "PRIVACY: A config holds your login. Atlas keeps it for you only; INFO never shows it.",
};
// The main menu's CHANGE LOBBY button: a stock button canvas (SHARE CODE is another copy of it).
constexpr std::uint64_t kButtonCanvas = 0x66257b519be74b46ULL;
constexpr std::uint32_t kButtonText = 4;
constexpr const char* kStockButton = "CHANGE LOBBY";

constexpr std::uint64_t kClicked = 0xf111358b713670cbULL;  // a button's click (the game acts on it)

// Shared with the worker (g_mutex).
std::mutex g_mutex;
std::vector<Saved> g_saved;
std::string g_running;  // config.json as Echo started on it
bool g_listKnown = false;
std::array<Row, kRows> g_rows{};

std::condition_variable g_wake;
bool g_wakeFlag = false;

// What the canvases showed. On PC the game shows elements and sends events, clicks too, from its worker threads as well as
// the game loop, several at once while it loads (logged 2026-12-22; Quest queues them for the game loop). Under g_ui;
// never held while a text is written or the game is called. Taken before g_mutex, never after it.
std::mutex g_ui;
void* g_popup = nullptr;
std::vector<void*> g_buttons;  // copies of the button canvas seen (the CHANGE LOBBY one is written)
long long g_buttonsUntil = 0;  // steady ms: look at them every frame until then, later once a second
int g_selected = 0;            // the popup's picked row
int g_infoHover = -1;          // the row whose INFO the pointer is on (kRows: the top INFO), -1 none
int g_infoFor = -1;            // the row whose INFO was clicked last
long long g_infoUntil = 0;     // steady ms: write the INFO page texts until then
std::vector<void*> g_infoPages;
void* g_about = nullptr;
bool g_okHovered = false;
bool g_ours = false;            // the popup shows our texts: only then is its OK ours
long long g_rewriteUntil = 0;  // steady ms: write the popup texts until then
long long g_lastPopupEvent = 0;

std::atomic<bool> g_textsDirty{false};
std::atomic<bool> g_restarting{false};

long long NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void Wake() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_wakeFlag = true;
  }
  g_wake.notify_all();
}

// Worker: the saved configs from Atlas (a copy is kept, for when Echo runs on a config of another
// server and Atlas cannot be asked), laid out against the running config.
void Worker() {
  const std::string cache = platform::CachePath();
  std::string lastError;
  bool fromAtlas = false;
  for (;;) {
    const evr_social::RpcReply r = evr_social::CallRpc("echo/configs", "{}");
    std::string body;
    if (r.ok) {
      body = r.body;
      if (platform::ReadText(cache) != body) platform::WriteText(cache, body);
      if (!fromAtlas) evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] saved configs read from Atlas");
      fromAtlas = true;
      lastError.clear();
    } else {
      body = platform::ReadText(cache);
      if (r.error != lastError)
        evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] Atlas configs not read (%s): %s", r.error.c_str(),
                 body.empty() ? "none known" : "the last copy is used");
      lastError = r.error;
    }
    const std::string previous = platform::ReadText(platform::PreviousPath());
    const std::vector<Saved> added = ParseSaved(platform::ReadText(platform::AddedPath()));
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      std::vector<Saved> saved = WithPrevious(WithAdded(ParseSaved(body), added), previous, g_running);
      const auto rows = Layout(saved, g_running);
      bool changed = !g_listKnown;
      for (std::size_t i = 0; i < kRows; ++i)
        changed = changed || rows[i].name != g_rows[i].name || rows[i].saved != g_rows[i].saved;
      g_saved = std::move(saved);
      g_rows = rows;
      g_listKnown = true;
      if (changed) {
        std::string list;
        for (const Row& row : g_rows)
          if (!row.name.empty()) list += (list.empty() ? "" : ", ") + row.name;
        evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] CHANGE CONFIG rows: %s", list.c_str());
        g_textsDirty.store(true);
      }
    }
    std::unique_lock<std::mutex> lock(g_mutex);
    g_wake.wait_for(lock, std::chrono::seconds(r.ok ? 60 : 10), [] { return g_wakeFlag; });
    g_wakeFlag = false;
  }
}

// Writes the chosen config and starts Echo again on it.
void Restart(Saved config) {
  const std::string path = platform::ConfigPath();
  std::string text = config.config;
  const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
  if (doc.is_object()) text = doc.dump(2) + "\n";
  const std::string previous = platform::ReadText(path);
  if (!previous.empty()) platform::WriteText(platform::PreviousPath(), previous);
  if (path.empty() || !platform::WriteText(path, text)) {
    evr::Log(evr::LogLevel::Warning, "[EVR.CONFIG] restart: config.json not written");
    g_restarting.store(false);
    return;
  }
  evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] restart on \"%s\" (%s): config.json written, Echo starts again",
           config.name.c_str(), config.server.c_str());
  if (!platform::RestartGame()) g_restarting.store(false);
}

// The text of element `index` of a canvas, "" if none. The same layout on both: the elements at +0x90 (count +0xb8,
// 0xe0 bytes each: type +8, text slot +0x90), the text offsets at +0x268 and their pool at +0x2a0 (Quest: READ in
// libr15's CUICanvasInstance::SetText and CStringTable::GetEntry).
std::string CanvasText(void* canvas, std::uint32_t index) {
  const auto c = reinterpret_cast<std::uint64_t>(canvas);
  std::uint64_t records = 0, count = 0, offsets = 0, base = 0;
  std::uint32_t type = 0, slot = 0, at = 0;
  char text[33] = {};
  if (!platform::Read(c + 0x90, &records, 8) || !platform::Read(c + 0xb8, &count, 8) ||
      !platform::Read(c + 0x268, &offsets, 8) || !platform::Read(c + 0x2a0, &base, 8) || index >= count || records == 0 ||
      offsets == 0 || base == 0)
    return {};
  const std::uint64_t rec = records + std::uint64_t{index} * 0xe0;
  if (!platform::Read(rec + 8, &type, 4) || type != 1 || !platform::Read(rec + 0x90, &slot, 4) ||
      !platform::Read(offsets + std::uint64_t{slot} * 4, &at, 4) || !platform::Read(base + at, text, 32))
    return {};
  return text;
}

// Game-loop thread, as the other writers: the canvas may keep the pointers to the static texts.
void WritePopupTexts() {
  void* popup = nullptr;
  int selected = 0;
  {
    std::lock_guard<std::mutex> ui(g_ui);
    popup = g_popup;
    selected = g_selected;
  }
  if (popup == nullptr) return;
  static std::array<std::string, kRows> names;
  static std::string ok;
  bool restart = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (std::size_t i = 0; i < kRows; ++i) names[i] = g_listKnown ? g_rows[i].name : (i == 0 ? "LOADING.." : "");
    restart = selected > 0 && g_rows[static_cast<std::size_t>(selected)].saved >= 0;
  }
  ok = restart ? "RESTART" : "OK";
  bool written = platform::SetText(popup, kTitle, "SELECT CONFIG");
  written = platform::SetText(popup, kFirstHeader, "CURRENT CONFIG") && written;
  written = platform::SetText(popup, kOthersHeader, "SAVED CONFIGS") && written;
  for (std::size_t i = 0; i < kRows; ++i) written = platform::SetText(popup, kNames[i], names[i].c_str()) && written;
  written = platform::SetText(popup, kOk, ok.c_str()) && written;
  std::lock_guard<std::mutex> ui(g_ui);
  if (g_popup == popup) g_ours = written;
}

// The INFO page for the row whose INFO was clicked (kRows: the top INFO).
void WriteInfoTexts() {
  int infoFor = -1;
  void* about = nullptr;
  std::vector<void*> pages;
  {
    std::lock_guard<std::mutex> ui(g_ui);
    infoFor = g_infoFor;
    about = g_about;
    pages = g_infoPages;
  }
  static std::string title, text1, text2;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const std::string how = "Save configs with /echo-config in the Atlas Discord bot: a name and your whole "
                            "config.json, up to 4. They are kept on Atlas for you only.";
    if (infoFor < 0 || infoFor >= static_cast<int>(kRows)) {
      title = "CHANGE CONFIG";
      text1 = "Switch the server Echo connects to. The top row is the config Echo runs on now.";
      text2 = how;
    } else {
      const Row& row = g_rows[static_cast<std::size_t>(infoFor)];
      const Saved* config = nullptr;
      if (row.saved >= 0 && static_cast<std::size_t>(row.saved) < g_saved.size())
        config = &g_saved[static_cast<std::size_t>(row.saved)];
      if (infoFor == 0)
        for (const Saved& c : g_saved)
          if (config == nullptr && SameConfig(c.config, g_running)) config = &c;
      if (config != nullptr) {
        title = Shown(config->name);
        text1 = "Server: " + config->server + "\nSaved: " + config->saved.substr(0, 10);
      } else if (infoFor == 0) {
        title = row.name;
        text1 = "Server: " + ServerOf(g_running) + "\nNot saved: save it with /echo-config to switch back to it.";
      } else {
        title = "ADD A CONFIG";
        text1 = "No config here yet.";
      }
      text2 = infoFor == 0 ? "Echo is running on this config." :
              config != nullptr ? "Pick it and press RESTART: Echo writes it to config.json and starts again on it."
                                : how;
    }
  }
  if (infoFor == static_cast<int>(kRows)) {  // the top INFO: what CHANGE CONFIG is
    if (about != nullptr) {
      platform::SetText(about, kAboutTitle, "CHANGE CONFIG");
      platform::SetText(about, kAboutSubtitle, "HOW IT WORKS");
      for (std::size_t i = 0; i < kAboutParagraphs.size(); ++i)
        platform::SetText(about, kAboutParagraphs[i], kAboutTexts[i]);
    }
    return;
  }
  for (void* page : pages) {
    platform::SetText(page, kInfoTitle, title.c_str());
    platform::SetText(page, kInfoHead1, "CONFIG");
    platform::SetText(page, kInfoText1, text1.c_str());
    platform::SetText(page, kInfoHead2, "HOW IT WORKS");
    platform::SetText(page, kInfoText2, text2.c_str());
    platform::SetText(page, kInfoOk, "OK");
    platform::SetText(page, kInfoNote, "");
  }
}

void WriteButton(const std::vector<void*>& buttons) {
  for (void* b : buttons)
    if (CanvasText(b, kButtonText) == kStockButton) {
      platform::SetText(b, kButtonText, "CHANGE CONFIG");
      evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] main menu button: CHANGE CONFIG");
    }
}

}  // namespace

void Frame() {
  static long long lastWrite = 0;
  const long long now = NowMs();
  static long long lastButton = 0;
  std::vector<void*> buttons;
  long long rewriteUntil = 0, infoUntil = 0;
  {
    std::lock_guard<std::mutex> ui(g_ui);
    rewriteUntil = g_rewriteUntil;
    infoUntil = g_infoUntil;
    if (!g_buttons.empty() && (now < g_buttonsUntil || now - lastButton >= 1000)) {
      lastButton = now;
      buttons = g_buttons;
    }
  }
  WriteButton(buttons);
  if (g_textsDirty.exchange(false) || (now < rewriteUntil && now - lastWrite >= 100)) {
    lastWrite = now;
    WritePopupTexts();
  }
  static long long lastInfo = 0;
  if (now < infoUntil && now - lastInfo >= 100) {
    lastInfo = now;
    WriteInfoTexts();
  }
}

// A click while OK's hover sprite is up, on a row other than the running config's: never reaches the game.
void OnEvent(std::uint64_t /*space*/, std::uint64_t event) {
  std::uint64_t symbol = 0;
  std::memcpy(&symbol, reinterpret_cast<const void*>(event + evr::event_layout::kSymbolOffset), 8);
  if (symbol != kClicked) return;
  int selected = 0;
  {
    std::lock_guard<std::mutex> ui(g_ui);
    const long long now = NowMs();
    if (now - g_lastPopupEvent > 60000) return;
    if (g_infoHover >= 0) {
      g_infoFor = g_infoHover;
      g_infoUntil = now + 2000;  // the INFO page opens: our texts over the lobby's
    }
    if (!g_ours || !g_okHovered || g_selected <= 0) return;
    selected = g_selected;
  }
  const std::uint64_t none = 0;
  std::memcpy(reinterpret_cast<void*>(event + evr::event_layout::kSymbolOffset), &none, 8);  // the game ignores it
  Saved chosen;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const int i = g_rows[static_cast<std::size_t>(selected)].saved;
    if (i >= 0 && static_cast<std::size_t>(i) < g_saved.size()) {
      chosen = g_saved[static_cast<std::size_t>(i)];
      found = true;
    }
  }
  if (!found || g_restarting.exchange(true)) return;
  std::thread(Restart, chosen).detach();
}

void OnElementVisible(void* canvas, std::uint64_t asset, std::uint32_t id, int on) {
  if (!Wants(asset)) return;  // most calls: no lock
  std::lock_guard<std::mutex> ui(g_ui);
  if (asset == kButtonCanvas) {
    bool known = false;
    for (void* b : g_buttons) known = known || b == canvas;
    if (!known && g_buttons.size() >= 32) g_buttons.erase(g_buttons.begin());  // an old menu's
    if (!known) {
      g_buttons.push_back(canvas);
      g_buttonsUntil = NowMs() + 500;  // the game writes its own text while the menu opens
    }
    return;
  }
  if (asset == kAboutCanvas) {
    g_about = canvas;
    return;
  }
  if (asset == kInfoCanvas) {
    bool known = false;
    for (void* p : g_infoPages) known = known || p == canvas;
    if (!known && g_infoPages.size() >= 4) g_infoPages.erase(g_infoPages.begin());
    if (!known) g_infoPages.push_back(canvas);
    return;
  }
  if (asset != kPopupCanvas) return;
  const long long now = NowMs();
  if (canvas != g_popup || now - g_lastPopupEvent > 2000) {
    if (canvas != g_popup) g_ours = false;
    g_popup = canvas;
    g_rewriteUntil = now + 1500;  // the popup opens: our texts over the stock ones while it settles
    Wake();                       // and the list fresh
  }
  g_lastPopupEvent = now;
  if (id == kOkHover) g_okHovered = on != 0;
  for (std::size_t i = 0; i < kRows; ++i)
    if (id == kInfoHover[i]) g_infoHover = on != 0 ? static_cast<int>(i) : (g_infoHover == static_cast<int>(i) ? -1 : g_infoHover);
  if (id == kTopInfoHover) g_infoHover = on != 0 ? static_cast<int>(kRows) : (g_infoHover == static_cast<int>(kRows) ? -1 : g_infoHover);
  for (std::size_t i = 0; i < kRows; ++i)
    if (id == kSelected[i] && on != 0 && g_selected != static_cast<int>(i)) {
      g_selected = static_cast<int>(i);
      g_textsDirty.store(true);  // OK or RESTART
    }
}

void OnCanvasCreated(void* canvas, std::uint64_t asset) {
  if (asset == kButtonCanvas) OnElementVisible(canvas, asset, 0, 1);
}

bool Wants(std::uint64_t asset) {
  return asset == kPopupCanvas || asset == kInfoCanvas || asset == kAboutCanvas || asset == kButtonCanvas;
}

void OnCanvasGone(void* canvas) {
  std::lock_guard<std::mutex> ui(g_ui);
  g_buttons.erase(std::remove(g_buttons.begin(), g_buttons.end(), canvas), g_buttons.end());
  g_infoPages.erase(std::remove(g_infoPages.begin(), g_infoPages.end(), canvas), g_infoPages.end());
  if (g_about == canvas) g_about = nullptr;
  if (g_popup == canvas) g_popup = nullptr, g_ours = false;
}

void Start() {
  const std::string running = platform::ReadText(platform::ConfigPath());
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_running = running;
  }
  std::thread(Worker).detach();
}

}  // namespace evr_config_switch
