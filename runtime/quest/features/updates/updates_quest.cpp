// UPDATES card and panel on Quest (see updates_quest.h). Port of runtime/src/updates/updates_pc.cpp: names, items,
// constants and the panel logic are the PC's; what differs is said where it differs.
#include "features/updates/updates_quest.h"

#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "evr/actors.h"
#include "evr/events.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "features/actors/actors_quest.h"
#include "features/resources/resources_core.h"
#include "features/updates/updates_pins.h"
#include "features/updates/updates_status.h"
#include "log/log.h"
#include "game/switches.h"
#include "updates/news_texture.h"
#include "updates/offer_art.h"
#include "updates/updates_level.h"
#include "updates/updates_panel.h"

namespace evr::quest::updates {
namespace {

namespace ul = evr_updates_level;
namespace up = evr_updates_panel;
using evr::quest::log::Log;
using ull = unsigned long long;

std::atomic<int> g_stage{0};  // 0 not installed / off, 1 A, 2 B
bool g_sync = false;
Loader g_loader;

// ---- the card's level edits (PC: updates_pc.cpp:46-73; the Quest level is mnu_master_lowspec, pins header) ----
using Edit = bool (*)(const ul::Bytes&, ul::Bytes*, std::string*);
struct Table {
  const char* label;
  std::uint64_t type;
  Edit edit;
  ul::Bytes served;
  std::atomic<int> logged{0};  // bit 1: accepted logged, bit 2: refused logged
};
Table g_tables[] = {
    {"updates card pointer mesh", ul::kPointerMeshType, &ul::EditPointerMeshes, {}, {0}},
    {"updates card transform", ul::kTransformType, &ul::EditTransforms, {}, {0}},
    {"updates card actor data", ul::kActorDataType, &ul::EditActorData, {}, {0}},
};

bool Transform(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void* user) {
  auto* t = static_cast<Table*>(user);
  const auto* p = static_cast<const std::uint8_t*>(original);
  std::string why;
  ul::Bytes result;
  if (!t->edit(ul::Bytes(p, p + size), &result, &why)) {
    if (!(t->logged.fetch_or(2) & 2)) Log("updates: %s not edited: %s (bytes=%llu)", t->label, why.c_str(), (ull)size);
    return false;
  }
  if (g_stage.load() < 2) {
    if (!(t->logged.fetch_or(1) & 1))
      Log("updates: %s: the PC editor accepts the Quest table (bytes=%llu); stage A: not served", t->label, (ull)size);
    return false;
  }
  t->served = std::move(result);
  *out = t->served.data();
  *outSize = t->served.size();
  if (!(t->logged.fetch_or(1) & 1)) Log("updates: %s served (bytes=%llu)", t->label, (ull)size);
  return true;
}

// ---- the loader ----
bool ResolveLoader(const Loader* given) {
  if (given != nullptr) {
    g_loader = *given;
  } else {
    void* h = dlopen(kLoaderSoname, RTLD_NOW | RTLD_NOLOAD);
    void* where = h != nullptr ? h : RTLD_DEFAULT;
    g_loader.status = reinterpret_cast<std::size_t (*)(char*, std::size_t)>(dlsym(where, "EvrUpdateStatus"));
    g_loader.start = reinterpret_cast<int (*)()>(dlsym(where, "EvrUpdateStart"));
    g_loader.skip = reinterpret_cast<int (*)()>(dlsym(where, "EvrUpdateSkip"));
    g_loader.relaunch = reinterpret_cast<int (*)()>(dlsym(where, "EvrUpdateRelaunch"));
    Log("updates: loader exports via %s: status=%d start=%d skip=%d relaunch=%d",
        h != nullptr ? kLoaderSoname : "RTLD_DEFAULT", g_loader.status != nullptr, g_loader.start != nullptr,
        g_loader.skip != nullptr, g_loader.relaunch != nullptr);
    g_loader.find = reinterpret_cast<std::size_t (*)(const char*, char*, std::size_t)>(dlsym(where, "EvrFind"));
  }
  return g_loader.status != nullptr && g_loader.start != nullptr && g_loader.skip != nullptr &&
         g_loader.relaunch != nullptr;
}

bool ReadStatus(up::Status* out) {
  std::string buf(16 * 1024, '\0');
  std::size_t n = g_loader.status(buf.data(), buf.size());
  if (n > buf.size() && n <= (1u << 20)) {
    buf.assign(n, '\0');
    n = g_loader.status(buf.data(), buf.size());
  }
  if (n == 0 || n > buf.size()) return false;
  buf.resize(n);
  if (!ParseStatus(buf, out)) {
    Log("updates: loader status unreadable (bytes=%llu)", (ull)n);
    return false;
  }
  return true;
}

// ---- the offered release's poster (updates/offer_art.h; PC: updates_pc.cpp) ----
std::optional<evr_offer_art::OfferArt> g_art(std::in_place, true);
std::string g_artBase;  // set by Install
GetFile g_get = nullptr;

std::uint64_t NowMs() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool ServeArt(const void*, std::uint64_t, const void** out, std::uint64_t* outSize, void* user) {
  return g_art->Serve(user != nullptr, out, outSize);
}

void FetchArt(const up::Status& s) {
  if (g_get == nullptr) return;
  const std::string url = g_art->Claim(s.title, s.version, g_artBase, NowMs());
  if (url.empty()) return;
  auto call = [url] {
    std::string bytes = g_get(url, evr_offer_art::kMaxBytes);
    const std::size_t n = bytes.size();
    const bool ok = g_art->Finish(std::move(bytes));
    Log("updates: the offered release's poster: %s (%llu bytes)", ok ? "ready" : "none, the stock picture shows", (ull)n);
  };
  if (g_sync) call();
  else std::thread(call).detach();
}

// The setting for test builds: `evr-update-art`, one line (offer_art.h Base).
std::string ArtSetting(const std::string& root) {
  char line[512] = {};
  if (FILE* f = std::fopen((root + "/evr-update-art").c_str(), "rb")) {
    if (std::fgets(line, sizeof line, f) == nullptr) line[0] = 0;
    std::fclose(f);
  }
  return line;
}

void InstallOfferArt(const std::string& root) {
  g_artBase = evr_offer_art::Base(ArtSetting(root));
  static bool payload = true;  // its address: ServeArt's `user` for the payload
  constexpr std::uint64_t kDescriptor = 0xE2EFE7289D5985B8ULL, kPayload = 0x489BB35D53CA50E9ULL;  // CGTextureResource Android, AndroidGPU
  const bool ok = resources::RegisterQuestTransform(kDescriptor, evr_offer_art::kOfferTexture, 0, &ServeArt, nullptr, "offered update art") &&
                  resources::RegisterQuestTransform(kPayload, evr_offer_art::kOfferTexture, 1, &ServeArt, &payload, "offered update art");
  if (!ok) {
    g_get = nullptr;  // nothing could be served
    Log("updates: the offered release's poster was refused by the registry");
  }
}

// ---- the menu (PC: updates_pc.cpp:130-176) ----
constexpr std::uint64_t kOpenPanel = 0xFB75D76107E450D8ULL;  // evt_news_info_clicked (echo-symbols names it)
constexpr std::uint64_t kLeftClicked = evr::Symbol64("evt_left_btn_clicked");
constexpr std::uint64_t kRightClicked = evr::Symbol64("evt_right_btn_clicked");
constexpr std::uint64_t kSwallowed = evr::Symbol64("evt_evr_updates_handled");
constexpr int kPollFrames = 10;
// The pop-up's script writes its news line with SetText(SAssetElement) (the game's translated texts), which FilterText never
// sees, and it writes after the open event: ours is written again until the script is done (PC: kRewriteFrames, 90).
constexpr int kRewriteFrames = 180;
constexpr std::uint64_t kOpenRelay = 0x08324E714B4A21AAULL;  // who sends the open event when the card is clicked (as PC)
constexpr std::uint64_t kOpenKey = 0x6CFC99D2A9BDA0DFULL;
constexpr int kFindFrames = 60;       // looking for the menu while it is not loaded
constexpr int kAutoOpenFrames = 180;  // after the menu shows, before the panel opens by itself (as PC)
constexpr int kOpenTries = 5;         // the home page takes the open event only while it is up; it may not be yet

constexpr std::uint64_t kPopup = 0x777CF8CEEC9BFD21ULL;  // the stock news pop-up (the PC's; in the Quest's actor table)
struct Item {
  std::uint64_t actor;
  std::uint64_t id;
  std::string up::Texts::*field;
  const char* stock;
  bool whileOpen;
};
const Item kItems[] = {
    {ul::kCard, evr::Symbol64("text"), &up::Texts::card, "SELF-GOALING PATCH", false},
    {kPopup, evr::Symbol64("headertext"), &up::Texts::header, "SELF-GOALING PATCH", false},
    {kPopup, evr::Symbol64("bodytext1"), &up::Texts::news, "Check out the Echo VR Mission Logs", false},
    {kPopup, evr::Symbol64("lefttext"), &up::Texts::left, "LEARN MORE", true},
    {kPopup, evr::Symbol64("righttext"), &up::Texts::right, "CONTINUE", true},
};
constexpr std::size_t kItemCount = sizeof(kItems) / sizeof(kItems[0]);

std::mutex g_mu;  // status and texts: written on the frame, read by FilterText (SetText's thread)
up::Status g_status;
bool g_haveStatus = false;
up::Texts g_texts;
int g_poll = 0;
std::atomic<bool> g_panelOpen{false};
std::atomic<int> g_rewrite{0};  // frames left of kRewriteFrames
PostText g_post = nullptr;
std::string g_shown[kItemCount];  // game-loop thread: what was written last; empty: the filter's text or the stock one

// Game loop only, the atomics apart.
std::uint64_t g_space = 0;   // the menu's space, 0 while it is not loaded
int g_find = 0;
int g_cardShown = -1;        // what we last told the game: -1 nothing yet
std::atomic<bool> g_cardWoken{false};  // the game turned the card on itself
int g_menuFrames = 0;        // since the menu showed, or since the last try to open the panel
int g_openTries = 0;
std::atomic<bool> g_panelSeen{false};  // the pop-up wrote its texts, or was clicked: it did open

std::atomic<int> g_seen[kItemCount + 4];  // per item: stock prefix seen; +0 open, +1 left, +2 right, +3 swallowed

void Act(up::Action a, const std::string& version) {
  if (a == up::Action::kNone) return;
  const char* what = a == up::Action::kStart ? "start" : a == up::Action::kSkip ? "skip" : "relaunch";
  Log("updates: %s %s", what, version.c_str());
  auto call = [a] {
    const int r = a == up::Action::kStart ? g_loader.start() : a == up::Action::kSkip ? g_loader.skip()
                                                                                       : g_loader.relaunch();
    Log("updates: loader answered %d", r);
  };
  if (g_sync) call();
  else std::thread(call).detach();  // file and network work stays off the game loop (as on PC)
  g_poll = 0;
}

// What the game shows of ours follows the status. FilterText gives a text as the game writes it, once per opening or page
// load; what changes after that is written here, and only to what is loaded: the card with the menu, the pop-up while open.
void WriteChanged(const up::Texts& t) {
  if (g_post == nullptr) return;
  const bool open = g_panelOpen.load();
  const bool again = g_rewrite.load() > 0;
  if (again) g_rewrite -= kPollFrames;
  for (std::size_t i = 0; i < kItemCount; ++i) {
    if (again && kItems[i].actor == kPopup) g_shown[i].clear();
    if (kItems[i].actor == kPopup ? !open : g_space == 0) {
      g_shown[i].clear();
      continue;
    }
    const std::string& text = t.*(kItems[i].field);
    if (g_shown[i] != text && g_post(kItems[i].actor, kItems[i].id, text)) g_shown[i] = text;
  }
}

// The card's own click, sent by us.
bool OpenPanel() {
  const int relay = evr::ActorIndex(g_space, kOpenRelay);
  const std::uint64_t id = actors::SpaceId(g_space);
  if (relay < 0 || id == 0) return false;
  const std::uint64_t ev[5] = {kOpenPanel, id, evr::SenderWord(static_cast<std::uint16_t>(relay)), kOpenKey, ~0ULL};
  return evr::SendComponentEvent(g_space, ev);
}

// Finds the menu, or notices it is gone. PC learns the space from the card's events; here the list of spaces says it.
void FollowMenu() {
  if (g_space != 0 && actors::SpaceLoaded(g_space)) return;
  if (g_space != 0) {
    Log("updates: the menu is gone");
    g_panelOpen = false;
    g_find = 0;
  }
  if (g_find <= 0) {
    g_space = actors::FindSpace(ul::kCard);
    g_find = kFindFrames / kPollFrames;
    g_cardShown = -1;
    g_menuFrames = 0;
    if (g_space != 0) Log("updates: the menu is loaded");
  }
  --g_find;
}

void ShowOrHideCard(const up::Status& s) {
  if (g_cardWoken.exchange(false)) g_cardShown = -1;
  const int visible = up::CardVisible(s) ? 1 : 0;
  if (g_space == 0 || visible == g_cardShown || !evr::SetActorEnabled(g_space, ul::kCard, visible != 0)) return;
  g_cardShown = visible;
  Log("updates: card %s", visible ? "shown" : "hidden");
}

// A new update opens the panel, once per start. A try nobody answered is repeated: the player may still be signing in.
void OpenByItself(const up::Status& s) {
  if (g_space == 0 || g_openTries >= kOpenTries || g_panelSeen.load()) return;
  if (g_menuFrames < kAutoOpenFrames || s.state == up::State::kChecking || g_art->Waiting(NowMs())) return;
  if (!up::OpensByItself(s)) {
    g_openTries = kOpenTries;
    return;
  }
  g_menuFrames = 0;
  ++g_openTries;
  Log("updates: opening the panel, try %d: %s", g_openTries, OpenPanel() ? "sent" : "not possible");
}

// The game's page scripts switch actors too.
void OnActor(std::uint64_t, std::uint64_t actor, bool on) {
  if (on && actor == ul::kCard) g_cardWoken = true;
}

// The release's own picture on the card (PC: news_texture_pc.cpp). The stock one stays when the release has none.
std::string g_news;
bool ServeNews(const void*, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
  if (size != g_news.size()) return false;  // not the texture this was made for
  *out = g_news.data();
  *outSize = g_news.size();
  return true;
}

void InstallNewsTexture() {
  if (g_loader.find == nullptr) return;
  char path[512] = {};
  const std::size_t n = g_loader.find(evr_news::kQuestFile, path, sizeof path);
  if (n == 0 || n >= sizeof path) return Log("updates: no picture in this release, the stock one stays");
  std::string bytes(evr_news::kQuestBytes + 1, '\0');
  FILE* f = std::fopen(path, "rb");
  bytes.resize(f != nullptr ? std::fread(bytes.data(), 1, bytes.size(), f) : 0);
  if (f != nullptr) std::fclose(f);
  if (bytes.size() != evr_news::kQuestBytes) return Log("updates: the release's picture is not used: wrong size");
  g_news = std::move(bytes);
  constexpr std::uint64_t kPayload = 0x489BB35D53CA50E9ULL;  // CGTextureResourceAndroidGPU, only for the log line
  const bool ok = resources::RegisterQuestTransform(kPayload, evr_news::kNewsTexture, 1, &ServeNews, nullptr, "release update art");
  Log("updates: the release's picture %s", ok ? "is served" : "was refused by the registry");
}

}  // namespace

void UseTextWriter(PostText post) { g_post = post; }
void UseDownloader(GetFile get) { g_get = get; }

std::uint64_t PictureFor(std::uint64_t element, std::uint64_t texture) {
  if (element != evr_offer_art::kPopupPicture && element != evr_offer_art::kCardPicture) return texture;
  if (g_stage.load(std::memory_order_relaxed) < 2) return texture;
  std::lock_guard<std::mutex> lk(g_mu);
  return g_art->TextureFor(element, texture, g_haveStatus && up::CardVisible(g_status), g_panelOpen.load());
}

int Install(const std::string& root, const Loader* loader) {
  if (access((root + "/evr-off-updates").c_str(), F_OK) == 0) {
    Log("updates: off by file (evr-off-updates)");
    return 0;
  }
  const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "updates");  // default B (game/switches.h)
  const bool stageB = sw.stageB;
  for (Table& t : g_tables)
    if (!evr::RegisterResourceTransform(t.type, kQuestLevel, &Transform, &t, t.label))
      Log("updates: %s: transform not registered", t.label);
  evr::OnComponentEvent(&OnComponentEvent);
  const bool haveLoader = ResolveLoader(loader);
  if (stageB) {
    evr::OnActorEnabled(&OnActor);
    InstallNewsTexture();
    InstallOfferArt(root);
  }
  g_stage.store(stageB ? 2 : 1);
  if (haveLoader) {
    up::Status s;
    if (ReadStatus(&s)) {
      std::lock_guard<std::mutex> lk(g_mu);
      g_status = s;
      g_haveStatus = true;
      g_texts = up::Compose(s);
    }
  }
  Log("updates: ready, stage %s; level edits registered for mnu_master_lowspec 0x%016llx; loader %s; status %d",
      evr::quest::switches::StageText("updates", sw).c_str(), (ull)kQuestLevel,
      haveLoader ? "found" : "MISSING (texts stay stock, no loader calls)",
      g_haveStatus ? static_cast<int>(g_status.state) : -1);
  return stageB ? 2 : 1;
}

