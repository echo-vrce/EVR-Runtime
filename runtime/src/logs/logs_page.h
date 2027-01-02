// logs/logs_page.h: how the SEND LOGS popup looks and what it says. It is a page of its own over the whole pop-up that shows a
// friend's profile (friends/friends_canvas.h), inside the game's own frame and with its colours, banner and button shapes. It
// stands below the canvas until SEND LOGS moves it in (logs.cpp).
//
// The pop-up's own buttons stay under the page and still take clicks. So ours stand clear of them, and CLOSE is drawn exactly
// over the stock middle button, which closes the pop-up by the game's own script.
//
// Pure logic, header only: PC and Quest.
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "friends/friends_canvas.h"

namespace evr_logs {

namespace page {

namespace fc = nevr_friends_canvas;
using Colour = fc::Colour;

inline constexpr float kWidth = 2546, kHeight = 1704, kHidden = 4000;
inline constexpr Colour kPicked{0.015f, 0.10f, 0.34f, 1.0f};  // a dark blue: it stands out from the slate without being bright
inline constexpr Colour kSoft{0.78f, 0.80f, 0.82f, 1.0f};

inline constexpr float kLeft = 150, kRight = 2396;
inline constexpr float kTileTop = 480, kTileHeight = 190, kTileWidth = 716, kTilePitch = 765;
inline constexpr float kConsoleTop = 750, kConsoleHeight = 230;
inline constexpr float kBarTop = kConsoleTop + kConsoleHeight - 12, kBarWidth = 360;
inline constexpr float kSendLeft = 780, kSendTop = 1120, kSendBottom = 1400;
inline constexpr float kFrameLine = 16;  // the white line of the pop-up's frame, over which its title bar reaches
inline constexpr std::uint32_t kStatusBytes = 65, kDetailBytes = 105, kButtonBytes = 25;

inline float TileLeft(int day) { return kLeft + kTilePitch * static_cast<float>(day - 1); }

}  // namespace page

struct StockPart {
  nevr_ui_canvas::Rect rect;  // resolved (RefreshLayout)
  nevr_friends_canvas::Colour colour;
};

/// Adds the page after everything else on the pop-up's canvas, so that it is drawn over it. `body`, `bar` and `middle` are the
/// pop-up's own background, title bar and middle button: the page has the same in the same places.
inline void AddPage(nevr_friends_canvas::detail::Builder* b, const nevr_ui_canvas::Behaviour& states,
                    const nevr_ui_canvas::Behaviour& pointer, const StockPart& body, const StockPart& bar, const StockPart& middle) {
  using namespace page;
  constexpr std::array<float, 2> kMid{0.5f, 0.5f}, kStart{0.0f, 0.5f};
  const auto wide = [](const nevr_ui_canvas::Rect& r) { return r.x1 - r.x0; };
  const auto high = [](const nevr_ui_canvas::Rect& r) { return r.y1 - r.y0; };
  const std::int32_t p = b->Group("logs_page", -1, {0, kHidden, kWidth, kHidden + kHeight}, fc::kClear);
  b->Group("logs_body", p, body.rect, body.colour);
  const std::int32_t title = b->Group("logs_bar_bg", p, bar.rect, bar.colour);
  b->Text("logs_title", title, {0, 0, wide(bar.rect), high(bar.rect)}, fc::kWhite, "SEND LOGS", 17, 72, kMid);
  b->Text("logs_why", p, {kLeft, 200, kRight, 300}, fc::kWhite, "Game broken? Send us your logs, we can see what went wrong.", 65, 56, kStart);
  b->Group("logs_rule", p, {kLeft, 330, kRight, 336}, kPicked);
  b->Text("logs_ask", p, {kLeft, 366, kRight, 456}, fc::kWhite, "HOW FAR BACK?", 25, 50, kStart);
  // A button of the game's look: `fill` under it, then a clear group with highlight, outline and label.
  const auto button = [&](const std::string& name, const nevr_ui_canvas::Rect& r, const std::string& text, std::uint32_t bytes, std::uint32_t size) {
    const std::int32_t g = b->Group(name.c_str(), p, r, fc::kButtonClear, kMid, true);
    b->Sprite((name + "_hl").c_str(), g, {0, 0, wide(r), high(r)}, fc::kButtonHighlight, fc::kHighlight);
    b->Sprite((name + "_line").c_str(), g, {0, 0, wide(r), high(r)}, fc::kButtonOutline, fc::kWhite);
    b->Text((name + "_txt").c_str(), g, {0, 0, wide(r), high(r)}, fc::kWhite, text, bytes, size, kMid);
    b->ButtonBehaviours(g, states, pointer);
  };
  const auto tile = [](int day) {
    return nevr_ui_canvas::Rect{TileLeft(day), kTileTop, TileLeft(day) + kTileWidth, kTileTop + kTileHeight};
  };
  for (int day = 1; day <= 3; ++day) b->Sprite(("logs_tile" + std::to_string(day)).c_str(), p, tile(day), fc::kButtonFill, fc::kButtonSlate);
  b->Sprite("logs_pick", p, tile(1), fc::kButtonFill, kPicked);  // over the picked one's slate, under its text
  for (int day = 1; day <= 3; ++day)
    button("logs_day" + std::to_string(day), tile(day), std::to_string(day) + (day == 1 ? " DAY" : " DAYS"), 9, 84);
  // What happens now.
  const std::int32_t c = b->Group("logs_console", p, {kLeft, kConsoleTop, kRight, kConsoleTop + kConsoleHeight}, fc::kBanner);
  b->Group("logs_console_edge", c, {0, 0, 12, kConsoleHeight}, kPicked);
  b->Text("logs_status", c, {50, 14, kRight - kLeft - 30, 114}, fc::kWhite, "READY", kStatusBytes, 60, kStart);
  b->Text("logs_detail", c, {50, 114, kRight - kLeft - 30, 204}, fc::kWhite, "", kDetailBytes, 42, kStart);
  b->Group("logs_bar", p, {kLeft, kHidden, kLeft + kBarWidth, kHidden + 12}, kPicked);
  b->Text("logs_who1", p, {kLeft, 1140, 760, 1215}, kSoft, "Sent with your", 33, 44, kStart);
  b->Text("logs_who2", p, {kLeft, 1215, 760, 1290}, kSoft, "Discord name and ID.", 33, 44, kStart);
  b->Text("logs_who3", p, {kLeft, 1290, 760, 1365}, kSoft, "No passwords.", 33, 44, kStart);
  const nevr_ui_canvas::Rect send{kSendLeft, kSendTop, kRight, kSendBottom};
  b->Sprite("logs_send_fill", p, send, fc::kButtonFill, kPicked);
  button("logs_send", send, "UPLOAD", kButtonBytes, 140);
  // CLOSE, exactly over the pop-up's middle button, which takes the click.
  const std::int32_t close = b->Group("logs_close", p, middle.rect, body.colour);
  const nevr_ui_canvas::Rect whole{0, 0, wide(middle.rect), high(middle.rect)};
  b->Sprite("logs_close_fill", close, whole, fc::kButtonFill, fc::kButtonSlate);
  b->Sprite("logs_close_line", close, whole, fc::kButtonOutline, fc::kWhite);
  b->Text("logs_close_txt", close, whole, fc::kWhite, "CLOSE", 9, 60, kMid);
}

/// A profile's own buttons that nothing of ours stands for: under our page they would still show their hints. They stand below
/// the canvas while it is open. The place (what PostUiMove takes) is written as the canvas is built, before anything can open.
struct Under {
  std::uint64_t item = 0;
  float x = 0, y = 0;
};
inline std::array<Under, 4>& UnderButtons() {
  static std::array<Under, 4> u{};
  return u;
}

/// The whole page, on the canvas BuildFriendProfile made.
inline bool AddToPopup(nevr_ui_canvas::Canvas* c, std::string* why) {
  namespace fc = nevr_friends_canvas;
  const auto* states = fc::detail::FindBehaviour(*c, fc::kButtonStates);
  const auto* pointer = fc::detail::FindBehaviour(*c, fc::kPointerInteract);
  const auto parent_of = [&](const char* name) -> std::int32_t {
    const std::int64_t at = c->Find(evr::Symbol64(name));
    return at < 0 ? -1 : c->elements[static_cast<std::size_t>(at)].parent();
  };
  const auto part = [&](std::int32_t at) {
    const auto& e = c->elements[static_cast<std::size_t>(at)];
    return StockPart{nevr_ui_canvas::detail::Get<nevr_ui_canvas::Rect>(e.raw.data() + 20), e.colour()};
  };
  const std::int32_t bar = parent_of("headertext"), button = parent_of("middletext");
  const auto find = [&](const char* name) { return static_cast<std::int32_t>(c->Find(evr::Symbol64(name))); };
  const std::array<std::int32_t, 4> under{find("LeftButton"), parent_of("righttext"), find("tab_arena"), find("tab_combat")};
  for (const std::int32_t u : under)
    if (u < 0) return fc::detail::Fail(why, "a button of the profile is missing");
  if (states == nullptr || pointer == nullptr || bar < 0 || button < 0 || c->elements.front().type() != nevr_ui_canvas::kGroup)
    return fc::detail::Fail(why, "the pop-up has no title bar or middle button");
  for (std::size_t i = 0; i < under.size(); ++i) {
    const auto& e = c->elements[static_cast<std::size_t>(under[i])];
    UnderButtons()[i] = {e.name(), nevr_ui_canvas::detail::Get<float>(e.raw.data() + 76), nevr_ui_canvas::detail::Get<float>(e.raw.data() + 80)};
  }
  {  // the title bar covers the white line of the frame on both sides: it ends inside it, here and on a profile
    auto& e = c->elements[static_cast<std::size_t>(bar)];
    nevr_ui_canvas::Rect o = e.offsets();
    o.x0 += page::kFrameLine;
    o.x1 -= page::kFrameLine;
    e.set_layout(e.anchors(), o);
    if (!nevr_ui_canvas::RefreshLayout(c)) return fc::detail::Fail(why, "an element names a parent after it");
  }
  const nevr_ui_canvas::Behaviour s = *states, p = *pointer;  // the table they are in grows
  fc::detail::Builder b{c, {}};
  AddPage(&b, s, p, part(0), part(bar), part(button));
  if (!b.error.empty()) return fc::detail::Fail(why, b.error);
  if (!nevr_ui_canvas::RefreshLayout(c)) return fc::detail::Fail(why, "an element names a parent after it");
  nevr_ui_canvas::RefreshHeaderCounts(c);
  const std::vector<std::string> problems = nevr_ui_canvas::Problems(*c);
  return problems.empty() ? true : fc::detail::Fail(why, problems.front());
}

// ---- what it says ----

enum class Step { kReady, kReading, kSending, kSent, kNoLogs, kNotSignedIn, kWait, kBusy, kFull, kRefused, kNoAnswer };

struct Texts {
  std::string status, detail, button;
  bool again = false;  // the button sends
};

inline std::string Minutes(std::uint64_t seconds) {
  const std::uint64_t m = (seconds + 59) / 60;
  if (m <= 1) return "1 MINUTE";
  return m < 120 ? std::to_string(m) + " MINUTES" : std::to_string((m + 59) / 60) + " HOURS";
}

/// `size`: bytes being sent; `wait`: seconds until the player may send again; `found`: the main error the server saw.
inline Texts Say(Step step, int days, std::uint64_t size, std::uint64_t wait, const std::string& found) {
  char mb[24];
  std::snprintf(mb, sizeof mb, "%.1f MB", static_cast<double>(size) / 1048576.0);
  const std::string last = days == 1 ? "the last day" : "the last " + std::to_string(days) + " days";
  switch (step) {
    case Step::kReady: return {"READY", "Sends the logs of " + last + ".", "UPLOAD", true};
    case Step::kReading: return {"READING LOGS...", "", "PLEASE WAIT", false};
    case Step::kSending: return {std::string("SENDING ") + mb + "...", "You can close this and play.", "PLEASE WAIT", false};
    case Step::kSent: return {"SENT. THANK YOU!", "Found: " + (found.empty() ? "nothing yet" : found), "DONE", false};
    case Step::kNoLogs: return {"NO LOGS FOUND", "There is nothing from " + last + ".", "TRY AGAIN", true};
    case Step::kNotSignedIn: return {"NOT LOGGED IN", "Link your Discord first, then try again.", "TRY AGAIN", true};
    case Step::kWait: return {"ALREADY SENT", "You can send again in " + Minutes(wait) + ".", "WAIT", false};
    case Step::kBusy: return {"SERVER IS BUSY", "Try again in a minute.", "TRY AGAIN", true};
    case Step::kFull: return {"SERVER IS FULL", "Please tell us on Discord.", "TRY AGAIN", true};
    case Step::kRefused: return {"NOT ACCEPTED", "Please tell us on Discord.", "TRY AGAIN", true};
    case Step::kNoAnswer: return {"NO CONNECTION", "The log server does not answer.", "TRY AGAIN", true};
  }
  return {};
}

}  // namespace evr_logs
