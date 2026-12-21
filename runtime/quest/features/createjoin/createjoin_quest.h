// CREATE GAME / JOIN VIA CODE main-menu cards on Quest: a port of runtime/src/menu/create_join_pc.cpp. Two resource
// transforms on the menu level (the page resource gains the two cards' elements on every page that holds PLAY, and
// PLAY trades poses with JOIN VIA CODE), through the resources registry (features/resources). No hook, no game
// address. The byte logic is the PC's, unchanged: runtime/src/menu/menu_page.h and menu_slots.h.
//
// Stage A (default): both transforms are registered as DRY RUNS: on each read they run the PC editor on the Quest
//   table, log once whether it accepts it and the size it would serve, and serve nothing.
// Stage B (file <root>/evr-on-createjoin): the edited tables are served. Display-only: nothing the game sends changes.
// <root>/evr-off-createjoin: nothing registered, one line.
// The registry only calls transforms at its level 2 (`evr-on-resources`), so either stage logs nothing without it.
#pragma once

#include <string>

namespace evr::quest::createjoin {

// Returns 0 off, 1 stage A, 2 stage B. Call once, after resources::Install.
int Install(const std::string& root);

// Tests only.
void ResetForTests();

}  // namespace evr::quest::createjoin
