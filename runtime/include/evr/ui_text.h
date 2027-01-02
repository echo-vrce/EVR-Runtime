// evr/ui_text.h: write text into the game's menu canvases.
//
// A target is (actor, item): the actor whose canvas component holds the text (its name symbol in the level) and
// the canvas item (its symbol). Posting is allowed from any thread; the write happens on the game-loop thread in
// the next frame in which the actor exists. A later post to the same target replaces a pending one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace evr {

enum class UiTextResult { Queued, Refused };

/// Queues `text` for (actor, item). Refused when the text is longer than 127 bytes or holds a byte the game's font
/// cannot draw (outside printable ASCII).
UiTextResult PostUiText(std::uint64_t actor, std::uint64_t item, const std::string& text);

/// Moves canvas element `item` so that its pivot is at (x, y) in its parent, in the canvas's own units, as the script
/// node SetUIElementPosition does. Queued like a text; its children and its pointer area move with it.
UiTextResult PostUiMove(std::uint64_t actor, std::uint64_t item, float x, float y);

/// Called for every text the game itself sets (not ours), on whichever thread sets it, several at once while the game
/// loads. Return a replacement (it must stay alive until this thread's next call: a constant, or KeepText of a string that
/// can change) or nullptr to keep `text`. Register at runtime start (before the game loop runs);
/// never removed.
using UiTextFilter = const char* (*)(std::uint64_t item, const char* text);
void OnUiTextSet(UiTextFilter fn);

/// A copy of `text` that is this thread's until its next KeepText, so a filter can hand out a string another thread may
/// replace. Cut at 255 bytes.
inline const char* KeepText(const std::string& text) {
  static thread_local char kept[256];
  const std::size_t n = text.size() < sizeof(kept) - 1 ? text.size() : sizeof(kept) - 1;
  std::memmove(kept, text.data(), n);
  kept[n] = 0;
  return kept;
}

/// Called when the game itself sets canvas item `item`, with the game space and actor whose canvas it is (found by a search of the
/// game spaces, so watch only items set now and then, such as page labels). Before the filters run; any thread.
/// Register at runtime start; never removed.
using UiTextWatch = void (*)(std::uint64_t space, std::uint64_t actor, std::uint64_t item, const char* text);
void WatchUiText(std::uint64_t item, UiTextWatch fn);

/// A text the game sets and never takes off again: every place where it sets a text that `is` accepts is remembered until it
/// sets another text there. One at a time; register at runtime start.
void FollowUiText(bool (*is)(const char* text));
/// Game loop: blanks every remembered place that is still there, and forgets them all. Returns how many were blanked.
int BlankFollowedUiText();

/// Dev aid: logs the first `limit` distinct (item, text) pairs the game itself sets ([EVR.TEXT] game sets ...).
void ProbeUiText(int limit);

/// PC: whether the two below work.
bool CanReachUiCanvas();
/// PC: the canvas component of `actor` in `space`; *system null: none. Where the game itself uses its canvases (the game
/// loop, a component system's update).
void FindUiCanvas(void* space, std::uint64_t actor, void** system, std::uint32_t* handle);
/// PC: writes a text at once, past the filters.
void SetUiCanvasText(void* system, std::uint32_t handle, std::uint64_t item, const char* text);

/// Hooks the game's text setter and registers the frame callback that drains the queue.
bool InstallUiText();

}  // namespace evr
