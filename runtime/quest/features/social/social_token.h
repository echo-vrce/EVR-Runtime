// The runtime's own sign-in on the Quest, platform-free part (tested on its own): the settings files' formats and the
// token cache ported from runtime/src/social/social_pc.cpp (Token(): POST <base>/evr/runtime/token with
// {"discord_id","password"}, reply {"access_token","expires_in"}, refreshed kTokenMarginS before expiry, retried after
// kTokenRetryMs on a failure).
//
// As on PC, the default source is the GAME's config.json (ParseGameConfig; read only with `evr-on-social`, lane B14);
// the runtime's own files override it for tests (README "Token source"). Nothing here logs a token, a password, an
// address or an account id (only lengths and counts).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace evr::quest::social {

constexpr std::uint64_t kTokenNoRouteRetryMs = 600000;  // a server without the route
constexpr std::uint64_t kTokenRetryMs = 60000;  // social_pc.cpp
constexpr std::uint64_t kTokenMarginS = 120;    // social_pc.cpp
constexpr std::size_t kMaxTokenBytes = 8192;
constexpr std::size_t kTokenReplyMax = 64 * 1024;  // social_pc.cpp evr::Http(..., 64 * 1024)

/// `evr-social-service`: one line, the service's base URL. Accepted: https://<host>[:port][/path], and for stand-ins
/// only http://127.0.0.1[:port][/path]. Trailing '/' removed (social_pc.cpp). Anything else: "".
std::string ParseServiceAddress(const std::string& fileContents);

/// `evr-social-token`: one line, a token issued to this player (printable ASCII, no spaces, 8..8192 bytes). Else "".
std::string ParseTokenFile(const std::string& fileContents);

/// `evr-social-login`: line 1 the account's discord id (decimal, 1..20 digits), line 2 the password (any bytes but
/// CR/LF, non-empty). False when either is missing or malformed.
bool ParseLoginFile(const std::string& fileContents, std::string* discordId, std::string* password);

/// `evr-social-account`, or line 1 of the login file: the decimal account id, 0 when malformed (social_pc.cpp
/// AccountId's rule: at most 20 digits).
std::uint64_t ParseAccountId(const std::string& text);

/// The GAME's own config file (owner's decision 2026-12-20T19:59Z: read as the PC runtime reads it). Parsed exactly as
/// social_pc.cpp ReadConfig (:72-96): `apiservice_host` (trailing '/' removed) is the service base; `loginservice_host`
/// is a URL whose query holds `discordid` (else `discord_id`) and `password`, URL-decoded. Quest addition: the base
/// must be http:// or https:// with a plain host[:port][/path] (the game's own service URLs are plain http; the
/// runtime's override files keep the stricter ParseServiceAddress rule). Nothing here logs a field.
struct GameConfig {
    bool present = false;  // the file had any bytes
    bool parsed = false;   // it was a JSON object
    std::string base;      // "" = absent or not a usable address
    std::string discordId; // never logged
    std::string password;  // never logged
    bool HasLogin() const { return !discordId.empty() && !password.empty(); }
};
GameConfig ParseGameConfig(const std::string& fileContents);

/// The game's config path from the loader's EVR folder: `<media>/<pkg>/files/EVR` -> `<media>/<pkg>/config.json`, the
/// file libr15's CR15NetGame::LoadLocalConfig opens (README "Where the game config is"). "" when `root` does not end
/// in `/files/EVR` (then the game config is not used).
std::string GameConfigPathFromRoot(const std::string& root);

/// The HTTP call the cache makes; status 0 / ok false = unreachable.
struct HttpReply {
    bool ok = false;
    long status = 0;
    std::string body;
};
using HttpFn = std::function<HttpReply(const std::string& url, const std::string& jsonBody, std::size_t maxBytes)>;

/// Whether a refusal comes from a server without /evr/runtime/token. Such a server answers for any unknown path:
/// Nakama's "Auth token or HTTP key required" (code 16) under /api, "Upgrade header required" at the root, or 404.
/// Atlas itself answers "invalid credentials" to a wrong password.
bool NoTokenRoute(const HttpReply& reply);

enum class TokenEvent {
    kNone,          // nothing new to say
    kCached,        // a valid cached token was returned
    kRetryWait,     // inside the retry window after a failure: ""
    kNotLoggedIn,   // the server has no login with our key (yet): "", asked again soon
    kNoCredentials, // no base or no credentials: "" (retry window starts)
    kIssued,        // a new token was issued
    kRequestFailed, // non-200 or unreachable
    kNotOnServer,   // the server has no /evr/runtime/token: no friends, invites or party names there
    kReplyUnreadable,
};
const char* TokenEventName(TokenEvent e);

/// social_pc.cpp's TokenState + Token() without the platform: the clock and HTTP are passed in.
class TokenCache {
public:
    /// Blocking (HTTP). `nowMs` a monotonic clock. Returns "" when there is no token; `*event` what happened.
    std::string Get(std::uint64_t nowMs, const std::string& base, const std::string& discordId,
                    const std::string& password, const HttpFn& http, TokenEvent* event, long* httpStatus);
    /// The same with the key of the game's login (social/login_key.h) instead of a password.
    std::string GetByLogin(std::uint64_t nowMs, const std::string& base, const HttpFn& http, TokenEvent* event, long* httpStatus);
    /// The player's Discord id as the reply to a login key has it, else 0. Never waits.
    std::uint64_t Account() const { return account_.load(); }
    /// The token if there is a valid one, "" otherwise and while a request runs. Never waits: for the game's thread.
    std::string Ready(std::uint64_t nowMs);
    std::uint64_t ExpiresAtMs() const { return expiresAtMs_; }
    void Clear();

private:
    std::string Exchange(std::uint64_t now, const std::string& base, const std::string& body, const HttpFn& http, bool byLogin,
                         TokenEvent* event, long* httpStatus);
    std::mutex mutex_;
    std::atomic<std::uint64_t> account_{0};
    std::string access_;
    std::uint64_t expiresAtMs_ = 0;
    std::uint64_t retryAtMs_ = 0;
};

}  // namespace evr::quest::social
