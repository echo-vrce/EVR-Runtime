// menu/guild_row.h: the CREATE GAME wizard's GUILD row (pure logic, PC and Quest).
//
// The review page has a stock AI DIFFICULTY row, which the game shows only for AI TEAMMATES. For the other game
// types the runtime keeps it shown and names it GUILD: its five values (BEGINNER..MASTER) become the player's
// guilds from Atlas invite/guilds, the main (/set-lobby) guild first. The game looks every label up by key in the
// wizard's language table as it shows it, so the key it looks up last for a value is the value picked.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace evr_guild_row {

inline constexpr std::uint64_t kWizardTable = 0xbc825c6476dc43b9ULL;  // the wizard's CLanguageTableResource
inline constexpr std::uint64_t kRowLabelKey = 0x13c62a5e49695d8bULL;  // "AI DIFFICULTY"
inline constexpr std::uint64_t kTooltipKey = 0x16c0220b4d6f5f8dULL;   // "Difficulty of the AI opponents"
inline constexpr std::uint64_t kValueKeys[5] = {
    0x46c67b081c6f5a8aULL,  // BEGINNER
    0x139728091a695adeULL,  // INTERMEDIATE
    0x11c02f08186e5d8cULL,  // ADVANCED
    0x13c32c041c6b5d8bULL,  // EXPERT
    0x1390230b1d6f0b89ULL,  // MASTER
};
inline constexpr std::size_t kValueCount = sizeof(kValueKeys) / sizeof(kValueKeys[0]);
inline constexpr char kRowLabel[] = "GUILD";
inline constexpr char kStockHint[] = "Choose ai difficulty";  // the page's hint line for the row
inline constexpr char kHint[] = "Choose the guild that hosts the game";
inline constexpr char kNoGuild[] = "MAIN GUILD";  // before Atlas answered
inline constexpr std::size_t kMaxName = 12;       // bytes the value field shows ("INTERMEDIATE")

/// The row's canvases (their resource's asset id) and the elements the game hides when the type has no AI.
inline constexpr std::uint64_t kRowCanvas = 0xa88246756dd350afULL;
inline constexpr std::uint32_t kRowElements[3] = {49, 53, 57};
inline constexpr std::uint64_t kPickerCanvas = 0x918eca2fb7e4e74dULL;
inline constexpr std::uint32_t kPickerElement = 21;
inline constexpr std::uint32_t kLabelElement = 51;  // the row's two text elements on kRowCanvas
inline constexpr std::uint32_t kValueElement = 52;
inline constexpr std::uint32_t kLeftArrowHover = 55;   // the arrows' hover sprites; shown again = a click
inline constexpr std::uint32_t kRightArrowHover = 59;
inline constexpr std::uint32_t kRegionValueElement = 28;  // SERVER REGION's value text

// The SHARE INVITE page after a create is the picker canvas: its 4th row's label and value texts. The game fills
// them with AI DIFFICULTY / BEGINNER for a lobby too.
inline constexpr std::uint32_t kShareLabelElement = 23;
inline constexpr std::uint32_t kShareValueElement = 24;

struct Guild {
  std::string id;
  std::string name;
};

/// 0..4 for one of the row's value keys, else -1.
inline int ValueIndex(std::uint64_t key) {
  for (std::size_t i = 0; i < kValueCount; ++i)
    if (kValueKeys[i] == key) return static_cast<int>(i);
  return -1;
}

/// A guild name as the value field shows it: trimmed, at most kMaxName bytes, never cut inside a UTF-8 character.
inline std::string Shown(const std::string& name) {
  std::size_t b = 0, e = name.size();
  while (b < e && static_cast<unsigned char>(name[b]) <= ' ') ++b;
  while (e > b && static_cast<unsigned char>(name[e - 1]) <= ' ') --e;
  std::string s = name.substr(b, e - b);
  if (s.size() > kMaxName) {  // cut, and ".." says so
    std::size_t cut = kMaxName - 2;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    s.resize(cut);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    s += "..";
  }
  return s.empty() ? std::string("GUILD") : s;
}

/// Atlas invite/guilds ({"active":id,"guilds":[{"id","name"}...]}): the active guild first, then the rest in
/// Atlas's order, at most kValueCount, no repeats. Empty for a bad reply.
inline std::vector<Guild> ParseGuilds(const std::string& body) {
  std::vector<Guild> out;
  const nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
  if (!j.is_object() || !j.contains("guilds") || !j["guilds"].is_array()) return out;
  const auto text = [](const nlohmann::json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  const std::string active = text(j, "active");
  std::vector<Guild> all;
  for (const auto& g : j["guilds"]) {
    if (!g.is_object()) continue;
    Guild x{text(g, "id"), text(g, "name")};
    if (x.id.empty()) continue;
    bool seen = false;
    for (const Guild& y : all) seen = seen || y.id == x.id;
    if (!seen) all.push_back(x);
  }
  for (const Guild& g : all)
    if (g.id == active) out.push_back(g);
  for (const Guild& g : all)
    if (g.id != active && out.size() < kValueCount) out.push_back(g);
  if (out.size() > kValueCount) out.resize(kValueCount);
  return out;
}

/// The pick after one arrow click (`delta` -1 or +1) through `n` guilds, wrapping; 0 for no guilds.
inline int Step(int current, int delta, int n) {
  if (n <= 0) return 0;
  const int c = ((current % n) + n) % n;
  return ((c + delta) % n + n) % n;
}

/// The guild a value index stands for: the list repeats to fill the five values. Null for an empty list.
inline const Guild* Pick(const std::vector<Guild>& guilds, int index) {
  if (guilds.empty() || index < 0) return nullptr;
  return &guilds[static_cast<std::size_t>(index) % guilds.size()];
}

}  // namespace evr_guild_row
