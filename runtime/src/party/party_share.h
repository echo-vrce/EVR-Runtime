// party/party_share.h: what goes around the party's shared JSON, on the PC and the Quest alike. Pure, tested without
// the game.
//
// Atlas relays the leader's party data and each member's own data as JSON. What gets lost
// or is missing on the way is put right here:
//   - Who is who. The party protocol knows members by their Discord id, a match knows players by their game account.
//     The game finds party members in a lobby by account (the staging area shows only them, the tablet marks them), so
//     each runtime adds its own account number to its member data, under "evr|account".
//   - Exact numbers. A match type is a 64-bit id, and a relay that keeps numbers as doubles rounds it: the tablet then
//     says "unknown match type" and shows no queue. The sender adds exact copies as text under "evr|exact"; from a
//     leader without them, a rounded id of a known match type is put back.
//   - What the search is for. The game says "Finding Match" to members whenever the leader's shared status starts a
//     search, also for the way back to a lobby. Members are pulled along then, so that search reads as no search.
//     It adds its platform ("evr|platform") too, as an account is only whole with it.
//   - Where they are. A member's runtime says which match type they are in ("evr|matchtype"; -1: the main menu). Without
//     it, Atlas's own "matchtype" counts, which it writes when a match is joined.
//   - Who still downloads. The leader waits for a member whose runtime says so under "evr|download" (party_download.h).
// The game never sees our keys.
#pragma once

#include <array>
#include <cstdint>
#include <cstdlib>
#include <string>

#include <nlohmann/json.hpp>

#include "party/party_members.h"

