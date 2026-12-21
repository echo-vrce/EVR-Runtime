// menu/config_switch_pc.cpp: see config_switch.h.
//
// The popup is the stock SELECT SOCIAL LOBBY (canvas d5a6defebc9d0340), with its texts rewritten (menu/config_list.h
// lays out the rows). Its rows are read from the canvas's own visibility: a row's hover sprite shows while the
// pointer is on it and its selected marker shows once it is picked. Clicks all come from the tablet's pointer, so a
// click is OK's when OK's hover sprite is up. OK on a row other than the first never reaches the game (it would
// switch the social lobby): the config is written to _local\config.json and Echo restarts on it.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>

#include "menu/config_switch.h"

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
#include "evr/frame.h"
#include "menu/config_list.h"
#include "menu/regions.h"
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
std::string g_running;  // _local\config.json as Echo started on it
bool g_listKnown = false;
std::array<Row, kRows> g_rows{};

std::condition_variable g_wake;
bool g_wakeFlag = false;

// Game-loop thread only.
void* g_popup = nullptr;
std::vector<void*> g_buttons;  // copies of the button canvas seen (the CHANGE LOBBY one is written)
int g_selected = 0;            // the popup's picked row
int g_infoHover = -1;          // the row whose INFO the pointer is on (kRows: the top INFO), -1 none
int g_infoFor = -1;            // the row whose INFO was clicked last
long long g_infoUntil = 0;     // steady ms: write the INFO page texts until then
std::vector<void*> g_infoPages;
void* g_about = nullptr;
bool g_okHovered = false;
long long g_rewriteUntil = 0;  // steady ms: write the popup texts until then
long long g_lastPopupEvent = 0;
std::atomic<bool> g_textsDirty{false};
std::atomic<bool> g_restarting{false};

long long NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string LocalDir() {
  std::string dir = evr::PluginsDir();  // <game>\bin\win10\plugins
  for (int up = 0; up < 3; ++up) {
    const std::size_t cut = dir.find_last_of("\\/");
    if (cut == std::string::npos) return {};
    dir.resize(cut);
  }
  return dir + "\\_local";
}

std::string ReadText(const std::string& path) {
  std::string text;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[4096];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
  }
  return text;
}

bool WriteText(const std::string& path, const std::string& text) {
  const std::string tmp = path + ".evr-tmp";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (f == nullptr) return false;
  const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
  if (std::fclose(f) != 0 || !ok) return false;
  return MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

void Wake() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_wakeFlag = true;
  }
  g_wake.notify_all();
}

// Worker: the saved configs from Atlas (a copy is kept in _local, for when Echo runs on a config of another
// server and Atlas cannot be asked), laid out against the running config.
void Worker() {
  const std::string cache = LocalDir() + "\\evr-configs.json";
  std::string lastError;
  bool fromAtlas = false;
  for (;;) {
    const evr_social::RpcReply r = evr_social::CallRpc("echo/configs", "{}");
    std::string body;
    if (r.ok) {
      body = r.body;
      if (ReadText(cache) != body) WriteText(cache, body);
      if (!fromAtlas) evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] saved configs read from Atlas");
      fromAtlas = true;
      lastError.clear();
    } else {
      body = ReadText(cache);
      if (r.error != lastError)
        evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] Atlas configs not read (%s): %s", r.error.c_str(),
                 body.empty() ? "none known" : "the last copy is used");
      lastError = r.error;
    }
    const std::string previous = ReadText(LocalDir() + "\\config.json.evr-prev");
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      std::vector<Saved> saved = WithPrevious(ParseSaved(body), previous, g_running);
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

// Writes the chosen config and starts Echo again with this run's command line, then ends this run (as the
// updater's relaunch does: a normal exit from here would run DLL detaches under the game's threads).
void Restart(Saved config) {
  const std::string path = LocalDir() + "\\config.json";
  std::string text = config.config;
  const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
  if (doc.is_object()) text = doc.dump(2) + "\n";
  const std::string previous = ReadText(path);
  if (!previous.empty()) WriteText(path + ".evr-prev", previous);
  if (!WriteText(path, text)) {
    evr::Log(evr::LogLevel::Warning, "[EVR.CONFIG] restart: config.json not written (error %lu)", GetLastError());
    g_restarting.store(false);
    return;
  }
  wchar_t exe[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    evr::Log(evr::LogLevel::Warning, "[EVR.CONFIG] restart: own path unknown");
    g_restarting.store(false);
    return;
  }
  std::wstring dir(exe);
  dir.resize(dir.find_last_of(L"\\/"));
  std::wstring cmd = GetCommandLineW();
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] restart on \"%s\" (%s): config.json written, Echo starts again",
           config.name.c_str(), config.server.c_str());
  if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
    evr::Log(evr::LogLevel::Warning, "[EVR.CONFIG] restart: Echo not started (error %lu); config.json is written",
             GetLastError());
    g_restarting.store(false);
    return;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  TerminateProcess(GetCurrentProcess(), 0);
}

