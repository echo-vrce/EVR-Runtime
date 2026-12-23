// menu_friends_avatars.h: the main-menu FRIENDS panel's avatars, each friend's Discord picture (#1535, prototype).
//
// The pictures set has 18 textures of 128x128 (friends_package.h). The first stays the placeholder; the others are handed
// out to the players on screen (menu_friends_pack.h Pictures), so the panel can have more rows than the set has. The
// runtime downloads each avatar_url (Discord) as a PNG, serves it as the payload of a texture nothing shows, and has the
// element's dynamic-texture behaviour load it.
#pragma once

#include <cstdint>

namespace nevr_menu_friends_avatars {

// Registers the slot transforms and hooks SetTexture. Logs one [NEVR.MENU] line for each decision. Client only.
void Install(std::uintptr_t gameBase);

// The friend profile pop-up shows `rosterId`'s picture (its profile_avatar element, the same picture as the row's) once
// it has arrived. Game-loop thread.
void ShowProfile(std::uint64_t rosterId);

// Asks for the pictures on screen that are not here yet and applies those that are. Game-loop thread.
void OnFrame();

}  // namespace nevr_menu_friends_avatars
