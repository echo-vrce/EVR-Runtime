// menu_friends_recents.h: the RECENT PLAYERS page of the FRIENDS panel: who we were last in a lobby or match with, and
// friend requests to them (social/recents.h). Any thread.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "social/recents.h"

namespace nevr_menu_friends_recents {

/// The page is being opened: reads the list again (the last one shows until it arrives).
void Open();

struct View {
  std::string title;  // the line over the rows
  std::vector<evr_social::Recent> players;
};
View Current();

/// The row's button. True when a request goes out.
bool Clicked(std::uint32_t row);

/// Whether something changed since the last call.
bool TakeChanged();

}  // namespace nevr_menu_friends_recents
