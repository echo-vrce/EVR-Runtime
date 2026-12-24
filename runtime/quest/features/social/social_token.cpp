// Platform-free sign-in logic (social_token.h). Ported from runtime/src/social/social_pc.cpp (Token, AccountId).
#include "features/social/social_token.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include <nlohmann/json.hpp>

#include "social/login_key.h"

namespace evr::quest::social {
namespace {

std::string FirstLine(const std::string& s, std::size_t* next = nullptr) {
    std::size_t end = s.find_first_of("\r\n");
    if (end == std::string::npos) end = s.size();
    if (next) {
        std::size_t n = end;
        if (n < s.size() && s[n] == '\r') ++n;
        if (n < s.size() && s[n] == '\n') ++n;
        *next = n;
    }
    return s.substr(0, end);
}

std::string Trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

bool AllDigits(const std::string& s) {
    return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
}

bool HostPortPathOk(const std::string& rest) {  // after the scheme
    if (rest.empty()) return false;
    for (char c : rest) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u >= 0x7f || c == '?' || c == '#' || c == '@' || c == '\\') return false;
    }
    const std::size_t slash = rest.find('/');
    const std::string hostPort = rest.substr(0, slash);
    if (hostPort.empty()) return false;
    const std::size_t colon = hostPort.find(':');
    if (colon != std::string::npos) {
        const std::string port = hostPort.substr(colon + 1);
        if (!AllDigits(port) || port.size() > 5 || std::atoi(port.c_str()) <= 0 || std::atoi(port.c_str()) > 65535)
            return false;
        if (colon == 0) return false;
    }
    return true;
}

}  // namespace

std::string ParseServiceAddress(const std::string& fileContents) {
    std::string s = Trim(FirstLine(fileContents));
    while (!s.empty() && s.back() == '/') s.pop_back();
    static const std::string kHttps = "https://";
    static const std::string kLocal = "http://127.0.0.1";
    if (s.compare(0, kHttps.size(), kHttps) == 0) return HostPortPathOk(s.substr(kHttps.size())) ? s : "";
    if (s.compare(0, kLocal.size(), kLocal) == 0) {
        const std::string rest = s.substr(kLocal.size());
        if (!rest.empty() && rest[0] != ':' && rest[0] != '/') return "";  // e.g. http://127.0.0.10
        return HostPortPathOk("127.0.0.1" + rest) ? s : "";
    }
    return "";
}

std::string ParseTokenFile(const std::string& fileContents) {
    const std::string t = Trim(FirstLine(fileContents));
    if (t.size() < 8 || t.size() > kMaxTokenBytes) return "";
    for (char c : t) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u >= 0x7f) return "";
    }
    return t;
}

bool ParseLoginFile(const std::string& fileContents, std::string* discordId, std::string* password) {
    std::size_t next = 0;
    const std::string id = Trim(FirstLine(fileContents, &next));
    const std::string pw = next < fileContents.size() ? FirstLine(fileContents.substr(next)) : std::string();
    if (!AllDigits(id) || id.size() > 20 || pw.empty()) return false;
    *discordId = id;
    *password = pw;
    return true;
}

std::uint64_t ParseAccountId(const std::string& text) {
    const std::string id = Trim(FirstLine(text));
    if (!AllDigits(id) || id.size() > 20) return 0;
    return std::strtoull(id.c_str(), nullptr, 10);
}

namespace {

std::string UrlDecode(const std::string& s) {  // social_pc.cpp UrlDecode
    std::string out;
    auto hex = [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; };
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) && hex(s[i + 2])) {
            out.push_back(static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(s[i] == '+' ? ' ' : s[i]);
        }
    }
    return out;
}

std::string QueryValue(const std::string& url, const std::string& key) {  // social_pc.cpp QueryValue
    const std::size_t q = url.find('?');
    if (q == std::string::npos) return "";
    std::size_t at = q + 1;
    while (at < url.size()) {
        std::size_t end = url.find('&', at);
        if (end == std::string::npos) end = url.size();
        const std::string pair = url.substr(at, end - at);
        const std::size_t eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key) return UrlDecode(pair.substr(eq + 1));
        at = end + 1;
    }
    return "";
}

std::string GameServiceAddress(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    for (const char* scheme : {"https://", "http://"}) {
        const std::string sc = scheme;
        if (s.compare(0, sc.size(), sc) == 0) return HostPortPathOk(s.substr(sc.size())) ? s : "";
    }
    return "";
}

}  // namespace

GameConfig ParseGameConfig(const std::string& fileContents) {
    GameConfig c;
    c.present = !fileContents.empty();
    const nlohmann::json j = nlohmann::json::parse(fileContents, nullptr, false);
    if (!j.is_object()) return c;
    c.parsed = true;
    const auto api = j.find("apiservice_host");
    if (api != j.end() && api->is_string()) c.base = GameServiceAddress(api->get<std::string>());
    const auto login = j.find("loginservice_host");
    if (login != j.end() && login->is_string()) {
        const std::string l = login->get<std::string>();
        c.discordId = QueryValue(l, "discordid");
        if (c.discordId.empty()) c.discordId = QueryValue(l, "discord_id");
        c.password = QueryValue(l, "password");
    }
    return c;
}

