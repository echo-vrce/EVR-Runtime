// voice/receiver.h: other players' voices without cuts at lost packets and slow frames. The hooks around the game's voice
// receiver (CR15NetVoipReceiverCS), one code for PC and Quest: its components are laid out alike on both.
#pragma once

#include <cstddef>
#include <cstdint>

namespace evr_voice {

struct Samples {  // CArrayView<short>
  std::int16_t* data;
  std::uint64_t count;
};

// (system, component handle, SR15NetUserVoipEvent, sound, bytes)
using ReceiveFn = void (*)(void*, std::uint32_t, const void*, const void*, std::uint32_t);
// (system, first speaker, end)
using DecodeFn = void (*)(void*, std::uint32_t, std::uint32_t);
// (system, component, samples)
using DecodedFn = void (*)(void*, void*, const Samples*);
// (system, out, samples wanted, component handle) -> samples given; on the sound engine's thread
using InputFn = std::uint64_t (*)(void*, std::int16_t*, std::uint64_t, std::uint64_t);

struct Game {
  ReceiveFn receive = nullptr;
  DecodeFn decode = nullptr;
  DecodedFn decoded = nullptr;
  InputFn input = nullptr;
};
extern Game g_game;  // the game's own functions, filled in by whoever installs the hooks
// All four hooks are in: from now on they do their work. Until then, and for good if one failed, they only call the game.
// `log` gets a line about what was repaired, at most one a minute.
void Start(void (*log)(const char* line));

// How loud each speaker is, in percent: asked on the thread packets come on, when a speaker is new and twice a second.
using LevelFn = int (*)(void* system, std::uint32_t user);
void SetLevels(LevelFn percentOf);

void OnReceive(void* system, std::uint32_t handle, const void* event, const void* sound, std::uint32_t bytes);
void OnDecode(void* system, std::uint32_t from, std::uint32_t to);
void OnDecoded(void* system, void* component, const Samples* samples);
std::uint64_t OnInput(void* system, std::int16_t* out, std::uint64_t wanted, std::uint64_t handle);

void ResetForTest();

}  // namespace evr_voice
