// menu/build_line.h: the small line at the bottom right of the main menu. Stock, it has three texts: the publisher lock
// ("echovrce"), the game's date ("2023-04-04T17:47:47Z") and its build ("631547"), all set by script f0c9097e9973b51b.
// Ours read "BETA  EVR-Runtime build  0.11.16". PC and Quest: same script, same items.
#pragma once

#include <cstdint>
#include <string>

namespace evr_build_line {

inline constexpr std::uint64_t kPublisher = 0xa6fbcbfe579dd357ULL, kDate = 0x457626a49b59152aULL, kBuild = 0x8607a8176ff5bd98ULL;

/// "RELEASE" for stable, a test channel's name in capitals ("BETA", "ALPHA"); nothing while the channel is not known. The
/// text stays until this thread's next call.
inline const char* ChannelText(const std::string& channel) {
  if (channel == "stable") return "RELEASE";
  thread_local char text[32];
  std::size_t n = 0;
  for (char c : channel)
    if (n < sizeof(text) - 1) text[n++] = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
  text[n] = 0;
  return text;
}

/// Our text for what the game sets in `item`, or nullptr to keep it. An empty text stays: the script clears the line with
/// it. `channel` is a function, so that it is asked for that one item only; `version` must stay alive.
template <typename Channel>
const char* Text(std::uint64_t item, const char* text, const char* version, Channel&& channel) {
  if (text == nullptr || *text == 0) return nullptr;
  if (item == kPublisher) return ChannelText(channel());
  if (item == kDate) return "EVR-Runtime build";
  if (item == kBuild) return version;
  return nullptr;
}

}  // namespace evr_build_line
