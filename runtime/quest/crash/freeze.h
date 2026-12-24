// What every thread of the game was doing when it froze, in <root>/evr-freeze.txt.
//
// A freeze leaves nothing behind: no signal, so no [EVR.CRASH] line and no tombstone, and the player closes the game. A
// thread looks at the count of game passes every two seconds; when it has not moved for 8 s (freeze_rules.h) it writes
// each thread's name, state, place and callers (module+offset, as the crash line) and the end of our log, private words
// taken out. When the game goes on after all (a long load, the headset taken off) the file is removed again and one log line
// says how long it stood. The last run's file is kept as evr-freeze.previous.txt. Off with evr-off-freezelog.
//
// A waiting thread is not touched: the kernel says where it waits and its stack is read as the guard reads. Only a
// thread that is running gets a signal, which notes its registers.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::freeze {

/// From the game's own thread, every pass.
void Beat();
/// Starts the watching thread, once.
void Start(const std::string& root, const std::string& logPath);
/// Every thread's place and callers; `first` (a tid) comes first. Also for tests.
std::string Describe(int first);

}  // namespace evr::quest::freeze
