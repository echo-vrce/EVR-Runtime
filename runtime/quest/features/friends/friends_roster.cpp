// Platform-free roster logic (friends_roster.h), and the Quest definitions of evr_social::Roster's out-of-line members
// (social_pc.cpp defines them on PC; they are platform-free, re-typed here).
#include "friends_roster.h"

#include <algorithm>
#include <cctype>
#include <utility>

#include <nlohmann/json.hpp>

#include "evr/symbol.h"

namespace evr_social {

std::uint32_t Roster::Online() const {
    return static_cast<std::uint32_t>(
        std::count_if(friends_.begin(), friends_.end(), [](const Friend& f) { return f.online; }));
}

bool Roster::IdAt(std::uint32_t row, std::uint64_t* id) const {
    if (row >= Count()) return false;
    *id = friends_[row].id;
    return true;
}

const Friend* Roster::Find(std::uint64_t id) const {
    for (const Friend& f : friends_)
        if (f.id == id) return &f;
    return nullptr;
}

}  // namespace evr_social

namespace evr::quest::friends {
namespace {

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string JsonString(const nlohmann::json& o, const char* key) {
    if (!o.is_object()) return "";
    const auto it = o.find(key);
    return (it != o.end() && it->is_string()) ? it->get<std::string>() : std::string();
}

}  // namespace

std::string ParseServiceAddress(const std::string& fileContents) {
    std::size_t a = 0, b = fileContents.size();
    while (a < b && std::isspace(static_cast<unsigned char>(fileContents[a]))) ++a;
    const std::size_t nl = fileContents.find_first_of("\r\n", a);
    if (nl != std::string::npos && nl < b) b = nl;
    while (b > a && std::isspace(static_cast<unsigned char>(fileContents[b - 1]))) --b;
    std::string s = fileContents.substr(a, b - a);
    while (!s.empty() && s.back() == '/') s.pop_back();
    if (s.empty() || s.size() > kMaxAddressChars) return "";
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u >= 0x7f || c == '"' || c == '\'' || c == '\\') return "";
    }
    std::size_t hostAt = 0;
    if (s.rfind("http://", 0) == 0) hostAt = 7;
    else if (s.rfind("https://", 0) == 0) hostAt = 8;
    else return "";
    if (hostAt >= s.size() || s[hostAt] == '/' || s[hostAt] == ':' || s[hostAt] == '?') return "";
    return s;
}

const char* FetchStatusName(FetchStatus s) {
    switch (s) {
        case FetchStatus::kOk: return "ok";
        case FetchStatus::kNoAddress: return "no_address";
        case FetchStatus::kNoToken: return "no_token";
        case FetchStatus::kUnreachable: return "unreachable";
        case FetchStatus::kTooBig: return "too_big";
        case FetchStatus::kBadStatus: return "bad_status";
        case FetchStatus::kMalformed: return "malformed";
    }
    return "?";
}

bool ParseFriendList(const std::string& body, evr_social::Roster* out, std::size_t* skipped) {
    std::size_t skip = 0;
    const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    const auto list = doc.find("friends");
    if (list == doc.end()) {
        // Nakama leaves an empty list out of the reply: an object without "friends" is zero friends.
        out->friends_.clear();
        if (skipped) *skipped = 0;
        return true;
    }
    if (!list->is_array()) return false;
    std::vector<evr_social::Friend> next;
    for (const auto& f : *list) {
        if (!f.is_object()) { ++skip; continue; }
        const auto st = f.find("state");
        const int state = (st != f.end() && st->is_number_integer()) ? st->get<int>() : 0;
        if (state != 0) { ++skip; continue; }
        const auto u = f.find("user");
        if (u == f.end() || !u->is_object()) { ++skip; continue; }
        evr_social::Friend fr;
        fr.userId = JsonString(*u, "id");
        if (fr.userId.empty() || fr.userId.size() > 64) { ++skip; continue; }
        fr.id = evr::Symbol64(fr.userId);
        fr.name = JsonString(*u, "display_name");
        if (fr.name.empty()) fr.name = JsonString(*u, "username");
        if (fr.name.size() > kMaxNameChars) fr.name.resize(kMaxNameChars);
        fr.avatarUrl = JsonString(*u, "avatar_url");
        const auto on = u->find("online");
        fr.online = on != u->end() && on->is_boolean() && on->get<bool>();
        if (next.size() >= kMaxFriends) { ++skip; continue; }
        next.push_back(std::move(fr));
    }
    std::stable_sort(next.begin(), next.end(), [](const evr_social::Friend& a, const evr_social::Friend& b) {
        if (a.online != b.online) return a.online;
        return Lower(a.name) < Lower(b.name);
    });
    out->friends_ = std::move(next);
    if (skipped) *skipped = skip;
    return true;
}

FetchResult FetchRoster(const std::string& base, const std::string& token, const HttpFn& http, evr_social::Roster* out) {
    FetchResult r;
    if (base.empty()) { r.status = FetchStatus::kNoAddress; return r; }
    if (token.empty()) { r.status = FetchStatus::kNoToken; return r; }
    r.requests = 1;
    const evr::HttpReply reply = http("GET", base + kFriendListPath, token, "", kMaxReplyBytes);
    r.httpStatus = reply.status;
    r.bytes = reply.body.size();
    if (!reply.ok) {
        // evr::Http keeps the part read so far and turns ok false when the cap was passed (CONTRACT.md, Http).
        r.status = (reply.status != 0 && reply.body.size() >= kMaxReplyBytes) ? FetchStatus::kTooBig
                                                                              : FetchStatus::kUnreachable;
        return r;
    }
    if (reply.status != 200) { r.status = FetchStatus::kBadStatus; return r; }
    evr_social::Roster parsed;
    if (!ParseFriendList(reply.body, &parsed, &r.skipped)) { r.status = FetchStatus::kMalformed; return r; }
    out->friends_ = std::move(parsed.friends_);
    r.status = FetchStatus::kOk;
    return r;
}

}  // namespace evr::quest::friends
