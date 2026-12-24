// UPDATES card and panel (PC). See updates.h, updates_level.h (where the card stands) and updates_panel.h (what it says).
//
// The card is the stock UPDATE NEWS card (actor 0x27dfdb284b22a843); it is enabled only while there is an update.
// Its click reaches the home page as 0xfb75d76107e450d8 from a relay actor, and the home page opens the stock news
// pop-up (actor 0x777cf8ceec9bfd21; header, picture, news lines, LEARN MORE left and CONTINUE right). We send that
// same event once when the menu first shows, so a new update opens the panel by itself. On opening, the pop-up's
// script writes its stock texts, so we write ours again for a while after each opening.
// Left is SKIP / LATER: rewritten into the right click, so the stock LEARN MORE link never opens and the panel closes.
// Right is UPDATE / RESTART NOW: rewritten into an event no script handles, so the panel stays open to show progress.
//
// The update itself is the loader's (hid.dll): it checked the feed at launch and keeps the verified offer. We read its
// status as JSON and ask it to start, skip or relaunch through its exports. Download, signature and hash checks,
// staging and rollback all stay in evr-updater.
#include "updates/updates.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "evr/actors.h"
#include "evr/core.h"
#include "evr/events.h"
#include "evr/frame.h"
#include "evr/launch_args.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "evr/ui_text.h"
#include "friends/friends_package.h"
#include "menu/multiplayer.h"
#include "updates/offer_art.h"
#include "updates/updates_level.h"
#include "updates/updates_panel.h"

namespace evr_updates {
namespace {

namespace ul = evr_updates_level;
namespace up = evr_updates_panel;

// ---- the card's level edits ----

using Edit = bool (*)(const ul::Bytes&, ul::Bytes*, std::string*);

struct Table {
  const char* label;
  std::uint64_t type;
  Edit edit;
  ul::Bytes served;
};
Table g_tables[] = {
    {"updates card pointer mesh", ul::kPointerMeshType, &ul::EditPointerMeshes, {}},
    {"updates card transform", ul::kTransformType, &ul::EditTransforms, {}},
    {"updates card actor data", ul::kActorDataType, &ul::EditActorData, {}},
};

bool Transform(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void* user) {
  auto* t = static_cast<Table*>(user);
  const auto* p = static_cast<const std::uint8_t*>(original);
  std::string why;
  ul::Bytes result;
  if (!t->edit(ul::Bytes(p, p + size), &result, &why)) {
    evr::Log(evr::LogLevel::Warning, "[EVR.UPDATES] %s not edited: %s", t->label, why.c_str());
    return false;
  }
  t->served = std::move(result);
  *out = t->served.data();
  *outSize = t->served.size();
  return true;
}

// ---- the loader's exports (hid.dll next to echovr.exe) ----

using StatusFn = std::size_t (*)(char* buffer, std::size_t capacity);
using CallFn = int (*)();

struct Loader {
  StatusFn status = nullptr;
  CallFn start = nullptr, skip = nullptr, relaunch = nullptr, bootOk = nullptr;
};
Loader g_loader;

bool FindLoader() {
  const std::string path = evr::GameDir() + "\\hid.dll";
  HMODULE h = GetModuleHandleA(path.c_str());
  if (h == nullptr) return false;
  g_loader.status = reinterpret_cast<StatusFn>(GetProcAddress(h, "EvrUpdateStatus"));
  g_loader.start = reinterpret_cast<CallFn>(GetProcAddress(h, "EvrUpdateStart"));
  g_loader.skip = reinterpret_cast<CallFn>(GetProcAddress(h, "EvrUpdateSkip"));
  g_loader.relaunch = reinterpret_cast<CallFn>(GetProcAddress(h, "EvrUpdateRelaunch"));
  g_loader.bootOk = reinterpret_cast<CallFn>(GetProcAddress(h, "EvrUpdateBootOk"));
  return g_loader.status != nullptr && g_loader.start != nullptr && g_loader.skip != nullptr &&
         g_loader.relaunch != nullptr;
}

bool ReadStatus(up::Status* out) {
  std::string buf(16 * 1024, '\0');
  std::size_t n = g_loader.status(buf.data(), buf.size());
  if (n > buf.size()) {
    buf.assign(n, '\0');
    n = g_loader.status(buf.data(), buf.size());
  }
  if (n == 0 || n > buf.size()) return false;
  buf.resize(n);
  try {
    const auto j = nlohmann::json::parse(buf);
    up::Status s;
    s.state = up::StateFromName(j.value("state", ""));
    s.version = j.value("version", "");
    s.title = j.value("title", "");
    s.error = j.value("error", "");
    s.notes = j.value("notes", std::vector<std::string>{});
    s.files = j.value("files", 0ULL);
    s.bytes = j.value("bytes", 0ULL);
    s.done = j.value("done", 0ULL);
    s.total = j.value("total", 0ULL);
    s.relaunch = j.value("relaunch", false);
    s.skipped = j.value("skipped", false);
    *out = std::move(s);
    return true;
  } catch (const nlohmann::json::exception& e) {
    evr::Log(evr::LogLevel::Warning, "[EVR.UPDATES] loader status unreadable: %s", e.what());
    return false;
  }
}

// ---- the offered release's poster (offer_art.h) ----

evr_offer_art::OfferArt g_art{false};
std::string g_artBase;  // set by Install

bool ServeArt(const void*, std::uint64_t, const void** out, std::uint64_t* outSize, void* user) {
  return g_art.Serve(user != nullptr, out, outSize);
}

void FetchArt(const up::Status& s) {
  const std::string url = g_art.Claim(s.title, s.version, g_artBase, GetTickCount64());
  if (url.empty()) return;
  std::thread([url] {
    evr::HttpReply r = evr::Http("GET", url, "", "", evr_offer_art::kMaxBytes);
    const std::size_t n = r.body.size();
    const bool ok = g_art.Finish(r.ok && r.status == 200 ? std::move(r.body) : std::string());
    evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] the offered release's poster: %s (HTTP %ld, %zu bytes)",
             ok ? "ready" : "none, the stock picture shows", r.status, n);
  }).detach();
}

