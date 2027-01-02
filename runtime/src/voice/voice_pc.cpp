// voice/voice_pc.cpp: addresses of the stock Win10 echovr.exe (timestamp 0x6452dff6), each checked against its bytes
// before any is hooked. They work only when all four are in (receiver.h).
#include "voice/voice_pc.h"

#include <windows.h>

#include <iterator>

#include "evr/core.h"
#include "tablet/volume_panel.h"
#include "voice/receiver.h"

namespace evr_voice {
namespace {

struct Target {
  const char* name;
  std::uint64_t va;
  std::uint8_t bytes[16];
  void* hook;
  void** original;
};

// CR15NetVoipReceiverCS
const Target kTargets[] = {
    {"voice.VoipInput", 0x140D8B950, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57},
     reinterpret_cast<void*>(&OnInput), reinterpret_cast<void**>(&g_game.input)},
    {"voice.VoipDecoded", 0x140D8B1B0, {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x50, 0x10, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41},
     reinterpret_cast<void*>(&OnDecoded), reinterpret_cast<void**>(&g_game.decoded)},
    {"voice.UpdateDecodeInstance", 0x140D78890, {0x41, 0x3B, 0xD0, 0x0F, 0x83, 0xE1, 0x07, 0x00, 0x00, 0x48, 0x8B, 0xC4, 0x44, 0x89, 0x40, 0x18},
     reinterpret_cast<void*>(&OnDecode), reinterpret_cast<void**>(&g_game.decode)},
    {"voice.ReceiveVoip", 0x140D376D0, {0x4C, 0x89, 0x4C, 0x24, 0x20, 0x53, 0x41, 0x55, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x70, 0x4C, 0x8B},
     reinterpret_cast<void*>(&OnReceive), reinterpret_cast<void**>(&g_game.receive)},
};

}  // namespace

bool Install() {
  for (const Target& t : kTargets) {
    const void* at = evr::ResolveVA(t.va);
    if (at == nullptr || !evr::CheckBytes(at, t.bytes, std::size(t.bytes))) {
      evr::Log(evr::LogLevel::Warning, "[EVR.VOICE] off: %s: the game's code differs", t.name);
      return false;
    }
  }
  for (const Target& t : kTargets) {
    if (evr::Hook(evr::ResolveVA(t.va), t.hook, t.original, t.name)) continue;
    evr::Log(evr::LogLevel::Error, "[EVR.VOICE] off: %s not hooked", t.name);
    return false;  // never started: the hooks that are in only call the game
  }
  SetLevels(&evr_volume::PercentOf);
  Start([](const char* line) { evr::Log(evr::LogLevel::Info, "[EVR.VOICE] %s", line); });
  evr::Log(evr::LogLevel::Info, "[EVR.VOICE] on: lost packets and slow frames no longer cut voices");
  return true;
}

}  // namespace evr_voice
