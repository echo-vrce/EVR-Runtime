// Sign-in on the Quest without a password in the config, platform-free part (tested on its own).
//
// A player who just installed has no config.json. The runtime writes one with EchoVRCE's public addresses (no account),
// asks the community server for a DEVICE CODE, and shows it on the game's own login-failed page. The player enters it
// at echovrce.com/device; the runtime then holds a session (a refresh token, kept in the app's private folder) and
//   - adds `Authorization: Bearer <access token>` to the game's login connection: the server signs the player in and
//     links this headset to the account by itself, also when the account has a password (Atlas session_ws.go,
//     evr_pipeline_login.go authenticateSession);
//   - gives the same token to friends, parties, invites and regions (social's session source).
// The code the server itself sends for an unlinked headset (for Discord's /link) is kept on the page beside ours.
//
// RPCs (Atlas evr_device_auth.go): device/auth/request {} -> {code, expires_in}; device/auth/poll {code} -> pending |
// expired | verified + access_token, refresh_token, expires_in; device/auth/refresh {refresh_token} -> a new pair. They
// need no session but do need the server's HTTP key (config.json `nevr_http_key`, else the build's EVR_QUEST_HTTP_KEY).
// Nothing here logs a code, a token, a key, an address or an id.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace evr::quest::login {

// ---- the server address of a fresh install ----

/// What the runtime writes to <media>/<package>/config.json when the file does not exist: EchoVRCE's public addresses
/// for every service the game and the runtime read, and nothing about a player. The same text as the official file,
/// https://github.com/EchoVRCE/echovrce src/config.json: keep it so.
std::string DefaultGameConfig();
/// What the runtime wrote up to 0.11.13. A config.json that still is exactly this becomes DefaultGameConfig(); it is the
/// same server under its other name, so the stored session goes with it.
std::string OldDefaultGameConfig();

/// The HTTP key and whether the file already signs the player in by password (then this feature adds nothing).
struct ConfigView {
    bool parsed = false;
    bool passwordLogin = false;  // loginservice_host (or login_host) carries discordid + password
    std::string httpKey;         // never logged
    std::string apiHost;         // http(s)://host[:port] for the game's hard-coded /api address, "" when unknown
};
ConfigView ReadConfig(const std::string& fileContents);

/// The game's own API address (hard-coded in libr15, no config key): the replacement, or "" to leave it. Only a dead
/// readyatdawn.com address, the kit's own g.echovrce.com, or a private LAN one a test build left behind, is replaced.
std::string RedirectApi(const std::string& gameUrl, const std::string& apiHost);

// ---- the session ----

struct HttpReply {
    bool ok = false;
    long status = 0;
    std::string body;
};
/// POST `body` to `url` with `bearer` ("" = none).
using PostFn = std::function<HttpReply(const std::string& url, const std::string& bearer, const std::string& body)>;

struct Stored {  // what is kept between starts, in the app's private folder
    std::string refresh;
    std::string access;
    std::int64_t accessUntil = 0;   // unix seconds
    std::int64_t refreshUntil = 0;  // unix seconds
    bool operator==(const Stored& o) const {
        return refresh == o.refresh && access == o.access && accessUntil == o.accessUntil && refreshUntil == o.refreshUntil;
    }
};
std::string EncodeStored(const Stored& s);
Stored DecodeStored(const std::string& text);  // empty when unreadable

/// The `did` (Discord id) in a Nakama token's payload, 0 when absent. Not a check of the token: the server does that.
std::uint64_t AccountOfToken(const std::string& jwt);

enum class Phase {
    kOff,       // no address or no HTTP key and nothing stored: the page keeps the server's own text
    kSignedIn,  // an access token is valid
    kRenewing,  // a refresh token is held, the access token has run out
    kCode,      // a device code is shown and polled
    kNoCode,    // no code now (asked again when one is wanted)
};
const char* PhaseName(Phase p);

/// Drives one session. Step() does the HTTP and is called by one worker thread; the getters may be called from any
/// thread and never block on HTTP. Clocks are unix seconds, passed in.
class Session {
public:
    void Start(const std::string& apiBase, const std::string& httpKey, const Stored& stored, std::int64_t now);

    /// Does what is due. Returns the seconds until it wants to be called again. `*save` true when Snapshot() must be
    /// written to storage.
    int Step(std::int64_t now, const PostFn& post, bool* save);

    /// The login-failed page is up (or a feature needs a token): keep a code on offer.
    void WantCode(bool want);

    std::string Access(std::int64_t now) const;  // "" unless valid for another few seconds
    std::uint64_t Account() const;               // Discord id of the session, 0 = none
    std::string Code(std::int64_t now) const;    // "" when none is on offer
    Phase Where() const;
    bool RenewalDue(std::int64_t now) const;     // a refresh token is held and Access() is ""
    Stored Snapshot() const;
    /// The server refused the token on the login connection although it looked valid: renew before the next use.
    void DropAccess();

private:
    bool TakePair(const std::string& body, std::int64_t now);
    mutable std::mutex mutex_;
    std::string base_, key_;
    Stored s_;
    std::uint64_t account_ = 0;
    std::string code_;
    std::int64_t codeUntil_ = 0;
    std::int64_t retryAt_ = 0;
    int failures_ = 0;
    bool want_ = false;
    bool usable_ = false;
};

// ---- the login-failed page (the game splits on '\n' and shows at most four lines) ----

/// The server's own link code in its text ("Your Code is: >>> ABCD <<<", wrapped any way), "" when there is none.
std::string ServerLinkCode(const std::string& serverText);
/// True for the refusal of a headset whose account has a password (a web sign-in is the way in).
bool NeedsWebSignIn(const std::string& serverText);
/// The code under the SIGN IN button (login/sign_in.h), "" for no button. The website takes both kinds. The server's own
/// comes first: it does not run out while the game waits behind the browser, a web code does after five minutes.
std::string ButtonCode(const std::string& serverText, const std::string& webCode);
/// The page's text. `webCode` "" = none on offer. `signedIn`: the code was entered, only a restart is left. Returns ""
/// to keep the server's text (any failure that is not about linking).
std::string LinkPage(const std::string& serverText, const std::string& webCode, bool signedIn);

// ---- the login connection ----

/// The WebSocket upgrade request with an Authorization header added after the request line. Unchanged when it is not a
/// GET request, already has one, or `token` is empty or not a plain token.
std::string WithBearer(const std::string& request, const std::string& token);
/// Whether this upgrade request is the login service's (its path ends in /login, whatever the query).
bool IsLoginRequest(const std::string& request);

/// Atlas answers a login connection whose token it does not take with HTTP 401 before the game says a word (checked
/// against a running Atlas): no login answer ever comes, and the game only tries again. So a second login connection
/// while the first one's token had no answer means the token was refused. Thread-safe.
class BearerWatch {
public:
    /// A login connection is about to be opened. True: the last token went unanswered; drop it and send none this time.
    bool Refused() { return sent_.exchange(false); }
    /// That connection carried a token.
    void Sent() { sent_ = true; }
    /// The login service answered (success or failure). Whether the answered connection carried a token.
    bool Answered() { return sent_.exchange(false); }

private:
    std::atomic<bool> sent_{false};
};

}  // namespace evr::quest::login
