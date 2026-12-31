// tablet/volume_page.h: what VOLUME adds to the tablet's page of a player, as the game reads that page and its touch
// boxes. The look is the EchoTablet mod's: one VOLUME tile, in the first of the page's eight places the game leaves
// free; pressed, the page becomes QUIETER, the level and LOUDER. Everything is made from the page's own tiles, icons
// and labels, so it looks as they do. PC and Quest have the same page. No game data is kept here.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "evr/symbol.h"
#include "friends/ui_canvas.h"

namespace evr_volume {

inline constexpr unsigned kPlaces = 8;  // the page's option tiles: two rows of four
inline constexpr unsigned kBars = 20;   // of the level's meter, 10% each

inline constexpr std::uint64_t kPageCanvas = evr::Symbol64("ui_ar_mp_user_actions");
inline constexpr std::uint64_t kPageActor = 0xbedd89349a5c23f1ULL;
inline constexpr std::uint64_t kBox = 0x2755735736742790ULL;  // the page's own touch boxes: + place

inline std::uint64_t Name(const char* format, unsigned n) {
  char text[48];
  std::snprintf(text, sizeof(text), format, n);
  return evr::Symbol64(std::string_view(text));
}

/// Every name used, made once.
struct Names {
  struct Open {
    std::uint64_t tile, icon, label;
  };
  Open open[kPlaces];                  // VOLUME, once for each place
  std::uint64_t bars[kBars];
  std::uint64_t openBox[kPlaces], downBox, upBox;
  std::uint64_t stock[kPlaces * 6];    // the page's own tiles: for each place back, picture, two of the highlight, two labels
  std::vector<std::uint64_t> levels;   // all that is shown with the level, but the bars
  std::uint64_t level;                 // the text "80%"
  static const Names& Get();

 private:
  Names();
};

/// Adds our elements, hidden. False, with `why`: not the page we know, and it is as it was.
bool EditPage(nevr_ui_canvas::Canvas* page, std::string* why);

/// The page's touch boxes are rows of a table: 56 bytes of head, then rows of 296. Adds ours, each a copy of a stock one
/// laid over its tile. False: not the table we know, nothing changed.
inline constexpr std::size_t kTableHead = 56, kRow = 296, kRowName = 0, kRowActor = 8, kRowPlace = 128, kRowSize = 156;
bool EditTable(std::vector<unsigned char>* table);

}  // namespace evr_volume
