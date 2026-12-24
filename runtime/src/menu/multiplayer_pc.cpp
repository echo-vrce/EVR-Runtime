// "Begin multiplayer" once at a time (PC). See multiplayer.h.
#include "menu/multiplayer.h"

namespace evr_multiplayer {
namespace {

// CR15Game::BeginMultiplayer as the menu's script node calls it (R15NetBeginMultiplayerNode, 0x140f53380). The nodes that
// restart a session end the running one first and do not come through here (0x1400fe0a0, 0x1400fe0e0, 0x1400fe180).
constexpr std::uint64_t kBegin = 0x1400FDDD0ULL;
constexpr std::uint8_t kPrologue[] = {0x48, 0x83, 0xEC, 0x78, 0x33, 0xC0, 0xC7, 0x44, 0x24, 0x20, 0x00, 0x00, 0x00, 0x00, 0x48, 0x89, 0x44, 0x24, 0x60, 0x48, 0x8D, 0x54, 0x24, 0x20, 0x48, 0x8B};
using BeginFn = void (*)(std::uintptr_t game);
BeginFn g_begin = nullptr;

void BeginHook(std::uintptr_t game) {
  if (RunningIn(game)) {
    evr::Log(evr::LogLevel::Info, "[EVR.MENU] multiplayer already runs: the menu's second start ignored");
    return;
  }
  g_begin(game);
}

}  // namespace

void Install() {
  evr::HookVA(kBegin, kPrologue, reinterpret_cast<void*>(&BeginHook), reinterpret_cast<void**>(&g_begin),
              "begin multiplayer");
}

}  // namespace evr_multiplayer