namespace evr_party {

inline constexpr char kAccountKey[] = "evr|account";
inline constexpr char kDownloadKey[] = "evr|download";  // a member's own: how far its download of assets is, 0..100
inline constexpr char kPlatformKey[] = "evr|platform";
inline constexpr char kPlaceKey[] = "evr|matchtype";    // as text: 64 bits
inline constexpr char kServerPlaceKey[] = "matchtype";
inline constexpr char kExactKey[] = "evr|exact";
inline constexpr char kStatusKey[] = "mm|status";
inline constexpr char kGameTypeKey[] = "mm|gametype";
inline constexpr std::size_t kMaxShared = 4096;  // Atlas refuses more (snsPartyDataMaxBytes)
// CNSLobby's status as the game's MatchmakingStatus reads it: 4 to 6 are a search, 0xb is none (the game's default).
inline constexpr std::int64_t kSearchFirst = 4, kSearchLast = 6, kNoSearch = 0xb;

// CSymbol64 of the match types (evr/symbol.h; the test checks them against their names).
inline constexpr std::array<std::uint64_t, 3> kSocialTypes = {0x042d9cf9cfddcf76, 0x305d6e37c1589c45, 0x163956e6e431e617};
inline constexpr std::array<std::uint64_t, 8> kMatchTypes = {0xcb60a4de7e1caf73, 0x09990965f4db8c03, 0xd53a9c73b8b2c760,
                                                             0xd54d62c40852c2f9, 0x3d5c3976578a321a, 0x33bbf6842df97a3f,
                                                             0x6b44ed1ad5234fbc, 0xea8d9b0bbdaa1c6a};

inline std::string DumpShared(const nlohmann::json& j) {
  return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

/// Our data as it is sent: with our account number (0: not known, or not a member's data) and exact copies of every
/// number a double cannot hold, and while we download assets how far that is (0..100; -1: nothing to say). `json` as it is when it is no object or would grow past what Atlas takes.
/// `platform` and `place` (a match type, ~0: the main menu) as in party_members.h; 0: not known.
inline std::string ForSending(const std::string& json, std::uint64_t account, int download = -1, std::uint64_t platform = 0,
                              std::uint64_t place = 0) {
  nlohmann::json j = nlohmann::json::parse(json, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return json;
  j.erase(kAccountKey);
  j.erase(kExactKey);
  j.erase(kDownloadKey);
  j.erase(kPlatformKey);
  j.erase(kPlaceKey);
  nlohmann::json exact = nlohmann::json::object();
  constexpr std::int64_t kWhole = std::int64_t{1} << 53;
  for (const auto& [key, value] : j.items()) {
    if (value.is_number_unsigned()) {
      const auto v = value.get<std::uint64_t>();
      if (v > static_cast<std::uint64_t>(kWhole)) exact[key] = std::to_string(v);
    } else if (value.is_number_integer()) {
      const auto v = value.get<std::int64_t>();
      if (v < -kWhole) exact[key] = std::to_string(v);
    }
  }
  if (!exact.empty()) j[kExactKey] = exact;
  if (account != 0) j[kAccountKey] = std::to_string(account);
  if (account != 0 && platform != 0) j[kPlatformKey] = platform;
  if (place != 0) j[kPlaceKey] = std::to_string(static_cast<std::int64_t>(place));
  if (download >= 0) j[kDownloadKey] = download;
  std::string out = DumpShared(j);
  return out.size() <= kMaxShared ? out : json;
}

struct Received {
  std::string json;           // for the game
  std::uint64_t account = 0;  // the member's game account number; 0: their runtime does not say
  int download = -1;          // how far the member's download of assets is, 0..100; -1: none
  std::uint64_t platform = 0;  // the account's platform code; 0: not said
  std::uint64_t place = 0;     // the match type the member is in, ~0: the main menu; 0: not said
  std::uint64_t server = 0;    // the same as the server says it, and
  std::uint64_t own = 0;       // as the member's runtime does (MemberPlaces)
};

/// A member's data with the match type that counts (MemberPlaces) where the server's stood: the game keeps the leader
/// from searching while any member's is a match.
inline std::string WithPlace(const std::string& json, std::uint64_t place) {
  if (place == kPlaceUnknown) return json;
  nlohmann::json j = nlohmann::json::parse(json, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return json;
  const auto at = j.find(kServerPlaceKey);
  if (at == j.end() || !at->is_number()) return json;
  *at = static_cast<std::int64_t>(place);
  return DumpShared(j);
}

/// The old leader's party data as the new leader goes on with it: that leader's search is over.
inline std::string TakenOver(const std::string& json) {
  nlohmann::json j = nlohmann::json::parse(json, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return "{}";
  const auto status = j.find(kStatusKey);
  if (status != j.end() && status->is_number()) {
    const double s = status->get<double>();
    if (s >= kSearchFirst && s <= kSearchLast) *status = kNoSearch;
  }
  return DumpShared(j);
}

/// What another member shared, as the game gets it (see the top of this file).
inline Received FromParty(const std::string& json) {
  Received out{json, 0, -1, 0, 0, 0, 0};
  nlohmann::json j = nlohmann::json::parse(json, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return out;

  if (const auto a = j.find(kAccountKey); a != j.end()) {
    if (a->is_string()) {
      const std::string text = a->get<std::string>();
      if (!text.empty() && text.size() <= 20 && text.find_first_not_of("0123456789") == std::string::npos)
        out.account = std::strtoull(text.c_str(), nullptr, 10);
    }
    j.erase(a);
  }

  if (const auto p = j.find(kPlatformKey); p != j.end()) {
    if (p->is_number()) {
      const double code = p->get<double>();
      if (code >= 1 && code <= 31) out.platform = PlatformOf(static_cast<std::uint64_t>(code));
    }
    j.erase(p);
  }

  if (const auto s = j.find(kServerPlaceKey); s != j.end() && s->is_number()) {
    if (s->is_number_integer()) out.place = static_cast<std::uint64_t>(s->get<std::int64_t>());
    const double got = s->get<double>();
    if (got == -1) out.place = kNowhere;
    for (const std::uint64_t t : kSocialTypes)
      if (static_cast<double>(static_cast<std::int64_t>(t)) == got) out.place = t;
    for (const std::uint64_t t : kMatchTypes)
      if (static_cast<double>(static_cast<std::int64_t>(t)) == got) out.place = t;
    out.server = out.place;
  }
  if (const auto s = j.find(kPlaceKey); s != j.end()) {
    if (s->is_string()) {
      const nlohmann::json type = nlohmann::json::parse(s->get<std::string>(), nullptr, false);
      if (type.is_number_integer()) out.place = out.own = static_cast<std::uint64_t>(type.get<std::int64_t>());
    }
    j.erase(s);
  }

  if (const auto d = j.find(kDownloadKey); d != j.end()) {
    if (d->is_number()) {
      const double percent = d->get<double>();
      if (percent >= 0 && percent <= 100) out.download = static_cast<int>(percent);
    }
    j.erase(d);
  }

  // The exact copy counts only where it is the same number: the server writes some keys itself.
  if (const auto e = j.find(kExactKey); e != j.end()) {
    const nlohmann::json exact = *e;
    j.erase(e);
    if (exact.is_object())
      for (const auto& [key, value] : exact.items()) {
        const auto at = j.find(key);
        if (at == j.end() || !at->is_number() || !value.is_string()) continue;
        const nlohmann::json number = nlohmann::json::parse(value.get<std::string>(), nullptr, false);
        if (number.is_number_integer() && number.get<double>() == at->get<double>()) *at = number;
      }
  }

  const auto type = j.find(kGameTypeKey);
  if (type != j.end() && type->is_number()) {
    bool social = false;
    const double got = type->get<double>();
    for (const std::uint64_t t : kSocialTypes)
      if (static_cast<double>(static_cast<std::int64_t>(t)) == got) {
        *type = static_cast<std::int64_t>(t);
        social = true;
      }
    for (const std::uint64_t t : kMatchTypes)
      if (static_cast<double>(static_cast<std::int64_t>(t)) == got) *type = static_cast<std::int64_t>(t);
    const auto status = j.find(kStatusKey);
    if (social && status != j.end() && status->is_number()) {
      const double s = status->get<double>();
      if (s >= kSearchFirst && s <= kSearchLast) *status = kNoSearch;
    }
  }
  out.json = DumpShared(j);
  return out;
}

}  // namespace evr_party