void OnFrame() {
  const int stage = g_stage.load(std::memory_order_relaxed);
  if (stage == 0 || g_loader.status == nullptr) return;
  if (g_space != 0 && g_menuFrames < kAutoOpenFrames) ++g_menuFrames;
  if (--g_poll > 0) return;
  g_poll = kPollFrames;
  up::Status s;
  up::Texts t;
  const bool read = ReadStatus(&s);
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (read) {
      if (!g_haveStatus || s.state != g_status.state)
        Log("updates: status %d version=%s skipped=%d relaunch=%d files=%llu", static_cast<int>(s.state), s.version.c_str(),
            s.skipped ? 1 : 0, s.relaunch ? 1 : 0, (ull)s.files);
      g_status = std::move(s);
      g_haveStatus = true;
      g_texts = up::Compose(g_status);
    }
    if (!g_haveStatus || stage < 2) return;
    s = g_status;
    t = g_texts;
  }
  if (up::CardVisible(s)) FetchArt(s);
  // Not under the lock: these call the game, which may write texts (FilterText) or send events before they return.
  FollowMenu();
  ShowOrHideCard(s);
  if (up::CardVisible(s)) WriteChanged(t);
  OpenByItself(s);
}

const char* FilterText(std::uint64_t item, const char* text) {
  const int stage = g_stage.load(std::memory_order_relaxed);
  if (stage == 0 || text == nullptr) return nullptr;
  std::lock_guard<std::mutex> lk(g_mu);
  for (std::size_t i = 0; i < kItemCount; ++i) {
    const Item& it = kItems[i];
    if (it.id != item || std::strncmp(text, it.stock, std::strlen(it.stock)) != 0) continue;
    if (it.actor == kPopup && g_panelOpen.load()) g_panelSeen = true;
    if (g_seen[i].fetch_add(1) == 0)
      Log("updates: SetText item 0x%016llx carries the stock text of '%s' (first time; stage %c)", (ull)item,
          i == 0 ? "card" : i == 1 ? "header" : i == 2 ? "news" : i == 3 ? "left" : "right", stage == 2 ? 'B' : 'A');
  }
  if (stage < 2 || !g_haveStatus || !up::CardVisible(g_status)) return nullptr;
  const bool open = g_panelOpen.load();
  if (open && std::strcmp(text, "Open the hyperlink") == 0) return "";
  for (const Item& it : kItems) {
    if (it.id != item || (it.whileOpen && !open)) continue;
    if (std::strncmp(text, it.stock, std::strlen(it.stock)) == 0) return (g_texts.*(it.field)).c_str();
  }
  return nullptr;
}

