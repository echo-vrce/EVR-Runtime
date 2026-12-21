// UPDATES card and panel on Quest (see updates_quest.h). Port of runtime/src/updates/updates_pc.cpp: names, items,
// constants and the panel logic are the PC's; what differs is said where it differs.
#include "features/updates/updates_quest.h"

#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "evr/resources.h"
#include "evr/symbol.h"
#include "features/updates/updates_pins.h"
#include "features/updates/updates_status.h"
#include "log/log.h"
#include "game/switches.h"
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
    g_loader.bootOk = reinterpret_cast<int (*)()>(dlsym(where, "EvrUpdateBootOk"));
    Log("updates: loader exports via %s: status=%d start=%d skip=%d relaunch=%d bootok=%d",
        h != nullptr ? kLoaderSoname : "RTLD_DEFAULT", g_loader.status != nullptr, g_loader.start != nullptr,
        g_loader.skip != nullptr, g_loader.relaunch != nullptr, g_loader.bootOk != nullptr);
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

// ---- the menu (PC: updates_pc.cpp:130-176) ----
constexpr std::uint64_t kOpenPanel = 0xFB75D76107E450D8ULL;  // evt_news_info_clicked (echo-symbols names it)
constexpr std::uint64_t kLeftClicked = evr::Symbol64("evt_left_btn_clicked");
constexpr std::uint64_t kRightClicked = evr::Symbol64("evt_right_btn_clicked");
constexpr std::uint64_t kSwallowed = evr::Symbol64("evt_evr_updates_handled");
constexpr int kPollFrames = 10;
constexpr int kBootOkFrames = 600;  // Quest: no card-sender check yet, so "main menu reached" = this many passes

struct Item {
  std::uint64_t id;
  std::string up::Texts::*field;
  const char* stock;
  bool whileOpen;
};
const Item kItems[] = {
    {evr::Symbol64("text"), &up::Texts::card, "SELF-GOALING PATCH", false},
    {evr::Symbol64("headertext"), &up::Texts::header, "SELF-GOALING PATCH", false},
    {evr::Symbol64("bodytext1"), &up::Texts::news, "Check out the Echo VR Mission Logs", false},
    {evr::Symbol64("lefttext"), &up::Texts::left, "LEARN MORE", true},
    {evr::Symbol64("righttext"), &up::Texts::right, "CONTINUE", true},
};
constexpr std::size_t kItemCount = sizeof(kItems) / sizeof(kItems[0]);

std::mutex g_mu;  // status and texts: written on the frame, read by FilterText (SetText's thread)
up::Status g_status;
bool g_haveStatus = false;
up::Texts g_texts;
int g_poll = 0;
std::uint64_t g_frames = 0;
bool g_bootOkSent = false;
std::atomic<bool> g_panelOpen{false};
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

}  // namespace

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
  const bool haveLoader = ResolveLoader(loader);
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
  if (g_stage.load(std::memory_order_relaxed) == 0 || g_loader.status == nullptr) return;
  ++g_frames;
  if (--g_poll <= 0) {
    g_poll = kPollFrames;
    up::Status s;
    if (ReadStatus(&s)) {
      std::lock_guard<std::mutex> lk(g_mu);
      if (!g_haveStatus || s.state != g_status.state)
        Log("updates: status %d skipped=%d relaunch=%d files=%llu", static_cast<int>(s.state), s.skipped ? 1 : 0,
            s.relaunch ? 1 : 0, (ull)s.files);
      g_status = std::move(s);
      g_haveStatus = true;
      g_texts = up::Compose(g_status);
    }
  }
  if (g_stage.load() == 2 && !g_bootOkSent && g_frames >= kBootOkFrames && g_loader.bootOk != nullptr) {
    g_bootOkSent = true;
    Log("updates: %d passes after install: boot ok -> %d", kBootOkFrames, g_loader.bootOk());
  }
}

const char* FilterText(std::uint64_t item, const char* text) {
  const int stage = g_stage.load(std::memory_order_relaxed);
  if (stage == 0 || text == nullptr) return nullptr;
  std::lock_guard<std::mutex> lk(g_mu);
  for (std::size_t i = 0; i < kItemCount; ++i) {
    const Item& it = kItems[i];
    if (it.id != item || std::strncmp(text, it.stock, std::strlen(it.stock)) != 0) continue;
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

void OnComponentEvent(std::uint64_t /*space*/, std::uint64_t event) {
  const int stage = g_stage.load(std::memory_order_relaxed);
  if (stage == 0 || event == 0) return;
  auto* w = reinterpret_cast<std::uint64_t*>(event);  // a const& from the game: readable (game.cpp EventCommon)
  const std::uint64_t s = w[0];
  const int k = s == kOpenPanel ? 0 : s == kLeftClicked ? 1 : s == kRightClicked ? 2 : -1;
  if (k < 0) return;
  const int n = g_seen[kItemCount + k].fetch_add(1);
  if (n < 5)  // words 1..3 are the space id, sender ident and key (PC layout, events.h): numbers, no player data
    Log("updates: event %s #%d words1-3=%016llx %016llx %016llx panel=%d stage %c",
        k == 0 ? "open(evt_news_info_clicked)" : k == 1 ? "left" : "right", n + 1, (ull)w[1], (ull)w[2], (ull)w[3],
        g_panelOpen.load() ? 1 : 0, stage == 2 ? 'B' : 'A');
  if (k == 0) {
    g_panelOpen = true;
    g_poll = 0;
    return;
  }
  // Quest: the PC checks the sender is the news pop-up (EventSender); that read is not ported (the space's actor
  // table offset is PC-only), so the window between the open event and a click stands in for it.
  if (!g_panelOpen.load()) return;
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
  g_frames = 0;
  g_bootOkSent = false;
  g_panelOpen = false;
  for (auto& s : g_seen) s = 0;
  for (Table& t : g_tables) t.logged = 0, t.served.clear();
}

void SetSynchronousForTests(bool on) { g_sync = on; }

}  // namespace evr::quest::updates
