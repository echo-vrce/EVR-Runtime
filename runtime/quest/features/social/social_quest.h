// The runtime's own sign-in on the Quest (lane Y1): where the token for the community service comes from.
// PC: runtime/src/social/social_pc.cpp (Token, ServiceBase, AccountId). The rest of runtime/src/social/social.h (the
// roster, CallRpc, InviteToParty) is defined on the Quest by features/friends/friends_quest.cpp; this folder supplies
// the token it waits for (friends::SetTokenSource) and the account id parties need.
//
// EVERYTHING here leads to a request, so all of it is OFF by default:
//   no `evr-on-social` in the EVR folder        -> Token() is always "" and nothing is read beyond the switch check;
//   switch, but no token source configured      -> "" and that is logged once.
// Token sources, first that gives one wins (README "Token source"; owner's decision 2026-12-20T19:59Z: the game's
// config is the default, as on PC; the runtime's own files are overrides for testing):
//   1. `evr-social-token`    a token issued to this player, one line (nothing is sent to get it);
//   2. `evr-social-login` + `evr-social-service`  discord id + password in the runtime's own file, exchanged at
//                            POST <evr-social-service>/evr/runtime/token exactly as on PC;
//   3. the game's config.json (`<media>/<pkg>/config.json`): apiservice_host + the discordid/password of
//                            loginservice_host, the same exchange (social_pc.cpp:72-96, :313-342);
//   4. the web session of features/login (SetSessionSource): a fresh install's source, no password anywhere;
//   5. the game's own login (social/login_key.h): a player linked with the server's code, no password and no web session;
//   6. `evr-social-gametoken` (an empty file) -> the token the GAME holds after its own login (the environment global
//                            CNSLoggedInUserAccessToken, F1's candidate); not known to be accepted by the service.
// The service base for every feature: `evr-social-service`, else the game config's apiservice_host.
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
    bool gameConfig = false;  // the game's config.json had bytes (read only with evr-on-social)
    bool gameConfigLogin = false;  // it held a discord id + password in loginservice_host
    bool gameToken = false;   // evr-social-gametoken present and the pins resolved
    bool accountId = false;   // an account id is known (evr-social-account, the login file, or the game config)
    const char* source = "none";  // the token source that will be tried first (a name only)
};

/// `root` the loader's EVR folder; `libr15Bias` module::Module::bias of libr15 after game.cpp identified it (0 = the
/// game-token source is not available). With `evr-on-social` absent nothing but the switch is checked. Otherwise the
/// runtime's own files in `root` and the game's config (GameConfigPathFromRoot(root), or `gameConfigPath`; "" = none)
/// are read. Call once, before Token().
InstallResult Install(const std::string& root, std::uint64_t libr15Bias);
InstallResult Install(const std::string& root, std::uint64_t libr15Bias, const std::string& gameConfigPath);

/// Tests only: every file Install reads goes through `reader` (nullptr = the platform's ReadFile).
void SetFileReaderForTest(std::string (*reader)(const std::string&));

/// The player's web session (features/login: a code entered at echovrce.com/device), used when no file and no config
/// password gives a token. Both are called often and must not block. Set once, before Install.
void SetSessionSource(std::string (*token)(), std::uint64_t (*account)());

/// A valid token or "". It may block on HTTP, except on the game's thread (GameThread): there only a token that is
/// ready is given. The friends folder's SetTokenSource takes this.
std::string Token();

/// The same, but it never waits for a request, on any thread. For everything the game calls: it runs its menu scripts on
/// its task threads too, and its main thread waits for those (Quest 3, 2026-12-22: 112 ms every minute).
std::string TokenNow();

/// The calling thread draws the game: a request there cost a 97 ms frame every minute (Quest 3, 2026-12-22).
void GameThread();

/// The base URL from evr-social-service, "" when absent (or stage B off).
std::string ServiceBase();

/// The player's account id for the party protocol (Atlas's party ids are discord ids, party_rules.h PlayerUuid), 0 when
/// unknown or stage B off. Never logged.
std::uint64_t AccountId();

}  // namespace evr::quest::social
