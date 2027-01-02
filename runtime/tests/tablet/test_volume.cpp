// The volume tiles on the tablet: the rules (tablet/volume.h), and the whole of volume_panel.cpp around a stand-in of the
// game's button system, laid out as echovr.exe and libr15.so have it.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "evr/events.h"
#include "evr/symbol.h"
#include "friends/ui_canvas.h"
#include "tablet/volume.h"
#include "tablet/volume_page.h"
#include "tablet/volume_panel.h"

namespace {
using namespace evr_volume;

TEST(VolumeLevels, StepsStopAtBothEnds) {
  Levels l;
  const auto p = KeyOf("Somebody");
  EXPECT_EQ(l.Of(p), 100);
  EXPECT_EQ(l.Step(p, false), 90);
  for (int i = 0; i < 30; ++i) l.Step(p, false);
  EXPECT_EQ(l.Of(p), 0);
  for (int i = 0; i < 30; ++i) l.Step(p, true);
  EXPECT_EQ(l.Of(p), 200);
  for (int i = 0; i < 10; ++i) l.Step(p, false);
  EXPECT_EQ(l.Of(p), 100);
  EXPECT_EQ(l.size(), 0u) << "100% needs no line";
  l.Step(0, true);
  EXPECT_EQ(l.size(), 0u);
}

TEST(VolumeLevels, NamesAreOneWhateverTheirCapitals) {
  EXPECT_EQ(KeyOf("Some-Body_1"), KeyOf(" some-body_1 "));
  EXPECT_NE(KeyOf("somebody"), KeyOf("somebodz"));
  EXPECT_EQ(KeyOf(""), 0u);
  EXPECT_EQ(KeyOf("  "), 0u);
}

TEST(VolumeLevels, TheFileComesBackAndHoldsNoName) {
  Levels a, b;
  a.Set(KeyOf("somebody"), 30);
  a.Set(KeyOf("other"), 200);
  EXPECT_EQ(a.Text().find("some"), std::string::npos);
  b.Read(a.Text());
  EXPECT_EQ(b.Of(KeyOf("SOMEBODY")), 30);
  EXPECT_EQ(b.Of(KeyOf("other")), 200);
  EXPECT_EQ(b.size(), 2u);
}

TEST(VolumeLevels, ABrokenFileIsReadAsFarAsItGoes) {
  Levels l;
  l.Read("rubbish\n\n0123456789abcdef 50\r\n0123456789abcde0 900\n0123456789abcde1 -5\n0123456789abcde2\n0123456789abcde3 60x\n0123 40\n0123456789abcde4 70");
  EXPECT_EQ(l.size(), 2u);
  EXPECT_EQ(l.Of(0x0123456789abcdefULL), 50);
  EXPECT_EQ(l.Of(0x0123456789abcde4ULL), 70);
  l.Read("");
  EXPECT_EQ(l.size(), 0u);
}

TEST(VolumeLevels, TheOldestGoesWhenItIsFull) {
  Levels l;
  for (std::uint64_t i = 1; i <= kMaxPlayers + 5; ++i) l.Set(i, 50);
  EXPECT_EQ(l.size(), kMaxPlayers);
  EXPECT_EQ(l.Of(1), 100);
  EXPECT_EQ(l.Of(kMaxPlayers + 5), 50);
}

TEST(VolumeScale, QuieterLouderAndNeverRound) {
  std::int16_t v[] = {0, 1000, -1000, 20000, 32767, -32768};
  std::int16_t half[6], twice[6], none[6], same[6];
  for (auto* c : {half, twice, none, same}) std::memcpy(c, v, sizeof(v));
  Scale(half, 6, 50), Scale(twice, 6, 200), Scale(none, 6, 0), Scale(same, 6, 100);
  EXPECT_EQ(half[1], 500);
  EXPECT_EQ(half[5], -16384);
  EXPECT_EQ(twice[1], 2000);
  EXPECT_EQ(twice[2], -2000);
  EXPECT_GT(twice[4], twice[3]);
  EXPECT_LT(twice[5], -30000);
  for (int i = 0; i < 6; ++i) {
    EXPECT_EQ(none[i], 0);
    EXPECT_EQ(same[i], v[i]);
  }
  int last = -40000;
  for (int i = -32768; i <= 32767; ++i) {
    std::int16_t s = static_cast<std::int16_t>(i);
    Scale(&s, 1, 200);
    ASSERT_GE(s, last) << i;
    last = s;
  }
}

constexpr unsigned kOther = 0b0000'0111, kOwn = 0b0000'1111;  // the options of another player and of oneself

TEST(VolumePage, VolumeTakesTheFirstFreePlace) {
  Page p;
  p.Step({0, 0, 5}, 1000);
  EXPECT_EQ(p.Now(), View::kNone) << "closed";
  p.Step({kOther, kOther, 5}, 1000);
  EXPECT_EQ(p.Now(), View::kNone) << "the script may still be at it";
  p.Step({kOther, kOther, 5}, 1000 + Page::kSettleMs);
  EXPECT_EQ(p.Now(), View::kTile);
  EXPECT_EQ(p.Place(), 3);
  p.Step({0b10111, 0b11111, 5}, 1100);  // the game wants that place now
  EXPECT_EQ(p.Now(), View::kNone);
  p.Step({0b10111, 0b11111, 5}, 1200);
  EXPECT_EQ(p.Place(), 5);
  p.Step({0b10011, 0b11111, 5}, 1300);
  p.Step({0b10011, 0b11111, 5}, 1400);
  EXPECT_EQ(p.Place(), 5) << "a tile that cannot be pressed is in its place all the same";
  p.Step({0b10011, 0xFF, 5}, 1500);
  EXPECT_EQ(p.Now(), View::kNone) << "full";
}

TEST(VolumePage, NotOnYourOwnPageAndNotWithoutAName) {
  Page own, nameless;
  for (std::uint64_t t = 0; t < 1000; t += 100) {
    own.Step({kOwn, kOwn, 5}, t), nameless.Step({kOther, kOther, 0}, t);
    own.Open(), nameless.Open();
    EXPECT_EQ(own.Now(), View::kNone);
    EXPECT_EQ(nameless.Now(), View::kNone);
    EXPECT_EQ(own.Player(), 0u);
  }
}

TEST(VolumePage, TheLevelStaysUntilThePageGoes) {
  Page p;
  p.Open();
  EXPECT_EQ(p.Now(), View::kNone);
  p.Step({kOther, kOther, 5}, 1000), p.Step({kOther, kOther, 5}, 1100);
  p.Open();
  EXPECT_EQ(p.Now(), View::kLevel);
  p.Step({kOther, 0, 5}, 1200);  // we hid the game's tiles
  p.Step({kOther, 0, 5}, 2200);
  EXPECT_EQ(p.Now(), View::kLevel);
  p.Step({0, 0, 0}, 2300);
  EXPECT_EQ(p.Now(), View::kLevel) << "it slides out as it is";
  EXPECT_FALSE(p.Up());
  p.Step({0, 0, 0}, 2300 + Page::kSlideMs);
  EXPECT_EQ(p.Now(), View::kNone);
  p.Step({kOther, kOther, 5}, 4000), p.Step({kOther, kOther, 5}, 4100), p.Open();
  p.Step({0, 0, 0}, 4200), p.Step({kOther, 0, 5}, 4300);
  EXPECT_EQ(p.Now(), View::kNone) << "closed and opened again at once";
  p.Step({kOther, kOther, 5}, 4400), p.Open();
  p.Step({kOther, 0, 6}, 4500);
  EXPECT_EQ(p.Now(), View::kNone) << "another player's page";
}

// ---- the game's page and boxes ----

namespace ui = nevr_ui_canvas;

ui::Element Make(std::uint64_t name, std::uint32_t type, const ui::Rect& at, std::int32_t parent = -1) {
  ui::ElementSpec s;
  s.name = name, s.type = type, s.offsets = at, s.parent = parent, s.texture = 9;
  return ui::MakeElement(s);
}

/// A page with what ours is made from, in the places of the game's.
ui::Canvas StandInPage() {
  ui::Canvas c;
  ui::detail::Put<std::uint32_t>(c.header.data() + 20, 1024), ui::detail::Put<std::uint32_t>(c.header.data() + 24, 768);
  const auto add = [&](ui::Element e) {
    e.set_index(static_cast<std::int32_t>(c.elements.size()));
    if (e.type() == ui::kText) e.set_text_slot(static_cast<std::uint32_t>(c.AddTextSlot("text", 33))), e.set_text_capacity(33);
    c.elements.push_back(e);
    return e.index();
  };
  add(Make(1, ui::kSprite, {0, 0, 1024, 768}));
  add(Make(evr::Symbol64("title"), ui::kText, {69, 60, 893, 147}));
  for (unsigned i = 0; i < kPlaces; ++i) {
    const float x = 103.0f + 217.0f * static_cast<float>(i % 4), y = i < 4 ? 196.0f : 448.0f;
    const auto in = add(Make(Name("button_%u_bg", i), ui::kSprite, {x, y, x + 166, y + 160}));
    add(Make(Name("button_%u_sprite", i), ui::kSprite, {8, 5, 158, 155}, in));
    const auto hl = add(Make(Name("option_%u_highlight", i), ui::kSprite, {x, y, x + 166, y + 160}));
    add(Make(Name("option_%u_highlight_fg", i), ui::kSprite, {0, 0, 166, 160}, hl));
    add(Make(Name("option_%u_action_label", i), ui::kText, {x - 17, y - 49, x + 183, y - 6}));
    add(Make(Name("option_%u_state_label", i), ui::kText, {x, y + 160, x + 166, y + 203}));
  }
  for (std::uint64_t s : {std::uint64_t{0x233f428d38db6487ULL}, evr::Symbol64("unmute")}) c.rects.push_back({s, {}});
  ui::RefreshLayout(&c);
  ui::RefreshHeaderCounts(&c);
  return c;
}

TEST(VolumeEdit, ThePageKeepsItsOwnAndGetsOursHidden) {
  const ui::Canvas stock = StandInPage();
  ui::Canvas c = stock;
  std::string why;
  ASSERT_TRUE(EditPage(&c, &why)) << why;
  ASSERT_EQ(c.elements.size(), stock.elements.size() + kPlaces * 3 + 12 + kBars);
  for (std::size_t i = 0; i < stock.elements.size(); ++i) EXPECT_EQ(c.elements[i].raw, stock.elements[i].raw) << i;
  for (std::size_t i = stock.elements.size(); i < c.elements.size(); ++i) EXPECT_EQ(c.elements[i].raw[16], 1) << i;
  const Names& n = Names::Get();
  std::set<std::uint64_t> all(n.levels.begin(), n.levels.end());
  all.insert(n.bars, n.bars + kBars);
  for (const auto& o : n.open) all.insert({o.tile, o.icon, o.label});
  EXPECT_EQ(all.size(), kPlaces * 3 + 12 + kBars);
  for (std::uint64_t e : all) EXPECT_GE(c.Find(e), static_cast<std::int64_t>(stock.elements.size()));
  const auto of = [&](std::uint64_t e) { return c.elements[static_cast<std::size_t>(c.Find(e))]; };
  EXPECT_EQ(c.Text(of(n.open[3].label)), "VOLUME");
  const ui::Rect tile = of(n.open[6].tile).offsets(), own = of(Name("button_%u_bg", 6)).offsets();
  EXPECT_EQ(std::memcmp(&tile, &own, sizeof(tile)), 0);
  EXPECT_EQ(of(n.open[6].icon).parent(), c.Find(n.open[6].tile));
  const auto bytes = ui::Encode(c);
  ui::Canvas back;
  EXPECT_TRUE(ui::Decode(bytes.data(), bytes.size(), &back, &why)) << why;
  EXPECT_FALSE(EditPage(&c, &why)) << "twice";
  for (int what = 0; what < 5; ++what) {
    ui::Canvas odd = stock;
    if (what == 0) odd.elements[2].set_name(7);
    if (what == 1) odd.rects.clear();
    if (what == 2) ui::detail::Put<std::uint32_t>(odd.header.data() + 20, 500);
    if (what == 3) odd.elements[1].set_name(7);
    if (what == 4) odd.elements[3].set_parent(-1);
    const auto was = ui::Encode(odd);
    EXPECT_FALSE(EditPage(&odd, &why)) << what;
    EXPECT_EQ(ui::Encode(odd), was) << what;
  }
}

std::vector<unsigned char> StandInTable() {
  constexpr std::uint64_t kRows = 10;
  std::vector<unsigned char> t(kTableHead + kRows * kRow);
  const std::uint64_t bytes = kRows * kRow;
  std::memcpy(&t[8], &bytes, 8), std::memcpy(&t[40], &kRows, 8), std::memcpy(&t[48], &kRows, 8);
  auto put = [&](std::size_t row, std::size_t at, const void* v, std::size_t n) { std::memcpy(&t[kTableHead + row * kRow + at], v, n); };
  for (std::size_t r = 0; r < kRows; ++r) {
    const std::uint64_t name = r < 8 ? kBox + r : 77 + r, actor = r == 9 ? 1 : kPageActor;
    const float place[3] = {r == 7 ? 0.1164f : 0.0546f + 0.0636f * static_cast<float>(r % 4), r == 7 ? -0.1451f : r < 4 ? -0.082f : -0.156f, 0.015f};
    const float size[3] = {r == 7 ? 0.0212f : 0.02f, 0.02f, 0.015f};
    put(r, kRowName, &name, 8), put(r, kRowActor, &actor, 8), put(r, kRowPlace, place, 12), put(r, kRowSize, size, 12);
  }
  return t;
}

TEST(VolumeEdit, TheBoxesLieOnTheirTiles) {
  const auto stock = StandInTable();
  auto t = stock;
  ASSERT_TRUE(EditTable(&t));
  ASSERT_EQ(t.size(), stock.size() + 10 * kRow);
  EXPECT_TRUE(std::equal(stock.begin() + kTableHead, stock.end(), t.begin() + kTableHead));
  const auto row = [&](std::size_t r, std::size_t at) {
    float v;
    std::memcpy(&v, &t[kTableHead + r * kRow + at], 4);
    return v;
  };
  for (std::size_t i = 0; i < 7; ++i) {
    EXPECT_NEAR(row(10 + i, kRowPlace), row(i, kRowPlace), 0.002f) << i;
    EXPECT_NEAR(row(10 + i, kRowPlace + 4), row(i, kRowPlace + 4), 0.002f) << i;
    EXPECT_EQ(row(10 + i, kRowPlace + 8), 0.015f);
  }
  EXPECT_NEAR(row(17, kRowPlace), 0.2454f, 0.002f) << "not where the game left it";
  EXPECT_NEAR(row(18, kRowPlace + 4), -0.119f, 0.002f) << "QUIETER: between the rows";
  EXPECT_EQ(row(18, kRowPlace + 4), row(19, kRowPlace + 4));
  EXPECT_FALSE(EditTable(&t)) << "twice";
  for (int what = 0; what < 4; ++what) {
    auto odd = stock;
    if (what == 0) odd.pop_back();
    if (what == 1) odd.resize(10);
    if (what == 2) odd[kTableHead + 4 * kRow]++;
    if (what == 3) odd[48]++;
    const auto was = odd;
    EXPECT_FALSE(EditTable(&odd)) << what;
    EXPECT_EQ(odd, was);
  }
}

// ---- the whole ----

struct Tablet {
  std::vector<unsigned char> table = StandInTable();
  alignas(8) char buttons[0x200] = {};
  alignas(8) char resource[0x40] = {};
  static constexpr std::uint16_t kAll = 20;
  std::uint16_t handles[kAll * 2], slots[kAll], reasons[kAll] = {};
  std::vector<char> instances = std::vector<char>(kAll * 400);
  std::vector<std::string> logs;
  std::string saved;
  std::uint64_t now = 1000;
  int updates = 0, canvases = 0, shows = 0;
  bool canvas = true;
  unsigned options = 0;

