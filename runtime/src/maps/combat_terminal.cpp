#include "maps/combat_terminal_install.h"

#include <cstdio>
#include <mutex>

#include "evr/resources.h"
#include "maps/combat_terminal.h"

namespace evr_combat_terminal {
namespace {

struct Served {
  std::size_t table = 0;
  Bytes bytes;  // what the game gets; stays alive
};
std::mutex g_mutex;  // the game reads its files on several threads
Served g_served[kTableCount];
bool g_refused[2] = {};    // a level whose tables are not the known ones gets nothing more
unsigned g_done[2] = {};  // tables changed since the last line in the log
void (*g_log)(const char*) = nullptr;
void (*g_added)(unsigned, unsigned) = nullptr;

void Say(const char* format, const char* a, const char* b) {
  char s[256];
  std::snprintf(s, sizeof s, format, a, b);
  if (g_log != nullptr) g_log(s);
}

bool OnRead(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void* user) {
  Served& s = *static_cast<Served*>(user);
  const Table& t = kTables[s.table];
  const char* level = t.lobby ? "the lobby" : "the Combat section";
  const std::lock_guard<std::mutex> hold(g_mutex);
  if (g_refused[t.lobby] || original == nullptr) return false;
  const auto* p = static_cast<const std::uint8_t*>(original);
  std::string why;
  Bytes made;
  if (!Edit(s.table, Bytes(p, p + size), &made, &why)) {
    g_refused[t.lobby] = true;
    Say("combat terminal: not added to %s: %s", level, (std::string(t.name) + ", " + why).c_str());
    return false;
  }
  s.bytes = std::move(made);
  if (g_added != nullptr && s.table == kFrustumTable) g_added(CullRowOf(s.bytes, kBody), static_cast<unsigned>(Stand().size()));
  *out = s.bytes.data();
  *outSize = s.bytes.size();
  unsigned all = 0;
  for (const Table& x : kTables) all += x.lobby == t.lobby;
  if (++g_done[t.lobby] == all) {
    g_done[t.lobby] = 0;
    Say("combat terminal: %s has %s", level, t.lobby ? "an eleventh place for the terminal" : "its stand");
  }
  return true;
}

}  // namespace

void Install(bool quest, void (*log)(const char*), void (*added)(unsigned, unsigned)) {
  g_log = log, g_added = added;
  bool ok = true;
  for (std::size_t i = 0; i < kTableCount; ++i) {
    g_served[i].table = i;
    const u64 level = kTables[i].lobby ? (quest ? kLobbyQuest : kLobbyPc) : (quest ? kCombatQuest : kCombatPc);
    ok &= evr::RegisterResourceTransform(kTables[i].type, level, &OnRead, &g_served[i], "combat terminal");
  }
  if (!ok) Say("combat terminal: %s%s", "not registered", "");
}

}  // namespace evr_combat_terminal
