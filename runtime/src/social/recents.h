// social/recents.h: the RECENT PLAYERS page: the last players we shared a lobby or match with (Atlas RPC friends/recent)
// and our friend requests to them (friends/request). Pure logic, PC and Quest (tests/social/test_recents.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "evr/symbol.h"
#include "social/social.h"

namespace evr_social {

struct Recent {
  enum class State { kNone, kAskedUs, kSending, kSent, kFriend, kWait, kFailed };
  std::uint64_t id = 0;  // Symbol64 of the user id
  std::string userId;
  std::string name;
  std::string avatarUrl;
  bool match = false;  // seen in a match, else in a lobby
  State state = State::kNone;
};

inline const char* SeenText(const Recent& r) { return r.match ? "Seen in match" : "Seen in lobby"; }

inline const char* ButtonText(const Recent& r) {
  switch (r.state) {
    case Recent::State::kNone: return "SEND REQUEST";
    case Recent::State::kAskedUs: return "ADD";  // they asked first: one click makes us friends
    case Recent::State::kSending: return "SENDING...";
    case Recent::State::kSent: return "REQUEST SENT";
    case Recent::State::kFriend: return "FRIENDS";
    case Recent::State::kWait: return "WAIT A MOMENT";
    case Recent::State::kFailed: return "TRY AGAIN";
  }
  return "";
}
/// Whether a click may ask now.
inline bool CanAsk(const Recent& r) {
  return r.state == Recent::State::kNone || r.state == Recent::State::kAskedUs || r.state == Recent::State::kWait ||
         r.state == Recent::State::kFailed;
}

inline Recent::State StateOf(const std::string& s) {
  return s == "friend" ? Recent::State::kFriend
         : s == "sent" ? Recent::State::kSent
         : s == "asked" ? Recent::State::kAskedUs
                        : Recent::State::kNone;
}

/// {"players":[{"id","name","avatar_url","where":"lobby|match","state":"none|sent|asked|friend"}]}, newest first.
inline bool ParseRecents(const std::string& body, std::size_t most, std::vector<Recent>* out) {
  const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
  if (!doc.is_object()) return false;
  const auto list = doc.find("players");
  if (list == doc.end() || !list->is_array()) return false;
  const auto text = [](const nlohmann::json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  out->clear();
  for (const auto& p : *list) {
    if (out->size() >= most) break;
    if (!p.is_object()) continue;
    Recent r;
    r.userId = text(p, "id");
    if (r.userId.empty()) continue;
    r.id = evr::Symbol64(r.userId.c_str());
    r.name = text(p, "name");
    if (r.name.empty()) r.name = "PLAYER";
    r.avatarUrl = text(p, "avatar_url");
    r.match = text(p, "where") == "match";
    r.state = StateOf(text(p, "state"));
    out->push_back(std::move(r));
  }
  return true;
}

/// What a friends/request reply makes of the row.
inline Recent::State AfterRequest(const RpcReply& r) {
  if (r.ok) {
    const nlohmann::json doc = nlohmann::json::parse(r.body, nullptr, false);
    const bool friends = doc.is_object() && doc.contains("state") && doc["state"] == "friend";
    return friends ? Recent::State::kFriend : Recent::State::kSent;
  }
  return r.error == "rate_limited" ? Recent::State::kWait : Recent::State::kFailed;
}

/// The page's line when the list could not be read: what the player can do about it, in at most 32 characters.
inline const char* WhyNoRecents(const RpcReply& r) {
  if (r.error == "no_login") return "NO PASSWORD IN CONFIG.JSON";
  if (r.error == "login_refused") return "LOGIN IN CONFIG.JSON REFUSED";
  if (r.error == "nevr_signed_out") return "NOT SIGNED IN TO NEVR";
  if (r.error == "nevr_refused") return "NEVR SIGN-IN REFUSED HERE";
  if (r.error == "unreachable") return "SERVER NOT REACHED";
  if (r.error == "no_service" || r.status == 404) return "THIS SERVER HAS NO FRIENDS PAGE";
  return "NOT AVAILABLE RIGHT NOW";
}

}  // namespace evr_social