  template <class T>
  static void Put(char* at, std::size_t offset, T v) { std::memcpy(at + offset, &v, sizeof(v)); }
  explicit Tablet(bool edited = true);

  // CUICanvasInstance: the page as the game has it in memory
  ui::Canvas page = StandInPage();
  alignas(8) char instance[0x2B0] = {};
  std::vector<char> elements;
  char* Row(std::uint64_t name) { return &elements[static_cast<std::size_t>(page.Find(name)) * ui::kElementBytes]; }
  bool On(std::uint64_t name) { return page.Find(name) >= 0 && Row(name)[0x10] == 0; }
  std::string TextOf(std::uint64_t name) {
    std::uint32_t slot;
    std::memcpy(&slot, Row(name) + 0x90, 4);
    return reinterpret_cast<const char*>(page.pool.data()) + page.text_offsets[slot];
  }
  void Write(std::uint64_t name, const char* text) {
    std::uint32_t slot, room;
    std::memcpy(&slot, Row(name) + 0x90, 4), std::memcpy(&room, Row(name) + 0x94, 4);
    std::snprintf(reinterpret_cast<char*>(page.pool.data()) + page.text_offsets[slot], room, "%s", text);
  }
  void Title(const char* name) { Write(evr::Symbol64("title"), name); }

