// The wording feature's one decision, kept apart from the hook so it is tested without the game. The table is the
// PC one (runtime/src/menu/wording.h, unchanged): the same stock texts and the same replacements on both platforms.
#pragma once

#include "menu/wording.h"

namespace evr::quest::wording {

// The text to hand the game's SetText: ours when stage B is on and the PC table rewords `text`, else the game's own
// pointer, unchanged. `*ours` (when given) is set to the table's replacement whether or not stage B is on, so the
// observer stage can log what WOULD change.
inline const char* TextToPass(const char* text, bool stageB, const char** ours = nullptr) {
    const char* r = evr_wording::Reword(text);
    if (ours) *ours = r;
    return (stageB && r != nullptr) ? r : text;
}

}  // namespace evr::quest::wording
