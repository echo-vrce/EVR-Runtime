// menu/queue_again.h: a second search in the same matchmaker queue, pure logic shared by PC and Quest.
//
// The game tells its menus about the place in line ("1ST IN LINE") only when an answer of the server changes the number it
// has stored. Cancelling a search leaves the queue as it is, and CR15NetMatchmakerQueues::SwitchToQueueForMatchType does
// nothing when the next search wants the same queue. So the next answer is the same number, nothing is said, and the pop-up
// never opens again until the game restarts. Before that function runs, this makes the queue's place unknown, as in a first
// search: the next answer is a change again. The queue asks once a second, and a lobby is often found sooner than that, so
// the pop-up would still be missed: the time of its last question is cleared too, and it asks in the next frame, as fast as
// a first search hears from joining. The player keeps the place in line at the server.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace evr_queue {

enum class Again { No, PlaceSaidAnew, JoinsAnew };

/// `queues`: the CR15NetMatchmakerQueues, `type`: the match type searched for. read(address, out, size): false when unreadable.
template <typename Read>
Again SearchAgain(std::uint64_t queues, std::uint64_t type, Read&& read) {
  constexpr std::size_t kTypes = 0x50, kCount = 0x58, kQueues = 0x68, kCurrent[] = {0x80, 0x88};  // social, the others
  constexpr std::size_t kState = 0x58, kPlace = 0x5c, kAskedAt = 0x64;  // kAskedAt: seconds; asks again when now - it >= 1 (Update)
  constexpr std::int32_t kNone = 0, kQueued = 1, kUnknown = -1;
  std::uint64_t types = 0, count = 0, list = 0, queue = 0;
  if (queues == 0 || !read(queues + kTypes, &types, 8) || !read(queues + kCount, &count, 8) || !read(queues + kQueues, &list, 8) ||
      count > 64)
    return Again::No;
  for (std::uint64_t i = 0; i < count && queue == 0; ++i) {
    std::uint64_t t = 0;
    if (!read(types + 8 * i, &t, 8)) return Again::No;
    if (t == type && !read(list + 8 * i, &queue, 8)) return Again::No;
  }
  if (queue == 0) return Again::No;
  for (const std::size_t at : kCurrent) {
    std::uint64_t current = 0;
    std::int32_t state = 0, place = 0;
    if (!read(queues + at, &current, 8) || current != queue) continue;
    if (!read(queue + kState, &state, 4) || !read(queue + kPlace, &place, 4)) return Again::No;
    if (state == kNone) {  // the queue was left (it does so by itself in time): without this the game never joins it again
      const std::uint64_t nothing = 0;
      std::memcpy(reinterpret_cast<void*>(queues + at), &nothing, 8);
      return Again::JoinsAnew;
    }
    if (state != kQueued || place == kUnknown) return Again::No;
    std::memcpy(reinterpret_cast<void*>(queue + kPlace), &kUnknown, 4);
    constexpr std::uint32_t kLongAgo = 0;
    std::memcpy(reinterpret_cast<void*>(queue + kAskedAt), &kLongAgo, 4);
    return Again::PlaceSaidAnew;
  }
  return Again::No;
}

}  // namespace evr_queue
