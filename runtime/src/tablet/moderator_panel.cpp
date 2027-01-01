#include "tablet/moderator_panel.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <string_view>
#include <vector>

#include "evr/events.h"
#include "evr/symbol.h"
#include "tablet/clip.h"
#include "tablet/moderator_page.h"
#include "tablet/volume_page.h"
#include "tablet/volume_panel.h"

namespace evr_moderator {

Platform g_platform;

namespace {

using evr_volume::Canvas;

// CR15ButtonInteractCS, as in volume_panel.cpp.
constexpr std::size_t kSpace = 0x80, kResource = 0xD0, kHandles = 0xE0, kSlots = 0xF0, kReasons = 0xF8, kCount = 0x10A, kInstances = 0x110;
constexpr std::size_t kInstance = 400, kResourceCount = 0x30;
constexpr std::size_t kRow = 296, kRowActor = 8;
constexpr std::uint16_t kByScript = 0x1, kOutOfSight = 0x2, kByUs = 0x4000;  // why a box is off; VOLUME's is 0x8000
constexpr std::size_t kAlpha = 0x358;                     // CUICanvasInstance

constexpr std::uint64_t kDown = evr::Symbol64("delegate_OnFullyDepressed"), kRelease = evr::Symbol64("delegate_OnRelease");

// What lies where our page goes: an element of each canvas, as its page names it: the player's sheet, the list, the
// heading and the way back on the root page. The game's other pages are canvases of their own, drawn over the root's
// whatever is on it: one's own profile, the list that LOBBY, PARTY and FRIENDS share, and what can be done with a player.
// The element is one of the canvas itself, not of a canvas in it: then all of it goes.
constexpr std::uint64_t kProfileActor = 0x7d3d02f79af5d321ULL;
constexpr std::uint64_t kListActor = 0x48afb33a2589e5a4ULL;     // arm_computer_user_list
constexpr std::uint64_t kPlayerActor = evr_volume::kPageActor;  // what can be done with a player: its boxes lie below our cards
struct Under {
  std::uint64_t actor, element;
};
constexpr Under kUnder[] = {{kRootActor, 0x865c42eeee19d750ULL}, {kRootActor, 0x85543e45166a31b2ULL}, {kRootActor, 0xb0f748428df4b2a2ULL},
                            {kRootActor, 0x460f6d9a47345e81ULL}, {kProfileActor, 0x41d2cf3808220b1aULL},
                            {kListActor, 0xf79f5459a0f0cf34ULL}, {kPlayerActor, 0x2fd5888f5f7a5286ULL}};
constexpr std::size_t kStockElements = 7;  // of the root page
constexpr std::uint64_t kLitTabs[] = {0x05a501ed6f664219ULL, 0x123e7045b00fc187ULL, 0x18e79a12ae1e86f3ULL, 0x45e35be1504ad85bULL};

template <class T>
T At(const void* base, std::size_t offset) {
  T v;
  std::memcpy(&v, static_cast<const char*>(base) + offset, sizeof(v));
  return v;
}

std::mutex g_mutex;  // never held in a call to the game
Tab g_tab;
std::atomic<bool> g_on{false};
std::atomic<int> g_state{0};  // TabState
std::atomic<const std::uint64_t*> g_theirs{nullptr};  // the tabs of another tablet mod (Platform::otherTabs)
/// Ours makes room for them as for the game's.
bool Theirs(std::uint64_t name) {
  const std::uint64_t* t = g_theirs.load(std::memory_order_acquire);
  for (int i = 0; t != nullptr && i < 16 && t[i] != 0; ++i)
    if (t[i] == name) return true;
  return false;
}
std::atomic<unsigned> g_said{0};
bool g_dirty = false;  // a press or an answer since the last look

// Of the button system's update alone.
void* g_owner = nullptr;
Drawn g_drawn;                // what is on the page
std::uint64_t g_looked = 0;
bool g_covered = false;       // the game's page is out of sight
bool g_dark = false;          // the whole tablet was, and our page stayed on it
float g_alpha[std::size(kUnder)] = {};

void Say(unsigned bit, const char* line) {  // once
  if ((g_said.fetch_or(1u << bit) >> bit & 1) == 0) g_platform.log(line);
}

struct Found {
  struct One {
    std::uint32_t handle = 0;
    std::uint16_t reasons = 0;
    bool here = false;
  };
  bool any = false, whole = false;
  One tabs[kStockTabs];
  std::vector<One> ours;
  std::vector<One> under;  // the game's own, below our page
};

Found LookAt(const void* buttons) {
  Found f;
  const void* const resource = At<const void*>(buttons, kResource);
  if (resource == nullptr) return f;
  const auto* const rows = At<const unsigned char*>(resource, 0);
  const std::uint64_t known = At<std::uint64_t>(resource, kResourceCount);
  const std::size_t count = At<std::uint16_t>(buttons, kCount);
  const auto* const handles = At<const std::uint16_t*>(buttons, kHandles);
  const auto* const slots = At<const std::uint16_t*>(buttons, kSlots);
  const auto* const reasons = At<const std::uint16_t*>(buttons, kReasons);
  const auto* const instances = At<const char*>(buttons, kInstances);
  if (rows == nullptr || handles == nullptr || slots == nullptr || reasons == nullptr || instances == nullptr) return f;
  if (known > 8192 || count > known) return f;
  const std::vector<Box>& boxes = Boxes();
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t row = At<std::uint16_t>(instances, i * kInstance);
    if (row >= known) return Found{};
    const unsigned char* const r = rows + row * kRow;
    const std::uint64_t actor = At<std::uint64_t>(r, kRowActor), name = At<std::uint64_t>(r, 0);
    if (actor != kRootActor && actor != kProfileActor && actor != kPlayerActor) continue;
    const std::uint16_t slot = slots[i];
    if (slot >= known) return Found{};
    const Found::One one{slot | static_cast<std::uint32_t>(handles[slot * 2 + 1]) << 16, reasons[i], true};
    if (actor == kPlayerActor) {
      f.under.push_back(one);
      continue;
    }
    f.any = true;
    if (f.ours.empty()) f.ours.resize(boxes.size());
    if (actor == kRootActor && name - kStockTab < kStockTabs) {
      f.tabs[name - kStockTab] = one;
      continue;
    }
    if (actor == kRootActor && Theirs(name)) continue;
    // Ours follow one another in the table.
    std::size_t at = 0;
    while (at < boxes.size() && (actor != kRootActor || boxes[at].name != name)) ++at;
    if (at < boxes.size()) f.ours[at] = one;
    else f.under.push_back(one);
  }
  f.whole = f.any && std::all_of(std::begin(f.tabs), std::end(f.tabs), [](const Found::One& o) { return o.here; }) &&
            std::all_of(f.ours.begin(), f.ours.end(), [](const Found::One& o) { return o.here; });
  return f;
}

/// Only what is on the page can be pressed. The level's script may switch every box of the tablet off: ours are taken
/// back from it; 0x2, the tablet is out of sight, stays the game's.
void SetBoxes(void* buttons, const Found& f, const std::vector<char>& live, bool open) {
  const evr_volume::Platform& game = evr_volume::g_platform;
  const auto set = [&](const Found::One& o, bool on) {
    if (!on && (o.reasons & kByUs) == 0) game.disable(buttons, o.handle, kByUs);
    if (on && (o.reasons & kByUs) != 0) game.enable(buttons, o.handle, kByUs);
  };
  for (std::size_t i = 0; i < f.ours.size(); ++i) {
    const bool on = i < live.size() && live[i] != 0;
    if (on && (f.ours[i].reasons & kByScript) != 0) game.enable(buttons, f.ours[i].handle, kByScript);
    set(f.ours[i], on);
  }
  for (const Found::One& o : f.under) set(o, !open);
}

/// The game's page out of sight, at every frame: it may change what it shows meanwhile. Or back as it was.
void Cover(void* space, const Canvas& root, bool cover, bool again) {
  if (!cover && !g_covered) return;
  const evr_volume::Platform& game = evr_volume::g_platform;
  unsigned found = 0;
  for (std::size_t i = 0; i < std::size(kUnder); ++i) {
    Canvas at = root;
    if (kUnder[i].actor != kRootActor) at = game.canvas(space, kUnder[i].actor);
    if (at.system == nullptr) continue;
    std::uint32_t number = ~0u;
    void* const canvas = const_cast<void*>(game.element(at, kUnder[i].element, &number));
    if (canvas == nullptr) continue;
    ++found;
    const float now = At<float>(canvas, kAlpha);
    if (cover) {
      if (!g_covered || now != 0) g_alpha[i] = now;
      if (now != 0) g_platform.alpha(canvas, 0);
    } else if (now == 0 && g_alpha[i] != 0) {
      g_platform.alpha(canvas, g_alpha[i]);
    }
  }
  if (cover && !g_covered) Say(found == std::size(kUnder) ? 7 : 8, found == std::size(kUnder) ? "moderator: the game's pages are hidden below it" : "moderator: some of the game's pages were not found");
  if (cover != g_covered || again)
    for (std::uint64_t e : kLitTabs) game.show(root, e, !cover);
  g_covered = cover;
}

void Update(void* buttons) {
  const Found f = LookAt(buttons);
  if (!f.any) return;  // another level's buttons
  if (!f.whole) return Say(0, "moderator: off: the tablet's buttons differ");
  const evr_volume::Platform& game = evr_volume::g_platform;
  if (game.otherMod != nullptr) {
    static std::atomic<int> other{-1};
    if (other.load() < 0) other.store(game.otherMod() ? 1 : 0);
    if (other.load() == 1) {
      SetBoxes(buttons, f, {}, false);
      return Say(1, "moderator: off: another tablet mod has its own tabs");
    }
  }
  // The game switches its tabs off while the tablet is away, and while it asks something of its own.
  bool up = std::any_of(std::begin(f.tabs), std::end(f.tabs), [](const Found::One& o) { return o.reasons == 0; });
  const std::uint64_t ms = game.now();
  if (!up) {
    std::vector<Call> calls;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_tab.Step(false, ms);
      for (Call c; g_tab.Take(&c, ms);) calls.push_back(std::move(c));
    }
    for (const Call& c : calls) g_platform.send(c);
  }
  if (g_owner != buttons) {
    if (!up) return SetBoxes(buttons, f, {}, false);
    g_owner = buttons;
    g_drawn = {};
    g_covered = g_dark = false;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_tab.Reset();
    g_dirty = true;
  }
  const bool shown = !g_drawn.on.empty();
  bool busy = up || g_covered;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    // One looks past the tablet: it is dark until one looks again, and our page stays on it. Taken off now, the game's
    // would be seen while it fades.
    const bool dark = !up && std::all_of(std::begin(f.tabs), std::end(f.tabs), [](const Found::One& o) { return (o.reasons & kOutOfSight) != 0; });
    if (dark && shown && g_covered && g_tab.Open()) g_dark = true;
    else if (!up) g_dark = false;
  }
  if (!up && g_dark) {
    // While it fades the game sets how much is seen of its pages, frame by frame.
    void* const space = At<void*>(buttons, kSpace);
    if (const Canvas root = game.canvas(space, kRootActor); root.system != nullptr) Cover(space, root, true, false);
    return SetBoxes(buttons, f, {}, true);
  }
  const bool again = g_dark;  // the game may have changed the page meanwhile
  g_dark = false;
  if (!busy && !shown) return SetBoxes(buttons, f, {}, false);

  void* const space = At<void*>(buttons, kSpace);
  const Canvas root = game.canvas(space, kRootActor);
  std::uint32_t number = ~0u;
  if (root.system == nullptr || game.element(root, Parts().front().name, &number) == nullptr) {
    if (up) Say(2, "moderator: off: the tablet's page came without our tab");
    g_drawn = {};
    g_covered = false;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_tab.Step(false, ms);
    return SetBoxes(buttons, f, {}, false);
  }

  std::vector<Call> calls;
  bool look = false, open = false;
  View view;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (up) g_tab.Step(true, ms);
    for (Call c; g_tab.Take(&c, ms);) calls.push_back(std::move(c));
    open = g_tab.Shown() != Screen::kClosed;
    look = g_dirty || again || !shown || !up || ms - g_looked >= 100;
    g_dirty = false;
    if (look) view = g_tab.Look(ms, g_platform.utc());
  }
  for (const Call& c : calls) g_platform.send(c);
  if (look) {
    g_looked = ms;
    open = view.screen != Screen::kClosed;
    if (view.tab) Say(3, "moderator: the tab is on the tablet");
    if (open) Say(4, "moderator: the tab is open");
    Drawn now = Draw(view);
    const std::vector<Part>& parts = Parts();
    if (!shown) {
      g_drawn.on.assign(parts.size(), 0);
      for (const Part& p : parts) g_drawn.text.push_back(p.text);
    }
    // What goes, before what comes.
    for (std::size_t i = 0; i < parts.size(); ++i)
      if (g_drawn.on[i] != 0 && now.on[i] == 0) game.show(root, parts[i].name, false);
    for (std::size_t i = 0; i < parts.size(); ++i) {
      if (now.on[i] == 0) {
        now.text[i] = g_drawn.text[i];  // not written while it is hidden
        continue;
      }
      if (parts[i].type == nevr_ui_canvas::kText && (again || now.text[i] != g_drawn.text[i])) game.text(root, parts[i].name, now.text[i].c_str());
      if (again || g_drawn.on[i] == 0) game.show(root, parts[i].name, true);
    }
    g_drawn = std::move(now);
  }
  Cover(space, root, open, again);
  SetBoxes(buttons, f, up ? g_drawn.live : std::vector<char>{}, open);
  if (!up) g_drawn = {};  // all is hidden: nothing to do until the tablet is back
}

