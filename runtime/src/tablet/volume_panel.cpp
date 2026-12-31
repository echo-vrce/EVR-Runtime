#include "tablet/volume_panel.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "evr/events.h"
#include "evr/symbol.h"
#include "tablet/volume.h"
#include "tablet/volume_page.h"

namespace evr_volume {

Platform g_platform;

namespace {

// CR15ButtonInteractCS. A box's place is [handles][slot]; reasons and instances go by place, `slots` leads back.
constexpr std::size_t kSpace = 0x80, kResource = 0xD0, kHandles = 0xE0, kSlots = 0xF0, kReasons = 0xF8, kCount = 0x10A, kInstances = 0x110;
constexpr std::size_t kInstance = 400;
constexpr std::size_t kResourceRows = 0x00, kResourceCount = 0x30;
constexpr std::uint16_t kByScript = 0x1, kByUs = 0x8000;  // why a box is off
constexpr std::size_t kNetGame = 0xB8;    // CR15NetVoipReceiverCS

constexpr std::uint64_t kTitle = evr::Symbol64("title");  // on a player's page: the name
constexpr std::uint64_t kRelease = evr::Symbol64("delegate_OnRelease");

template <class T>
T At(const void* base, std::size_t offset) {
  T v;
  std::memcpy(&v, static_cast<const char*>(base) + offset, sizeof(v));
  return v;
}

std::mutex g_mutex;  // never held in a call to the game
Levels g_levels;
Page g_page;
void* g_owner = nullptr;  // the button system whose page `g_page` is
bool g_linksOff = false;  // the page's links to its own tiles (SetLinks)
struct Drawn {
  View view = View::kNone;
  int place = 0, percent = -1;
} g_drawn;                               // what we last put on the page
bool g_stockShown[kPlaces * 6] = {};     // the page's own tiles, before the level took their place
std::uint64_t g_nameless = 0;  // since when a player's page is up without a name, ms
std::atomic<bool> g_on{false};
std::atomic<unsigned> g_said{0};

void Say(unsigned bit, const char* line) {  // once
  if ((g_said.fetch_or(1u << bit) & 1u << bit) == 0 && g_platform.log != nullptr) g_platform.log(line);
}

// CUICanvasInstance, an element of it, and CStringTable
constexpr std::size_t kElements = 0x90, kElementCount = 0xC0, kStrings = 0x268;
constexpr std::size_t kElement = 0xE0, kType = 0x08, kHidden = 0x10, kString = 0x90, kCapacity = 0x94, kChars = 0x38;
constexpr std::uint32_t kText = 1;

struct Element {
  const void* canvas = nullptr;
  char* row = nullptr;  // null: there is none
};
Element Find(const Canvas& at, std::uint64_t name) {
  std::uint32_t number = ~0u;
  const void* const canvas = g_platform.element(at, name, &number);
  if (canvas == nullptr || number >= At<std::uint64_t>(canvas, kElementCount)) return {};
  char* const rows = At<char*>(canvas, kElements);
  return rows != nullptr ? Element{canvas, rows + number * kElement} : Element{};
}

/// The text an element shows now, read as CUICanvasInstance::SetText finds the place it writes to. "": none.
std::string_view TextOf(const Canvas& at, std::uint64_t name) {
  const Element e = Find(at, name);
  if (e.row == nullptr || At<std::uint32_t>(e.row, kType) != kText) return {};
  const char* const places = At<const char*>(e.canvas, kStrings);
  const char* const chars = At<const char*>(e.canvas, kStrings + kChars);
  if (places == nullptr || chars == nullptr) return {};
  const char* const text = chars + At<std::uint32_t>(places, std::size_t{At<std::uint32_t>(e.row, kString)} * 4);
  const std::size_t most = std::min<std::size_t>(At<std::uint32_t>(e.row, kCapacity), 128);
  std::size_t n = 0;
  while (n < most && text[n] != 0) ++n;
  return {text, n};
}

// The page's script fills its elements through links that CCanvasUICS::UpdateBindings follows at every frame: a variable
// of the script goes to the text, the picture or the visibility of an element. They would show the page's own tiles again
// at every frame, so they are off while the level is in their place: that function passes over a kind above 7.
constexpr std::size_t kLinks = 0x138, kLinkCount = 0x168, kLinkLock = 0x178;                                    // CCanvasUICS
constexpr std::size_t kLink = 0x28, kLinkCanvas = 0x06, kLinkKind = 0x0C, kLinkElement = 0x10;                 // a link
constexpr std::uint32_t kLinkOff = 0x100, kColourLink = 2, kMostLinks = 1 << 16;

/// Switches the links of the page's own tiles off or on. How many were; -1: the game holds the table, again at the next frame.
int SetLinks(const Canvas& at, bool on) {
  auto* const lock = At<std::atomic<std::uint32_t>*>(at.system, kLinkLock);
  if (lock == nullptr) return 0;
  for (int turn = 0;; ++turn) {  // the game's own spin lock
    std::uint32_t open = 0;
    if (lock->compare_exchange_weak(open, 1, std::memory_order_acquire)) break;
    if (turn == 2000) return -1;
  }
  int changed = 0;
  const auto& stock = Names::Get().stock;
  char* const links = At<char*>(at.system, kLinks);
  const std::uint64_t count = links != nullptr ? At<std::uint64_t>(at.system, kLinkCount) : 0;
  for (std::uint64_t i = 0; count <= kMostLinks && i < count; ++i) {
    char* const link = links + i * kLink;
    if (At<std::uint16_t>(link, kLinkCanvas) != (at.handle & 0xFFFF)) continue;
    const std::uint32_t kind = At<std::uint32_t>(link, kLinkKind);
    if (((kind & kLinkOff) != 0) != on) continue;
    const std::uint64_t element = At<std::uint64_t>(link, kLinkElement);
    if ((kind & ~kLinkOff) == kColourLink || std::find(std::begin(stock), std::end(stock), element) == std::end(stock)) continue;
    const std::uint32_t now = kind ^ kLinkOff;
    std::memcpy(link + kLinkKind, &now, sizeof(now));
    ++changed;
  }
  lock->store(0, std::memory_order_release);
  return changed;
}

bool Shown(const Canvas& at, std::uint64_t name) {
  const Element e = Find(at, name);
  return e.row != nullptr && At<std::uint32_t>(e.row, kHidden) == 0;
}

// The boxes on the page's actor: the page's own by place, then ours.
constexpr unsigned kDownBox = kPlaces * 2, kUpBox = kDownBox + 1, kBoxes = kUpBox + 1;
struct Found {
  unsigned here = 0;
  std::uint32_t handle[kBoxes] = {};
  std::uint16_t reasons[kBoxes] = {};
};

unsigned BoxOf(std::uint64_t name) {
  if (name - kBox < kPlaces) return static_cast<unsigned>(name - kBox);
  const Names& names = Names::Get();
  for (unsigned i = 0; i < kPlaces; ++i)
    if (name == names.openBox[i]) return kPlaces + i;
  return name == names.downBox ? kDownBox : name == names.upBox ? kUpBox : kBoxes;
}

Found Look(const void* buttons) {
  Found f;
  const void* const resource = At<const void*>(buttons, kResource);
  if (resource == nullptr) return f;
  const auto* const rows = At<const unsigned char*>(resource, kResourceRows);
  const std::uint64_t known = At<std::uint64_t>(resource, kResourceCount);
  const std::size_t count = At<std::uint16_t>(buttons, kCount);
  const auto* const handles = At<const std::uint16_t*>(buttons, kHandles);
  const auto* const slots = At<const std::uint16_t*>(buttons, kSlots);
  const auto* const reasons = At<const std::uint16_t*>(buttons, kReasons);
  const auto* const instances = At<const char*>(buttons, kInstances);
  if (rows == nullptr || handles == nullptr || slots == nullptr || reasons == nullptr || instances == nullptr) return f;
  if (known > 8192 || count > known) return f;
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t row = At<std::uint16_t>(instances, i * kInstance);
    if (row >= known) return Found{};
    const unsigned char* const r = rows + row * kRow;
    if (At<std::uint64_t>(r, kRowActor) != kPageActor) continue;
    const unsigned box = BoxOf(At<std::uint64_t>(r, kRowName));
    if (box == kBoxes) continue;
    const std::uint16_t slot = slots[i];
    if (slot >= known) return Found{};
    f.here |= 1u << box;
    f.handle[box] = slot | static_cast<std::uint32_t>(handles[slot * 2 + 1]) << 16;
    f.reasons[box] = reasons[i];
  }
  return f;
}

/// Only the boxes of what is on the page can be pressed. The page's script switches every box of the page off and only its
/// own on again, so ours are taken back from it; 0x2, the page is out of sight, stays the game's.
void SetBoxes(void* buttons, const Found& f, View view, int place) {
  for (unsigned i = 0; i < kBoxes; ++i) {
    const bool stock = i < kPlaces;
    const bool on = stock ? view != View::kLevel : i < kDownBox ? view == View::kTile && i - kPlaces == static_cast<unsigned>(place) : view == View::kLevel;
    if (!on) {
      if ((f.reasons[i] & kByUs) == 0) g_platform.disable(buttons, f.handle[i], kByUs);
      continue;
    }
    if (!stock && (f.reasons[i] & kByScript) != 0) g_platform.enable(buttons, f.handle[i], kByScript);
    if ((f.reasons[i] & kByUs) != 0) g_platform.enable(buttons, f.handle[i], kByUs);
  }
}

/// From what is on the page (`was`) to `now`.
void Draw(const Canvas& at, const Drawn& was, const Drawn& now) {
  const Names& names = Names::Get();
  if (was.view == View::kTile && (now.view != View::kTile || now.place != was.place))
    for (std::uint64_t e : {names.open[was.place].tile, names.open[was.place].icon, names.open[was.place].label}) g_platform.show(at, e, false);
  if (was.view == View::kLevel && now.view != View::kLevel) {
    for (std::uint64_t e : names.levels) g_platform.show(at, e, false);
    for (std::uint64_t e : names.bars) g_platform.show(at, e, false);
    for (std::size_t i = 0; i < std::size(names.stock); ++i)
      if (g_stockShown[i]) g_platform.show(at, names.stock[i], true);
  }
  if (now.view == View::kTile)
    for (std::uint64_t e : {names.open[now.place].tile, names.open[now.place].icon, names.open[now.place].label}) g_platform.show(at, e, true);
  if (now.view != View::kLevel) return;
  if (was.view != View::kLevel)
    for (std::size_t i = 0; i < std::size(names.stock); ++i) g_stockShown[i] = Shown(at, names.stock[i]);
  for (std::uint64_t e : names.stock) g_platform.show(at, e, false);
  char level[8];
  std::snprintf(level, sizeof(level), "%d%%", now.percent);
  g_platform.text(at, names.level, level);
  for (std::uint64_t e : names.levels) g_platform.show(at, e, true);
  for (unsigned i = 0; i < kBars; ++i) g_platform.show(at, names.bars[i], static_cast<int>(i) < now.percent / kStep);
}

void UpdatePage(void* buttons) {
  const Found f = Look(buttons);
  if (f.here == 0) return;  // another level's buttons
  if (f.here != (1u << kBoxes) - 1) return Say(0, "volume: off: the tablet's page differs");
  Seen seen;
  for (unsigned i = 0; i < kPlaces; ++i)
    if ((f.reasons[i] & ~kByUs) == 0) seen.live |= 1u << i;
  const bool up = seen.live != 0;
  if (up && g_platform.otherMod != nullptr) {
    static std::atomic<int> other{-1};
    if (other.load() < 0) other.store(g_platform.otherMod() ? 1 : 0);
    if (other.load() == 1) {
      SetBoxes(buttons, f, View::kNone, 0);
      return Say(1, "volume: off: another tablet mod has its own");
    }
  }
  Say(2, "volume: the tablet's player page is there");

  Drawn was, now;
  bool linksOff = false, busy = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_owner != buttons && up) {
      g_owner = buttons;
      g_page = {};
      g_drawn = {};
      g_linksOff = false;
      g_nameless = 0;
    }
    busy = g_owner == buttons && (g_page.Now() != View::kNone || g_drawn.view != View::kNone || g_linksOff);
  }
  if (!up && !busy) return SetBoxes(buttons, f, View::kNone, 0);

  const Names& names = Names::Get();
  const Canvas at = g_platform.canvas(At<void*>(buttons, kSpace), kPageActor);
  const bool ready = at.system != nullptr && Find(at, names.level).row != nullptr;
  if (!ready) {
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_page = {};  // the canvas went, with all we did to it
      g_drawn = {};
      g_linksOff = false;
    }
    if (up) Say(3, at.system == nullptr ? "volume: off: the tablet's player page has no canvas" : "volume: off: the page came without our tiles");
    return SetBoxes(buttons, f, View::kNone, 0);
  }
  if (up) {
    seen.player = KeyOf(TextOf(at, kTitle));
    for (unsigned i = 0; i < kPlaces; ++i)
      if (Shown(at, names.stock[i * 6])) seen.tiles |= 1u << i;
  }
  const std::uint64_t ms = g_platform.now();
  bool nameless = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_page.Step(seen, ms);
    was = g_drawn;
    now = {g_page.Now(), g_page.Place(), g_levels.Of(g_page.Player())};
    if (now.view != View::kLevel) now.percent = -1;
    g_drawn = now;
    linksOff = g_linksOff;
    g_linksOff = linksOff || now.view == View::kLevel;
    if (!up || seen.player != 0) g_nameless = 0;
    else if (g_nameless == 0) g_nameless = ms;
    nameless = g_nameless != 0 && ms - g_nameless > 1000;
  }
  if (nameless) Say(4, "volume: a player's page has no name on it");
  if ((seen.live >> kGhostAll & 1) != 0) Say(5, "volume: your own page: no volume there");

  if (was.view != now.view || was.place != now.place || was.percent != now.percent) {
    Draw(at, was, now);
    if (now.view == View::kTile) Say(7, "volume: shown on a player's page");
    if (now.view == View::kLevel) Say(8, "volume: the level is open");
  }
  if (now.view == View::kLevel) {
    SetLinks(at, false);  // at every frame: the script may make new ones
  } else if (linksOff && SetLinks(at, true) >= 0) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_linksOff = false;
  }
  SetBoxes(buttons, f, now.view, now.place);
}

