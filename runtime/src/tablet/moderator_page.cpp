#include "tablet/moderator_page.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <utility>

namespace evr_moderator {
namespace {

namespace ui = nevr_ui_canvas;
using ui::Rect;
using Colour = std::array<float, 4>;

constexpr std::uint64_t kTexture = 0x79563b60c7895d4eULL;  // the tablet's pictures
constexpr float kTextureWide = 2048, kTextureHigh = 3424;

constexpr Colour kWhite{1, 1, 1, 1}, kBlack{0, 0, 0, 1}, kText{0.86f, 0.86f, 0.86f, 1}, kSoft{0.62f, 0.66f, 0.70f, 1}, kCard{0.16f, 0.19f, 0.23f, 1},
    kTeal{0.18f, 0.63f, 0.68f, 1}, kTealDark{0.10f, 0.34f, 0.37f, 1}, kBlue{0.20f, 0.52f, 0.95f, 1}, kOrange{1, 0.60f, 0.01f, 1}, kGrey{0.45f, 0.48f, 0.52f, 1},
    kRed{0.86f, 0.18f, 0.14f, 1}, kDim{0, 0, 0, 0.6f}, kGround{0.043f, 0.043f, 0.047f, 1}, kGlow{0.97f, 0.60f, 0.13f, 1}, kGlowFrame{0.98f, 0.87f, 0.46f, 1};

// Pictures
constexpr Rect kPanel{30, 1586, 498, 1929}, kRound{1428, 301, 1515, 384}, kCross{1538, 328, 1576, 366}, kCheck{1605, 330, 1646, 361}, kLight{1802, 2335, 2022, 2555},
    kFrame{1060, 1835, 1260, 2035}, kBack{1316, 322, 1350, 357}, kKicked{260, 0, 476, 216}, kMicOff{703, 11, 919, 227}, kBan{1060, 1622, 1255, 1817}, kPerson{771, 247, 987, 463};
constexpr std::array<Rect, 3> kPictures{kKicked, kMicOff, kBan};  // CHANGE NAME has none: it says ABC

struct Layout {
  std::vector<Part> parts;
  std::vector<Box> boxes;

  struct Choice {
    int back, label;
  };
  struct Push {  // a round button of a popup, with all its parts
    int first, last;
  };
  int tabOff[3], tabOn[3];  // rim, inside, text
  int ground, title[2], titleBar, back;
  struct Card {
    int back, blue, orange, none, name, line, warn, muted, gone;
  } cards[kCards];
  int streamerOff, streamerOn, streamerText, leftOff, leftOn, leftText, previous[2], next[2], pages, hint, status, sideStatus;
  int factName[kFacts], factText[kFacts], noteTitle, note[2];
  struct Deed {
    int back, strip, icon, label, line, dim;
  } deeds[kActions + 1];
  int recordsTitle;
  struct Record {
    int back, warn, plain, what, reason;
  } records[kRecords];
  Choice choices[kChoices];
  int panel, who, ask, detail, foot, pictures[kActions];
  Push no, yes, sure, ok;

  int Add(Part p) {
    char name[24];
    std::snprintf(name, sizeof(name), "evr_mod_%u", static_cast<unsigned>(parts.size()));
    p.name = evr::Symbol64(std::string_view(name));
    parts.push_back(std::move(p));
    return static_cast<int>(parts.size()) - 1;
  }
  int Plate(Rect at, Colour c) {
    Part p;
    p.at = at, p.colour = c;
    return Add(p);
  }
  int Picture(Rect at, Rect from, Colour c) {
    Part p;
    p.type = ui::kSprite, p.at = at, p.colour = c, p.picture = from;
    return Add(p);
  }
  int Text(Rect at, std::uint32_t size, Colour c, unsigned most, float across = 0, const char* says = "") {
    Part p;
    p.type = ui::kText, p.at = at, p.colour = c, p.size = size, p.capacity = most + 1, p.across = across, p.text = says;
    return Add(p);
  }
  void Touch(Rect at, Button what, unsigned index = 0, bool popup = false) {
    char name[24];
    std::snprintf(name, sizeof(name), "evr_mod_box_%u", static_cast<unsigned>(boxes.size()));
    boxes.push_back({evr::Symbol64(std::string_view(name)), what, index, popup, at});
  }
  Push Round(float x, float y, Colour button, Rect glyph, const char* label, Colour glow, Colour frame) {
    const Rect all{x, y, x + 160, y + 160};
    Push p{};
    p.first = Picture(all, kLight, glow);
    Picture(all, kFrame, frame);
    Picture({x + 26, y + 29, x + 134, y + 136}, kRound, button);
    const float w = glyph.x1 - glyph.x0, h = glyph.y1 - glyph.y0;
    Picture({x + 80 - w / 2, y + 79 - h / 2, x + 80 + w / 2, y + 79 + h / 2}, glyph, kWhite);
    p.last = Text({x, y + 164, x + 160, y + 200}, 30, kText, 7, 0.5f, label);
    return p;
  }