/// Bytes the game reads for good: it reads the tablet's level once or twice.
template <class Bytes>
void Serve(const Bytes& bytes, const void** out, std::uint64_t* outSize) {
  auto copy = std::make_unique<unsigned char[]>(bytes.size());
  std::memcpy(copy.get(), bytes.data(), bytes.size());
  *outSize = bytes.size();
  *out = copy.release();
}

constexpr const char* kStreamerFile = "streamer";

}  // namespace

bool ServePage(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
  if (original == nullptr || size > 1 << 20 || !g_on.load(std::memory_order_acquire)) return false;
  nevr_ui_canvas::Canvas page;
  std::string why;
  const bool read = nevr_ui_canvas::Decode(static_cast<const std::uint8_t*>(original), static_cast<std::size_t>(size), &page, &why);
  if (read && page.elements.size() != kStockElements && g_platform.otherTabs != nullptr) {
    const std::uint64_t* const theirs = g_platform.otherTabs();
    g_theirs.store(theirs, std::memory_order_release);
    if (theirs == nullptr) {
      Say(9, "moderator: off: another tablet mod has the page to itself, it needs its newest version");
      return false;
    }
  }
  if (!read || !EditRoot(&page, &why)) {
    Say(5, ("moderator: off: the tablet's page is not the one we know: " + why).c_str());
    return false;
  }
  Serve(nevr_ui_canvas::Encode(page), out, outSize);
  return true;
}

