// The runtime's own sign-in on the Quest (lane Y1): where the token for the community service comes from.
// PC: runtime/src/social/social_pc.cpp (Token, ServiceBase, AccountId). The rest of runtime/src/social/social.h (the
// roster, CallRpc, InviteToParty) is defined on the Quest by features/friends/friends_quest.cpp; this folder supplies
// the token it waits for (friends::SetTokenSource) and the account id parties need.
//
// EVERYTHING here leads to a request, so all of it is OFF by default:
//   no `evr-on-social` in the EVR folder        -> Token() is always "" and nothing is read beyond the switch check;
//   switch, but no token source configured      -> "" and that is logged once.
// Token sources, first that gives one wins (README "Token source", an OPEN POINT for the owner):
//   1. `evr-social-token`    a token issued to this player, one line (nothing is sent to get it);
//   2. `evr-social-login`    discord id + password (two lines, the runtime's OWN file, never the game's config.json),
//                            exchanged at POST <evr-social-service>/evr/runtime/token exactly as on PC;
//   3. `evr-social-gametoken` (an empty file) -> the token the GAME holds after its own login (the environment global
//                            CNSLoggedInUserAccessToken, F1's candidate); not known to be accepted by the service.
// No function here logs a token, a password, an address or an account id.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::social {

struct InstallResult {
    bool stageB = false;      // evr-on-social present
    bool address = false;     // evr-social-service holds a valid address
    bool tokenFile = false;   // evr-social-token holds a token
    bool loginFile = false;   // evr-social-login holds an id + password
    bool gameToken = false;   // evr-social-gametoken present and the pins resolved
    bool accountId = false;   // an account id is known (evr-social-account or the login file)
};

/// `root` the loader's EVR folder; `libr15Bias` module::Module::bias of libr15 after game.cpp identified it (0 = the
/// game-token source is not available). Reads only the runtime's own files in `root`. Call once, before Token().
InstallResult Install(const std::string& root, std::uint64_t libr15Bias);

/// Worker threads only (it may block on HTTP): a valid token or "". The friends folder's SetTokenSource takes this.
std::string Token();

/// The base URL from evr-social-service, "" when absent (or stage B off).
std::string ServiceBase();

/// The player's account id for the party protocol (Atlas's party ids are discord ids, party_rules.h PlayerUuid), 0 when
/// unknown or stage B off. Never logged.
std::uint64_t AccountId();

}  // namespace evr::quest::social