// The text of element `index` of a canvas (its text pool: [canvas+0x268] offsets, [+0x2a0] base), "" if none.
std::string CanvasText(void* canvas, std::uint32_t index) {
  const auto* c = static_cast<const std::uint8_t*>(canvas);
  if (!evr::IsReadable(c, 0x2a8)) return {};
  std::uint64_t records = 0, count = 0, offsets = 0, base = 0;
  std::memcpy(&records, c + 0x90, 8);
  std::memcpy(&count, c + 0xb8, 8);
  std::memcpy(&offsets, c + 0x268, 8);
  std::memcpy(&base, c + 0x2a0, 8);
  if (index >= count || records == 0 || offsets == 0 || base == 0) return {};
  const auto* rec = reinterpret_cast<const std::uint8_t*>(records + std::uint64_t{index} * 0xe0);
  if (!evr::IsReadable(rec, 0xe0)) return {};
  std::uint32_t type = 0, slot = 0;
  std::memcpy(&type, rec + 8, 4);
  std::memcpy(&slot, rec + 0x90, 4);
  if (type != 1) return {};
  const auto* off = reinterpret_cast<const std::uint8_t*>(offsets + std::uint64_t{slot} * 4);
  if (!evr::IsReadable(off, 4)) return {};
  std::uint32_t at = 0;
  std::memcpy(&at, off, 4);
  const auto* text = reinterpret_cast<const char*>(base + at);
  if (!evr::IsReadable(text, 32)) return {};
  return std::string(text, strnlen(text, 32));
}

void WritePopupTexts() {
  if (g_popup == nullptr) return;
  static std::array<std::string, kRows> names;
  static std::string ok;
  bool restart = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (std::size_t i = 0; i < kRows; ++i) names[i] = g_listKnown ? g_rows[i].name : (i == 0 ? "LOADING.." : "");
    restart = g_selected > 0 && g_rows[static_cast<std::size_t>(g_selected)].saved >= 0;
  }
  ok = restart ? "RESTART" : "OK";
  evr_regions::SetCanvasText(g_popup, kTitle, "SELECT CONFIG");
  evr_regions::SetCanvasText(g_popup, kFirstHeader, "CURRENT CONFIG");
  evr_regions::SetCanvasText(g_popup, kOthersHeader, "SAVED CONFIGS");
  for (std::size_t i = 0; i < kRows; ++i) evr_regions::SetCanvasText(g_popup, kNames[i], names[i].c_str());
  evr_regions::SetCanvasText(g_popup, kOk, ok.c_str());
}

// The INFO page for row `row` (kRows: the top INFO).
void WriteInfoTexts() {
  static std::string title, text1, text2;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const std::string how = "Save configs with /echo-config in the Atlas Discord bot: a name and your whole "
                            "config.json, up to 4. They are kept on Atlas for you only.";
    if (g_infoFor < 0 || g_infoFor >= static_cast<int>(kRows)) {
      title = "CHANGE CONFIG";
      text1 = "Switch the server Echo connects to. The top row is the config Echo runs on now.";
      text2 = how;
    } else {
      const Row& row = g_rows[static_cast<std::size_t>(g_infoFor)];
      const Saved* config = nullptr;
      if (row.saved >= 0 && static_cast<std::size_t>(row.saved) < g_saved.size())
        config = &g_saved[static_cast<std::size_t>(row.saved)];
      if (g_infoFor == 0)
        for (const Saved& c : g_saved)
          if (config == nullptr && SameConfig(c.config, g_running)) config = &c;
      if (config != nullptr) {
        title = Shown(config->name);
        text1 = "Server: " + config->server + "\nSaved: " + config->saved.substr(0, 10);
      } else if (g_infoFor == 0) {
        title = row.name;
        text1 = "Server: " + ServerOf(g_running) + "\nNot saved: save it with /echo-config to switch back to it.";
      } else {
        title = "ADD A CONFIG";
        text1 = "No config here yet.";
      }
      text2 = g_infoFor == 0 ? "Echo is running on this config." :
              config != nullptr ? "Pick it and press RESTART: Echo writes it to config.json and starts again on it."
                                : how;
    }
  }
  if (g_infoFor == static_cast<int>(kRows)) {  // the top INFO: what CHANGE CONFIG is
    if (g_about != nullptr) {
      evr_regions::SetCanvasText(g_about, kAboutTitle, "CHANGE CONFIG");
      evr_regions::SetCanvasText(g_about, kAboutSubtitle, "HOW IT WORKS");
      for (std::size_t i = 0; i < kAboutParagraphs.size(); ++i)
        evr_regions::SetCanvasText(g_about, kAboutParagraphs[i], kAboutTexts[i]);
    }
    return;
  }
  for (void* page : g_infoPages) {
    evr_regions::SetCanvasText(page, kInfoTitle, title.c_str());
    evr_regions::SetCanvasText(page, kInfoHead1, "CONFIG");
    evr_regions::SetCanvasText(page, kInfoText1, text1.c_str());
    evr_regions::SetCanvasText(page, kInfoHead2, "HOW IT WORKS");
    evr_regions::SetCanvasText(page, kInfoText2, text2.c_str());
    evr_regions::SetCanvasText(page, kInfoOk, "OK");
    evr_regions::SetCanvasText(page, kInfoNote, "");
  }
}

