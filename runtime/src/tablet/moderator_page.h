// tablet/moderator_page.h: how the MOD tab looks (moderator.h: what it does), as elements and touch boxes that are added
// to the tablet's root page. The popups are made as the game makes its party popups, from the game's own pictures. PC and
// Quest have the same tablet. No game data is kept here.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "evr/symbol.h"
#include "friends/ui_canvas.h"
#include "tablet/moderator.h"

namespace evr_moderator {

inline constexpr std::uint64_t kRootCanvas = evr::Symbol64("ui_ar_mp_tablet");
inline constexpr std::uint64_t kRootActor = 0x6c1f6ff04e070923ULL;
inline constexpr std::uint64_t kStockTab = 0x275876572b742791ULL;  // the touch boxes of LOBBY, PARTY, FRIENDS, PROFILE: + 0 to 3
inline constexpr unsigned kStockTabs = 4;

/// One thing on the page: a plain box, a picture or a text.
struct Part {
  std::uint64_t name = 0;
  std::uint32_t type = nevr_ui_canvas::kGroup;
  nevr_ui_canvas::Rect at{};
  std::array<float, 4> colour{};
  nevr_ui_canvas::Rect picture{};  // pixels of the tablet's texture
  std::uint32_t size = 0, capacity = 0;
  float across = 0;                // 0 left, 0.5 middle
  std::string text;                // the text it starts with
};
struct Box {
  std::uint64_t name = 0;
  Button what = Button::kTab;
  unsigned index = 0;
  bool popup = false;              // of the second question: a place of its own
  nevr_ui_canvas::Rect at{};
};
const std::vector<Part>& Parts();
const std::vector<Box>& Boxes();

/// What is shown of the parts, and the texts. The same size as Parts().
struct Drawn {
  std::vector<char> on;
  std::vector<std::string> text;
  std::vector<char> live;  // of Boxes()
};
Drawn Draw(const View& view);

/// Adds the parts, hidden. False, with `why`: not the page we know, and it is as it was.
bool EditRoot(nevr_ui_canvas::Canvas* page, std::string* why);
/// Adds the touch boxes to the button table of the tablet's level.
bool EditButtons(std::vector<unsigned char>* table);

}  // namespace evr_moderator