  Layout() {
    // The tab, right of the game's four.
    const auto tab = [&](Colour rim, Colour in, Colour text, int* to) {
      to[0] = Plate({900, 662, 989, 751}, rim);
      to[1] = Plate({908, 670, 981, 743}, in);
      to[2] = Text({900, 662, 989, 751}, 32, text, 7, 0.5f, "MOD");
    };
    tab({0.62f, 0.62f, 0.62f, 1}, {0.38f, 0.38f, 0.38f, 1}, kWhite, tabOff);
    tab(kWhite, {0.30f, 0.55f, 0.59f, 1}, kWhite, tabOn);
    Touch({900, 662, 989, 751}, Button::kTab);

    // Between the tablet's two white lines, below all of ours: the game's lists, a friend's page and the party's stay on
    // the tablet when MOD is pressed, and would be seen between the cards.
    ground = Plate({14, 112, 1010, 641}, kGround);
    titleBar = Plate({54, 22, 878, 90}, kWhite);
    title[0] = Text({76, 22, 870, 90}, 44, kBlack, 31);
    title[1] = Text({144, 22, 870, 90}, 44, kBlack, 31);
    back = Picture({54, 22, 122, 90}, kBack, kWhite);
    Touch({40, 14, 136, 98}, Button::kBack);

    for (unsigned i = 0; i < kCards; ++i) {
      const float x = 28 + 477.0f * static_cast<float>(i % 2), y = 108 + 110.0f * static_cast<float>(i / 2);
      const Rect all{x, y, x + 465, y + 100}, strip{x, y, x + 10, y + 100}, low{x + 28, y + 55, x + 400, y + 92};
      Card& c = cards[i];
      c.back = Plate(all, kCard);
      c.blue = Plate(strip, kBlue);
      c.orange = Plate(strip, kOrange);
      c.none = Plate(strip, kGrey);
      c.name = Text({x + 28, y + 8, x + 400, y + 56}, 34, kText, 20);
      c.line = Text(low, 24, kSoft, 32);
      c.warn = Text(low, 24, kOrange, 32);
      c.muted = Picture({x + 397, y + 20, x + 457, y + 80}, kMicOff, kOrange);
      c.gone = Plate(all, kDim);
      Touch(all, Button::kCard, i);
    }
    const Rect toggle{28, 556, 255, 632}, gone{267, 556, 493, 632}, before{505, 556, 605, 632}, after{870, 556, 970, 632};
    streamerOff = Plate(toggle, kCard);
    streamerOn = Plate(toggle, kTealDark);
    streamerText = Text(toggle, 24, kText, 23, 0.5f);
    Touch(toggle, Button::kStreamer);
    leftOff = Plate(gone, kCard);
    leftOn = Plate(gone, kTealDark);
    leftText = Text(gone, 24, kText, 23, 0.5f);
    Touch(gone, Button::kLeft);
    previous[0] = Plate(before, kCard);
    previous[1] = Text(before, 44, kText, 7, 0.5f, "<");
    Touch(before, Button::kPrevious);
    next[0] = Plate(after, kCard);
    next[1] = Text(after, 44, kText, 7, 0.5f, ">");
    Touch(after, Button::kNext);
    pages = Text({605, 556, 870, 632}, 32, kText, 15, 0.5f);
    hint = Text({28, 632, 880, 660}, 20, kSoft, 47);
    status = Text({28, 300, 970, 360}, 36, kSoft, 31, 0.5f);
    sideStatus = Text({505, 330, 970, 390}, 26, kSoft, 31, 0.5f);

    for (unsigned i = 0; i < kFacts; ++i) {
      const float y = 108 + 46.0f * static_cast<float>(i);
      factName[i] = Text({34, y, 232, y + 44}, 22, kSoft, 15);
      factText[i] = Text({226, y, 500, y + 44}, 28, kText, 23);
    }
    noteTitle = Text({34, 450, 493, 482}, 22, kSoft, 15);
    note[0] = Text({34, 484, 493, 522}, 26, kOrange, 31);
    note[1] = Text({34, 522, 493, 560}, 26, kOrange, 31);

    for (unsigned i = 0; i < kActions + 1; ++i) {
      const float y = 108 + 106.0f * static_cast<float>(i);
      const Rect all{505, y, 970, y + 97};
      const bool info = i == kActions;
      Deed& d = deeds[i];
      d.back = Plate(all, kCard);
      d.strip = Plate({505, y, 515, y + 97}, info ? kTeal : i == 2 ? kRed : kOrange);
      const Rect icon{534, y + 8, 615, y + 89};
      d.icon = info || i < kPictures.size() ? Picture(icon, info ? kPerson : kPictures[i], kWhite) : Text(icon, 38, kWhite, 7, 0.5f, "ABC");
      d.label = Text({640, y + 8, 965, y + 56}, 36, kText, 15);
      d.line = Text({640, y + 55, 965, y + 89}, 20, kSoft, 31);
      d.dim = Plate(all, kDim);
      Touch(all, info ? Button::kInfo : Button::kAction, info ? 0 : i);
    }

    recordsTitle = Text({505, 104, 970, 136}, 22, kSoft, 31, 0, "KICKS AND SUSPENSIONS");
    for (unsigned i = 0; i < kRecords; ++i) {
      const float y = 142 + 98.0f * static_cast<float>(i);
      Record& r = records[i];
      r.back = Plate({505, y, 970, y + 90}, kCard);
      r.warn = Plate({505, y, 515, y + 90}, kRed);
      r.plain = Plate({505, y, 515, y + 90}, kGrey);
      r.what = Text({530, y + 8, 965, y + 46}, 26, kText, 31);
      r.reason = Text({530, y + 46, 965, y + 82}, 20, kSoft, 40);
    }

    for (unsigned i = 0; i < kChoices; ++i) {
      const float x = 28 + 477.0f * static_cast<float>(i % 2), y = 108 + 106.0f * static_cast<float>(i / 2);
      const Rect all{x, y, x + 465, y + 96};
      choices[i] = {Plate(all, kCard), Text(all, 34, kText, 20, 0.5f)};
      Touch(all, Button::kChoice, i);
    }

    // The questions, as the party's.
    panel = Picture({117, 99, 906, 647}, kPanel, {0.58f, 0.58f, 0.58f, 1});
    who = Text({130, 124, 893, 196}, 54, kText, 24, 0.5f);
    ask = Text({130, 196, 893, 246}, 36, kText, 39, 0.5f);
    detail = Text({130, 246, 893, 284}, 26, kOrange, 55, 0.5f);
    foot = Text({146, 598, 430, 634}, 22, kSoft, 24);
    for (unsigned i = 0; i < kActions; ++i) pictures[i] = i < kPictures.size() ? Picture({447, 300, 577, 430}, kPictures[i], kWhite) : Text({412, 300, 612, 430}, 80, kWhite, 7, 0.5f, "ABC");
    no = Round(144, 292, kOrange, kCross, "NO", kGlow, kGlowFrame);
    yes = Round(708, 292, kTeal, kCheck, "YES", kGlow, kGlowFrame);
    sure = Round(432, 440, kRed, kCheck, "YES", {0.90f, 0.20f, 0.15f, 1}, {1, 0.45f, 0.38f, 1});
    ok = Round(708, 292, kTeal, kCheck, "OK", kGlow, kGlowFrame);
    Touch({144, 292, 304, 452}, Button::kNo);
    Touch({708, 292, 868, 452}, Button::kYes);
    Touch({432, 440, 592, 600}, Button::kYes, 0, true);
  }
};
const Layout& Get() {
  static const Layout layout;
  return layout;
}

template <class T>
T At(const unsigned char* at) {
  T v;
  std::memcpy(&v, at, sizeof(v));
  return v;
}

/// A line of at most `most` letters, broken at a space, and the rest.
std::array<std::string, 2> Break(const std::string& text, std::size_t most) {
  if (text.size() <= most) return {text, ""};
  std::size_t at = text.rfind(' ', most);
  if (at == std::string::npos || at == 0) return {text.substr(0, most), Plain(text.substr(most), most)};
  return {text.substr(0, at), Plain(text.substr(at + 1), most)};
}

}  // namespace

const std::vector<Part>& Parts() { return Get().parts; }
const std::vector<Box>& Boxes() { return Get().boxes; }

Drawn Draw(const View& v) {
  const Layout& l = Get();
  Drawn d;
  d.on.assign(l.parts.size(), 0);
  d.text.resize(l.parts.size());
  d.live.assign(l.boxes.size(), 0);
  for (std::size_t i = 0; i < l.parts.size(); ++i) d.text[i] = l.parts[i].text;

  const auto show = [&](int part, bool on = true) { d.on[static_cast<std::size_t>(part)] = on ? 1 : 0; };
  const auto say = [&](int part, const std::string& text) {
    const std::size_t at = static_cast<std::size_t>(part);
    d.text[at] = Plain(text, l.parts[at].capacity - 1);
    d.on[at] = text.empty() ? 0 : 1;
  };
  const auto push = [&](const Layout::Push& p) {
    for (int i = p.first; i <= p.last; ++i) show(i);
  };
  const auto live = [&](Button what, unsigned index = 0, bool popup = false) {
    for (std::size_t i = 0; i < l.boxes.size(); ++i)
      if (l.boxes[i].what == what && l.boxes[i].index == index && l.boxes[i].popup == popup) d.live[i] = 1;
  };

  if (v.tab) {
    for (int part : v.lit ? l.tabOn : l.tabOff) show(part);
    if (!IsQuestion(v.screen)) live(Button::kTab);
  }
  if (v.screen == Screen::kClosed) return d;
  show(l.ground);

  if (IsQuestion(v.screen)) {
    show(l.panel);
    say(l.who, v.who);
    say(l.ask, v.ask);
    say(l.detail, v.detail);
    say(l.foot, v.foot);
    show(l.pictures[static_cast<unsigned>(v.action == Action::kUnmute ? Action::kMute : v.action)]);
    if (v.no) push(l.no), live(Button::kNo);
    if (v.yes) push(v.screen == Screen::kSure ? l.sure : v.screen == Screen::kDone ? l.ok : l.yes), live(Button::kYes, 0, v.screen == Screen::kSure);
    return d;
  }

  const bool back = v.screen != Screen::kList;
  show(l.titleBar);
  say(l.title[back ? 1 : 0], v.title);
  if (back) show(l.back), live(Button::kBack);
  const auto facts = [&] {
    for (unsigned i = 0; i < kFacts && i < v.facts.size(); ++i) say(l.factName[i], v.facts[i][0]), say(l.factText[i], v.facts[i][1]);
    if (v.note.empty()) return;
    say(l.noteTitle, v.noteTitle);
    const auto lines = Break(v.note, 31);
    say(l.note[0], lines[0]), say(l.note[1], lines[1]);
  };
  switch (v.screen) {
    case Screen::kList:
      for (unsigned i = 0; i < kCards && i < v.cards.size(); ++i) {
        const View::Card& c = v.cards[i];
        const Layout::Card& at = l.cards[i];
        show(at.back);
        show(c.team == 1 ? at.blue : c.team == 2 ? at.orange : at.none);
        say(at.name, c.name);
        say(c.warn ? at.warn : at.line, c.line);
        show(at.muted, c.muted);
        show(at.gone, c.gone);
        if (!c.gone) live(Button::kCard, i);
      }
      show(v.streamer ? l.streamerOn : l.streamerOff);
      say(l.streamerText, v.streamer ? "STREAMER: ON" : "STREAMER: OFF");
      live(Button::kStreamer);
      show(v.left ? l.leftOn : l.leftOff);
      say(l.leftText, v.leftText);
      live(Button::kLeft);
      if (v.previous) show(l.previous[0]), show(l.previous[1]), live(Button::kPrevious);
      if (v.next) show(l.next[0]), show(l.next[1]), live(Button::kNext);
      say(l.pages, v.pages);
      say(l.hint, v.hint);
      say(l.status, v.status);
      break;
    case Screen::kPlayer:
      facts();
      for (unsigned i = 0; i < kActions + 1; ++i) {
        const bool info = i == kActions, can = info ? v.info : i < v.deeds.size() && v.deeds[i].can;
        if (!info && i >= v.deeds.size()) continue;
        const Layout::Deed& at = l.deeds[i];
        show(at.back), show(at.strip), show(at.icon);
        say(at.label, info ? "INFO" : v.deeds[i].label);
        say(at.line, info ? (v.info || !v.streamer ? "LEVEL, GAMES, RECORD" : "OFF IN STREAMER MODE") : v.deeds[i].line);
        show(at.dim, !can);
        if (can) live(info ? Button::kInfo : Button::kAction, info ? 0 : i);
      }
      break;
    case Screen::kInfo:
      facts();
      if (v.facts.empty()) {
        say(l.status, v.status);
        break;
      }
      show(l.recordsTitle);
      say(l.sideStatus, v.status);
      for (unsigned i = 0; i < kRecords && i < v.records.size(); ++i) {
        const Layout::Record& at = l.records[i];
        show(at.back), show(v.records[i].warn ? at.warn : at.plain);
        say(at.what, v.records[i].what), say(at.reason, v.records[i].reason);
      }
      break;
    default:
      for (unsigned i = 0; i < kChoices && i < v.choices.size(); ++i) show(l.choices[i].back), say(l.choices[i].label, v.choices[i]), live(Button::kChoice, i);
      break;
  }
  return d;
}

bool EditRoot(ui::Canvas* page, std::string* why) {
  const auto fail = [why](std::string what) {
    if (why != nullptr) *why = std::move(what);
    return false;
  };
  ui::Canvas c = *page;
  if (c.authored_width() != 1024 || c.authored_height() != 768) return fail("another size");
  for (const char* name : {"entry_playerstat", "list", "ui_ar_tablet_bg_mp", "ui_ar_tablet_label"})
    if (c.Find(evr::Symbol64(std::string_view(name))) < 0) return fail("a part is missing");
  if (c.Find(Parts().front().name) >= 0) return fail("it has the tab already");
  const std::vector<ui::Element> stock = c.elements;
  for (const Part& p : Parts()) {
    ui::ElementSpec s;
    s.name = p.name, s.type = p.type, s.offsets = p.at, s.colour = p.colour;
    if (p.type == ui::kSprite) {
      s.texture = kTexture;
      s.uv = {p.picture.x0 / kTextureWide, p.picture.y0 / kTextureHigh, p.picture.x1 / kTextureWide, p.picture.y1 / kTextureHigh};
    } else if (p.type == ui::kText) {
      const std::int64_t slot = c.AddTextSlot(p.text, p.capacity);
      if (slot < 0) return fail("a text is too long");
      s.text_slot = static_cast<std::uint32_t>(slot);
      s.capacity = p.capacity;
      s.font_size = p.size;
      s.alignment = {p.across, 0.5f};
    }
    const std::int32_t at = ui::Append(&c, s);
    ui::detail::Put<std::uint32_t>(c.elements[static_cast<std::size_t>(at)].raw.data() + 16, 1);  // hidden
  }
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

bool EditButtons(std::vector<unsigned char>* table) {
  constexpr std::size_t kHead = 56, kRow = 296, kName = 0, kActor = 8, kPlace = 128, kSize = 156;
  std::vector<unsigned char>& t = *table;
  if (t.size() < kHead || (t.size() - kHead) % kRow != 0) return false;
  const std::size_t rows = (t.size() - kHead) / kRow;
  if (At<std::uint64_t>(&t[48]) != rows || At<std::uint64_t>(&t[40]) != rows || At<std::uint64_t>(&t[8]) != rows * kRow) return false;
  std::size_t tab = 0;
  unsigned tabs = 0;
  for (std::size_t at = kHead; at < t.size(); at += kRow) {
    const std::uint64_t name = At<std::uint64_t>(&t[at + kName]);
    if (name == Boxes().front().name) return false;
    if (name - kStockTab < kStockTabs && At<std::uint64_t>(&t[at + kActor]) == kRootActor) tabs |= 1u << (name - kStockTab), tab = name == kStockTab ? at : tab;
  }
  if (tabs != (1u << kStockTabs) - 1) return false;
  const std::vector<unsigned char> like(t.begin() + static_cast<std::ptrdiff_t>(tab), t.begin() + static_cast<std::ptrdiff_t>(tab + kRow));
  for (const Box& b : Boxes()) {
    std::vector<unsigned char> row = like;
    constexpr float kMetre = 0.3f / 1024;
    const float at[2] = {(b.at.x0 + b.at.x1) / 2 * kMetre, -(b.at.y0 + b.at.y1) / 2 * kMetre};
    // A little smaller than it looks: a finger between two presses neither.
    const float half[2] = {((b.at.x1 - b.at.x0) / 2 - 8) * kMetre, ((b.at.y1 - b.at.y0) / 2 - 8) * kMetre};
    std::memcpy(&row[kName], &b.name, sizeof(b.name));
    std::memcpy(&row[kPlace], at, sizeof(at));
    std::memcpy(&row[kSize], half, sizeof(half));
    t.insert(t.end(), row.begin(), row.end());
  }
  const std::uint64_t now = (t.size() - kHead) / kRow, bytes = now * kRow;
  std::memcpy(&t[8], &bytes, 8);
  std::memcpy(&t[40], &now, 8);
  std::memcpy(&t[48], &now, 8);
  return true;
}

}  // namespace evr_moderator
