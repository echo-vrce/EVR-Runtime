// maps/combat_terminal_install.h: puts one more lobby terminal in the Combat section (combat_terminal.h). PC and Quest.
#pragma once

namespace evr_combat_terminal {

/// Once at start, after the resource hook. `log` gets whole lines.
/// `added`: when the Combat section gets the stand, the number of its first piece in the level's list, and how many.
void Install(bool quest, void (*log)(const char*), void (*added)(unsigned first, unsigned count) = nullptr);

}  // namespace evr_combat_terminal
