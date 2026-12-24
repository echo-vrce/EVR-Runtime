// CREATE GAME / JOIN VIA CODE cards on Quest (see createjoin_quest.h). Port of runtime/src/menu/create_join_pc.cpp:
// the same two transforms and texts; the level name is the Quest one, and stage A serves nothing.
#include "features/createjoin/createjoin_quest.h"

#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "evr/resources.h"
#include "evr/symbol.h"
#include "features/createjoin/createjoin_pins.h"
#include "log/log.h"
#include "game/switches.h"
#include "menu/menu_page.h"
#include "menu/menu_slots.h"

namespace evr::quest::createjoin {
namespace {

using evr::quest::log::Log;
using ull = unsigned long long;

constexpr std::uint64_t kPageType = evr::Symbol64("CR15UIPage2CR");
constexpr std::uint64_t kTransformType = evr::Symbol64("CTransformCR");

std::atomic<int> g_stage{0};
std::atomic<int> g_logged{0};       // bits: 1 swap ok, 2 swap refused, 4 cards ok, 8 cards refused
std::vector<std::uint8_t> g_served;  // the page we serve; stays alive for the game
std::vector<std::uint8_t> g_table;   // the transform table we serve

bool Once(int bit) { return (g_logged.fetch_or(bit) & bit) == 0; }

// The stock order is JOIN VIA CODE, PLAY, TUTORIALS, CREATE GAME. PLAY trades places with JOIN VIA CODE, then
// TUTORIALS with CREATE GAME, so the menu reads PLAY, JOIN VIA CODE, CREATE GAME, TUTORIALS (create_join_pc.cpp,
// 0.10.4). A refused second swap keeps the first, as on PC.
bool SwapPlayJoin(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
  const auto* p = static_cast<const std::uint8_t*>(original);
  std::string why;
  std::vector<std::uint8_t> result = evr_menu_slots::SwapPoses({p, p + size}, kPlayCard, kJoinCard, &why);
  if (!why.empty()) {
    if (Once(2)) Log("createjoin: PLAY / JOIN VIA CODE not swapped: %s (bytes=%llu)", why.c_str(), (ull)size);
    return false;
  }
  std::vector<std::uint8_t> moved = evr_menu_slots::SwapPoses(result, kTutorialsCard, kCreateCard, &why);
  const bool both = why.empty();
  if (both)
    result = std::move(moved);
  else if (Once(16))
    Log("createjoin: TUTORIALS / CREATE GAME not swapped: %s (bytes=%llu)", why.c_str(), (ull)size);
  if (g_stage.load() < 2) {
    if (Once(1))
      Log("createjoin: card places accepted (%s) (bytes=%llu); stage A: not served",
          both ? "PLAY, JOIN VIA CODE, CREATE GAME, TUTORIALS" : "PLAY / JOIN VIA CODE only", (ull)size);
    return false;
  }
  g_table = std::move(result);
  *out = g_table.data();
  *outSize = g_table.size();
  if (Once(1))
    Log("createjoin: cards placed: %s",
        both ? "PLAY, JOIN VIA CODE, CREATE GAME, TUTORIALS" : "PLAY, JOIN VIA CODE (TUTORIALS / CREATE GAME kept)");
  return true;
}

bool AddCards(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
  const auto* p = static_cast<const std::uint8_t*>(original);
  const std::vector<std::uint8_t> in(p, p + size);
  const evr_menu_page::Keys keys{evr::Symbol64("default"), evr::Symbol64("sprite"), evr::Symbol64("text"),
                                 evr::Symbol64("subtext"), evr::Symbol64("tip")};
  const std::vector<evr_menu_page::NewCard> cards = {
      {kCreateCard, evr::Symbol64("tile_create"), "CREATE GAME", "", "Create a private match"},
      {kJoinCard, evr::Symbol64("tile_join"), "JOIN VIA CODE", "", "Join a match with an invite code"},
  };
  std::string why;
  int pages = 0;
  std::vector<std::uint8_t> result = evr_menu_page::AddCards(in, kPlayCard, cards, keys, &pages, &why);
  if (!why.empty()) {
    if (Once(8)) Log("createjoin: cards not added: %s (bytes=%llu)", why.c_str(), (ull)size);
    return false;
  }
  if (g_stage.load() < 2) {
    if (Once(4))
      Log("createjoin: cards accepted pages=%d bytes %llu -> %zu; stage A: not served", pages, (ull)size,
          result.size());
    return false;
  }
  g_served = std::move(result);
  *out = g_served.data();
  *outSize = g_served.size();
  if (Once(4)) Log("createjoin: cards added pages=%d bytes %llu -> %zu", pages, (ull)size, g_served.size());
  return true;
}

}  // namespace

int Install(const std::string& root) {
  if (access((root + "/evr-off-createjoin").c_str(), F_OK) == 0) {
    Log("createjoin: off by file (evr-off-createjoin)");
    return 0;
  }
  const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "createjoin");  // default B (game/switches.h)
  const bool stageB = sw.stageB;
  g_stage.store(stageB ? 2 : 1);
  if (!evr::RegisterResourceTransform(kPageType, kQuestLevel, &AddCards, nullptr, "create/join cards"))
    Log("createjoin: cards: transform not registered");
  if (!evr::RegisterResourceTransform(kTransformType, kQuestLevel, &SwapPlayJoin, nullptr, "create/join card places"))
    Log("createjoin: card places: transform not registered");
  Log("createjoin: ready, stage %s; transforms for mnu_master_lowspec 0x%016llx (served only at resources level 2)",
      evr::quest::switches::StageText("createjoin", sw).c_str(), (ull)kQuestLevel);
  return stageB ? 2 : 1;
}

void ResetForTests() {
  g_stage = 0;
  g_logged = 0;
  g_served.clear();
  g_table.clear();
}

}  // namespace evr::quest::createjoin
