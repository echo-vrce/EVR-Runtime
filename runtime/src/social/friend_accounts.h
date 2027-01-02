// social/friend_accounts.h: the friends' Discord ids, the numbers the game and Atlas know a friend by (evr_pipeline_friends.go
// discordAccountID). Nakama's friend list leaves them out, and the tablet's page of a friend asks Atlas for the profile by that
// number: with any other the page stays blank. A friend's picture has the id in its address; the others are looked up, once.
// Pure but for FetchAccounts. PC and Quest; the roster's worker thread only.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "social/social.h"

namespace evr_social {

/// A Discord id at the start of `text`, up to `end` (0: the end of the text), or 0. They have 17 to 20 digits.
inline std::uint64_t ReadDiscordId(const std::string& text, std::size_t at = 0, char end = '\0') {
  std::uint64_t id = 0;
  std::size_t digits = 0;
  for (; at + digits < text.size() && text[at + digits] >= '0' && text[at + digits] <= '9'; ++digits) {
    const auto d = static_cast<std::uint64_t>(text[at + digits] - '0');
    if (digits == 20 || id > (~0ULL - d) / 10) return 0;
    id = id * 10 + d;
  }
  const bool ends = end == '\0' ? at + digits == text.size() : at + digits < text.size() && text[at + digits] == end;
  return digits >= 17 && ends ? id : 0;
}

/// https://cdn.discordapp.com/avatars/<id>/<picture>.png, or .../guilds/<guild>/users/<id>/avatars/<picture>.png; else 0.
inline std::uint64_t AccountFromPicture(const std::string& url) {
  std::size_t host = std::string::npos;
  for (const char* h : {"https://cdn.discordapp.com/", "https://media.discordapp.net/"})
    if (url.rfind(h, 0) == 0) host = std::string(h).size();
  if (host == std::string::npos) return 0;
  if (url.compare(host, 8, "avatars/") == 0) return ReadDiscordId(url, host + 8, '/');
  const std::size_t users = url.find("/users/", host);
  return url.compare(host, 7, "guilds/") == 0 && users != std::string::npos ? ReadDiscordId(url, users + 7, '/') : 0;
}

class FriendAccounts {
 public:
  static constexpr std::size_t kAtOnce = 5;                // look-ups for one fetch of the list
  static constexpr std::uint64_t kAgainMs = 10 * 60 * 1000;  // after one without an answer

  /// Puts what is known into the roster; returns whom to look up now (user ids).
  std::vector<std::string> Apply(Roster* roster, std::uint64_t now) {
    std::vector<std::string> ask;
    for (Friend& f : roster->friends_) {
      if (const std::uint64_t id = AccountFromPicture(f.avatarUrl)) known_[f.userId] = id;
      const auto it = known_.find(f.userId);
      f.account = it == known_.end() ? 0 : it->second;
      if (f.account != 0 || ask.size() == kAtOnce) continue;
      const auto asked = asked_.find(f.userId);
      if (asked == asked_.end() || now - asked->second >= kAgainMs) ask.push_back(f.userId);
    }
    return ask;
  }
  /// The answer of account/lookup, {"id","discord_id",...}; false when it does not say.
  bool Learn(const std::string& userId, const RpcReply& r, std::uint64_t now) {
    asked_[userId] = now;
    if (!r.ok) return false;
    const nlohmann::json doc = nlohmann::json::parse(r.body, nullptr, false);
    if (!doc.is_object()) return false;
    const auto who = doc.find("id"), id = doc.find("discord_id");
    if (who == doc.end() || *who != userId || id == doc.end() || !id->is_string()) return false;
    const std::uint64_t account = ReadDiscordId(id->get<std::string>());
    if (account != 0) known_[userId] = account;
    return account != 0;
  }

 private:
  std::map<std::string, std::uint64_t> known_, asked_;
};

/// The friends' accounts put into a fetched roster; a few unknown ones are asked for first.
/// How many are known, when that has changed since the last fetch; else -1.
inline int FetchAccounts(Roster* roster) {
  static FriendAccounts accounts;
  const auto now = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
  const std::vector<std::string> ask = accounts.Apply(roster, now);
  for (const std::string& userId : ask) {
    const RpcReply r = CallRpc("account/lookup", nlohmann::json{{"user_id", userId}}.dump());
    if (r.status == 0) break;  // no connection or no login yet: all of them again at the next fetch
    accounts.Learn(userId, r, now);
  }
  if (!ask.empty()) accounts.Apply(roster, now);
  static int before = -1;
  int known = 0;
  for (const Friend& f : roster->friends_) known += f.account != 0 ? 1 : 0;
  if (known == before) return -1;
  return before = known;
}

}  // namespace evr_social