/// Bytes the game reads for good: it reads the tablet's level once or twice.
template <class Bytes>
void Serve(const Bytes& bytes, const void** out, std::uint64_t* outSize) {
  auto copy = std::make_unique<unsigned char[]>(bytes.size());
  std::memcpy(copy.get(), bytes.data(), bytes.size());
  *outSize = bytes.size();
  *out = copy.release();
}

}  // namespace

bool ServePage(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
  if (original == nullptr || size > 1 << 20 || !g_on.load(std::memory_order_acquire)) return false;
  nevr_ui_canvas::Canvas page;
  std::string why;
  if (!nevr_ui_canvas::Decode(static_cast<const std::uint8_t*>(original), static_cast<std::size_t>(size), &page, &why) || !EditPage(&page, &why)) {
    Say(9, ("volume: off: the tablet's page is not the one we know: " + why).c_str());
    return false;
  }
  Serve(nevr_ui_canvas::Encode(page), out, outSize);
  return true;
}

bool ServeTable(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
  if (original == nullptr || size == 0 || size > 1 << 20 || !g_on.load(std::memory_order_acquire)) return false;
  const auto* const bytes = static_cast<const unsigned char*>(original);
  std::vector<unsigned char> table(bytes, bytes + size);
  if (!EditTable(&table)) {
    Say(10, "volume: off: the tablet's buttons are not the ones we know");
    return false;
  }
  Serve(table, out, outSize);
  return true;
}

