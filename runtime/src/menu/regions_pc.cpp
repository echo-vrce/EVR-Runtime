// CREATE GAME wizard: SERVER REGION shows Atlas's live regions (PC). The table rewrite is in region_labels.h.
//
// A worker asks Atlas invite/regions (every 30 s once signed in), names each region with servers ("GB London"),
// adds AUTO (best ping), finds the wizard's language table in the heap (cached; scanned again when it moved),
// and builds the changed table from a copy. The game-loop frame callback writes it, so the game never reads a
// half-written table. The stock label bytes are kept from the first sight of the table, to write again later.
//
// GUILD row (guild_row.h): the stock AI DIFFICULTY row stays shown for the game types that have no AI and lists the
// player's guilds (Atlas invite/guilds). A hook on the game's localized string lookup gives the row its GUILD texts
// and sees which value is picked; picking another guild wakes the worker, which asks invite/regions for that
// guild's servers, and invite/create goes to that guild (ChosenGuild).
#include "menu/regions.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "evr/core.h"
#include "evr/frame.h"
#include "evr/seh.h"
#include "evr/ui_text.h"
#include "menu/config_switch.h"
#include "menu/guild_row.h"
#include "menu/region_labels.h"
#include "social/social.h"

namespace evr_regions {
namespace {

std::string Squash(const std::string& s) {
  std::string out;
  for (char c : s)
    if (std::isalnum(static_cast<unsigned char>(c))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::mutex g_mutex;
std::map<std::string, std::string> g_codes;  // squashed label -> region code
std::uint8_t* g_table = nullptr;             // the wizard table in the game's heap, as last found
std::vector<Slot> g_slots;                   // its stock label slots
std::vector<std::uint8_t> g_pending;         // a changed table for the frame callback to write at g_table
std::atomic<bool> g_hasPending{false};

namespace gr = evr_guild_row;
std::vector<gr::Guild> g_guilds;          // the row's guilds, main first; under g_mutex
std::atomic<bool> g_guildRow{false};      // the game hid the AI row (no AI in this type): it is the GUILD row
std::atomic<int> g_picked{0};             // the row's value index the game looked up last
std::atomic<int> g_guildPick{0};          // the GUILD row's pick: an index into g_guilds
std::atomic<int> g_regionKey{-1};         // the SERVER REGION value the game looked up last (kRegionKeys index)
std::vector<std::string> g_written;       // the region labels as written, kRegionKeys[k] shows [k % size]; g_mutex
std::atomic<bool> g_regionTextDirty{false};  // a guild switch changed the regions: rewrite the shown one
std::atomic<void*> g_rowCanvas{nullptr};  // the row's canvas, as the game last showed or hid it
std::atomic<bool> g_rowTextDirty{false};  // the frame callback writes the GUILD texts again
std::atomic<void*> g_shareCanvas{nullptr};  // the SHARE INVITE page's canvas (the type picker's), as last seen
std::atomic<long long> g_rewriteUntil{0};  // steady ms: keep writing them until then (the summary page after a create)
std::condition_variable g_wake;
bool g_wakeFlag = false;  // under g_mutex

void Wake() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_wakeFlag = true;
  }
  g_wake.notify_all();
}

// Sleeps `s`, or less when the GUILD row's pick changes.
void Rest(std::chrono::seconds s) {
  std::unique_lock<std::mutex> lock(g_mutex);
  g_wake.wait_for(lock, s, [] { return g_wakeFlag; });
  g_wakeFlag = false;
}

// The picked guild's id, "" for the main one (Atlas then uses the /set-lobby guild); under g_mutex.
std::string PickedGuildLocked() {
  if (!g_guildRow.load()) return {};
  const gr::Guild* g = gr::Pick(g_guilds, g_guildPick.load());
  return g != nullptr ? g->id : std::string();
}

std::string PickedGuildNameLocked() {
  const gr::Guild* g = gr::Pick(g_guilds, g_guildPick.load());
  return g != nullptr ? g->name : std::string(gr::kNoGuild);
}

// Atlas's guilds for the row; keeps the last list when Atlas does not answer.
void AskGuilds() {
  const evr_social::RpcReply r = evr_social::CallRpc("invite/guilds", "{}");
  if (!r.ok) return;
  std::vector<gr::Guild> guilds = gr::ParseGuilds(r.body);
  if (guilds.empty()) return;
  std::string list;
  for (const gr::Guild& g : guilds) list += (list.empty() ? "" : ", ") + g.name;
  bool changed;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    changed = guilds.size() != g_guilds.size();
    for (std::size_t i = 0; !changed && i < guilds.size(); ++i)
      changed = guilds[i].id != g_guilds[i].id || guilds[i].name != g_guilds[i].name;
    g_guilds = std::move(guilds);
  }
  if (changed) evr::Log(evr::LogLevel::Info, "[EVR.REGIONS] guild picker: %s", list.c_str());
}

// Our copies of the table are zeroed before they are freed, so a later heap scan finds only the game's.
void Scrub(std::vector<std::uint8_t>* v) {
  if (!v->empty()) SecureZeroMemory(v->data(), v->size());
  v->clear();
}

// Copies the table at `at` (if it still is the wizard table) into `out`.
bool CopyTable(std::uint8_t* at, std::vector<std::uint8_t>* out) {
  bool ok = false;
  EVR_TRY {
    const Layout l = Parse(at, 4096);
    if (l.ok && l.size <= 4096) {
      out->assign(at, at + l.size);
      ok = true;
    }
  }
  EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { ok = false; }
  return ok;
}

// The wizard table's address in the heap: committed private read-write memory, a u32 31 then its first key.
std::uint8_t* FindTable() {
  MEMORY_BASIC_INFORMATION mbi{};
  std::uint8_t* addr = nullptr;
  while (VirtualQuery(addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
    auto* base = static_cast<std::uint8_t*>(mbi.BaseAddress);
    const std::size_t size = mbi.RegionSize;
    if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && mbi.Protect == PAGE_READWRITE && size >= 64) {
      std::uint8_t* found = nullptr;
      EVR_TRY {
        for (std::size_t o = 0; o + 12 <= size; o += 4)
          if (Read32(base + o) == kTableCount && Read64(base + o + 4) == kTableFirstKey &&
              Parse(base + o, size - o).ok) {
            found = base + o;
            break;
          }
      }
      EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { found = nullptr; }
      if (found != nullptr) return found;
    }
    addr = base + size;
    if (addr < base) break;
  }
  return nullptr;
}

struct Live {
  std::vector<std::string> labels;
  std::map<std::string, std::string> codes;
};

// Atlas's regions with servers, best ping first, then AUTO; ok = false when Atlas did not answer.
bool AskAtlas(const std::string& guild, Live* live, std::string* error) {
  nlohmann::json req{{"experience", "social"}};
  if (!guild.empty()) req["group_id"] = guild;
  const evr_social::RpcReply r = evr_social::CallRpc("invite/regions", req.dump());
  if (!r.ok) {
    *error = r.error;
    return false;
  }
  const nlohmann::json rows = nlohmann::json::parse(r.body, nullptr, false);
  if (!rows.is_array()) {
    *error = "bad reply";
    return false;
  }
  struct Row {
    std::string code, label;
    int ping;
  };
  std::vector<Row> found;
  for (const auto& row : rows) {
    if (!row.is_object()) continue;
    try {
      const std::string code = row.value("code", "");
      const int total = row.value("total", 0);
      if (code.empty() || code == "default" || total <= 0) continue;
      const std::string label = RegionLabel(code, row.value("location", ""));
      if (!label.empty()) found.push_back(Row{code, label, row.value("ping_min_ms", 0)});
    } catch (const nlohmann::json::exception&) {
    }
  }
  std::stable_sort(found.begin(), found.end(), [](const Row& a, const Row& b) { return a.ping < b.ping; });
  for (const Row& row : found) {
    if (live->codes.count(Squash(row.label)) != 0) continue;  // two codes, one name: the closer one
    live->labels.push_back(row.label);
    live->codes[Squash(row.label)] = row.code;
  }
  live->labels.push_back(kAutoLabel);
  live->codes[Squash(kAutoLabel)] = "default";
  return true;
}

void Worker() {
  std::vector<std::string> shown;  // labels last written
  std::string shownGuild;          // the guild they are for
  std::string lastError;
  bool tableMissLogged = false;
  for (;;) {
    AskGuilds();
    std::string guild, guildName;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      guild = PickedGuildLocked();
      guildName = guild.empty() ? std::string("main guild") : PickedGuildNameLocked();
    }
    Live live;
    std::string error;
    if (!AskAtlas(guild, &live, &error)) {
      if (error != lastError) evr::Log(evr::LogLevel::Info, "[EVR.REGIONS] Atlas regions not read yet: %s", error.c_str());
      lastError = error;
      Rest(std::chrono::seconds(5));
      continue;
    }
    lastError.clear();
    std::vector<std::uint8_t> copy;
    std::uint8_t* at;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      at = g_table;
    }
    bool moved = false;
    if (at == nullptr || !CopyTable(at, &copy)) {
      at = FindTable();
      moved = true;
      if (at == nullptr || !CopyTable(at, &copy)) {
        if (!tableMissLogged) evr::Log(evr::LogLevel::Info, "[EVR.REGIONS] the wizard's label table is not loaded yet");
        tableMissLogged = true;
        Rest(std::chrono::seconds(5));
        continue;
      }
    }
    tableMissLogged = false;
    const Layout l = Parse(copy.data(), copy.size());
    std::vector<Slot> slots;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (moved || g_slots.empty()) {
        std::vector<Slot> stock = StockSlots(copy.data(), l);
        if (!stock.empty() || at != g_table) g_slots = stock;
      }
      g_table = at;
      slots = g_slots;
    }
    if (slots.empty()) {
      evr::Log(evr::LogLevel::Warning, "[EVR.REGIONS] the wizard's label table is not the stock one: left as it is");
      Scrub(&copy);
      std::this_thread::sleep_for(std::chrono::seconds(60));
      continue;
    }
    std::vector<std::uint8_t> next = copy;
    const std::vector<std::string> written = Apply(next.data(), l, slots, live.labels);
    if (!written.empty() && next != copy) {  // ours are not there yet, or the game loaded the table again
      std::map<std::string, std::string> codes;
      std::string list;
      for (const std::string& w : written) {
        for (std::size_t i = 0; i < live.labels.size(); ++i)
          if (live.labels[i].compare(0, w.size(), w) == 0) {
            codes[Squash(w)] = live.codes[Squash(live.labels[i])];
            break;
          }
        list += (list.empty() ? "" : ", ") + w;
      }
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_written = written;
        if (guild != shownGuild) g_regionTextDirty.store(true);
        g_codes = codes;
        Scrub(&g_pending);
        g_pending = next;
        g_hasPending.store(true);
      }
      if (live.labels != shown || guild != shownGuild || moved)
        evr::Log(evr::LogLevel::Info, "[EVR.REGIONS] server region picker (%s): %s", guildName.c_str(), list.c_str());
      shown = live.labels;
      shownGuild = guild;
    }
    Scrub(&next);
    Scrub(&copy);
    Rest(std::chrono::seconds(30));
  }
}

