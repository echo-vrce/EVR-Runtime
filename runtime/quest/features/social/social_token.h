// The runtime's own sign-in on the Quest, platform-free part (tested on its own): the settings files' formats and the
// token cache ported from runtime/src/social/social_pc.cpp (Token(): POST <base>/evr/runtime/token with
// {"discord_id","password"}, reply {"access_token","expires_in"}, refreshed kTokenMarginS before expiry, retried after
// kTokenRetryMs on a failure).
//
// Quest difference (README "Token source"): the PC reads the discord id and password out of the GAME's config.json.
// On the Quest that file is never read. The credentials come from a separate file of the runtime's own
// (`evr-social-login`), or a ready token from `evr-social-token`; nothing here logs a token, a password, an address or
// an account id (only lengths and counts).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace evr::quest::social {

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

/// The HTTP call the cache makes; status 0 / ok false = unreachable.
struct HttpReply {
    bool ok = false;
    long status = 0;
    std::string body;
};
using HttpFn = std::function<HttpReply(const std::string& url, const std::string& jsonBody, std::size_t maxBytes)>;

enum class TokenEvent {
    kNone,          // nothing new to say
    kCached,        // a valid cached token was returned
    kRetryWait,     // inside the retry window after a failure: ""
    kNoCredentials, // no base or no credentials: "" (retry window starts)
    kIssued,        // a new token was issued
    kRequestFailed, // non-200 or unreachable
    kReplyUnreadable,
};
const char* TokenEventName(TokenEvent e);

/// social_pc.cpp's TokenState + Token() without the platform: the clock and HTTP are passed in.
class TokenCache {
public:
    /// Blocking (HTTP). `nowMs` a monotonic clock. Returns "" when there is no token; `*event` what happened.
    std::string Get(std::uint64_t nowMs, const std::string& base, const std::string& discordId,
                    const std::string& password, const HttpFn& http, TokenEvent* event, long* httpStatus);
    std::uint64_t ExpiresAtMs() const { return expiresAtMs_; }
    void Clear();

private:
    std::mutex mutex_;
    std::string access_;
    std::uint64_t expiresAtMs_ = 0;
    std::uint64_t retryAtMs_ = 0;
};

}  // namespace evr::quest::social
