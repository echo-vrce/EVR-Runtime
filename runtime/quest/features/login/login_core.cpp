// Platform-free sign-in logic (login_core.h).
#include "features/login/login_core.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

#include <nlohmann/json.hpp>

#include "features/social/social_token.h"

namespace evr::quest::login {
namespace {

using nlohmann::json;

constexpr int kPollEvery = 4;         // seconds between polls of a code on offer
constexpr int kRenewBefore = 300;     // renew this long before the access token ends
constexpr int kIdle = 30;
constexpr std::size_t kMaxToken = 4096;

std::string Str(const json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}
std::int64_t Int(const json& j, const char* key, std::int64_t fallback) {
    const auto it = j.find(key);
    return it != j.end() && it->is_number_integer() ? it->get<std::int64_t>() : fallback;
}
bool PlainToken(const std::string& t) {  // what may go into a header line
    if (t.size() < 8 || t.size() > kMaxToken) return false;
    return std::all_of(t.begin(), t.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_' || c == '=' || c == '~' ||
               c == '+' || c == '/';
    });
}
bool CodeOk(const std::string& c) {
    return c.size() >= 4 && c.size() <= 8 &&
           std::all_of(c.begin(), c.end(), [](char x) { return std::isalnum(static_cast<unsigned char>(x)); });
}
std::string QueryEscape(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '-' || c == '_' || c == '.' || c == '~') o += c;
        else (o += '%', o += hex[u >> 4], o += hex[u & 15]);
    }
    return o;
}
std::string Origin(const std::string& url) {  // scheme://host[:port]
    const std::size_t s = url.find("://");
    if (s == std::string::npos) return "";
    return url.substr(0, url.find('/', s + 3));
}
std::string HostOf(const std::string& url) {
    std::string o = Origin(url);
    if (o.empty()) return "";
    o = o.substr(o.find("://") + 3);
    return o.substr(0, o.find(':'));
}
int Backoff(int failures) { return std::min(300, 5 << std::min(failures, 6)); }

}  // namespace

std::string DefaultGameConfig() {
    return R"({
  "apiservice_host": "http://global.echovrce.com:80/api",
  "configservice_host": "ws://global.echovrce.com:80/config",
  "loginservice_host": "ws://global.echovrce.com:80/login",
  "matchingservice_host": "ws://global.echovrce.com:80/matching",
  "serverdb_host": "ws://global.echovrce.com:80/serverdb",
  "transactionservice_host": "ws://global.echovrce.com:80/transaction",
  "publisher_lock": "echovrce"
}
)";
}

std::string OldDefaultGameConfig() {
    json c;
    c["apiservice_host"] = "https://g.echovrce.com";
    c["configservice_host"] = "ws://g.echovrce.com:80/config";
    c["loginservice_host"] = "ws://g.echovrce.com:80/login";
    c["matchingservice_host"] = "ws://g.echovrce.com:80/matching";
    c["transactionservice_host"] = "ws://g.echovrce.com:80/transaction";
    c["serverdb_host"] = "ws://g.echovrce.com:80/serverdb";
    c["publisher_lock"] = "echovrce";
    return c.dump(2) + "\n";
}

ConfigView ReadConfig(const std::string& text) {
    ConfigView v;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return v;
    v.parsed = true;
    const social::GameConfig g = social::ParseGameConfig(text);
    v.passwordLogin = g.HasLogin();
    if (!v.passwordLogin && j.contains("login_host")) {  // the older key the game reads first
        json k;
        k["loginservice_host"] = j["login_host"];
        v.passwordLogin = social::ParseGameConfig(k.dump()).HasLogin();
    }
    v.httpKey = Str(j, "nevr_http_key");
    if (v.httpKey.empty()) v.httpKey = Str(j, "http_key");
    v.apiHost = Origin(g.base);
    return v;
}

std::string RedirectApi(const std::string& gameUrl, const std::string& apiHost) {
    if (apiHost.empty()) return "";
    const std::string host = HostOf(gameUrl);
    static const std::string kOld = "readyatdawn.com";
    const bool dead = host.size() >= kOld.size() && host.compare(host.size() - kOld.size(), kOld.size(), kOld) == 0;
    const bool lan = host.compare(0, 8, "192.168.") == 0 || host.compare(0, 3, "10.") == 0;
    const bool builtIn = host == "g.echovrce.com";  // what the kit writes into libr15 (quest/kit/make_table.py)
    if (!dead && !lan && !builtIn) return "";
    if (HostOf(apiHost) == host) return "";
    return apiHost + "/api";
}

std::string EncodeStored(const Stored& s) {
    json j;
    j["refresh_token"] = s.refresh;
    j["access_token"] = s.access;
    j["access_until"] = s.accessUntil;
    j["refresh_until"] = s.refreshUntil;
    return j.dump();
}

