// login/sign_in.h: the big SIGN IN button on the game's login-failed page, for the one failure it helps with: the account
// is not linked and the server gives the player a code ("Your Code is: >>> HSHD <<<").
//
// The button is the main menu's SUPPORT & SOCIAL card (actor 0x12bfda55b0b0af9f), which the FRIENDS panel's level edits
// hide (friends/friends_level.h). These edits run after them, on the same resources in memory:
//   CUICanvasResource    its canvas ui_mnu_discord is built again: the button, "This is your code: HSHD" under it and a
//                        line that says what a click did;
//   CR15UIPage2CR        it moves from the home page to the login-failed page, so the game shows and hides it with that page;
//   CScriptCR            its button script gets the new button and an event of its own, which no game script handles; the
//                        menu's ui_mnu_widget_positioner, which puts it at a fixed place, no longer has it;
//   CR15PointerMeshCR, CTransformCR, CActorDataResource   its size and its place, under the failure's text. And RETRY
//                        goes above QUIT: the stock page has both at one place, where QUIT covers RETRY.
// That page is for every failed login: at run time the actor is off unless the failure is ours (sign_in_card.cpp).
//
// Pure logic, header only, no platform headers, no exceptions: PC (sign_in_pc.cpp) and Quest (features/login).
#pragma once

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "evr/symbol.h"
#include "friends/friends_canvas.h"
#include "friends/friends_level.h"
#include "friends/ui_canvas.h"
#include "menu/menu_page.h"

namespace evr_sign_in {

using Bytes = std::vector<std::uint8_t>;

/// The only page the button opens. Never an address from the server's text.
inline constexpr const char* kPage = "https://echovrce.com/device";

inline constexpr std::uint64_t kLevel = nevr_friends_level::kLevel;            // mnu_master (PC)
inline constexpr std::uint64_t kQuestLevel = nevr_friends_level::kQuestLevel;  // mnu_master_lowspec
inline constexpr std::uint64_t kCard = nevr_friends_level::kSocial;
inline constexpr std::uint64_t kCanvas = evr::Symbol64("ui_mnu_discord");
inline constexpr std::uint64_t kCanvasType = evr::Symbol64("CUICanvasResource");
/// RETRY, which only the login-failed page has (page actor 0x854dc27f5f2dc80a).
inline constexpr std::uint64_t kRetry = 0x5E699120D20A5B7DULL;

/// What a page sends for each of its elements as it opens and closes (the element's actor is the sender).
inline constexpr std::uint64_t kElementOn = evr::Symbol64("delegate_OnPageElementEnabled");
inline constexpr std::uint64_t kElementOff = evr::Symbol64("delegate_OnPageElementDisabled");
static_assert(kElementOn == 0xCC6C1A23AA12B818ULL && kElementOff == 0xE06A2704D47EA01CULL, "as the game sends them");

inline constexpr nevr_friends_level::Button kButton{"signin_btn", "signin_hl", "evt_evr_signin_clicked",
                                                    "Open echovrce.com/device in a web browser"};
inline constexpr std::uint64_t kClicked = evr::Symbol64("evt_evr_signin_clicked");
inline constexpr std::uint64_t kCodeText = evr::Symbol64("signin_code");
inline constexpr std::uint64_t kNoteText = evr::Symbol64("signin_note");

// ---- the server's text ----

/// The link code in the server's text (wrapped any way), "" for every other failure. The refusal of a new location also
/// has a code between these marks ("Select code >>> 32 <<<"), a number to pick on Discord: not ours.
inline std::string LinkCode(const std::string& text) {
  const std::size_t a = text.find(">>>");
  const std::size_t b = a == std::string::npos ? a : text.find("<<<", a);
  if (b == std::string::npos) return "";
  std::string code;
  bool letter = false;
  for (std::size_t i = a + 3; i < b; ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (std::isspace(c)) continue;
    if (c > 126 || !std::isalnum(c)) return "";
    letter = letter || std::isalpha(c);
    code += static_cast<char>(c);
  }
  return letter && code.size() >= 4 && code.size() <= 8 ? code : "";
}

/// The page with the code filled in: the player only confirms it there. The plain page for a code that is not just letters
/// and digits, so that nothing else from a server ever gets into the address.
inline std::string PageAddress(const std::string& code) {
  if (code.empty() || code.size() > 8) return kPage;
  for (const char c : code)
    if (static_cast<unsigned char>(c) > 126 || !std::isalnum(static_cast<unsigned char>(c))) return kPage;
  return std::string(kPage) + "?code=" + code;
}

inline std::string CodeLine(const std::string& code) { return code.empty() ? "" : "This is your code: " + code; }

/// The failure's own text while the button shows the code (the game splits it on '\n').
inline constexpr const char* kPageText = "1. Press SIGN IN\n2. Press Authorize Device\n3. Press RETRY\nOr use /link in discord";

enum class Browser { kNotAsked, kOpening, kOpened, kFailed };

/// The line under the code.
inline const char* Note(Browser b, bool quest) {
  switch (b) {
    case Browser::kNotAsked: return quest ? "Opens a website" : "Opens on your desktop";
    case Browser::kOpening: return "Opening...";
    case Browser::kOpened: return quest ? "Press Authorize Device there" : "Look at your desktop";
    case Browser::kFailed: return "Go to echovrce.com/device";
  }
  return "";
}

/// One click opens one page: after an accepted click the next ones are dropped for a while. Under the caller's lock.
class ClickGuard {
 public:
  static constexpr std::uint64_t kQuietMs = 4000;
  bool Take(std::uint64_t nowMs) {
    if (taken_ && nowMs - last_ < kQuietMs) return false;
    taken_ = true;
    last_ = nowMs;
    return true;
  }

