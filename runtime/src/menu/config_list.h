// menu/config_list.h: the CHANGE CONFIG popup's rows, from the player's saved configs (Atlas echo/configs) and the
// config.json Echo runs on. Kept apart from the hooks (config_switch_pc.cpp) so it is tested without the game.
//
// The popup is the stock SELECT SOCIAL LOBBY one: four rows, the first under its own header. The first row is the
// running config (OK on it changes nothing, as the stock Playground row); the three below are the other saved
// configs, and picking one makes OK a RESTART onto it.
#pragma once

#include <array>
#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace evr_config_switch {

struct Saved {
  std::string name;
  std::string server;  // host:port of its config service (no login)
  std::string saved;   // RFC 3339
  std::string config;  // the config.json text
};

struct Row {
  std::string name;  // as shown (already cut to fit)
  int saved = -1;    // index into the saved list; -1: nothing to switch to
};

inline constexpr std::size_t kRows = 4;
inline constexpr std::size_t kMaxShown = 22;  // the stock rows hold "CASUAL MATURE GAMERS" with room to spare
inline constexpr const char* kAddHint = "ADD ONE: /ECHO-CONFIG";

/// The text at `key`, "" when there is none or it is something else (json's value() throws on another type).
inline std::string TextAt(const nlohmann::json& object, const char* key) {
  const auto it = object.find(key);
  return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/// The configs of an echo/configs reply (or its cached copy, or the file of added ones, which has the same form);
/// empty when unreadable. Rows without a config dropped.
inline std::vector<Saved> ParseSaved(const std::string& body) {
  std::vector<Saved> out;
  const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
  if (!doc.is_object() || !doc.contains("configs") || !doc["configs"].is_array()) return out;
  for (const nlohmann::json& c : doc["configs"]) {
    if (!c.is_object()) continue;
    Saved s;
    s.name = TextAt(c, "name");
    s.server = TextAt(c, "server");
    s.saved = TextAt(c, "saved");
    s.config = TextAt(c, "config");
    if (!s.name.empty() && !s.config.empty()) out.push_back(std::move(s));
  }
  return out;
}

/// Two config.json texts mean the same config: equal JSON objects (key order and spacing ignored).
inline bool SameConfig(const std::string& a, const std::string& b) {
  const nlohmann::json x = nlohmann::json::parse(a, nullptr, false);
  const nlohmann::json y = nlohmann::json::parse(b, nullptr, false);
  return x.is_object() && y.is_object() && x == y;
}

/// host:port of a config's config service (never its login); empty when unreadable.
inline std::string ServerOf(const std::string& config) {
  const nlohmann::json doc = nlohmann::json::parse(config, nullptr, false);
  if (!doc.is_object()) return {};
  std::string url = TextAt(doc, "configservice_host");
  const std::size_t scheme = url.find("://");
  if (scheme == std::string::npos) return {};
  url = url.substr(scheme + 3);
  const std::size_t end = url.find_first_of("/?#");
  if (end != std::string::npos) url.resize(end);
  const std::size_t at = url.rfind('@');  // user:password@host
  return at == std::string::npos ? url : url.substr(at + 1);
}

/// A name as the row shows it: capitals, printable ASCII, at most kMaxShown (cut ones end in "..").
inline std::string Shown(const std::string& name) {
  std::string out;
  for (char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u >= 0x20 && u <= 0x7E) out += static_cast<char>(std::toupper(u));
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (out.size() > kMaxShown) {
    out.resize(kMaxShown - 2);
    while (!out.empty() && out.back() == ' ') out.pop_back();
    out += "..";
  }
  return out;
}

/// Two names are the same config's: equal but for case, as /echo-config has it.
inline bool SameName(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  return true;
}

/// The configs added on this device (platform::AddedPath, written by the Quest installer) before the ones saved on
/// Atlas. A config in both is listed once (by its Atlas name when the added one only has its server for a name), and of
/// two with one name the one saved last counts (RFC 3339 in UTC sorts as text).
inline std::vector<Saved> WithAdded(const std::vector<Saved>& atlas, const std::vector<Saved>& added) {
  const auto addedWins = [](const Saved& a, const Saved& onAtlas) {
    return SameConfig(a.config, onAtlas.config) ? a.name != a.server : a.saved >= onAtlas.saved;
  };
  const auto oneRow = [](const Saved& a, const Saved& b) { return SameConfig(a.config, b.config) || SameName(a.name, b.name); };
  std::vector<Saved> out;
  for (const Saved& a : added) {
    bool keep = true;
    for (const Saved& b : atlas) keep = keep && (!oneRow(a, b) || addedWins(a, b));
    if (keep) out.push_back(a);
  }
  for (const Saved& b : atlas) {
    bool keep = true;
    for (const Saved& a : added) keep = keep && !(oneRow(a, b) && addedWins(a, b));
    if (keep) out.push_back(b);
  }
  return out;
}

/// The saved configs with the config Echo last switched away from (`previous`, config.json.evr-prev) put first as
/// "PREVIOUS" when it is none of them and not the running one: the way back even when the Atlas that holds the
/// saved list is not the one Echo runs on now.
inline std::vector<Saved> WithPrevious(std::vector<Saved> saved, const std::string& previous, const std::string& running) {
  const nlohmann::json doc = nlohmann::json::parse(previous, nullptr, false);
  if (!doc.is_object() || SameConfig(previous, running)) return saved;
  for (const Saved& s : saved)
    if (SameConfig(s.config, previous)) return saved;
  saved.insert(saved.begin(), Saved{"PREVIOUS", ServerOf(previous), "", previous});
  return saved;
}

/// The four rows: the running config first (its saved name, else its server), then the other saved
/// configs in order, then a hint to add one, then blanks.
inline std::array<Row, kRows> Layout(const std::vector<Saved>& saved, const std::string& running) {
  std::array<Row, kRows> rows{};
  int current = -1;
  for (std::size_t i = 0; i < saved.size() && current < 0; ++i)
    if (SameConfig(saved[i].config, running)) current = static_cast<int>(i);
  if (current >= 0) {
    rows[0] = Row{Shown(saved[static_cast<std::size_t>(current)].name), -1};
  } else {
    const std::string server = ServerOf(running);
    rows[0] = Row{Shown(server.empty() ? "UNSAVED CONFIG" : server), -1};
  }
  std::size_t r = 1;
  for (std::size_t i = 0; i < saved.size() && r < kRows; ++i)
    if (static_cast<int>(i) != current) rows[r++] = Row{Shown(saved[i].name), static_cast<int>(i)};
  if (r < kRows) rows[r++] = Row{kAddHint, -1};
  return rows;
}

}  // namespace evr_config_switch