void WriteButton() {
  for (void* b : g_buttons)
    if (CanvasText(b, kButtonText) == kStockButton) {
      evr_regions::SetCanvasText(b, kButtonText, "CHANGE CONFIG");
      evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] main menu button: CHANGE CONFIG");
    }
}

void Frame() {
  static long long lastWrite = 0;
  const long long now = NowMs();
  if (!g_buttons.empty()) {
    static long long lastButton = 0;
    if (now - lastButton >= 1000) {
      lastButton = now;
      WriteButton();
    }
  }
  if (g_textsDirty.exchange(false) || (now < g_rewriteUntil && now - lastWrite >= 100)) {
    lastWrite = now;
    WritePopupTexts();
  }
  static long long lastInfo = 0;
  if (now < g_infoUntil && now - lastInfo >= 100) {
    lastInfo = now;
    WriteInfoTexts();
  }
}

// A click while OK's hover sprite is up, on a row other than the running config's: never reaches the game.
void OnEvent(std::uint64_t /*space*/, std::uint64_t event) {
  std::uint64_t symbol = 0;
  std::memcpy(&symbol, reinterpret_cast<const void*>(event + evr::event_layout::kSymbolOffset), 8);
  if (symbol == kClicked && g_infoHover >= 0 && NowMs() - g_lastPopupEvent <= 60000) {
    g_infoFor = g_infoHover;
    g_infoUntil = NowMs() + 2000;  // the INFO page opens: our texts over the lobby's
  }
  if (symbol != kClicked || !g_okHovered || g_selected <= 0 || NowMs() - g_lastPopupEvent > 60000) return;
  const std::uint64_t none = 0;
  std::memcpy(reinterpret_cast<void*>(event + evr::event_layout::kSymbolOffset), &none, 8);  // the game ignores it
  Saved chosen;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const int i = g_rows[static_cast<std::size_t>(g_selected)].saved;
    if (i >= 0 && static_cast<std::size_t>(i) < g_saved.size()) {
      chosen = g_saved[static_cast<std::size_t>(i)];
      found = true;
    }
  }
  if (!found || g_restarting.exchange(true)) return;
  std::thread(Restart, chosen).detach();
}

}  // namespace

void OnElementVisible(void* canvas, std::uint64_t asset, std::uint32_t id, int on) {
  if (asset == kButtonCanvas) {
    bool known = false;
    for (void* b : g_buttons) known = known || b == canvas;
    if (!known && g_buttons.size() < 8) g_buttons.push_back(canvas);
    return;
  }
  if (asset == kAboutCanvas) {
    g_about = canvas;
    return;
  }
  if (asset == kInfoCanvas) {
    bool known = false;
    for (void* p : g_infoPages) known = known || p == canvas;
    if (!known && g_infoPages.size() < 4) g_infoPages.push_back(canvas);
    evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] TEMP info page %p element %u %s", canvas, id, on ? "shown" : "hidden");
    return;
  }
  if (asset != kPopupCanvas) return;
  const long long now = NowMs();
  if (canvas != g_popup || now - g_lastPopupEvent > 2000) {
    g_popup = canvas;
    g_rewriteUntil = now + 1500;  // the popup opens: our texts over the stock ones while it settles
    Wake();                       // and the list fresh
  }
  g_lastPopupEvent = now;
  if (id != 12 && id != 24 && id != 34 && id != 44 && id != 13 && id != 25 && id != 35 && id != 45 && id != kOkHover &&
      id != 28 && id != 38)  // TEMP (dev)
    evr::Log(evr::LogLevel::Info, "[EVR.CONFIG] TEMP popup element %u %s", id, on ? "shown" : "hidden");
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

void Install() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_running = ReadText(LocalDir() + "\\config.json");
  }
  evr::OnComponentEvent(&OnEvent);
  evr::OnFrame(&Frame);
  std::thread(Worker).detach();
}

}  // namespace evr_config_switch