  // CCanvasUICS with its links, followed at every frame as UpdateBindings does
  alignas(8) char system[0x200] = {};
  std::vector<char> links;
  std::uint32_t lock = 0;
  void Link(std::uint64_t element, std::uint32_t kind, std::uint16_t canvas = 1) {
    links.resize(links.size() + 0x28);
    char* const l = &links[links.size() - 0x28];
    Put<std::uint16_t>(l, 6, canvas), Put<std::uint32_t>(l, 0xC, kind), Put<std::uint64_t>(l, 0x10, element);
    Put<const void*>(system, 0x138, links.data()), Put<std::uint64_t>(system, 0x168, links.size() / 0x28);
  }
  std::uint32_t Kind(std::size_t i) const {
    std::uint32_t k;
    std::memcpy(&k, &links[i * 0x28 + 0xC], 4);
    return k;
  }
  void Bindings() {
    if (lock != 0) return;
    for (unsigned i = 0; i < kPlaces; ++i)
      for (unsigned k : {0u, 4u, 5u})
        for (std::size_t l = 0; l < links.size() / 0x28; ++l) {
          std::uint64_t e;
          std::uint16_t canvas;
          std::memcpy(&e, &links[l * 0x28 + 0x10], 8), std::memcpy(&canvas, &links[l * 0x28 + 6], 2);
          if (canvas == 1 && Kind(l) == 3 && e == Names::Get().stock[i * 6 + k]) Row(e)[0x10] = (options >> i & 1) != 0 ? 0 : 1;
        }
  }

