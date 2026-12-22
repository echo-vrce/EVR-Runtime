// The PC's edits inside the game's script libraries, on Quest (README.md): the early-quit notice, the FIND MATCH bar, the
// EARLY QUIT page and card (rules: runtime/src/earlyquit/lockout_rules.h), and the texts that skip the text setter
// (runtime/src/menu/wording.h). Each edit is one code word, checked against the whole function around it; a script that
// differs stays as it is. On by default; off with `evr-off-scriptpatches`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace evr::quest::scriptpatches {

/// Reads the switch and listens for scripts. Before the game loads its first one.
void Install(const std::string& root);
bool On();

/// Whether the tablet has a notice to show (else HOME goes home), and whether the server reported a new early quit
/// (else the menu's EARLY QUIT page stays away). A change is written into the loaded script at once.
void SetNoticePending(bool pending);
void SetQuitReported(bool reported);

struct Applied {
    int nodes = 0, nodesWanted = 0;
    int texts = 0;
};
/// Edits script `name` ("lib<16 hex>.so") mapped at `base`. Called for every loaded script; tests call it on a copy.
Applied Apply(const std::string& name, std::uint8_t* base);

void ResetForTests();

}  // namespace evr::quest::scriptpatches