// CUICanvasInstance::SetText(canvas, element, text), the end of the game's SetItemText.
constexpr std::uint64_t kCanvasSetTextVA = 0x140727F10;
constexpr std::uint8_t kCanvasSetTextPrologue[16] = {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74,
                                                     0x24, 0x20, 0x89, 0x54, 0x24, 0x10, 0x57, 0x48};
using CanvasSetTextFn = std::uint64_t (*)(void* canvas, std::uint32_t id, const char* text);
CanvasSetTextFn g_canvasSetText = nullptr;

bool SetRowText(void* canvas, std::uint32_t id, const char* text) {
  bool ok = false;
  EVR_TRY {
    g_canvasSetText(canvas, id, text);
    ok = true;
  }
  EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { ok = false; }
  return ok;
}

// The GUILD row's label and value (the game writes them only for a type with AI).
long long NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::uint64_t CanvasAsset(void* canvas);

void WriteRowTexts() {
  if (!g_rowTextDirty.exchange(false) || !g_guildRow.load() || g_canvasSetText == nullptr) return;
  void* canvas = g_rowCanvas.load();
  if (canvas == nullptr) return;
  const bool summary = NowMs() < g_rewriteUntil.load();
  std::string name;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const gr::Guild* g = gr::Pick(g_guilds, g_guildPick.load());
    name = g != nullptr ? gr::Shown(g->name) : std::string(gr::kNoGuild);
  }
  static std::string kept[2];  // the canvas may keep the pointer
  kept[0] = gr::kRowLabel;
  kept[1] = name;
  const bool ok = SetRowText(canvas, gr::kLabelElement, kept[0].c_str()) &&
                  SetRowText(canvas, gr::kValueElement, kept[1].c_str());
  // After a create: the SHARE INVITE page's 4th row too (the pointer checked: a canvas of a reloaded menu is gone).
  if (summary) {
    void* share = g_shareCanvas.load();
    if (share != nullptr && CanvasAsset(share) == gr::kPickerCanvas) {
      SetRowText(share, gr::kShareLabelElement, kept[0].c_str());
      SetRowText(share, gr::kShareValueElement, kept[1].c_str());
    }
  }
  static std::string logged;
  if (!ok || name != logged) {
    evr::Log(ok ? evr::LogLevel::Info : evr::LogLevel::Warning, "[EVR.REGIONS] GUILD row shows %s%s", name.c_str(),
             ok ? "" : " (write failed)");
    logged = ok ? name : std::string();
  }
}


