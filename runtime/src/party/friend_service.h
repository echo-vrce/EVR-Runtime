// party/friend_service.h: reads and answers friend requests at Atlas with the player's own token (PC and Quest). Worker
// threads only.
#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "evr/core.h"
#include "party/friend_requests.h"
#include "social/social.h"

namespace evr_party {

/// The requests in Nakama's friend list body (state 2: received), or false when it is not one.
inline bool ParseFriendRequests(const std::string& body, std::vector<FriendRequest>* out) {
  const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
  if (!doc.is_object()) return false;
  const auto text = [](const nlohmann::json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  const auto list = doc.find("friends");
  if (list == doc.end()) return true;  // none
  if (!list->is_array()) return false;
  for (const auto& f : *list) {
    if (!f.is_object()) continue;
    const auto state = f.find("state");
    const auto user = f.find("user");
    if (state == f.end() || !state->is_number_integer() || state->get<int>() != 2) continue;
    if (user == f.end() || !user->is_object()) continue;
    FriendRequest r{text(*user, "id"), text(*user, "display_name"), Ask::kFriend, {}};
    if (r.name.empty()) r.name = text(*user, "username");
    if (r.name.empty()) r.name = "PLAYER";
    if (!r.userId.empty()) out->push_back(std::move(r));
  }
  return true;
}

inline bool FetchFriendRequests(std::vector<FriendRequest>* out) {
  const std::string base = evr_social::ServiceBase(), token = evr_social::Token();
  if (base.empty() || token.empty()) return false;
  const evr::HttpReply r = evr::Http("GET", base + "/v2/friend?limit=100&state=2", token, "");
  return r.ok && r.status == 200 && ParseFriendRequests(r.body, out);
}

/// Yes adds them (which accepts their request), no removes the request.
inline bool SendFriendAnswer(const FriendAnswer& a) {
  const std::string base = evr_social::ServiceBase(), token = evr_social::Token();
  if (base.empty() || token.empty() || a.userId.empty()) return false;
  const evr::HttpReply r = evr::Http(a.accept ? "POST" : "DELETE", base + "/v2/friend?ids=" + a.userId, token, "");
  return r.ok && r.status == 200;
}

}  // namespace evr_party
