// social/presence.h: where the online friends are (Atlas RPC friends/presence), put into a fetched roster. Nakama's own
// friend list says only online or not. PC and Quest; worker threads only for FetchPresence.
#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "social/social.h"

namespace evr_social {

/// The panel's order: in a lobby, online elsewhere, offline; by name in each.
inline void SortFriends(std::vector<Friend>* friends) {
  const auto lower = [](std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
  };
  std::stable_sort(friends->begin(), friends->end(), [&](const Friend& a, const Friend& b) {
    const Group ga = GroupOf(a), gb = GroupOf(b);
    return ga != gb ? ga < gb : lower(a.name) < lower(b.name);
  });
}

/// {"friends":[{"id":"<user id>","where":"menu|lobby|match"}]}: the friends in the game now. False, and the roster as it
/// was, when `body` is something else.
inline bool ApplyPresence(const std::string& body, Roster* roster) {
  const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
  if (!doc.is_object()) return false;
  const auto list = doc.find("friends");
  if (list == doc.end() || !list->is_array()) return false;
  std::map<std::string, Where> where;
  for (const auto& f : *list) {
    if (!f.is_object()) continue;
    const auto id = f.find("id"), at = f.find("where");
    if (id == f.end() || !id->is_string() || at == f.end() || !at->is_string()) continue;
    const std::string w = at->get<std::string>();
    where[id->get<std::string>()] = w == "menu"    ? Where::kMenu
                                    : w == "lobby" ? Where::kLobby
                                    : w == "match" ? Where::kMatch
                                                   : Where::kUnknown;
  }
  for (Friend& f : roster->friends_) {
    const auto it = where.find(f.userId);
    f.where = it == where.end() ? Where::kUnknown : it->second;
    if (it != where.end()) f.online = true;
  }
  SortFriends(&roster->friends_);
  return true;
}

/// Asks Atlas and applies the answer; an Atlas without the RPC is asked again only every ten minutes, and the friends are
/// then ONLINE or OFFLINE.
inline void FetchPresence(Roster* roster) {
  static std::atomic<std::int64_t> notBefore{0};
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  if (roster->friends_.empty() || now < notBefore.load()) return;
  const RpcReply r = CallRpc("friends/presence", "{}");
  if (r.status == 404) notBefore = now + 600000;
  if (r.ok) ApplyPresence(r.body, roster);
}

}  // namespace evr_social
