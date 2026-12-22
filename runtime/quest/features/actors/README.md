# features/actors: actors and events on the Quest

`runtime/include/evr/actors.h` and `evr/events.h`, as on PC: switch an actor on or off by name, find who sent an event,
send one, listen, drop. Features include those two headers. `actors_quest.h` is for `game/game.cpp`, which owns the hooks,
and has two extras: `FindSpace(actor)` (the loaded space that has it) and `SpaceLoaded(space)`.

    evr::OnComponentEvent(&Event);                       // in Install
    if (evr::EventSender(space, event) == kMyActor) ...  // in the listener
    evr::SetActorEnabled(space, kMyActor, false);        // game loop only (OnFrame, listeners)

- A listener gets a copy of the event. It may rewrite the symbol (word 0) and the key (word 3); other words are not written back.
- Keep no space pointer over a level change without `SpaceLoaded`.
- Actor table, in the space at +0x370: names +0x80, capacity +0xa8, count +0xb0 (READ in `libr15.so`; the menu's real table agrees).
  EchoCombat's +0xb8 is another name list that is mostly empty in the menu.
- Tests: `tests/test_actors_quest.cpp` (`runtime/quest/tests/run_device.sh`). Not tried on a headset yet.