// ---- the menu ----

constexpr std::uint64_t kCard = ul::kCard;
constexpr std::uint64_t kPopup = 0x777CF8CEEC9BFD21ULL;  // the stock news pop-up
// What the card's click becomes: the home page receives fb75d761 from this relay actor, key 6cfc99d2, and opens the
// pop-up. We send the same event to open the panel by itself.
constexpr std::uint64_t kOpenPanel = 0xFB75D76107E450D8ULL;
constexpr std::uint64_t kOpenRelay = 0x08324E714B4A21AAULL;
constexpr std::uint64_t kOpenKey = 0x6CFC99D2A9BDA0DFULL;
constexpr std::uint64_t kLeftClicked = evr::Symbol64("evt_left_btn_clicked");
constexpr std::uint64_t kRightClicked = evr::Symbol64("evt_right_btn_clicked");  // the pop-up closes on it
constexpr std::uint64_t kSwallowed = evr::Symbol64("evt_evr_updates_handled");  // no script handles it
constexpr int kRewriteFrames = 90;   // after the pop-up opens, its script writes the stock texts; ours win after it
constexpr int kPollFrames = 10;
constexpr int kAutoOpenFrames = 180;  // after the menu first shows, before the panel opens by itself

// Each text we own, with the stock text the game writes there (the pop-up writes its own on every opening; the
// text filter swaps it for ours as it is written, so the stock one never shows).
struct Item {
  std::uint64_t actor;
  std::uint64_t id;
  std::string up::Texts::*field;
  const char* stock;     // prefix of the game's own text for it
  bool whileOpen;        // swapped only while our panel is open (other pop-ups use the same button texts)
};
const Item kItems[] = {
    {kCard, evr::Symbol64("text"), &up::Texts::card, "SELF-GOALING PATCH", false},
    {kPopup, evr::Symbol64("headertext"), &up::Texts::header, "SELF-GOALING PATCH", false},
    {kPopup, evr::Symbol64("bodytext1"), &up::Texts::news, "Check out the Echo VR Mission Logs", false},
    {kPopup, evr::Symbol64("lefttext"), &up::Texts::left, "LEARN MORE", true},
    {kPopup, evr::Symbol64("righttext"), &up::Texts::right, "CONTINUE", true},
};
constexpr std::size_t kItemCount = sizeof(kItems) / sizeof(kItems[0]);

// Game-loop thread only.
std::string g_shown[kItemCount];
bool g_autoOpened = false;
bool g_nobodyThere = false;  // -headless or -autoupdate: the panel never opens by itself

// Shared with the event listener and the text filter, which the game calls from its worker threads too. Under g_mutex;
// never held while the game or the loader is called: the events we send come back to the listener on the same thread.
std::mutex g_mutex;
up::Status g_status;
bool g_haveStatus = false;
up::Texts g_texts;          // what we show now
std::uint64_t g_space = 0;  // the menu's space, from the card's own events
int g_cardShown = -1;       // what we last told the game: -1 nothing yet
int g_rewrite = 0;
int g_poll = 0;
int g_menuFrames = -1;      // frames since the menu first showed; -1 not yet
bool g_bootOkSent = false;
bool g_panelOpen = false;   // between the open event and a click that closes it