void Frame() {
  // After a create the game moves to its summary page and puts the AI row's stock texts back on the same canvas
  // (through no setter hooked here): write the GUILD texts again, every 100 ms, while that page settles.
  static long long lastRewrite = 0;
  const long long now = NowMs();
  if (now < g_rewriteUntil.load() && now - lastRewrite >= 100) {
    lastRewrite = now;
    g_rowTextDirty.store(true);
  }
  WriteRowTexts();
  if (!g_hasPending.load()) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_hasPending.store(false);
  if (g_table == nullptr || g_pending.empty()) return;
  bool ok = false;
  EVR_TRY {
    const Layout l = Parse(g_table, g_pending.size());
    if (l.ok && l.size == g_pending.size()) {
      std::memcpy(g_table, g_pending.data(), g_pending.size());
      ok = true;
    }
  }
  EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { ok = false; }
  Scrub(&g_pending);
  if (!ok) {
    evr::Log(evr::LogLevel::Info, "[EVR.REGIONS] the label table moved before it was written: found again next round");
    g_table = nullptr;
    return;
  }
  // After a guild switch the SERVER REGION row still shows the old guild's label: write the new one there.
  void* canvas = g_rowCanvas.load();
  const int key = g_regionKey.load();
  if (g_regionTextDirty.exchange(false) && g_guildRow.load() && canvas != nullptr && key >= 0 && !g_written.empty() &&
      g_canvasSetText != nullptr) {
    static std::string kept;
    kept = g_written[static_cast<std::size_t>(key) % g_written.size()];
    SetRowText(canvas, gr::kRegionValueElement, kept.c_str());
  }
}