bool ServeTable(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
  if (original == nullptr || size == 0 || size > 1 << 20 || !g_on.load(std::memory_order_acquire)) return false;
  const auto* const bytes = static_cast<const unsigned char*>(original);
  std::vector<unsigned char> table(bytes, bytes + size);
  if (!EditButtons(&table)) {
    Say(6, "moderator: off: the tablet's buttons are not the ones we know");
    return false;
  }
  Serve(table, out, outSize);
  return true;
}

bool Start() {
  const Platform& p = g_platform;
  if (p.alpha == nullptr || p.send == nullptr || p.utc == nullptr || p.log == nullptr) return false;
  if (p.read != nullptr) {
    const std::string text = p.read();
    std::lock_guard<std::mutex> lock(g_mutex);
    g_tab.SetStreamer(text.rfind(kStreamerFile, 0) == 0);
  }
  g_on.store(true, std::memory_order_release);
  p.log("moderator: on: a tab on the tablet for moderators");
  return true;
}

void OnUpdate(void* buttons) {
  if (buttons == nullptr || !g_on.load(std::memory_order_acquire)) return;
  Update(buttons);
  bool moderator;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    moderator = g_tab.Moderator();
    g_state.store(g_covered ? 2 : moderator ? 1 : 0, std::memory_order_release);
  }
  evr_clip::Enable(moderator);
  evr_clip::OnFrame(buttons);
}