void OnComponentEvent(std::uint64_t space, std::uint64_t event) {
  const int stage = g_stage.load(std::memory_order_relaxed);
  if (stage == 0 || event == 0) return;
  auto* w = reinterpret_cast<std::uint64_t*>(event);  // game.cpp's readable copy, or the game's own (evr-off-guard)
  const std::uint64_t s = w[0];
  const int k = s == kOpenPanel ? 0 : s == kLeftClicked ? 1 : s == kRightClicked ? 2 : -1;
  if (k < 0) return;
  const std::uint64_t sender = evr::EventSender(space, event);
  const int n = g_seen[kItemCount + k].fetch_add(1);
  if (n < 5)
    Log("updates: event %s #%d sender=%016llx key=%016llx panel=%d stage %c",
        k == 0 ? "open(evt_news_info_clicked)" : k == 1 ? "left" : "right", n + 1, (ull)sender, (ull)w[3],
        g_panelOpen.load() ? 1 : 0, stage == 2 ? 'B' : 'A');
  if (k == 0) {
    g_panelOpen = true;
    g_rewrite = kRewriteFrames;
    g_poll = 0;
    return;
  }
  // Other pop-ups use the same two events. A sender that cannot be read counts as ours only while our panel is open.
  if (sender != kPopup && (sender != 0 || !g_panelOpen.load())) return;
  g_panelSeen = true;
  up::Status st;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_haveStatus) return;
    st = g_status;
  }
  if (k == 1) {
    g_panelOpen = false;
    if (stage < 2) return;
    w[0] = kRightClicked;  // the stock LEARN MORE link never opens; the panel closes as on CONTINUE
    Act(up::OnLeft(st), st.version);
  } else {
    if (!up::RightKeepsOpen(st)) {
      g_panelOpen = false;
      return;
    }
    if (stage < 2) return;
    w[0] = kSwallowed;
    g_seen[kItemCount + 3].fetch_add(1);
    Act(up::OnRight(st), st.version);
  }
}

void ResetForTests() {
  g_stage = 0;
  g_loader = Loader{};
  std::lock_guard<std::mutex> lk(g_mu);
  g_status = up::Status{};
  g_haveStatus = false;
  g_texts = up::Texts{};
  g_poll = 0;
  g_panelOpen = false;
  g_rewrite = 0;
  g_post = nullptr;
  g_space = 0;
  g_find = g_menuFrames = g_openTries = 0;
  g_cardShown = -1;
  g_cardWoken = g_panelSeen = false;
  g_news.clear();
  g_art.emplace(true);
  g_get = nullptr;
  for (std::string& s : g_shown) s.clear();
  for (auto& s : g_seen) s = 0;
  for (Table& t : g_tables) t.logged = 0, t.served.clear();
}

void SetSynchronousForTests(bool on) { g_sync = on; }

}  // namespace evr::quest::updates