// CUICanvasInstance::SetVisible(canvas, element, on).
constexpr std::uint64_t kElementVisibleVA = 0x14071C820;
constexpr std::uint8_t kElementVisiblePrologue[16] = {0x89, 0x54, 0x24, 0x10, 0x57, 0x41, 0x57, 0x48,
                                                      0x83, 0xec, 0x38, 0x48, 0x8b, 0x81, 0xc0, 0x00};
using ElementVisibleFn = void (*)(void* canvas, std::uint32_t id, int on);
ElementVisibleFn g_elementVisible = nullptr;

// The asset id of a canvas's resource (canvas +0x08 -> resource, +0x38), 0 when unreadable.
std::uint64_t CanvasAsset(void* canvas) {
  std::uint64_t asset = 0;
  EVR_TRY {
    const auto* res = *reinterpret_cast<const std::uint8_t* const*>(static_cast<const std::uint8_t*>(canvas) + 0x08);
    if (res != nullptr) asset = *reinterpret_cast<const std::uint64_t*>(res + 0x38);
  }
  EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { asset = 0; }
  return asset;
}

bool IsRowElement(void* canvas, std::uint32_t id) {
  if (canvas == nullptr) return false;
  if (id == gr::kPickerElement) return CanvasAsset(canvas) == gr::kPickerCanvas;
  for (const std::uint32_t e : gr::kRowElements)
    if (e == id) return CanvasAsset(canvas) == gr::kRowCanvas;
  return false;
}

