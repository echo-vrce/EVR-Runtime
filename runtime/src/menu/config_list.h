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

/// The configs of an echo/configs reply (or its cached copy); empty when unreadable. Rows without a config dropped.
inline std::vector<Saved> ParseSaved(const std::string& body) {
  std::vector<Saved> out;
  const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
  if (!doc.is_object() || !doc.contains("configs") || !doc["configs"].is_array()) return out;
  for (const nlohmann::json& c : doc["configs"]) {
    if (!c.is_object()) continue;
    Saved s;
    s.name = c.value("name", std::string());
    s.server = c.value("server", std::string());
    s.saved = c.value("saved", std::string());
    s.config = c.value("config", std::string());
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
  std::string url = doc.value("configservice_host", std::string());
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
