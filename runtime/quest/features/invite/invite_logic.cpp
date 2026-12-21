// invite_logic.h: invite_pc.cpp's platform-free parts (same rules, same names where the PC had them).
#include "features/invite/invite_logic.h"

#include <cctype>
#include <cstring>

#include <nlohmann/json.hpp>

namespace evr::quest::invite {
namespace {

std::string Text(const nlohmann::json& o, const char* key) {
    if (o.contains(key) && o[key].is_string()) return o[key].get<std::string>();
    if (o.contains("event_detail") && o["event_detail"].is_object()) {
        const nlohmann::json& d = o["event_detail"];
        if (d.contains(key) && d[key].is_string()) return d[key].get<std::string>();
    }
    return "";
}

int Hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string Squash(const std::string& s) {
    std::string out;
    for (char c : s)
        if (std::isalnum(static_cast<unsigned char>(c))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

}  // namespace

Click ParseClick(const std::string& line) {
    Click c;
    const nlohmann::json doc = nlohmann::json::parse(line, nullptr, false);
    if (!doc.is_object() || Text(doc, "panel_type") != "deep_linking") return c;
    const std::string panel = Text(doc, "panel_name"), event = Text(doc, "event_name");
    if (panel == "create_game_review_settings" && event == "create_invite") {
        c.kind = Click::kCreate;
        c.region = Text(doc, "Server_region");
        c.expires = Text(doc, "Expires_after");
    } else if (panel == "create_game_summary" && event == "join") {
        c.kind = Click::kJoinCreated;
    } else if (event.find("regenerate") != std::string::npos || panel.find("regenerate") != std::string::npos) {
        c.kind = Click::kRegenerate;
    } else if (panel == "join_via_code" && event == "join") {
        c.code = Text(doc, "join_code");
        c.kind = (c.code.empty() || c.code == "<invalid>") ? Click::kJoinNoCode : Click::kJoinCode;
        if (c.kind == Click::kJoinNoCode) c.code.clear();
    }
    return c;
}

const char* ClickName(Click::Kind k) {
    switch (k) {
        case Click::kCreate: return "create";
        case Click::kJoinCreated: return "join_created";
        case Click::kRegenerate: return "regenerate";
        case Click::kJoinCode: return "join_code";
        case Click::kJoinNoCode: return "join_without_code";
        case Click::kNone: break;
    }
    return "none";
}

long long ExpirySeconds(const std::string& s) {
    long long n = 0;
    std::size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) && n < 100000000) n = n * 10 + (s[i++] - '0');
    std::string unit;
    for (; i < s.size(); ++i)
        if (std::isalpha(static_cast<unsigned char>(s[i]))) unit += static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    if (n <= 0) return 0;
    if (unit.rfind("min", 0) == 0) return n * 60;
    if (unit.rfind("hour", 0) == 0) return n * 3600;
    if (unit.rfind("day", 0) == 0) return n * 86400;
    return 0;
}

bool ParseGuid(const std::string& id, std::uint8_t out[16]) {
    std::string hex;
    for (char c : id.substr(0, id.find('.'))) {
        if (c == '-') continue;
        if (Hex(c) < 0) return false;
        hex += c;
    }
    if (hex.size() != 32) return false;
    std::uint8_t raw[16];
    for (int i = 0; i < 16; ++i) raw[i] = static_cast<std::uint8_t>(Hex(hex[2 * i]) * 16 + Hex(hex[2 * i + 1]));
    const int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    for (int i = 0; i < 16; ++i) out[i] = raw[order[i]];
    return true;
}

bool RegionNeedsLookup(const std::string& label) {
    const std::string want = Squash(label);
    return !(want.empty() || want == "default" || want == "auto" || want == "notset");
}

std::string RegionsBody(const std::string& guild) {
    nlohmann::json ask{{"experience", "social"}};
    if (!guild.empty()) ask["group_id"] = guild;
    return ask.dump();
}

std::string CreateBody(const std::string& code, long long seconds, const std::string& guild) {
    nlohmann::json req{{"experience", "social"}, {"region", code}, {"expires_s", seconds}};
    if (!guild.empty()) req["group_id"] = guild;
    return req.dump();
}

std::string RegionCode(const std::string& label, bool regionsOk, const std::string& regionsBody) {
    if (!RegionNeedsLookup(label)) return "default";
    const std::string want = Squash(label);
    const nlohmann::json rows = regionsOk ? nlohmann::json::parse(regionsBody, nullptr, false) : nlohmann::json();
    if (!rows.is_array()) return "default";
    std::string partial;
    for (const auto& row : rows) {
        if (!row.is_object()) continue;
        const std::string code = row.value("code", ""), where = row.value("location", "");
        if (code.empty() || code == "default") continue;
        const std::string c = Squash(code), w = Squash(where);
        if (want == c || want == w) return code;
        if (partial.empty() && ((!w.empty() && (w.find(want) != std::string::npos || want.find(w) != std::string::npos)) ||
                                c.find(want) != std::string::npos))
            partial = code;
    }
    return partial.empty() ? "default" : partial;
}

evr_invite::Result ReadCreate(bool ok, const std::string& body, const std::string& error) {
    evr_invite::Result out;
    out.kind = evr_invite::Kind::Create;
    if (ok) {
        const nlohmann::json a = nlohmann::json::parse(body, nullptr, false);
        if (a.is_object()) {
            out.code = a.value("code", "");
            out.matchId = a.value("match_id", "");
            out.expiresAt = a.value("expires_at", "");
        }
        out.ok = !out.code.empty();
    }
    out.error = out.ok ? "" : (error.empty() ? "unreadable" : error);
    return out;
}

evr_invite::Result ReadResolve(const std::string& code, bool ok, const std::string& body, const std::string& error) {
    evr_invite::Result out;
    out.kind = evr_invite::Kind::Join;
    out.code = code;
    if (ok) {
        const nlohmann::json a = nlohmann::json::parse(body, nullptr, false);
        if (a.is_object()) {
            out.matchId = a.value("match_id", "");
            out.mode = a.value("mode", "");
            out.level = a.value("level", "");
        }
        out.ok = !out.matchId.empty();
    }
    out.error = out.ok ? "" : (error.empty() ? "unreadable" : error);
    return out;
}

Rpc CallRpc(const std::string& base, const std::string& token, const std::string& id, const std::string& json,
            const HttpFn& http) {
    Rpc r;
    if (base.empty() || token.empty() || !http) {
        r.error = base.empty() ? "no_address" : (token.empty() ? "no_token" : "no_http");
        return r;
    }
    r.sent = true;
    const evr::HttpReply reply = http("POST", base + "/v2/rpc/" + id + "?unwrap", token, json, 64u * 1024u);
    r.status = reply.status;
    r.body = reply.body;
    r.ok = reply.ok && reply.status == 200;
    if (!r.ok) {
        const nlohmann::json e = nlohmann::json::parse(reply.body, nullptr, false);
        if (e.is_object() && e.contains("message") && e["message"].is_string()) r.error = e["message"].get<std::string>();
        if (r.error.empty()) r.error = reply.ok ? "status" : "unreachable";
    }
    return r;
}

std::string ParseServiceAddress(const std::string& fileContents) {
    std::size_t a = 0, b = fileContents.size();
    while (a < b && std::isspace(static_cast<unsigned char>(fileContents[a]))) ++a;
    const std::size_t nl = fileContents.find_first_of("\r\n", a);
    if (nl != std::string::npos && nl < b) b = nl;
    while (b > a && std::isspace(static_cast<unsigned char>(fileContents[b - 1]))) --b;
    std::string s = fileContents.substr(a, b - a);
    while (!s.empty() && s.back() == '/') s.pop_back();
    if (s.empty() || s.size() > 512) return "";
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u >= 0x7f || c == '"' || c == '\'' || c == '\\') return "";
    }
    std::size_t hostAt = 0;
    if (s.rfind("http://", 0) == 0) hostAt = 7;
    else if (s.rfind("https://", 0) == 0) hostAt = 8;
    else return "";
    if (s.size() <= hostAt || s[hostAt] == '/' || s[hostAt] == ':') return "";
    return s;
}

const char* StageName(Stage s) {
    switch (s) {
        case Stage::kStaged: return "staged";
        case Stage::kUserPending: return "lobby-user route pending";
        case Stage::kGroupPending: return "lobby-group id pending";
        case Stage::kLobbyPending: return "another lobby id pending";
    }
    return "?";
}

Stage StageLobby(std::uint8_t* game, const std::uint8_t nil[16], const std::uint8_t lobby[16]) {
    std::uint64_t userWord = 0;
    std::memcpy(&userWord, game + route::kUserWord, 8);
    if ((game[route::kUserFlags] & 0xF) != 0 && userWord != 0) return Stage::kUserPending;
    if (std::memcmp(game + route::kGroupId, nil, 16) != 0) return Stage::kGroupPending;
    if (std::memcmp(game + route::kLobbyId, nil, 16) != 0) return Stage::kLobbyPending;
    std::memcpy(game + route::kLobbyId, lobby, 16);
    const std::uint16_t noTeam = 0xFFFF;
    std::memcpy(game + route::kTeam, &noTeam, 2);
    return Stage::kStaged;
}

}  // namespace evr::quest::invite