bool Start(bool voices) {
  const Platform& p = g_platform;
  if (p.log == nullptr) return false;
  if (!voices) return p.log("volume: off: it needs the voice fix, which is off"), false;
  if (p.read != nullptr) {
    const std::string text = p.read();
    std::lock_guard<std::mutex> lock(g_mutex);
    g_levels.Read(text);
  }
  g_on.store(true, std::memory_order_release);
  p.log("volume: on: VOLUME on the tablet's page of a player");
  return true;
}

void OnUpdate(void* buttons) {
  if (buttons != nullptr && g_on.load(std::memory_order_acquire)) UpdatePage(buttons);
  if (g_platform.also != nullptr) g_platform.also(buttons);
  g_platform.update(buttons);
}

void OnEvent(std::uint64_t, std::uint64_t event) {
  if (!g_on.load(std::memory_order_acquire)) return;
  const auto* const e = reinterpret_cast<const char*>(event);
  if (At<std::uint64_t>(e, evr::event_layout::kSymbolOffset) != kRelease) return;
  const std::uint64_t box = At<std::uint64_t>(e, evr::event_layout::kComponentOffset);
  const unsigned which = BoxOf(box);
  if (which < kPlaces || which == kBoxes) return;
  std::string text;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_page.Up() || g_page.Player() == 0) return;
    if (which < kDownBox) return g_page.Open();  // all of it is drawn at the page's next update
    if (g_page.Now() != View::kLevel) return;
    g_levels.Step(g_page.Player(), which == kUpBox);
    text = g_levels.Text();
  }
  if (g_platform.save != nullptr) g_platform.save(text);
}

int PercentOf(void* voip, std::uint32_t user) {
  if (!g_on.load(std::memory_order_acquire)) return kStock;
  void* const netGame = At<void*>(voip, kNetGame);
  const char* const name = netGame != nullptr ? g_platform.userName(netGame, user) : nullptr;
  if (name == nullptr) return kStock;
  const std::uint64_t player = KeyOf(name);
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_levels.Of(player);
}

void ResetForTest() {
  g_linksOff = false;
  g_drawn = {};
  g_on = false;
  g_said = 0;
  g_levels = {};
  g_page = {};
  g_owner = nullptr;
  g_nameless = 0;
  g_platform = {};
}

}  // namespace evr_volume