std::string GameConfigPathFromRoot(const std::string& root) {
    static const std::string kTail = "/files/EVR";
    std::string r = root;
    while (r.size() > 1 && r.back() == '/') r.pop_back();
    if (r.size() <= kTail.size() || r.compare(r.size() - kTail.size(), kTail.size(), kTail) != 0) return "";
    return r.substr(0, r.size() - kTail.size()) + "/config.json";
}

const char* TokenEventName(TokenEvent e) {
    switch (e) {
        case TokenEvent::kNone: return "none";
        case TokenEvent::kCached: return "cached";
        case TokenEvent::kRetryWait: return "retry-wait";
        case TokenEvent::kNotLoggedIn: return "not-logged-in-yet";
        case TokenEvent::kNoCredentials: return "no-credentials";
        case TokenEvent::kIssued: return "issued";
        case TokenEvent::kRequestFailed: return "request-failed";
        case TokenEvent::kNotOnServer: return "not-on-this-server (no friends, invites or party names here)";
        case TokenEvent::kReplyUnreadable: return "reply-unreadable";
    }
    return "?";
}

bool NoTokenRoute(const HttpReply& reply) {
    if (reply.status == 404) return true;
    if (reply.status == 400) return reply.body.find("Upgrade header required") != std::string::npos;
    return reply.status == 401 && reply.body.find("HTTP key required") != std::string::npos;
}

void TokenCache::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    access_.clear();
    expiresAtMs_ = 0;
    retryAtMs_ = 0;
    account_ = 0;
}

std::string TokenCache::Ready(std::uint64_t now) {
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    return lock.owns_lock() && now < expiresAtMs_ ? access_ : std::string();
}

std::string TokenCache::Get(std::uint64_t now, const std::string& base, const std::string& discordId,
                            const std::string& password, const HttpFn& http, TokenEvent* event, long* httpStatus) {
    nlohmann::json body = nlohmann::json::object();
    body["discord_id"] = discordId;
    body["password"] = password;
    return Exchange(now, base, discordId.empty() || password.empty() ? "" : body.dump(), http, false, event, httpStatus);
}

std::string TokenCache::GetByLogin(std::uint64_t now, const std::string& base, const HttpFn& http, TokenEvent* event, long* httpStatus) {
    return Exchange(now, base, "{\"login_key\":\"" + evr_social::login_key::Secret() + "\"}", http, true, event, httpStatus);
}

std::string TokenCache::Exchange(std::uint64_t now, const std::string& base, const std::string& body, const HttpFn& http, bool byLogin,
                                 TokenEvent* event, long* httpStatus) {
    std::lock_guard<std::mutex> lock(mutex_);
    *event = TokenEvent::kNone;
    *httpStatus = 0;
    if (!access_.empty() && now < expiresAtMs_) {
        *event = TokenEvent::kCached;
        return access_;
    }
    if (now < retryAtMs_) {
        *event = TokenEvent::kRetryWait;
        return "";
    }
    if (base.empty() || body.empty() || !http) {
        retryAtMs_ = now + kTokenRetryMs;
        *event = TokenEvent::kNoCredentials;
        return "";
    }
    const HttpReply reply = http(base + "/evr/runtime/token", body, kTokenReplyMax);
    *httpStatus = reply.status;
    if (!reply.ok || reply.status != 200) {
        const auto refusal = evr_social::login_key::WhyRefused(reply.ok, reply.status, reply.body);
        if (byLogin && refusal == evr_social::login_key::Refusal::kPending) {
            retryAtMs_ = now + evr_social::login_key::kPendingRetryMs;
            *event = TokenEvent::kNotLoggedIn;
            return "";
        }
        const bool noRoute = byLogin ? refusal == evr_social::login_key::Refusal::kOldServer : NoTokenRoute(reply);
        retryAtMs_ = now + (noRoute ? kTokenNoRouteRetryMs : kTokenRetryMs);
        *event = noRoute ? TokenEvent::kNotOnServer : TokenEvent::kRequestFailed;
        return "";
    }
    access_.clear();
    const nlohmann::json j = nlohmann::json::parse(reply.body, nullptr, false);
    long long expires = 3600;
    if (j.is_object()) {
        const auto at = j.find("access_token");
        if (at != j.end() && at->is_string()) access_ = ParseTokenFile(at->get<std::string>());
        const auto ex = j.find("expires_in");
        if (ex != j.end() && ex->is_number_integer()) expires = ex->get<long long>();
        const auto id = j.find("discord_id");
        if (id != j.end() && id->is_string()) account_ = ParseAccountId(id->get<std::string>());
    }
    if (access_.empty()) {
        retryAtMs_ = now + kTokenRetryMs;
        *event = TokenEvent::kReplyUnreadable;
        return "";
    }
    expiresAtMs_ = now + static_cast<std::uint64_t>(std::max<long long>(expires - static_cast<long long>(kTokenMarginS), 60)) * 1000;
    *event = TokenEvent::kIssued;
    return access_;
}

}  // namespace evr::quest::social