// g_mutex not held.
void Act(up::Action a, const std::string& version) {
  if (a == up::Action::kNone) return;
  const char* what = a == up::Action::kStart ? "start" : a == up::Action::kSkip ? "skip" : "relaunch";
  evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] %s %s", what, version.c_str());
  // The loader's calls do file and network work; keep them off the game loop.
  std::thread([a] {
    const int r = a == up::Action::kStart ? g_loader.start() : a == up::Action::kSkip ? g_loader.skip()
                                                                                         : g_loader.relaunch();
    evr::Log(r == 0 ? evr::LogLevel::Info : evr::LogLevel::Warning, "[EVR.UPDATES] loader answered %d", r);
  }).detach();
  std::lock_guard<std::mutex> lock(g_mutex);
  g_poll = 0;
}

// The relay's index in the menu space, for the open event's sender word.
bool OpenPanel(std::uint64_t space) {
  const int relay = evr::ActorIndex(space, kOpenRelay);
  if (relay < 0 || !evr::IsReadable(reinterpret_cast<const void*>(space + 0x58), 8)) return false;
  std::uint64_t ev[5];
  ev[0] = kOpenPanel;
  ev[1] = *reinterpret_cast<const std::uint64_t*>(space + 0x58);
  ev[2] = evr::SenderWord(static_cast<std::uint16_t>(relay));
  ev[3] = kOpenKey;
  ev[4] = ~0ULL;
  return evr::SendComponentEvent(space, ev);
}

void Frame() {
  if (g_loader.status == nullptr) return;
  bool poll;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    poll = --g_poll <= 0;
    if (poll) g_poll = kPollFrames;
  }
  if (poll) {
    up::Status s;
    if (ReadStatus(&s)) {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (!g_haveStatus || s.state != g_status.state)
        evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] status %d version=%s skipped=%d relaunch=%d error=%s",
                 static_cast<int>(s.state), s.version.c_str(), s.skipped ? 1 : 0, s.relaunch ? 1 : 0, s.error.c_str());
      g_status = std::move(s);
      g_haveStatus = true;
    }
  }
  up::Status status;
  up::Texts t;
  std::uint64_t space = 0;
  int cardShown = -1;
  bool force = false, menuSettled = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_haveStatus) return;
    g_texts = up::Compose(g_status);
    status = g_status;
    t = g_texts;
    space = g_space;
    cardShown = g_cardShown;
    force = g_rewrite > 0;
    if (force) --g_rewrite;
    if (space != 0 && g_menuFrames >= 0 && g_menuFrames < kAutoOpenFrames) ++g_menuFrames;
    menuSettled = g_menuFrames >= kAutoOpenFrames;
  }
  if (up::CardVisible(status) && !g_nobodyThere) FetchArt(status);
  for (std::size_t i = 0; i < kItemCount; ++i) {
    const std::string& text = t.*(kItems[i].field);
    if (!force && g_shown[i] == text) continue;
    if (evr::PostUiText(kItems[i].actor, kItems[i].id, text) == evr::UiTextResult::Queued) g_shown[i] = text;
  }
  if (space == 0) return;
  const int visible = up::CardVisible(status) ? 1 : 0;
  if (visible != cardShown && evr::SetActorEnabled(space, kCard, visible != 0)) {
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (g_space == space) g_cardShown = visible;  // else a new menu: its card is still to be set
    }
    evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] card %s", visible ? "shown" : "hidden");
  }
  if (!g_autoOpened && menuSettled && status.state != up::State::kChecking && !g_art.Waiting(GetTickCount64())) {
    g_autoOpened = true;
    // With -spectatorstream or -mp the game is already on its way to a match, with nobody to answer the panel.
    if (up::OpensByItself(status) && g_nobodyThere)
      evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] -headless or -autoupdate: the panel stays closed");
    else if (up::OpensByItself(status) && evr_multiplayer::RunningInSpace(space))
      evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] multiplayer runs: the panel stays closed, the card has the update");
    else if (up::OpensByItself(status))
      evr::Log(OpenPanel(space) ? evr::LogLevel::Info : evr::LogLevel::Warning, "[EVR.UPDATES] panel opened by itself");
  }
}

