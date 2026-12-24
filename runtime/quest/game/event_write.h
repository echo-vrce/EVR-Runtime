// The features see a guarded copy of an event (game.cpp EventCommon). What one of them changed in its first word has to
// reach the game's own event, or the change is lost: the UPDATES pop-up's buttons would do what the stock ones do.
#pragma once

#include <sys/uio.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>

namespace evr::quest::game {

// Writes `now` to `event` when it differs from `before`. False: it could not be written (the event stays as it was).
inline bool WriteEventWord(uint64_t event, uint64_t before, uint64_t now) {
    if (now == before) return true;
    iovec l{&now, sizeof now}, r{reinterpret_cast<void*>(event), sizeof now};
    return event != 0 && process_vm_writev(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(sizeof now);
}

}  // namespace evr::quest::game
