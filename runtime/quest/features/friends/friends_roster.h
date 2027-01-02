// The FRIENDS panel's roster on the Quest: the platform-free part, tested off the headset.
//
// The panel's data model is evr_social::Roster (runtime/src/social/social.h), which the shared panel code reads
// (menu_friends_pack.cpp, menu_friends_profile.cpp). On PC it is filled by social_pc.cpp from Atlas's
// GET <base>/v2/friend?limit=100&state=0 with the player's Bearer token. This file is the same request and the same
// parse, with the HTTP function passed in, so a test can hand it a stand-in server and the Quest hands it evr::Http.
//
// What differs from PC, on purpose:
//   - the base address is NOT read from the game's config (on Quest that file holds the player's password and the
//     runtime never reads it): it is one line in a file the owner places, absent by default; with no address there is
//     no request at all;
//   - the reply has a size cap (kMaxReplyBytes, passed to evr::Http) and a friend-count cap (kMaxFriends);
//   - no token source exists on Quest yet: with none, there is no request either.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "evr/core.h"
#include "social/social.h"

namespace evr::quest::friends {

// The friend list reply. Atlas sends each friend's whole metadata: about 8.6 KB a friend (180034 bytes for 21, a player's log,
// 2026-12-29). With 256 KB everyone with some 30 friends had an empty list.
inline constexpr std::size_t kMaxReplyBytes = 4u * 1024u * 1024u;
inline constexpr std::size_t kMaxFriends = 100;              // the request's own limit=100
inline constexpr std::size_t kMaxAddressChars = 200;
inline constexpr std::size_t kMaxNameChars = 64;

/// The one service address line of the address file: trimmed; "" unless it is http:// or https:// followed by a host,
/// at most kMaxAddressChars, with no space, quote or control character. A trailing '/' is dropped.
std::string ParseServiceAddress(const std::string& fileContents);

enum class FetchStatus {
    kOk,
    kNoAddress,   // no request made
    kNoToken,     // no request made
    kUnreachable, // transfer did not complete (or exceeded the size cap: see kTooBig)
    kTooBig,      // the reply passed kMaxReplyBytes
    kBadStatus,   // completed, status != 200
    kMalformed,   // 200 but not the expected JSON
};
const char* FetchStatusName(FetchStatus s);

/// The parse of GET /v2/friend (social_pc.cpp FetchRoster): mutual friends only (state 0), an entry without a user id
/// skipped, display_name else username (cut to kMaxNameChars), online first then by lower-case name, at most
/// kMaxFriends. False (and `out` untouched) when the body is not a JSON object with a "friends" array.
bool ParseFriendList(const std::string& body, evr_social::Roster* out, std::size_t* skipped);

using HttpFn = std::function<evr::HttpReply(const char* method, const std::string& url, const std::string& bearer,
                                            const std::string& payload, std::size_t maxBytes)>;

struct FetchResult {
    FetchStatus status = FetchStatus::kNoAddress;
    long httpStatus = 0;
    std::size_t bytes = 0;
    std::size_t skipped = 0;
    int requests = 0;  // how many requests were made (0 or 1)
};

/// One roster fetch. `base` from ParseServiceAddress, `token` the player's token ("" = none). Makes no request when
/// either is empty. On kOk `out` holds the new roster.
FetchResult FetchRoster(const std::string& base, const std::string& token, const HttpFn& http, evr_social::Roster* out);

/// The path and query the panel's roster request uses (the PC's, social_pc.cpp:150).
inline constexpr const char* kFriendListPath = "/v2/friend?limit=100&state=0";

}  // namespace evr::quest::friends