 private:
  bool taken_ = false;
  std::uint64_t last_ = 0;
};

// ---- when the card shows ----

/// What the card should be, from what the game does. Under the caller's lock; it calls nothing.
class Card {
 public:
  /// The login failed with a link code (or another code the website takes), "" for any other failure.
  void Failed(const std::string& code) {
    if (code != code_) browser_ = Browser::kNotAsked;
    code_ = code;
    writes_ = kWrites;
  }
  /// The login-failed page opened or closed.
  void Page(bool on) {
    page_ = on;
    writes_ = on ? kWrites : 0;
  }
  void SetBrowser(Browser b) {
    browser_ = b;
    writes_ = 1;
  }
  bool Visible() const { return page_ && !code_.empty(); }
  /// Whether the actor should be on: the page itself shows and hides it.
  bool Wanted() const { return !code_.empty(); }
  const std::string& Code() const { return code_; }
  Browser Where() const { return browser_; }
  bool Writes() const { return writes_ > 0; }
  /// Whether the two lines must be written now, and that they were. A few times after the card shows, in case the first ones
  /// came before the game had set up the canvas.
  bool TakeWrite() {
    if (!Visible() || writes_ == 0) return false;
    --writes_;
    return true;
  }

 private:
  static constexpr int kWrites = 5;
  std::string code_;
  bool page_ = false;
  Browser browser_ = Browser::kNotAsked;
  int writes_ = 0;
};

/// A failed login sends this too, though it has its own page. The menu's ui_mnu_main_page_error_detect (stock) remembers it
/// and shows the plain ERROR page over the next "logging in" page: RETRY logged in, but the player never saw it.
/// The other one that listens is ui_mnu_popup, the box with the failure's text: it puts the text in then.
inline constexpr std::uint64_t kErrorEvent = evr::Symbol64("delegate_onnetgameerror");
static_assert(kErrorEvent == 0x60BA106E8F93F286ULL, "as the game sends it");
inline constexpr std::uint64_t kTextBox = 0xE644C254CB9CA62AULL;  // the actor of that page's ui_mnu_popup

/// Picks that one event of a failed login, and no later error's: it goes to the text box only.
class FailedLoginEvent {
 public:
  static constexpr std::uint64_t kWithinMs = 1000;  // it comes within a frame or two
  void LoginFailed(std::uint64_t nowMs) { until_ = nowMs + kWithinMs; }
  bool Take(std::uint64_t nowMs) {
    const bool ours = nowMs < until_;
    until_ = 0;
    return ours;
  }