  void Up(unsigned on) {  // the page's script
    options = on;
    for (unsigned i = 0; i < kAll; ++i)
      if (i < 8 || i >= 10) reasons[i] = static_cast<std::uint16_t>((reasons[i] & 0x8000) | (i < 8 && (on >> i & 1) != 0 ? 0 : 1));
  }
  void Closed() {
    for (std::uint16_t& r : reasons) r |= 2;
  }
  void Frames(int n) {
    for (int i = 0; i < n; ++i) now += 100, OnUpdate(buttons), Bindings();
  }
  void Press(std::uint64_t box, const char* what = "delegate_OnRelease") {
    char e[evr::event_layout::kEventBytes] = {};
    Put(e, evr::event_layout::kSymbolOffset, evr::Symbol64(what));
    Put(e, evr::event_layout::kComponentOffset, box);
    OnEvent(1, reinterpret_cast<std::uint64_t>(e));
  }
  /// The boxes that can be pressed: the page's own by place, ours from 8, QUIETER 16, LOUDER 17.
  std::set<unsigned> Live() const {
    std::set<unsigned> out;
    for (unsigned i = 0; i < kAll; ++i)
      if (reasons[i] == 0 && (i < 8 || i >= 10)) out.insert(i < 8 ? i : i - 2);
    return out;
  }
  /// The places of the page's own tiles, and of VOLUME.
  std::set<unsigned> Stock() {
    std::set<unsigned> out;
    for (unsigned i = 0; i < kPlaces; ++i)
      if (On(Names::Get().stock[i * 6])) out.insert(i);
    return out;
  }
  std::set<unsigned> Volume() {
    std::set<unsigned> out;
    for (unsigned i = 0; i < kPlaces; ++i) {
      const auto& o = Names::Get().open[i];
      EXPECT_EQ(On(o.tile), On(o.icon));
      EXPECT_EQ(On(o.tile), On(o.label));
      if (On(o.tile)) out.insert(i);
    }
    return out;
  }
  bool Level() {
    unsigned on = 0;
    for (std::uint64_t e : Names::Get().levels) on += On(e);
    EXPECT_TRUE(on == 0 || on == 12);
    return on == 12;
  }
  int Bars() {
    int on = 0;
    for (std::uint64_t e : Names::Get().bars) on += On(e);
    return on;
  }
  bool Said(const char* what) const {
    for (const auto& l : logs)
      if (l.find(what) != std::string::npos) return true;
    return false;
  }
};
Tablet* g_t = nullptr;
int g_netGame = 0;
using Set = std::set<unsigned>;

Tablet::Tablet(bool edited) {
  g_t = this;
  ResetForTest();
  if (edited) EXPECT_TRUE(EditPage(&page, nullptr));
  EXPECT_TRUE(EditTable(&table));
  for (const auto& e : page.elements) elements.insert(elements.end(), e.raw.begin(), e.raw.end());
  Put<const void*>(resource, 0, table.data() + kTableHead);
  Put<std::uint64_t>(resource, 0x30, kAll);
  for (std::uint16_t i = 0; i < kAll; ++i) {
    slots[i] = static_cast<std::uint16_t>(kAll - 1 - i);  // a slot is not the place
    handles[slots[i] * 2] = i, handles[slots[i] * 2 + 1] = static_cast<std::uint16_t>(3 + i);
    Put<std::uint16_t>(instances.data(), i * 400u, i);
  }
  Put<const void*>(buttons, 0xD0, resource), Put<const void*>(buttons, 0xE0, handles), Put<const void*>(buttons, 0xF0, slots);
  Put<const void*>(buttons, 0xF8, reasons), Put<const void*>(buttons, 0x110, instances.data()), Put<std::uint16_t>(buttons, 0x10A, kAll);
  Put<const void*>(buttons, 0x80, this);
  g_platform.update = [](void*) { ++g_t->updates; };
  g_platform.enable = [](void*, std::uint32_t h, std::uint32_t why) {
    const std::uint16_t place = g_t->handles[(h & 0xFFFF) * 2];
    EXPECT_EQ(h >> 16, 3u + place);
    g_t->reasons[place] &= static_cast<std::uint16_t>(~why);
  };
  g_platform.disable = [](void*, std::uint32_t h, std::uint32_t why) { g_t->reasons[g_t->handles[(h & 0xFFFF) * 2]] |= static_cast<std::uint16_t>(why); };
  g_platform.canvas = [](void* space, std::uint64_t actor) {
    EXPECT_EQ(space, g_t);
    EXPECT_EQ(actor, kPageActor);
    ++g_t->canvases;
    return g_t->canvas ? Canvas{g_t->system, 0x20001} : Canvas{};
  };
  Put<const void*>(instance, 0x90, elements.data()), Put<std::uint64_t>(instance, 0xC0, page.elements.size());
  Put<const void*>(instance, 0x268, page.text_offsets.data()), Put<const void*>(instance, 0x268 + 0x38, page.pool.data());
  g_platform.element = [](const Canvas& at, std::uint64_t name, std::uint32_t* number) -> const void* {
    EXPECT_EQ(at.handle, 0x20001u);
    const std::int64_t i = g_t->page.Find(name);
    if (i < 0) return nullptr;
    *number = static_cast<std::uint32_t>(i);
    return g_t->instance;
  };
  g_platform.show = [](const Canvas&, std::uint64_t e, bool on) { ++g_t->shows, g_t->Row(e)[0x10] = on ? 0 : 1; };
  g_platform.text = [](const Canvas&, std::uint64_t e, const char* s) { g_t->Write(e, s); };
  g_platform.now = [] { return g_t->now; };
  g_platform.userName = [](void*, std::uint32_t user) -> const char* { return user == 1 ? "SomeBody" : user == 2 ? "Other" : nullptr; };
  g_platform.read = [] { return g_t->saved; };
  g_platform.save = [](const std::string& s) { g_t->saved = s; };
  g_platform.log = [](const char* l) { g_t->logs.emplace_back(l); };
  for (unsigned i = 0; i < kPlaces; ++i) {
    const std::uint64_t* const own = &Names::Get().stock[i * 6];
    Link(own[0], 3), Link(own[0], 2), Link(own[4], 3), Link(own[5], 3), Link(own[4], 0), Link(own[1], 6);
    Row(own[2])[0x10] = 1;
  }
  Link(evr::Symbol64("title"), 0), Link(Names::Get().stock[0], 3, 2);  // the name; another canvas
  Put<const void*>(system, 0x178, &lock);
  Title("text");
  Up(0);
  Closed();
}

struct Voip {
  alignas(8) char at[0x100] = {};
  Voip() { const void* p = &g_netGame; std::memcpy(at + 0xB8, &p, 8); }
};

TEST(VolumeTablet, OneTileThenTheLevel) {
  Tablet t;
  Voip v;
  const Names& n = Names::Get();
  ASSERT_TRUE(Start(true));
  t.Frames(3);
  EXPECT_EQ(t.canvases, 0) << "nothing is looked up while the page is closed";
  t.Title("SomeBody"), t.Up(kOther), t.Bindings();
  t.Frames(2);
  EXPECT_EQ(t.Stock(), (Set{0, 1, 2}));
  EXPECT_EQ(t.Volume(), Set{3});
  EXPECT_EQ(t.Live(), (Set{0, 1, 2, 8 + 3}));
  EXPECT_FALSE(t.Level());
  const int shows = t.shows;
  t.Frames(50);
  EXPECT_EQ(t.shows, shows) << "drawn once, never flashing";
  t.Press(n.upBox), t.Press(kBox + 1), t.Press(n.openBox[3], "delegate_OnFullyDepressed");
  t.Frames(1);
  EXPECT_FALSE(t.Level());
  const auto links = t.links;

  t.Press(n.openBox[3]);
  t.Frames(1);
  EXPECT_TRUE(t.Level());
  EXPECT_EQ(t.Stock(), Set{});
  EXPECT_EQ(t.Volume(), Set{});
  EXPECT_EQ(t.Live(), (Set{16, 17}));
  EXPECT_EQ(t.TextOf(n.level), "100%");
  EXPECT_EQ(t.Bars(), 10);
  const int open = t.shows;
  t.Frames(50);
  EXPECT_EQ(t.shows, open);
  EXPECT_EQ(t.Stock(), Set{}) << "the page's own links do not bring its tiles back";
  t.Press(n.downBox), t.Press(n.downBox), t.Frames(1);
  EXPECT_EQ(t.TextOf(n.level), "80%");
  EXPECT_EQ(t.Bars(), 8);
  EXPECT_EQ(PercentOf(v.at, 1), 80);
  EXPECT_EQ(PercentOf(v.at, 2), 100);
  EXPECT_EQ(PercentOf(v.at, 3), 100) << "gone";
  EXPECT_FALSE(t.saved.empty());
  for (const auto& l : t.logs) EXPECT_EQ(l.find("SomeBody"), std::string::npos);
  EXPECT_EQ(t.saved.find("SomeBody"), std::string::npos);
  t.Link(n.stock[0], 3), t.Frames(2);  // the script made a new one
  EXPECT_EQ(t.Stock(), Set{}) << "off before the game follows it";
  t.links.resize(links.size()), t.Put<std::uint64_t>(t.system, 0x168, links.size() / 0x28);

  t.Closed(), t.Frames(3);  // BACK
  EXPECT_TRUE(t.Level()) << "it slides out as it is";
  t.Press(n.upBox);
  EXPECT_EQ(PercentOf(v.at, 1), 80) << "a closed page takes no press";
  t.lock = 1, t.Frames(8);
  EXPECT_FALSE(t.Level());
  EXPECT_EQ(t.links != links, true) << "the game held them just then";
  t.lock = 0, t.Frames(1);
  EXPECT_EQ(t.links, links) << "all given back";
  EXPECT_EQ(t.Stock(), (Set{0, 1, 2}));
  EXPECT_EQ(t.reasons[0], 2);
  const int looks = t.canvases;
  t.Frames(5);
  EXPECT_EQ(t.canvases, looks) << "and nothing more to do";

  t.Title("Me"), t.Up(kOwn), t.Frames(5);
  EXPECT_EQ(t.Volume(), Set{});
  EXPECT_EQ(t.Live(), (Set{0, 1, 2, 3}));
  EXPECT_TRUE(t.Said("your own page"));
  t.Closed(), t.Frames(1), t.Title("Other"), t.Up(0b110111), t.Frames(3);
  EXPECT_EQ(t.Volume(), Set{3});
  t.Up(0b111111), t.Title("Other"), t.Frames(1);  // the game wants the place
  EXPECT_EQ(t.Volume(), Set{});
  EXPECT_EQ(t.updates, 3 + 2 + 50 + 1 + 1 + 50 + 1 + 2 + 3 + 8 + 1 + 5 + 5 + 1 + 3 + 1) << "the game's own update ran at every frame";
  // the next start of the game
  const std::string saved = t.saved;
  Tablet again;
  again.saved = saved;
  ASSERT_TRUE(Start(true));
  EXPECT_EQ(PercentOf(v.at, 1), 80);
}

TEST(VolumeTablet, TheCanvasGoesWhileTheLevelIsOpen) {
  Tablet t;
  Start(true);
  t.Title("SomeBody"), t.Up(kOther), t.Bindings(), t.Frames(2);
  t.Press(Names::Get().openBox[3]), t.Frames(1);
  EXPECT_TRUE(t.Level());
  t.canvas = false;
  t.Closed(), t.Frames(20);
  for (unsigned i = 0; i < 8; ++i) EXPECT_EQ(t.reasons[i] & 0x8000, 0) << "the page's own boxes are given back";
  const int looks = t.canvases;
  t.Frames(5);
  EXPECT_EQ(t.canvases, looks);
  EXPECT_FALSE(t.Said("no canvas"));
}

TEST(VolumeTablet, ServedOnlyWhenItIsOn) {
  Tablet t;
  const auto page = ui::Encode(StandInPage());
  const auto table = StandInTable();
  const void* out = nullptr;
  std::uint64_t n = 0;
  EXPECT_FALSE(ServePage(page.data(), page.size(), &out, &n, nullptr));
  EXPECT_FALSE(ServeTable(table.data(), table.size(), &out, &n, nullptr));
  Start(true);
  EXPECT_FALSE(ServePage(nullptr, 100, &out, &n, nullptr));
  EXPECT_FALSE(ServeTable(nullptr, 100, &out, &n, nullptr));
  ASSERT_TRUE(ServePage(page.data(), page.size(), &out, &n, nullptr));
  EXPECT_GT(n, page.size());
  delete[] static_cast<const unsigned char*>(out);
  ASSERT_TRUE(ServeTable(table.data(), table.size(), &out, &n, nullptr));
  EXPECT_EQ(n, table.size() + 10 * kRow);
  delete[] static_cast<const unsigned char*>(out);
  EXPECT_FALSE(ServePage(page.data(), page.size() - 9, &out, &n, nullptr));
  EXPECT_FALSE(ServeTable(table.data(), table.size() - 1, &out, &n, nullptr));
  EXPECT_TRUE(t.Said("page is not the one we know"));
  EXPECT_TRUE(t.Said("buttons are not the ones we know"));
}

TEST(VolumeTablet, WhatIsMissingKeepsItAway) {
  {
    Tablet t;
    EXPECT_FALSE(Start(false));
    EXPECT_TRUE(t.Said("voice fix"));
    t.Title("SomeBody"), t.Up(kOther), t.Bindings(), t.Frames(3);
    EXPECT_EQ(t.Volume(), Set{});
    EXPECT_EQ(t.updates, 3);
  }
  for (bool canvas : {false, true}) {  // no canvas; a page without our tiles
    Tablet t(!canvas);
    t.canvas = canvas;
    Start(true);
    t.Title("SomeBody"), t.Up(kOther), t.Bindings(), t.Frames(20);
    EXPECT_EQ(t.Volume(), Set{});
    EXPECT_EQ(t.Live(), (Set{0, 1, 2}));
    EXPECT_EQ(std::count_if(t.logs.begin(), t.logs.end(), [](const std::string& l) { return l.find("volume: off") != std::string::npos; }), 1);
  }
  for (int what = 0; what < 2; ++what) {  // no name can be read
    Tablet t;
    Start(true);
    t.Title(what == 0 ? "" : "SomeBody");
    if (what == 1) t.Put<std::uint32_t>(t.Row(evr::Symbol64("title")), 8, 2);
    t.Up(kOther), t.Bindings(), t.Frames(5);
    EXPECT_FALSE(t.Said("no name")) << "it may still come";
    t.Frames(20);
    EXPECT_EQ(t.Volume(), Set{}) << what;
    EXPECT_TRUE(t.Said("no name")) << what;
    if (what != 0) continue;
    t.Title("SomeBody"), t.Frames(2);
    EXPECT_EQ(t.Volume(), Set{3}) << "late, but there";
  }
  {
    Tablet t;
    t.table = StandInTable();  // our boxes are not in it
    t.Put<const void*>(t.resource, 0, t.table.data() + kTableHead);
    t.Put<std::uint64_t>(t.resource, 0x30, 20), t.Put<std::uint16_t>(t.buttons, 0x10A, 10);
    Start(true);
    t.Title("SomeBody"), t.Up(kOther), t.Bindings(), t.Frames(20);
    EXPECT_EQ(t.Volume(), Set{});
    EXPECT_TRUE(t.Said("page differs"));
  }
  {
    Tablet t;  // another level's buttons, a table that is not one
    Start(true);
    t.Put<const void*>(t.buttons, 0xD0, nullptr);
    t.Frames(1);
    t.Put<const void*>(t.buttons, 0xD0, t.resource);
    t.Put<std::uint64_t>(t.resource, 0x30, 3);
    t.Frames(1);
    t.Put<std::uint64_t>(t.resource, 0x30, 1ULL << 40);
    t.Frames(1);
    EXPECT_EQ(t.updates, 3);
    EXPECT_EQ(t.canvases, 0);
  }
}

}  // namespace
