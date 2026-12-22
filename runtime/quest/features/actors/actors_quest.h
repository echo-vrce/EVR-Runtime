// evr/actors.h and evr/events.h on the Quest (PC: runtime/src/core/actors_pc.cpp, events_pc.cpp). Features use those two
// headers; this one is for game/game.cpp, which owns the hooks and calls in here. Nothing is hooked here.
//
// Quest differences: a listener gets a copy of the event and may rewrite only its symbol and key (game.cpp writes those
// back); evr::LogDistinctEvents does nothing (game.cpp logs them itself). InstallActorHooks and InstallEventHook only say
// whether the calls into the game are ready.
#pragma once

#include <cstddef>
#include <cstdint>

#include "evr/actors.h"
#include "evr/events.h"

namespace evr::quest::actors {

// Where the Quest's names stand in a space's actor table (READ from libr15's CncaGameSpace::Actor and ActorNodeID, and
// from the menu's CActorDataResource, which has the same layout: 200 names, +0xa8 is the capacity, +0xb0 the count).
inline constexpr std::size_t kActorTable = 0x370;  // in the space
inline constexpr std::size_t kNames = 0x80, kCount = 0xB0;
inline constexpr std::size_t kSpaceId = 0x58;
// CncaGame's spaces: {id, space} pairs and how many (READ from SendComponentEventGlobal).
inline constexpr std::size_t kSpaces = 0x1F48, kSpaceCount = 0x1F78;

/// The game's own calls, through their pinned entries. True when all three are what they should be.
bool Install(void* libr15, std::uint64_t bias);
struct Targets {
    void (*enable)(void* space, std::uint64_t ident) = nullptr;
    void (*disable)(void* space, std::uint64_t ident) = nullptr;
    void (*send)(void* space, const void* event, std::uint32_t flags) = nullptr;
};
void InstallAt(const Targets& t);  // tests

/// game.cpp, once per RunLoop pass: `game` is the CR15Game.
void OnFrame(const void* game);

/// The loaded space that has `actor`, 0 when none. Reads the whole list: not for every frame. Game-loop thread.
std::uint64_t FindSpace(std::uint64_t actor);
/// Whether `space` is still one of the game's loaded spaces (a kept pointer may be to a level that is gone).
bool SpaceLoaded(std::uint64_t space);
/// A space's id, word 1 of the events it sends; 0 when it cannot be read.
std::uint64_t SpaceId(std::uint64_t space);

/// game.cpp, around the game's event senders. Sends inside a send are the same event for the spaces inside: only the
/// outermost one reaches gates and listeners, as on PC.
class EventScope {
public:
    EventScope();
    ~EventScope();
    /// `event`: readable, kEventBytes. False: drop it.
    bool Dispatch(std::uint64_t space, std::uint64_t event) const;

private:
    bool outer_;
};

/// game.cpp, after the game enabled or disabled an actor.
void AfterActor(std::uint64_t space, std::uint64_t ident, bool on);

void ResetForTests();

}  // namespace evr::quest::actors
