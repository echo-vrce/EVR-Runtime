// party/party_request.h: asking a friend who is in a lobby or match to let us join their party. The friend panel's
// REQUEST INVITE sends it (Atlas party/request); the friend's runtime shows it on their tablet (friend_requests.h, kParty).
// On a yes their runtime invites us, making the party first when they have none, so they lead it, and ours takes that one
// invite without asking again. PC and Quest (tests/party/test_party_request.cpp).
#pragma once

#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "party/friend_requests.h"
#include "party/party_invite.h"
#include "social/social.h"

namespace evr_party {

/// Whose invite we asked for. Any thread.
class AwaitedInvite {
 public:
  static constexpr std::uint64_t kWaitMs = 120000;  // as long as Atlas keeps the request

  void Expect(std::uint64_t senderId, std::uint64_t nowMs) {
    const std::lock_guard<std::mutex> lock(mutex_);
    sender_ = senderId;
    since_ = nowMs;
  }
  /// Whether an invite from `senderId` is the one we asked for. True once.
  bool Takes(std::uint64_t senderId, std::uint64_t nowMs) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (sender_ == 0 || senderId != sender_ || nowMs - since_ >= kWaitMs) return false;
    sender_ = 0;
    return true;
  }

 private:
  std::mutex mutex_;
  std::uint64_t sender_ = 0;
  std::uint64_t since_ = 0;
};

/// {"requests":[{"id","name","stamp"}]}, newest first; false when `body` is something else.
inline bool ParsePartyRequests(const std::string& body, std::vector<FriendRequest>* out) {
  const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
  if (!doc.is_object()) return false;
  const auto list = doc.find("requests");
  if (list == doc.end() || !list->is_array()) return false;
  const auto text = [](const nlohmann::json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  for (const auto& r : *list) {
    if (!r.is_object()) continue;
    FriendRequest q{text(r, "id"), text(r, "name"), Ask::kParty, text(r, "stamp")};
    if (q.name.empty()) q.name = "PLAYER";
    if (!q.userId.empty()) out->push_back(std::move(q));
  }
  return true;
}

/// Worker threads only. False: not read (try again later). An Atlas without the RPC has none.
inline bool FetchPartyRequests(std::vector<FriendRequest>* out) {
  const evr_social::RpcReply r = evr_social::CallRpc("party/requests", "{}");
  return r.status == 404 || (r.ok && ParsePartyRequests(r.body, out));
}

/// Worker threads only. After a yes, invite them (Party::QueueInvite makes the party).
inline bool SendPartyAnswer(const FriendAnswer& a) {
  const nlohmann::json body{{"user_id", a.userId}, {"accept", a.accept}};
  return evr_social::CallRpc("party/request/answer", body.dump()).ok;
}

struct RequestOutcome {
  const char* label;         // the button's text now
  std::uint64_t sender = 0;  // whose invite to take, 0: none
};
inline RequestOutcome OutcomeOf(const evr_social::RpcReply& r) {
  if (r.ok) {
    const nlohmann::json doc = nlohmann::json::parse(r.body, nullptr, false);
    const auto id = doc.is_object() ? doc.find("account_id") : doc.end();
    const bool named = doc.is_object() && id != doc.end() && id->is_string();
    return {"REQUEST SENT", named ? std::strtoull(id->get<std::string>().c_str(), nullptr, 10) : 0};
  }
  if (r.error == "target_offline") return {"OFFLINE"};
  if (r.error == "target_in_menu") return {"NOT IN A GAME"};
  if (r.error == "target_outdated") return {"CANNOT BE ASKED"};  // their game has no EVR-Runtime
  if (r.error == "same_party") return {"IN YOUR PARTY"};
  if (r.error == "party_full") return {"PARTY IS FULL"};
  if (r.error == "not_in_game") return {"NOT SIGNED IN"};
  if (r.error == "not_friends") return {"NOT FRIENDS"};
  if (r.error == "rate_limited") return {"WAIT A MOMENT"};
  return {"TRY AGAIN"};
}

/// Worker threads only: asks. An Atlas without the RPC still has the plain invite to our own party.
inline RequestOutcome RequestInvite(const std::string& userId) {
  const evr_social::RpcReply r = evr_social::CallRpc("party/request", nlohmann::json{{"user_id", userId}}.dump());
  if (r.status == 404) return {evr_social::PartyInviteLabel(InviteFriendToParty(userId))};
  const RequestOutcome out = OutcomeOf(r);
  const PartyMaker* maker = g_partyMaker.load();
  if (out.sender != 0 && maker != nullptr && maker->expect != nullptr) maker->expect(out.sender);
  return out;
}

}  // namespace evr_party