Stored DecodeStored(const std::string& text) {
    Stored s;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return s;
    s.refresh = Str(j, "refresh_token");
    s.access = Str(j, "access_token");
    s.accessUntil = Int(j, "access_until", 0);
    s.refreshUntil = Int(j, "refresh_until", 0);
    if (!PlainToken(s.refresh)) return Stored();
    if (!PlainToken(s.access)) s.access.clear(), s.accessUntil = 0;
    return s;
}

std::uint64_t AccountOfToken(const std::string& jwt) {
    const std::size_t a = jwt.find('.');
    const std::size_t b = a == std::string::npos ? a : jwt.find('.', a + 1);
    if (b == std::string::npos) return 0;
    std::string out;
    std::uint32_t acc = 0;
    int bits = 0;
    for (std::size_t i = a + 1; i < b; ++i) {
        const char c = jwt[i];
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '-' || c == '+') v = 62;
        else if (c == '_' || c == '/') v = 63;
        else if (c == '=') break;
        else return 0;
        acc = (acc << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((acc >> bits) & 0xff);
        }
    }
    const json j = json::parse(out, nullptr, false);
    if (!j.is_object()) return 0;
    const auto vars = j.find("vrs");  // Nakama's SessionTokenClaims: uid, usn, vrs, exp
    if (vars == j.end() || !vars->is_object()) return 0;
    return social::ParseAccountId(Str(*vars, "did"));
}

const char* PhaseName(Phase p) {
    switch (p) {
        case Phase::kOff: return "off";
        case Phase::kSignedIn: return "signed in";
        case Phase::kRenewing: return "renewing";
        case Phase::kCode: return "code on offer";
        case Phase::kNoCode: return "not signed in";
    }
    return "?";
}

void Session::Start(const std::string& apiBase, const std::string& httpKey, const Stored& stored, std::int64_t now) {
    std::lock_guard<std::mutex> lock(mutex_);
    base_ = apiBase;
    key_ = httpKey;
    s_ = stored;
    if (s_.refreshUntil != 0 && s_.refreshUntil <= now) s_ = Stored();
    account_ = AccountOfToken(s_.access);
    if (account_ == 0) account_ = AccountOfToken(s_.refresh);
    code_.clear();
    codeUntil_ = retryAt_ = 0;
    failures_ = 0;
    want_ = false;
    usable_ = !base_.empty() && (!key_.empty() || !s_.refresh.empty());
}

bool Session::TakePair(const std::string& body, std::int64_t now) {  // locked
    const json j = json::parse(body, nullptr, false);
    if (!j.is_object()) return false;
    const std::string access = Str(j, "access_token"), refresh = Str(j, "refresh_token");
    if (!PlainToken(access) || !PlainToken(refresh)) return false;
    s_.access = access;
    s_.refresh = refresh;
    s_.accessUntil = now + std::max<std::int64_t>(60, Int(j, "expires_in", 3600));
    s_.refreshUntil = now + std::max<std::int64_t>(3600, Int(j, "refresh_token_expires_in", 30 * 24 * 3600));
    const std::uint64_t did = AccountOfToken(access);
    if (did != 0) account_ = did;
    code_.clear();
    codeUntil_ = 0;
    failures_ = 0;
    retryAt_ = 0;
    return true;
}

int Session::Step(std::int64_t now, const PostFn& post, bool* save) {
    *save = false;
    std::string base, key, refresh, access, code;
    enum { kRefresh, kPoll, kRequest } what;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!usable_) return kIdle;
        if (now < retryAt_) return static_cast<int>(std::min<std::int64_t>(retryAt_ - now, kIdle));
        if (!s_.refresh.empty()) {
            if (now < s_.accessUntil - kRenewBefore && !s_.access.empty())
                return static_cast<int>(std::min<std::int64_t>(s_.accessUntil - kRenewBefore - now, kIdle));
            what = kRefresh;
        } else if (!code_.empty() && now < codeUntil_) {
            what = kPoll;
        } else if (want_ && !key_.empty()) {
            code_.clear();
            what = kRequest;
        } else {
            code_.clear();
            return kIdle;
        }
        base = base_, key = key_, refresh = s_.refresh, access = now < s_.accessUntil ? s_.access : "", code = code_;
    }
    const std::string rpc = base + "/v2/rpc/device/auth/" +
                            (what == kRefresh ? "refresh" : what == kPoll ? "poll" : "request") + "?unwrap" +
                            (key.empty() ? "" : "&http_key=" + QueryEscape(key));
    json body = json::object();
    if (what == kRefresh) body["refresh_token"] = refresh;
    if (what == kPoll) body["code"] = code;
    // Without an HTTP key a still valid access token is what lets a renewal through.
    const HttpReply r = post(rpc, key.empty() ? access : std::string(), body.dump());

    std::lock_guard<std::mutex> lock(mutex_);
    const json j = json::parse(r.body, nullptr, false);
    if (r.ok && r.status == 200 && j.is_object()) {
        if (what == kRefresh) {
            if (TakePair(r.body, now)) return *save = true, kIdle;
        } else if (what == kPoll) {
            const std::string st = Str(j, "status");
            if (st == "verified" && TakePair(r.body, now)) return *save = true, kIdle;
            if (st == "pending") return failures_ = 0, kPollEvery;
            if (st == "expired") return code_.clear(), 1;
        } else {
            const std::string c = Str(j, "code");
            if (CodeOk(c)) {
                code_ = c;
                codeUntil_ = now + std::max<std::int64_t>(30, Int(j, "expires_in", 300));
                failures_ = 0;
                return kPollEvery;
            }
        }
    }
    // The server says the refresh token itself is no good (its RPC error, not a missing key: that is 401 with "HTTP
    // key"): forget it and start over with a code. Anything else (no network, 5xx, a busy server) keeps it.
    if (what == kRefresh && r.ok && (r.status == 401 || r.status == 400) &&
        r.body.find("refresh token") != std::string::npos) {
        s_ = Stored();
        account_ = 0;
        *save = true;
        return 1;
    }
    const int wait = Backoff(failures_++);
    retryAt_ = now + wait;
    return std::min(wait, kIdle);
}