// The game's own texts as it writes them: the pop-up's stock header, news and button labels become ours, and its
// LEARN MORE tooltip ("Open the hyperlink") is blanked while our panel is open.
const char* Filter(std::uint64_t item, const char* text) {
  if (text == nullptr) return nullptr;
  const bool tooltip = std::strcmp(text, "Open the hyperlink") == 0;
  const Item* found = nullptr;
  for (const Item& it : kItems)
    if (found == nullptr && it.id == item && std::strncmp(text, it.stock, std::strlen(it.stock)) == 0) found = &it;
  if (!tooltip && found == nullptr) return nullptr;  // most texts: no lock
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_haveStatus || !up::CardVisible(g_status)) return nullptr;
  if (tooltip && g_panelOpen) return "";
  if (found == nullptr || (found->whileOpen && !g_panelOpen)) return nullptr;
  return evr::KeepText(g_texts.*(found->field));
}

void Event(std::uint64_t space, std::uint64_t event) {
  if (!evr::IsReadable(reinterpret_cast<const void*>(event), evr::event_layout::kEventBytes)) return;
  auto* symbol = reinterpret_cast<std::uint64_t*>(event + evr::event_layout::kSymbolOffset);
  if (*symbol == kOpenPanel) {
    const auto* w = reinterpret_cast<const std::uint64_t*>(event);
    evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] panel opening words=%016llx %016llx %016llx %016llx %016llx",
             (unsigned long long)w[0], (unsigned long long)w[1], (unsigned long long)w[2], (unsigned long long)w[3],
             (unsigned long long)w[4]);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_rewrite = kRewriteFrames;
    g_poll = 0;
    g_panelOpen = true;
    return;
  }
  const std::uint64_t sender = evr::EventSender(space, event);
  if (sender == kCard) {
    bool booted = false;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (g_space != space) {
        g_space = space;
        g_cardShown = -1;
        if (g_menuFrames < 0) g_menuFrames = 0;
      }
      booted = !g_bootOkSent && g_loader.bootOk != nullptr;
      if (booted) g_bootOkSent = true;
    }
    if (booted) {  // the main menu is up: this runtime version boots
      evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] main menu reached: boot ok -> %d", g_loader.bootOk());
    }
    return;
  }
  const std::uint64_t s = *symbol;
  if (sender != kPopup || (s != kLeftClicked && s != kRightClicked)) return;
  up::Action action = up::Action::kNone;
  std::string version;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_haveStatus) return;
    version = g_status.version;
    if (s == kLeftClicked) {
      *symbol = kRightClicked;  // the stock LEARN MORE link never opens; the panel closes as on CONTINUE
      g_panelOpen = false;
      action = up::OnLeft(g_status);
    } else if (!up::RightKeepsOpen(g_status)) {  // nothing to do: the game closes the panel
      g_panelOpen = false;
      return;
    } else {
      *symbol = kSwallowed;
      action = up::OnRight(g_status);
    }
  }
  Act(action, version);
}

}  // namespace

std::uint64_t PictureFor(std::uint64_t element, std::uint64_t texture) {
  if (element != evr_offer_art::kPopupPicture && element != evr_offer_art::kCardPicture) return texture;
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_art.TextureFor(element, texture, g_haveStatus && up::CardVisible(g_status), g_panelOpen);
}

void Install(const std::string& artBase) {
  for (Table& t : g_tables)
    if (!evr::RegisterResourceTransform(t.type, ul::kLevel, &Transform, &t, t.label))
      evr::Log(evr::LogLevel::Warning, "[EVR.UPDATES] %s: transform not registered", t.label);
  if (!FindLoader()) {
    evr::Log(evr::LogLevel::Warning, "[EVR.UPDATES] the loader has no update exports: the card stays the stock one");
    return;
  }
  g_artBase = evr_offer_art::Base(artBase);
  namespace fp = nevr_friends_package;
  static bool payload = true;  // its address: ServeArt's `user` for the payload
  evr::RegisterResourceTransform(fp::kTextureDescriptorType, evr_offer_art::kOfferTexture, &ServeArt, nullptr, "offered update art");
  evr::RegisterResourceTransform(fp::kTexturePayloadType, evr_offer_art::kOfferTexture, &ServeArt, &payload, "offered update art");
  g_nobodyThere = evr::HasArg(L"-headless") || evr::AutoUpdates();
  evr::OnFrame(&Frame);
  evr::OnComponentEvent(&Event);
  evr::OnUiTextSet(&Filter);
  evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] ready");
}

}  // namespace evr_updates
