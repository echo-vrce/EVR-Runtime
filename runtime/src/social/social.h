// social/social.h: the player's friends and party, from Atlas (Nakama REST with the player's own Bearer token).
//
// The token comes from Atlas's POST /evr/runtime/token: with the key of the game's own login (social/login_key.h), so a
// player who linked with the code needs nothing else, or with the discordid and password of the loginservice_host in the
// game's _local\config.json when it has them. The REST base is that file's apiservice_host. The password is read, sent to
// that endpoint and nothing else; it is never logged.
//
// The roster is fetched by a worker (GET /v2/friend, mutual friends only) and put in use on the game-loop thread
// (roster_cell.h). Clicks and the party calls read it from other threads too, so Friends() hands out a list to hold.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace evr_social {

/// Where a friend is in the game (social/presence.h); kUnknown while offline or when Atlas does not say.
enum class Where : std::uint8_t { kUnknown, kMenu, kLobby, kMatch };

struct Friend {
  std::uint64_t id = 0;   // Symbol64 of the Nakama user id: the panel's key for a friend
  std::uint64_t account = 0;  // Discord id, 0 while not known (social/friend_accounts.h)
  std::string userId;     // Nakama user id
  std::string name;       // display name, else username
  std::string avatarUrl;
  bool online = false;
  Where where = Where::kUnknown;
};

/// The panel's groups, in its order.
enum class Group : std::uint8_t { kLobby, kOnline, kOffline };
inline Group GroupOf(const Friend& f) {
  return !f.online ? Group::kOffline : f.where == Where::kLobby ? Group::kLobby : Group::kOnline;
}
inline const char* WhereText(Where w) {
  return w == Where::kMenu ? "IN MENU" : w == Where::kLobby ? "IN LOBBY" : w == Where::kMatch ? "IN MATCH" : "";
}

class Roster {
 public:
  std::uint32_t Count() const { return static_cast<std::uint32_t>(friends_.size()); }
  std::uint32_t Online() const;
  const char* NameAt(std::uint32_t row) const { return row < Count() ? friends_[row].name.c_str() : ""; }
  const char* StatusTextAt(std::uint32_t row) const { return row < Count() ? WhereText(friends_[row].where) : ""; }
  bool OnlineAt(std::uint32_t row) const { return row < Count() && friends_[row].online; }
  bool IdAt(std::uint32_t row, std::uint64_t* id) const;
  std::uint64_t PartyIdAt(std::uint32_t) const { return 0; }
  const Friend* Find(std::uint64_t id) const;
  /// The number the game itself gets for a friend: it asks Atlas for their profile by it. The key while it is not known.
  std::uint64_t GameIdAt(std::uint32_t row) const {
    return row >= Count() ? 0 : friends_[row].account != 0 ? friends_[row].account : friends_[row].id;
  }
  const Friend* FindGameId(std::uint64_t id) const {
    for (const Friend& f : friends_)
      if (id != 0 && (f.account == id || f.id == id)) return &f;
    return nullptr;
  }

  std::vector<Friend> friends_;
};

/// Starts the roster worker (fetches now, then every 20 s and when RefreshSoon is called).
void Start();

/// Game-loop thread: takes the newest fetched roster. Call once per frame.
void Adopt();

/// Any thread: the roster in use, never null. It does not change and lives as long as it is held: keep the pointer in a
/// variable while using a name or a Friend from it, and take what belongs together from one Friends().
std::shared_ptr<const Roster> Friends();

/// Any thread: drops a friend at the next Adopt (after an unfriend) and fetches again.
void Remove(std::uint64_t id);
void RefreshSoon();

/// Worker threads only (they block): the REST base ("" when the game's config has none) and a valid access token
/// ("" when there is none).
std::string ServiceBase();
std::string Token();

/// Any thread, never waits: the player's account id (the discordid of the game's login config, or as Atlas told us with
/// the token), 0 while there is none. Never logged.
std::uint64_t AccountId();

/// Worker threads only: POST /v2/rpc/<id>?unwrap with `json` and the player's token. Not ok when there is no base or
/// token. On a refusal Atlas answers {"error","message","code"}; the message is the refusal's token.
struct RpcReply {
  bool ok = false;     // 200
  long status = 0;
  std::string body;    // the RPC's answer on 200, else Atlas's error object
  std::string error;   // the error's message, when there is one. Without a request: no_address, not_logged_in (the game
                       // is not yet), login_refused (the config's password), server_old, unreachable, no_token
};
RpcReply CallRpc(const std::string& id, const std::string& json);

/// Worker threads only: invites the friend to the player's party through Atlas party/invite. Refusals (logged):
/// not_in_game, not_in_party, target_offline.
RpcReply InviteToParty(const std::string& userId);

/// The profile pop-up's button text for an invite's outcome.
const char* PartyInviteLabel(const RpcReply& r);

}  // namespace evr_social