 private:
  std::uint64_t until_ = 0;
};

// ---- the canvas ----

inline constexpr std::uint32_t kWidth = 1000, kHeight = 440;       // authored units
inline constexpr std::uint32_t kPixelsW = 1000, kPixelsH = 440;    // render target, the same aspect
inline constexpr float kButtonHeight = 250.0f;

/// Builds the card's canvas from the stock ui_mnu_discord: its header, named rects and button behaviours are kept.
inline bool BuildCanvas(const Bytes& in, Bytes* out, std::string* why) {
  namespace fc = nevr_friends_canvas;
  namespace uc = nevr_ui_canvas;
  uc::Canvas stock;
  if (!uc::Decode(in.data(), in.size(), &stock, why)) return false;
  const uc::Behaviour* states = fc::detail::FindBehaviour(stock, fc::kButtonStates);
  const uc::Behaviour* pointer = fc::detail::FindBehaviour(stock, fc::kPointerInteract);
  if (states == nullptr || pointer == nullptr) return fc::detail::Fail(why, "the stock card has no button behaviours");
  uc::Canvas c;
  c.header = stock.header;
  const std::uint32_t dims[4] = {kPixelsW, kPixelsH, kWidth, kHeight};
  std::memcpy(c.header.data() + 12, dims, sizeof(dims));
  c.rects = stock.rects;
  fc::detail::Builder b{&c, {}};
  const float w = kWidth, h = kButtonHeight;
  constexpr fc::Colour kGreen{0.10f, 0.55f, 0.30f, 1.0f};
  const std::int32_t g = b.Group(kButton.element, -1, {0, 0, w, h}, fc::kButtonClear, {0.5f, 0.5f}, true);
  b.Sprite("signin_fill", g, {0, 0, w, h}, fc::kButtonFill, kGreen);
  b.Sprite(kButton.highlight, g, {0, 0, w, h}, fc::kButtonHighlight, fc::kHighlight);
  b.Sprite("signin_outline", g, {0, 0, w, h}, fc::kButtonOutline, fc::kWhite);
  b.Text("signin_label", g, {0, 0, w, h}, fc::kWhite, "SIGN IN", 17, 130, {0.5f, 0.5f});
  b.ButtonBehaviours(g, *states, *pointer);
  constexpr fc::Colour kPlate{0.03f, 0.035f, 0.045f, 1.0f};  // the menu behind is nearly white
  b.Sprite("signin_plate", -1, {0, h + 10, w, kHeight}, fc::kButtonFill, kPlate);
  b.Text("signin_code", -1, {0, h + 18, w, h + 112}, fc::kWhite, "", 49, 70, {0.5f, 0.5f});
  b.Text("signin_note", -1, {0, h + 114, w, h + 178}, fc::kTeal, "", 65, 40, {0.5f, 0.5f});
  if (!b.error.empty()) return fc::detail::Fail(why, b.error);
  if (!uc::RefreshLayout(&c)) return fc::detail::Fail(why, "an element names a parent after it");
  uc::RefreshHeaderCounts(&c);
  const std::vector<std::string> problems = uc::Problems(c);
  if (!problems.empty()) return fc::detail::Fail(why, problems.front());
  *out = uc::Encode(c);
  return true;
}

// ---- the level ----

inline constexpr std::array<float, 2> kMesh{2.5f, 1.1f};  // metres, the canvas's aspect
// The failure's text stands at (0, -0.42, 5.70), facing the player; the card stands under it and a little nearer.
inline constexpr std::array<float, 4> kRotation{0.0f, 1.0f, 0.0f, 0.0f};
inline constexpr std::array<float, 3> kPosition{0.0f, -1.75f, 5.4f};
inline constexpr float kRetryUp = 0.5f;  // metres: one button of that column

inline bool EditPointerMeshes(const Bytes& in, Bytes* out, std::string* why) {
  using namespace nevr_friends_level::detail;
  std::size_t entry = 0, count = 0;
  if (!Flat(in, &entry, &count) || entry < 40) return Fail(why, "not a flat pointer-mesh table");
  const auto card = EntriesOf(in, entry, count, kCard);
  if (card.size() != 1) return Fail(why, "the card does not have one pointer mesh");
  *out = in;
  Put(out, card[0] + 32, kMesh);
  return true;
}

inline bool EditTransforms(const Bytes& in, Bytes* out, std::string* why) {
  using namespace nevr_friends_level::detail;
  std::size_t entry = 0, count = 0;
  if (!Flat(in, &entry, &count) || entry < 0x3C) return Fail(why, "not a flat transform table");
  const auto card = EntriesOf(in, entry, count, kCard);
  const auto retry = EntriesOf(in, entry, count, kRetry);
  if (card.empty() || retry.empty()) return Fail(why, "the card or RETRY has no transform");
  *out = in;
  for (const std::size_t at : card) {
    Put(out, at + 0x20, kRotation);
    Put(out, at + 0x30, kPosition);
  }
  for (const std::size_t at : retry) Put(out, at + 0x34, Get<float>(in, at + 0x34) + kRetryUp);
  return true;
}

/// The same pose in the actor data (its layout: friends_level.h).
inline bool EditActorData(const Bytes& in, Bytes* out, std::string* why) {
  using namespace nevr_friends_level::detail;
  constexpr std::size_t kHeader = 784;
  if (in.size() < kHeader) return Fail(why, "shorter than the actor data header");
  const auto count = [&in](std::size_t d) { return Get<std::uint64_t>(in, d + 48); };
  const std::uint64_t headers = count(0), components = count(64), actors = count(128);
  if (count(184) != actors || count(240) != actors || count(296) != actors) return Fail(why, "the actor arrays disagree");
  if (headers > in.size() || components > in.size() || actors > in.size()) return Fail(why, "a count is too large");
  std::size_t at = kHeader + 16 * headers;
  std::uint64_t indices = 0;
  for (std::uint64_t k = 0; k < components; ++k) {
    if (at + 64 * (k + 1) > in.size()) return Fail(why, "the components run past the end");
    indices += Get<std::uint64_t>(in, at + 64 * k + 8 + 48);
  }
  if (indices > in.size()) return Fail(why, "a count is too large");
  at += 64 * components + 2 * indices;
  at = (at + 7) / 8 * 8;
  const std::size_t ids = at, transforms = ids + 3 * 8 * actors;
  if (transforms + 48 * actors > in.size()) return Fail(why, "the transforms run past the end");
  int cards = 0, retries = 0;
  *out = in;
  for (std::uint64_t i = 0; i < actors; ++i) {
    const std::uint64_t id = Get<std::uint64_t>(in, ids + 8 * i);
    const std::size_t t = transforms + 48 * i;
    if (id == kCard) {
      Put(out, t, kRotation);
      Put(out, t + 16, kPosition);
      ++cards;
    } else if (id == kRetry) {
      Put(out, t + 20, Get<float>(in, t + 20) + kRetryUp);
      ++retries;
    }
  }
  if (cards != 1 || retries != 1) return Fail(why, "the card or RETRY is not once in the actor data");
  return true;
}

/// The stock marker of the card's place, one of the four actors of the menu's ui_mnu_widget_positioner.
inline constexpr std::uint64_t kPlace = 0x5502BBB6F4AE1862ULL;
inline constexpr std::uint64_t kPositioner = evr::Symbol64("ui_mnu_widget_positioner");

/// The card's button script: our button, highlight, event and tooltip. And the positioner puts the marker at the marker's
/// place, no longer the card.
inline bool EditScripts(const Bytes& in, Bytes* out, std::string* why) {
  using namespace nevr_friends_level::detail;
  std::vector<Script> scripts;
  if (!SplitScripts(in, &scripts)) return Fail(why, "not a script table");
  Script* card = nullptr;
  int positioners = 0;
  for (Script& s : scripts) {
    if (Get<std::uint64_t>(s.flat, 32) == kPositioner) {
      Bytes& b = s.inline_bytes;
      for (std::size_t at = 0; at + 32 <= b.size(); at += 32) {  // only actor settings: key, -1, actor, 0
        if (Get<std::uint64_t>(b, at + 16) != kCard) continue;
        Put(&b, at + 16, kPlace);
        ++positioners;
      }
    }
    if (Get<std::uint64_t>(s.flat, 8) != kCard || Get<std::uint64_t>(s.flat, 32) != nevr_friends_level::kButtonScript) continue;
    if (card != nullptr) return Fail(why, "the card has more than one button script");
    card = &s;
  }
  if (card == nullptr) return Fail(why, "the card has no button script");
  if (positioners != 1) return Fail(why, "the menu's positioner does not have the card once");
  *card = ButtonInstance(Bytes(card->flat), kCard, kButton);
  *out = JoinScripts(in, scripts);
  return true;
}

/// The card leaves the page that has it (the home page) for the one that has RETRY.
inline bool EditPages(const Bytes& in, Bytes* out, std::string* why) {
  namespace mp = evr_menu_page;
  using nevr_friends_level::detail::Fail;
  using nevr_friends_level::detail::Put;
  std::vector<mp::Page> pages;
  if (!mp::Decode(in, &pages)) return Fail(why, "not a page resource this build writes");
  std::size_t from = 0, to = 0, element = 0;
  int cards = 0, retries = 0;
  for (std::size_t p = 0; p < pages.size(); ++p)
    for (std::size_t e = 0; e < pages[p].owners.size(); ++e) {
      if (pages[p].owners[e] == kCard) from = p, element = e, ++cards;
      if (pages[p].owners[e] == kRetry) to = p, ++retries;
    }
  if (cards != 1 || retries != 1 || from == to) return Fail(why, "the card or RETRY is not on one page of its own");
  const std::size_t at = pages[from].elementsAt + element * mp::kElementBytes;
  const Bytes row(in.begin() + static_cast<std::ptrdiff_t>(at), in.begin() + static_cast<std::ptrdiff_t>(at + mp::kElementBytes));
  for (std::size_t k = 0; k < 8; ++k)
    if (mp::detail::U64(row.data() + 24 + 56 * k + 0x28) != 0) return Fail(why, "the card's element has settings");
  const std::size_t end = pages[to].elementsAt + pages[to].elements * mp::kElementBytes;
  *out = in;
  const auto count = [out](const mp::Page& page, std::uint64_t n) {
    Put<std::uint64_t>(out, page.elementsHeader + 0x08, n * mp::kElementBytes);
    Put<std::uint64_t>(out, page.elementsHeader + 0x28, n);
    Put<std::uint64_t>(out, page.elementsHeader + 0x30, n);
  };
  count(pages[from], pages[from].elements - 1);
  count(pages[to], pages[to].elements + 1);
  const auto put = [&] { out->insert(out->begin() + static_cast<std::ptrdiff_t>(end), row.begin(), row.end()); };
  const auto cut = [&] {
    out->erase(out->begin() + static_cast<std::ptrdiff_t>(at), out->begin() + static_cast<std::ptrdiff_t>(at + mp::kElementBytes));
  };
  if (end > at) put(), cut();  // the later one first
  else cut(), put();
  std::vector<mp::Page> check;
  if (!mp::Decode(*out, &check) || check.size() != pages.size() || check[to].owners.back() != kCard)
    return Fail(why, "the result does not decode");
  return true;
}

struct Edit {
  const char* label;
  std::uint64_t type;
  bool canvas;  // the resource is the canvas, else the level
  bool (*run)(const Bytes&, Bytes*, std::string*);
};
/// All of them, or no card: the caller shows it only when every one was served.
inline constexpr std::array<Edit, 6> kEdits{{
    {"sign-in card canvas", kCanvasType, true, &BuildCanvas},
    {"sign-in card pointer mesh", nevr_friends_level::kPointerMeshType, false, &EditPointerMeshes},
    {"sign-in card transform", nevr_friends_level::kTransformType, false, &EditTransforms},
    {"sign-in card actor data", nevr_friends_level::kActorDataType, false, &EditActorData},
    {"sign-in card page", evr::Symbol64("CR15UIPage2CR"), false, &EditPages},
    {"sign-in card script", nevr_friends_level::kScriptType, false, &EditScripts},
}};

}  // namespace evr_sign_in
