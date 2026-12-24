// friends_layout.h: where the FRIENDS panel's rows and group bands stand. The canvas (friends_canvas.h) has a fixed set of
// rows and bands; the runtime moves them into place, because how many friends each group has is known only then.
// Pure logic, PC and Quest (tests/friends/test_friends_layout.cpp).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "social/social.h"

namespace nevr_friends_layout {

inline constexpr std::uint32_t kRows = 5;      // friends on one page at most
inline constexpr std::uint32_t kBands = 3;     // IN LOBBY, ONLINE, OFFLINE
inline constexpr std::uint32_t kRecents = 10;  // the RECENT PLAYERS page

inline constexpr float kListTop = 112.0f, kListBottom = 1014.0f;
inline constexpr float kBandHeight = 58.0f, kBandPitch = 64.0f;
inline constexpr float kRowHeight = 136.0f, kRowPitch = 142.0f;
inline constexpr float kRecentTop = 170.0f, kRecentHeight = 78.0f, kRecentPitch = 84.0f;
inline constexpr float kButtonTop = 1022.0f, kButtonBottom = 1134.0f;  // SHOW RECENTS, BACK
inline constexpr float kHidden = 3000.0f;  // a y below the canvas: not drawn, and the pointer cannot reach it
static_assert(kListTop + kBands * kBandPitch + kRows * kRowPitch <= kListBottom + 6.0f, "a page holds every row and band");
static_assert(kRecentTop + kRecents * kRecentPitch <= kListBottom, "the ten players fit");

struct Band {
  evr_social::Group group = evr_social::Group::kOffline;
  float y = kHidden;
};
struct Row {
  std::uint32_t index = 0;  // in the roster
  float y = kHidden;
};
struct Page {
  std::vector<Band> bands;
  std::vector<Row> rows;
};

/// The pages for a roster in panel order (evr_social::SortFriends). A group nobody is in has no band; a group that goes on
/// over the page has its band again on the next one. Never empty.
inline std::vector<Page> Plan(const std::vector<evr_social::Friend>& friends) {
  std::vector<Page> pages(1);
  float y = kListTop;
  for (std::uint32_t i = 0; i < friends.size(); ++i) {
    const evr_social::Group group = evr_social::GroupOf(friends[i]);
    Page* page = &pages.back();
    const bool band = page->bands.empty() || page->bands.back().group != group;
    if (y + (band ? kBandPitch : 0.0f) + kRowHeight > kListBottom || page->rows.size() == kRows) {
      pages.emplace_back();
      page = &pages.back();
      y = kListTop;
    }
    if (page->bands.empty() || page->bands.back().group != group) {
      page->bands.push_back({group, y});
      y += kBandPitch;
    }
    page->rows.push_back({i, y});
    y += kRowPitch;
  }
  return pages;
}

inline std::string BandText(evr_social::Group group, const std::vector<evr_social::Friend>& friends) {
  std::size_t n = 0;
  for (const auto& f : friends) n += evr_social::GroupOf(f) == group ? 1 : 0;
  const char* name = group == evr_social::Group::kLobby    ? "IN LOBBY"
                     : group == evr_social::Group::kOnline ? "ONLINE"
                                                           : "OFFLINE";
  return std::string(name) + " (" + std::to_string(n) + ")";
}

}  // namespace nevr_friends_layout