int TabState() { return g_state.load(std::memory_order_acquire); }

void OnEvent(std::uint64_t, std::uint64_t event) {
  if (!g_on.load(std::memory_order_acquire)) return;
  const auto* const e = reinterpret_cast<const char*>(event);
  const std::uint64_t what = At<std::uint64_t>(e, evr::event_layout::kSymbolOffset);
  if (what != kDown && what != kRelease) return;
  const std::uint64_t name = At<std::uint64_t>(e, evr::event_layout::kComponentOffset), tab = name - kStockTab;
  const std::vector<Box>& boxes = Boxes();
  const auto box = std::find_if(boxes.begin(), boxes.end(), [&](const Box& b) { return b.name == name; });
  const bool other = Theirs(name);
  if (tab >= kStockTabs && !other && box == boxes.end()) return;
  const std::uint64_t ms = evr_volume::g_platform.now();
  bool changed = false, streamer = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool was = g_tab.Streamer();
    if (tab < kStockTabs || other) {
      if (what == kDown) g_tab.StockTab();
    }
    // A finger that was on the other question's YES is not on this one's.
    else if (what == kRelease && (box->what != Button::kYes || box->popup == (g_tab.Now() == Screen::kSure))) g_tab.Press(box->what, box->index, ms);
    g_dirty = true;
    streamer = g_tab.Streamer();
    changed = streamer != was;
  }
  if (!changed) return;
  g_platform.log(streamer ? "moderator: streamer mode is on" : "moderator: streamer mode is off");
  if (g_platform.save != nullptr) g_platform.save(streamer ? kStreamerFile : "");
}

void OnReply(std::uint32_t number, const Reply& reply) {
  const std::uint64_t ms = evr_volume::g_platform.now();
  std::lock_guard<std::mutex> lock(g_mutex);
  g_tab.Answer(number, reply, ms);
  g_dirty = true;
}

void ResetForTest() {
  g_on = false;
  g_said = 0;
  g_tab = Tab();
  g_owner = nullptr;
  g_drawn = {};
  g_looked = 0;
  g_covered = g_dark = false;
  g_dirty = false;
  g_state = 0;
  g_theirs = nullptr;
  g_platform = {};
}

}  // namespace evr_moderator