void Session::WantCode(bool want) {
    std::lock_guard<std::mutex> lock(mutex_);
    want_ = want;
}

std::string Session::Access(std::int64_t now) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return now + 10 < s_.accessUntil ? s_.access : std::string();
}
std::uint64_t Session::Account() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return s_.refresh.empty() ? 0 : account_;
}
std::string Session::Code(std::int64_t now) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return now + 5 < codeUntil_ ? code_ : std::string();
}
Phase Session::Where() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!usable_) return Phase::kOff;
    if (!s_.refresh.empty()) return s_.access.empty() ? Phase::kRenewing : Phase::kSignedIn;
    return code_.empty() ? Phase::kNoCode : Phase::kCode;
}
bool Session::RenewalDue(std::int64_t now) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return usable_ && !s_.refresh.empty() && now + 10 >= s_.accessUntil;
}
Stored Session::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return s_;
}
void Session::DropAccess() {
    std::lock_guard<std::mutex> lock(mutex_);
    s_.access.clear();
    s_.accessUntil = 0;
    retryAt_ = 0;
}

std::string ServerLinkCode(const std::string& t) {
    const std::size_t a = t.find(">>>");
    if (a == std::string::npos) return "";
    const std::size_t b = t.find("<<<", a);
    if (b == std::string::npos) return "";
    std::string code;
    for (std::size_t i = a + 3; i < b; ++i)
        if (!std::isspace(static_cast<unsigned char>(t[i]))) code += t[i];
    return CodeOk(code) ? code : "";
}

bool NeedsWebSignIn(const std::string& t) {
    std::string flat;  // the server wraps its text at 60 columns
    for (const char c : t) flat += c == '\n' ? ' ' : c;
    return flat.find("requires password authentication") != std::string::npos ||
           flat.find("requires password  authentication") != std::string::npos;
}

std::string LinkPage(const std::string& serverText, const std::string& webCode, bool signedIn) {
    const std::string discord = ServerLinkCode(serverText);
    const bool web = NeedsWebSignIn(serverText);
    if (discord.empty() && !web) return "";
    if (signedIn) return "YOU ARE SIGNED IN\nRestart Echo VR to play";
    if (!webCode.empty()) {
        std::string s = "SIGN IN TO PLAY\nGo to echovrce.com/device and enter   " + webCode;
        if (!discord.empty()) s += "\nor in Discord use   /link " + discord;
        return s + "\nthen restart Echo VR";
    }
    if (!discord.empty()) return "SIGN IN TO PLAY\nIn the EchoVRCE Discord use   /link " + discord + "\nthen restart Echo VR";
    return "THIS ACCOUNT HAS A PASSWORD\nNo website sign-in code right now. Try again later, or put\nyour Discord ID and password in config.json,\nthen restart Echo VR";
}

bool IsLoginRequest(const std::string& r) {
    if (r.compare(0, 4, "GET ") != 0) return false;
    const std::size_t end = r.find("\r\n");
    std::string path = r.substr(4, end == std::string::npos ? std::string::npos : end - 4);
    path = path.substr(0, path.find_first_of(" ?"));
    while (!path.empty() && path.back() == '/') path.pop_back();
    static const std::string kTail = "/login";
    return path.size() >= kTail.size() && path.compare(path.size() - kTail.size(), kTail.size(), kTail) == 0;
}

std::string WithBearer(const std::string& r, const std::string& token) {
    if (!PlainToken(token) || r.compare(0, 4, "GET ") != 0) return r;
    const std::size_t end = r.find("\r\n");
    if (end == std::string::npos || r.find("\r\n\r\n") == std::string::npos) return r;
    std::string low = r;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (low.find("\r\nauthorization:") != std::string::npos) return r;
    return r.substr(0, end + 2) + "Authorization: Bearer " + token + "\r\n" + r.substr(end + 2);
}

}  // namespace evr::quest::login