// The game hides the AI row for a type with no AI: it stays shown, as the GUILD row.
void ElementVisibleHook(void* canvas, std::uint32_t id, int on) {
  if (canvas != nullptr) evr_config_switch::OnElementVisible(canvas, CanvasAsset(canvas), id, on);
  if ((id == gr::kLeftArrowHover || id == gr::kRightArrowHover) && g_guildRow.load() && canvas == g_rowCanvas.load()) {
    // The arrow's hover sprite: shown again while it is shown is a click (the game ignores the row's clicks here).
    static std::atomic<bool> hovered[2];
    const int side = id == gr::kRightArrowHover ? 1 : 0;
    const bool was = hovered[side].exchange(on != 0);
    if (on != 0 && was) {
      int n;
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        n = static_cast<int>(g_guilds.size());
      }
      const int next = gr::Step(g_guildPick.load(), side == 1 ? 1 : -1, n);
      if (next != g_guildPick.exchange(next)) Wake();
      g_rowTextDirty.store(true);
    }
  }
  if (IsRowElement(canvas, id)) {
    const bool guildRow = on == 0;
    if (id != gr::kPickerElement) g_rowCanvas.store(canvas);
    else g_shareCanvas.store(canvas);
    if (g_guildRow.exchange(guildRow) != guildRow) {
      evr::Log(evr::LogLevel::Info, "[EVR.REGIONS] wizard row: %s", guildRow ? "GUILD" : "AI DIFFICULTY");
      Wake();
    }
    if (guildRow) g_rowTextDirty.store(true);
    on = 1;
  }
  g_elementVisible(canvas, id, on);
}

// The game's localized string lookup: (manager, table asset, string id) -> text.
constexpr std::uint64_t kLocLookupVA = 0x1404FF900;
constexpr std::uint8_t kLocLookupPrologue[10] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x30};
using LocLookupFn = const char* (*)(void* mgr, std::uint64_t table, std::uint64_t id);
LocLookupFn g_locLookup = nullptr;

const char* LocLookupHook(void* mgr, std::uint64_t table, std::uint64_t id) {
  const char* stock = g_locLookup(mgr, table, id);
  if (table != gr::kWizardTable) return stock;
  for (std::size_t k = 0; k < kRegionCount; ++k)
    if (kRegionKeys[k] == id) g_regionKey.store(static_cast<int>(k));
  const int value = gr::ValueIndex(id);
  if (value >= 0) g_picked.store(value);
  return stock;
}

// The page's hint line for the row.
const char* HintFilter(std::uint64_t, const char* text) {
  if (text == nullptr || !g_guildRow.load()) return nullptr;
  return std::strcmp(text, gr::kStockHint) == 0 ? gr::kHint : nullptr;
}

}  // namespace

std::string CodeForLabel(const std::string& label) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const auto it = g_codes.find(Squash(label));
  return it == g_codes.end() ? std::string() : it->second;
}

std::string CodeForShownRegion() {
  const int key = g_regionKey.load();
  std::lock_guard<std::mutex> lock(g_mutex);
  if (key < 0 || g_written.empty()) return {};
  const auto it = g_codes.find(Squash(g_written[static_cast<std::size_t>(key) % g_written.size()]));
  return it == g_codes.end() ? std::string() : it->second;
}

bool SetCanvasText(void* canvas, std::uint32_t id, const char* text) {
  return canvas != nullptr && text != nullptr && g_canvasSetText != nullptr && SetRowText(canvas, id, text);
}

void NoteCreated() {
  if (g_guildRow.load()) g_rewriteUntil.store(NowMs() + 3000);
}

std::string ChosenGuild() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return PickedGuildLocked();
}

void Install() {
  // The texts first: a row kept shown without them would offer AI difficulties for a lobby.
  const bool named = evr::HookVA(kLocLookupVA, kLocLookupPrologue, reinterpret_cast<void*>(&LocLookupHook),
                                 reinterpret_cast<void**>(&g_locLookup), "localized string lookup");
  const bool shown = named && evr::HookVA(kElementVisibleVA, kElementVisiblePrologue,
                                          reinterpret_cast<void*>(&ElementVisibleHook),
                                          reinterpret_cast<void**>(&g_elementVisible), "wizard row visibility");
  if (shown) {
    g_canvasSetText = evr::CheckBytes(evr::ResolveVA(kCanvasSetTextVA), kCanvasSetTextPrologue, sizeof(kCanvasSetTextPrologue))
                          ? reinterpret_cast<CanvasSetTextFn>(evr::ResolveVA(kCanvasSetTextVA))
                          : nullptr;
    evr::OnUiTextSet(&HintFilter);
  }
  if (!shown) evr::Log(evr::LogLevel::Warning, "[EVR.REGIONS] no GUILD row: the game's code is not the expected build");
  evr::OnFrame(&Frame);
  std::thread(Worker).detach();
}

}  // namespace evr_regions
