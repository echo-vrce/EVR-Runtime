#include "tablet/volume_page.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <initializer_list>
#include <utility>

namespace evr_volume {
namespace {

namespace ui = nevr_ui_canvas;

constexpr const char* kStock[6] = {"button_%u_bg", "button_%u_sprite", "option_%u_highlight", "option_%u_highlight_fg", "option_%u_action_label", "option_%u_state_label"};
constexpr unsigned kDownPlace = 0, kUpPlace = 3;  // QUIETER and LOUDER: over the outer tiles, but half way down
constexpr float kLower = 126.0f;                  // from the upper row to the middle of both
constexpr std::uint64_t kSmall = 0x233f428d38db6487ULL, kBig = evr::Symbol64("unmute");  // the page's loudspeakers

constexpr std::uint64_t kDownTile = evr::Symbol64("evr_volume_down_tile"), kDownIcon = evr::Symbol64("evr_volume_down_icon"),
                        kDownLabel = evr::Symbol64("evr_volume_down_label"), kDownStep = evr::Symbol64("evr_volume_down_step"),
                        kUpTile = evr::Symbol64("evr_volume_up_tile"), kUpIcon = evr::Symbol64("evr_volume_up_icon"),
                        kUpLabel = evr::Symbol64("evr_volume_up_label"), kUpStep = evr::Symbol64("evr_volume_up_step"),
                        kHeading = evr::Symbol64("evr_volume_heading"), kLevel = evr::Symbol64("evr_volume_level"),
                        kTrack = evr::Symbol64("evr_volume_track"), kTick = evr::Symbol64("evr_volume_tick");

ui::Rect Lower(ui::Rect r) {
  r.y0 += kLower;
  r.y1 += kLower;
  return r;
}

template <class T>
T At(const unsigned char* at) {
  T v;
  std::memcpy(&v, at, sizeof(v));
  return v;
}

}  // namespace

Names::Names() {
  for (unsigned i = 0; i < kPlaces; ++i) {
    open[i] = {Name("evr_volume_open_%u_tile", i), Name("evr_volume_open_%u_icon", i), Name("evr_volume_open_%u_label", i)};
    openBox[i] = Name("evr_volume_open_%u_box", i);
    for (unsigned k = 0; k < 6; ++k) stock[i * 6 + k] = Name(kStock[k], i);
  }
  for (unsigned i = 0; i < kBars; ++i) bars[i] = Name("evr_volume_bar_%u", i);
  downBox = evr::Symbol64("evr_volume_down_box");
  upBox = evr::Symbol64("evr_volume_up_box");
  levels = {kDownTile, kDownIcon, kDownLabel, kDownStep, kUpTile, kUpIcon, kUpLabel, kUpStep, kHeading, kLevel, kTrack, kTick};
  level = kLevel;
}

const Names& Names::Get() {
  static const Names names;
  return names;
}

bool EditPage(ui::Canvas* page, std::string* why) {
  const auto fail = [why](std::string what) {
    if (why != nullptr) *why = std::move(what);
    return false;
  };
  const Names& names = Names::Get();
  ui::Canvas c = *page;
  if (c.authored_width() != 1024 || c.authored_height() != 768) return fail("another size");
  if (c.Find(names.level) >= 0) return fail("it has a volume already");

  // Its own elements, to be copied.
  std::array<std::int64_t, kPlaces * 6> own;
  for (std::size_t i = 0; i < own.size(); ++i) {
    own[i] = c.Find(names.stock[i]);
    const std::uint32_t type = i % 6 < 4 ? ui::kSprite : ui::kText;
    if (own[i] < 0 || c.elements[static_cast<std::size_t>(own[i])].type() != type) return fail("a tile is missing");
    if (i % 6 == 1 && c.elements[static_cast<std::size_t>(own[i])].parent() != own[i - 1]) return fail("a picture is not in its tile");
  }
  const std::int64_t title = c.Find(evr::Symbol64("title"));
  if (title < 0 || c.elements[static_cast<std::size_t>(title)].type() != ui::kText) return fail("it has no title");
  ui::Rect pictures[2];
  for (int i = 0; i < 2; ++i) {
    const std::uint64_t want = i == 0 ? kSmall : kBig;
    const auto at = std::find_if(c.rects.begin(), c.rects.end(), [&](const ui::NamedRect& r) { return r.symbol == want; });
    if (at == c.rects.end()) return fail("a loudspeaker is missing");
    std::memcpy(&pictures[i], at->rect.data(), sizeof(ui::Rect));
  }
  const std::vector<ui::Element> stock = c.elements;

  const auto add = [&](ui::Element e, std::uint64_t name, const ui::Rect& place, std::int32_t parent) {
    const auto at = static_cast<std::int32_t>(c.elements.size());
    e.set_name(name);
    ui::detail::Put<std::uint32_t>(e.raw.data() + 16, 1);  // hidden
    e.set_layout({0, 0, 0, 0}, place);
    e.set_parent(parent);
    e.set_index(at);
    c.elements.push_back(e);
    return at;
  };
  const auto like = [&](unsigned place, unsigned kind) -> const ui::Element& { return stock[static_cast<std::size_t>(own[place * 6 + kind])]; };
  const auto tile = [&](unsigned place, const ui::Rect& at, std::uint64_t back, std::uint64_t icon, const ui::Rect& picture) {
    const std::int32_t in = add(like(place, 0), back, at, -1);
    ui::Element e = like(place, 1);
    e.set_uv(picture);
    add(e, icon, like(place, 1).offsets(), in);
  };
  const auto text = [&](ui::Element e, std::uint64_t name, const char* says, const ui::Rect& at) {
    e.set_text_slot(static_cast<std::uint32_t>(c.AddTextSlot(says, 16)));
    e.set_text_capacity(16);
    add(e, name, at, -1);
  };

  for (unsigned i = 0; i < kPlaces; ++i) {
    tile(i, like(i, 0).offsets(), names.open[i].tile, names.open[i].icon, pictures[1]);
    text(like(i, 4), names.open[i].label, "VOLUME", like(i, 4).offsets());
  }
  tile(kDownPlace, Lower(like(kDownPlace, 0).offsets()), kDownTile, kDownIcon, pictures[0]);
  text(like(kDownPlace, 4), kDownLabel, "QUIETER", Lower(like(kDownPlace, 4).offsets()));
  text(like(kDownPlace, 5), kDownStep, "-10%", Lower(like(kDownPlace, 5).offsets()));
  tile(kUpPlace, Lower(like(kUpPlace, 0).offsets()), kUpTile, kUpIcon, pictures[1]);
  text(like(kUpPlace, 4), kUpLabel, "LOUDER", Lower(like(kUpPlace, 4).offsets()));
  text(like(kUpPlace, 5), kUpStep, "+10%", Lower(like(kUpPlace, 5).offsets()));

  ui::Element heading = like(1, 4), level = stock[static_cast<std::size_t>(title)];
  heading.set_alignment(0.5f, 0.5f);
  level.set_alignment(0.5f, 0.5f);
  level.set_font_size(96);
  text(heading, kHeading, "VOLUME", {319, 273, 703, 316});
  text(level, kLevel, "100%", {319, 322, 703, 426});

  const auto bar = [&](std::uint64_t name, const ui::Rect& at, const std::array<float, 4>& colour) {
    ui::ElementSpec s;  // a plain box
    s.colour = colour;
    add(ui::MakeElement(s), name, at, -1);
  };
  constexpr float kLeft = 335, kTop = 444, kRight = 687, kBottom = 466, kPitch = (kRight - kLeft) / kBars;
  const std::array<float, 4> green = like(0, 0).colour(), white = like(0, 4).colour();
  bar(kTrack, {kLeft - 4, kTop - 4, kRight + 4, kBottom + 4}, {0.06f, 0.07f, 0.08f, 1.0f});
  for (unsigned i = 0; i < kBars; ++i) {
    const float x = kLeft + kPitch * static_cast<float>(i);
    bar(names.bars[i], {x, kTop, x + kPitch - 3, kBottom}, i < kBars / 2 ? std::array<float, 4>{green[0], green[1], green[2], 1.0f} : std::array<float, 4>{0.93f, 0.62f, 0.20f, 1.0f});
  }
  const float middle = kLeft + kPitch * kBars / 2 - 1.5f;  // 100%
  bar(kTick, {middle - 1, kTop - 10, middle + 1, kBottom + 10}, {white[0], white[1], white[2], 1.0f});

  if (!ui::RefreshLayout(&c)) return fail("a part comes before the one it is in");
  std::copy(stock.begin(), stock.end(), c.elements.begin());  // the page's own stay as they are, byte for byte
  const auto header = c.header;
  ui::RefreshHeaderCounts(&c);
  for (std::size_t at : {8, 40, 44, 48})
    ui::detail::Put(c.header.data() + at, std::max(ui::detail::Get<std::uint32_t>(header.data() + at), ui::detail::Get<std::uint32_t>(c.header.data() + at)));
  const std::vector<std::string> problems = ui::Problems(c);
  if (!problems.empty()) return fail(problems.front());
  *page = std::move(c);
  return true;
}

bool EditTable(std::vector<unsigned char>* table) {
  std::vector<unsigned char>& t = *table;
  if (t.size() < kTableHead || (t.size() - kTableHead) % kRow != 0) return false;
  const std::size_t rows = (t.size() - kTableHead) / kRow;
  if (At<std::uint64_t>(&t[48]) != rows || At<std::uint64_t>(&t[40]) != rows || At<std::uint64_t>(&t[8]) != rows * kRow) return false;
  const Names& names = Names::Get();
  std::size_t own[kPlaces] = {};
  for (std::size_t at = kTableHead; at < t.size(); at += kRow) {
    const std::uint64_t name = At<std::uint64_t>(&t[at + kRowName]), place = name - kBox;
    if (name == names.downBox) return false;
    if (place < kPlaces && At<std::uint64_t>(&t[at + kRowActor]) == kPageActor) own[place] = at;
  }
  for (std::size_t at : own)
    if (at == 0) return false;
  // The tile in the page's 1024 x 768 is 0.3 m wide. The rows the game has: 0.0546 to 0.2454 across, -0.082 and -0.156.
  // Its box for place 7, which it never uses, lies across two other tiles: that is why ours have places of their own.
  const auto add = [&](std::uint64_t name, unsigned like, unsigned place, float down) {
    std::vector<unsigned char> row(t.begin() + static_cast<std::ptrdiff_t>(own[like]), t.begin() + static_cast<std::ptrdiff_t>(own[like] + kRow));
    constexpr float kMetre = 0.3f / 1024;
    const float at[2] = {(186.0f + 217.3f * static_cast<float>(place % 4)) * kMetre, -((place < 4 ? 276.0f : 528.0f) + down) * kMetre};
    const float half[2] = {83.0f * kMetre, 80.0f * kMetre};
    std::memcpy(&row[kRowName], &name, sizeof(name));
    std::memcpy(&row[kRowPlace], at, sizeof(at));
    std::memcpy(&row[kRowSize], half, sizeof(half));
    t.insert(t.end(), row.begin(), row.end());
  };
  t.reserve(t.size() + (kPlaces + 2) * kRow);
  for (unsigned i = 0; i < kPlaces; ++i) add(names.openBox[i], i, i, 0);
  add(names.downBox, kDownPlace, kDownPlace, kLower);
  add(names.upBox, kUpPlace, kUpPlace, kLower);
  const std::uint64_t now = (t.size() - kTableHead) / kRow, bytes = now * kRow;
  std::memcpy(&t[8], &bytes, 8);
  std::memcpy(&t[40], &now, 8);
  std::memcpy(&t[48], &now, 8);
  return true;
}

}  // namespace evr_volume
