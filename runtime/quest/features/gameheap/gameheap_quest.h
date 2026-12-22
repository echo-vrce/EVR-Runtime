// Gives the game's own "System" memory pool 640 MB in place of 400 (Quest 2: 512), and 1024 render target layouts in
// place of 512. A full pool returns nothing, and Echo writes to that address. README.md.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::gameheap {

/// Before the game's library loads.
void Prepare(const std::string& root);
/// On the thread that loads the game's libraries, after each of them: acts once libr15.so is there, before the game runs.
void LibraryReady();
/// "System=212/640 Resource=100/320 ...": MB free of MB in the game's pools; "" before the game made them.
std::string Free(std::uint64_t bias);

}  // namespace evr::quest::gameheap
