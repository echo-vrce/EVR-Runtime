// effects.h: particle effects end when the actor they follow is gone, instead of playing on at 0,0,0 (stray_effects.h).
#pragma once

namespace evr_effects {

/// Before EchoCombat's hooks: it chains in behind the attachment hook.
void Install();

}  // namespace evr_effects
