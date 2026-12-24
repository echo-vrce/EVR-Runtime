// guard.h is header-only (inline functions and C++17 inline variables), so every feature that guards a read and every
// feature test script that compiles such a feature links with no new source file. This file stays as the one place
// that compiles the header on its own (evr_quest_core lists it), so a header error shows even when no feature uses it.
#include "crash/guard.h"
