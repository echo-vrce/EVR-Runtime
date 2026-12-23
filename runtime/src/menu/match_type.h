// What the CREATE GAME wizard's match type asks Atlas for (pure logic, PC and Quest).
//
// The create click carries the review page's text as "game_type". The game's own script builds it from fixed English
// words, the same on PC and Quest (script 7d6a4f136a16799d, read 2026-12-23):
//   Lobby
//   Arena / Standard
//   Arena / AI Teammates / BEGINNER | INTERMEDIATE | ADVANCED | EXPERT | MASTER
//   Combat / Random
//   Combat / Capture Point / Dyson | Combustion
//   Combat / Payload / Fission | Surge
// Surge is the level mpl_combat_gauss: the wizard's own value for it is the symbol "gauss".
#pragma once

#include <cctype>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace evr_invite {

struct MatchType {
  std::string experience;  // Atlas's word: social, arena, combat (always the private mode)
  std::string map;         // a level name, "" = the server picks (Combat / Random)
  std::string ai;          // AI Teammates: the bots' difficulty, "" = no bots
};

/// The create's error when the type does not read. Nothing is created then: another match than the chosen one is worse.
inline constexpr char kUnknownType[] = "unknown match type";

/// `text` is the click's game_type; nothing when it is none of the wizard's.
inline std::optional<MatchType> ReadMatchType(const std::string& text) {
  std::vector<std::string> part(1);
  for (const char c : text) {
    const auto u = static_cast<unsigned char>(c);
    if (c == '/') part.emplace_back();
    else if (std::isalnum(u)) part.back() += static_cast<char>(std::tolower(u));
  }
  const std::string& type = part[0];
  if (type == "lobby" && part.size() == 1) return MatchType{"social", "", ""};
  if (type == "arena" && part.size() == 2 && part[1] == "standard") return MatchType{"arena", "", ""};
  if (type == "arena" && part.size() == 3 && part[1] == "aiteammates") {
    for (const char* level : {"beginner", "intermediate", "advanced", "expert", "master"})
      if (part[2] == level) return MatchType{"arena", "", level};
  }
  if (type == "combat" && part.size() == 2 && part[1] == "random") return MatchType{"combat", "", ""};
  if (type == "combat" && part.size() == 3) {
    static constexpr struct { const char *mode, *name, *level; } kMaps[] = {
        {"capturepoint", "dyson", "mpl_combat_dyson"},
        {"capturepoint", "combustion", "mpl_combat_combustion"},
        {"payload", "fission", "mpl_combat_fission"},
        {"payload", "surge", "mpl_combat_gauss"},
    };
    for (const auto& m : kMaps)
      if (part[1] == m.mode && part[2] == m.name) return MatchType{"combat", m.level, ""};
  }
  return std::nullopt;
}

/// invite/create's body. `guild` "" is the main /set-lobby guild. An Atlas that does not know "ai" ignores it.
inline std::string CreateBody(const MatchType& type, const std::string& region, long long seconds,
                              const std::string& guild) {
  nlohmann::json req{{"experience", type.experience}, {"region", region}, {"expires_s", seconds}};
  if (!type.map.empty()) req["map"] = type.map;
  if (!type.ai.empty()) req["ai"] = type.ai;
  if (!guild.empty()) req["group_id"] = guild;
  return req.dump();
}

}  // namespace evr_invite
