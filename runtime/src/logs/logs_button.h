// logs/logs_button.h: where SEND LOGS stands: in the main menu's left column, between LEGAL and QUIT, a button like them. The
// menu's level has four BACK buttons that are alike in everything. One of them is on one page only: that page gets the BACK of
// four other pages, and the one set free goes to the home pages, with our label, tooltip and click event and QUIT's place. QUIT
// goes one step down, and so does FRIENDS LIST under it, which only a Quest shows.
//
// Edits of the menu level's tables (friends/friends_level.h describes them), after the friends panel's own. Each checks what it
// finds and refuses a table it does not know. Pure byte logic, header only: PC and Quest.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "evr/symbol.h"
#include "friends/friends_level.h"
#include "menu/menu_page.h"

namespace evr_logs {

using Bytes = nevr_friends_level::Bytes;

inline constexpr std::uint64_t kButton = 0x0AB013B4A8C9B2C9ULL;     // the BACK that is on one page only
inline constexpr std::uint64_t kOtherBack = 0x7131D456929F96DBULL;  // the same button on four other pages
inline constexpr std::uint64_t kLegal = 0x7593D0177B013E69ULL, kQuit = 0x720D06F0EC096825ULL, kFriendsList = 0x1B71F837DC9E5669ULL;
inline constexpr std::uint64_t kStockClick = evr::Symbol64("evt_btn_clicked");
inline constexpr std::uint64_t kBackElement = 0x34F99A282BFE876DULL;  // the page element id every BACK has
inline constexpr std::uint64_t kElement = evr::Symbol64("evr_logs_btn");
inline constexpr const char* kStockLabel = "BACK";
inline constexpr const char* kStockTooltip = "Return to the main menu";
inline constexpr const char* kLabel = "SEND LOGS";
inline constexpr const char* kTooltip = "Game broken? Send us your logs";
inline constexpr std::uint64_t kOpenClicked = evr::Symbol64("evt_evr_logs_open_clicked");

namespace button_detail {

using namespace nevr_friends_level::detail;

/// Where the positions (x, y, z) of SEND LOGS, LEGAL, QUIT and FRIENDS LIST are.
inline constexpr std::array<std::uint64_t, 4> kColumn{kButton, kLegal, kQuit, kFriendsList};
inline bool Place(Bytes* b, const std::array<std::size_t, 4>& at, std::string* why) {
  std::array<std::array<float, 3>, 4> p;
  for (std::size_t i = 0; i < 4; ++i) p[i] = Get<std::array<float, 3>>(*b, at[i]);
  const float step = p[1][1] - p[2][1];
  bool column = step > 0.2f && step < 0.6f;
  for (const auto& q : p) column = column && Near(q[0], p[1][0]) && Near(q[2], p[1][2]);
  if (!column) return Fail(why, "BACK, LEGAL, QUIT and FRIENDS LIST are not one column");
  Put(b, at[0], p[2]);
  for (const std::size_t i : {std::size_t{2}, std::size_t{3}}) Put(b, at[i] + 4, p[i][1] - step);
  return true;
}

}  // namespace button_detail

inline bool PlaceInTransforms(const Bytes& in, Bytes* out, std::string* why) {
  using namespace button_detail;
  std::size_t entry = 0, count = 0;
  if (!Flat(in, &entry, &count) || entry < 0x3C) return Fail(why, "not a flat transform table");
  std::array<std::size_t, 4> at{};
  for (std::size_t i = 0; i < 4; ++i) {
    const auto found = EntriesOf(in, entry, count, kColumn[i]);
    if (found.size() != 1) return Fail(why, "a button of the left column has no transform");
    at[i] = found[0] + 0x30;
  }
  Bytes b = in;
  if (!Place(&b, at, why)) return false;
  *out = std::move(b);
  return true;
}

inline bool PlaceInActorData(const Bytes& in, Bytes* out, std::string* why) {
  using namespace button_detail;
  // The friends panel's edit has checked the table; its transforms are the last array, 48 bytes each, and the ids are 8-aligned
  // three arrays of u64 before it.
  if (in.size() < 784) return Fail(why, "shorter than the actor data header");
  const std::uint64_t headers = Get<std::uint64_t>(in, 48), components = Get<std::uint64_t>(in, 64 + 48), actors = Get<std::uint64_t>(in, 128 + 48);
  std::size_t at = 784 + 16 * static_cast<std::size_t>(headers);
  if (at + 64 * components > in.size()) return Fail(why, "the components run past the end");
  std::uint64_t indices = 0;
  for (std::uint64_t k = 0; k < components; ++k) indices += Get<std::uint64_t>(in, at + 64 * k + 8 + 48);
  const std::size_t ids = (at + 64 * components + 2 * indices + 7) / 8 * 8, transforms = ids + 3 * 8 * actors;
  if (transforms + 48 * actors > in.size()) return Fail(why, "the transforms run past the end");
  std::array<std::size_t, 4> found{};
  for (std::uint64_t i = 0; i < actors; ++i) {
    const auto id = Get<std::uint64_t>(in, ids + 8 * i);
    for (std::size_t k = 0; k < 4; ++k)
      if (id == kColumn[k]) found[k] = transforms + 48 * static_cast<std::size_t>(i) + 16;
  }
  if (std::count(found.begin(), found.end(), std::size_t{0}) != 0) return Fail(why, "a button of the left column is not in the actor data");
  Bytes b = in;
  if (!Place(&b, found, why)) return false;
  *out = std::move(b);
  return true;
}

inline bool NameInScripts(const Bytes& in, Bytes* out, std::string* why) {
  using namespace button_detail;
  std::vector<Script> scripts;
  if (!SplitScripts(in, &scripts)) return Fail(why, "not a script table");
  int named = 0, pages = 0;
  for (Script& s : scripts) {
    if (Get<std::uint64_t>(s.flat, 8) != kButton) {  // the script of the page that had it: an actor setting (key, -1, actor, 0)
      for (std::size_t at = 0; at + 24 <= s.inline_bytes.size(); at += 8) {
        if (Get<std::uint64_t>(s.inline_bytes, at + 16) != kButton || Get<std::int64_t>(s.inline_bytes, at + 8) != -1) continue;
        Put(&s.inline_bytes, at + 16, kOtherBack);
        ++pages;
      }
    }
    if (Get<std::uint64_t>(s.flat, 8) != kButton || Get<std::uint64_t>(s.flat, 32) != nevr_friends_level::kButtonScript) continue;
    // Its settings: symbols (24 bytes each: key, -1, value), then strings (80 bytes: key, -1, 64 characters).
    std::size_t at = 0, symbols = 0, strings = 0;
    for (const std::size_t d : nevr_friends_level::kInline) {
      if (d == 328) symbols = at;
      if (d == 496) strings = at;
      if (Get<std::uint64_t>(s.flat, d + 48) != 0) at += static_cast<std::size_t>(Get<std::uint64_t>(s.flat, d + 8));
    }
    const auto symbol_count = Get<std::uint64_t>(s.flat, 328 + 48), string_count = Get<std::uint64_t>(s.flat, 496 + 48);
    if (symbols + 24 * symbol_count > s.inline_bytes.size() || strings + 80 * string_count > s.inline_bytes.size())
      return Fail(why, "BACK's settings run past the end");
    int click = 0, label = 0, tip = 0;
    for (std::uint64_t i = 0; i < symbol_count; ++i) {
      const std::size_t e = symbols + 24 * static_cast<std::size_t>(i);
      if (Get<std::uint64_t>(s.inline_bytes, e) != nevr_friends_level::kKeyEvent || Get<std::uint64_t>(s.inline_bytes, e + 16) != kStockClick) continue;
      Put<std::uint64_t>(&s.inline_bytes, e + 16, kOpenClicked);
      ++click;
    }
    for (std::uint64_t i = 0; i < string_count; ++i) {
      const std::size_t e = strings + 80 * static_cast<std::size_t>(i);
      char* const text = reinterpret_cast<char*>(s.inline_bytes.data() + e + 16);
      const bool is_label = std::strncmp(text, kStockLabel, 64) == 0;
      const bool is_tip = std::strncmp(text, kStockTooltip, 64) == 0;
      if (!is_label && !is_tip) continue;
      std::memset(text, 0, 64);
      std::strncpy(text, is_label ? kLabel : kTooltip, 63);
      ++(is_label ? label : tip);
    }
    if (click != 1 || label != 1 || tip != 1) return Fail(why, "BACK's button is not the one we know");
    ++named;
  }
  if (named != 1 || pages != 1) return Fail(why, "BACK has no button script or no page of its own");
  *out = JoinScripts(in, scripts);
  return true;
}

/// The element id clicks come with: not BACK's, on which a page goes back.
inline bool NamePageElement(const Bytes& in, Bytes* out, std::string* why) {
  using namespace button_detail;
  std::size_t entry = 0, count = 0;
  if (!Flat(in, &entry, &count) || entry != 96) return Fail(why, "not a page element table");
  const auto at = EntriesOf(in, entry, count, kButton);
  if (at.size() != 1 || Get<std::uint64_t>(in, at[0] + 88) != kBackElement) return Fail(why, "the element is not BACK's");
  Bytes b = in;
  Put(&b, at[0] + 88, kElement);
  *out = std::move(b);
  return true;
}

/// CR15UIPage2CR: the page that had the button gets the other BACK, and every page with LEGAL and QUIT gets the button.
inline bool PutOnPages(const Bytes& in, Bytes* out, std::string* why) {
  namespace mp = evr_menu_page;
  using namespace button_detail;
  std::vector<mp::Page> pages;
  if (!mp::Decode(in, &pages)) return Fail(why, "not a page resource this build writes");
  Bytes b = in;
  int had = 0, homes = 0;
  for (std::size_t p = pages.size(); p-- > 0;) {  // the last first: what is put in moves only what comes after it
    const mp::Page& page = pages[p];
    const auto find = [&](std::uint64_t owner) { return static_cast<std::size_t>(std::find(page.owners.begin(), page.owners.end(), owner) - page.owners.begin()); };
    const std::size_t n = page.owners.size(), ours = find(kButton), quit = find(kQuit);
    if (ours != n) {
      if (find(kOtherBack) != n) return Fail(why, "a page has both BACK buttons");
      Put(&b, page.elementsAt + ours * mp::kElementBytes, kOtherBack);
      ++had;
    }
    if (quit == n || find(kLegal) == n) continue;
    const auto at = in.begin() + static_cast<std::ptrdiff_t>(page.elementsAt + quit * mp::kElementBytes);
    Bytes row(at, at + static_cast<std::ptrdiff_t>(mp::kElementBytes));
    for (std::size_t k = 0; k < 8; ++k)
      if (mp::detail::U64(row.data() + 24 + 56 * k + 0x28) != 0) return Fail(why, "QUIT's element has settings");
    Put(&row, 0, kButton);
    b.insert(b.begin() + static_cast<std::ptrdiff_t>(page.elementsAt + n * mp::kElementBytes), row.begin(), row.end());
    Put<std::uint64_t>(&b, page.elementsHeader + 0x08, (n + 1) * mp::kElementBytes);
    for (const std::size_t o : {std::size_t{0x28}, std::size_t{0x30}}) Put<std::uint64_t>(&b, page.elementsHeader + o, n + 1);
    ++homes;
  }
  if (had != 1 || homes == 0) return Fail(why, "BACK or the home page is not where we know it");
  std::vector<mp::Page> check;
  if (!mp::Decode(b, &check) || check.size() != pages.size()) return Fail(why, "the result does not decode");
  *out = std::move(b);
  return true;
}

}  // namespace evr_logs
