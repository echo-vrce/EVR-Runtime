// What a log line may keep when it is copied to the shared storage, where the player can open and send it. Pure logic.
// The rule is to hide too much rather than too little: addresses, links, ids, codes, tokens, quoted names.
#pragma once

#include <cctype>
#include <cstddef>
#include <cstring>
#include <string>

namespace evr::log {

namespace redact_detail {
inline bool Word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-'; }
inline bool Hex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }
inline bool Digit(char c) { return c >= '0' && c <= '9'; }

/// The last word before `i`, lower case: "Display name = 'x'" -> "name".
inline std::string Before(const std::string& s, std::size_t i) {
    while (i > 0 && (s[i - 1] == ' ' || s[i - 1] == '=' || s[i - 1] == ':' || s[i - 1] == '"' || s[i - 1] == '\'')) --i;
    std::size_t a = i;
    while (a > 0 && Word(s[a - 1])) --a;
    std::string w = s.substr(a, i - a);
    for (char& c : w) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return w;
}
/// Whether what follows this word is private.
inline bool Private(const std::string& w) {
    static const char* const kEnds[] = {"name", "user", "player", "friend", "guild", "code", "token", "key", "password", "pass",
                                        "secret", "session", "auth", "authorization", "bearer", "email", "account", "login",
                                        "invite", "link", "host", "server", "address", "addr", "ip", "serial", "id", "uid"};
    for (const char* e : kEnds) {
        const std::size_t n = std::strlen(e);
        if (w.size() >= n && w.compare(w.size() - n, n, e) == 0 && (w.size() == n || n > 2 || w[w.size() - n - 1] == '_' || w[w.size() - n - 1] == '-'))
            return true;
    }
    return false;
}
/// "login: config is there": our own lines about the login, whose first word is no name. Only at the start of a message (after
/// its time and "[EVR]") or after "after" and "the game's", as we write them; anywhere else "login: x" may name a player.
inline bool OwnLoginLine(const std::string& s, std::size_t i, const std::string& w) {
    constexpr const char* kTag = "login: ";
    if (i < 7 || s.compare(i - 7, 7, kTag) != 0) return false;
    for (const char c : w)
        if (!std::isalpha(static_cast<unsigned char>(c))) return false;
    const std::string head = s.substr(0, i - 7);
    const auto ends = [&head](const char* e) {
        const std::size_t n = std::strlen(e);
        return head.size() >= n && head.compare(head.size() - n, n, e) == 0;
    };
    return head.empty() || (head.size() > 1 && head.back() == ' ' && Digit(head[head.size() - 2])) || ends("[EVR] ") || ends("channel after ") ||
           ends("the game's ");
}
}  // namespace redact_detail

inline std::string Redact(const std::string& s) {
    using namespace redact_detail;
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const char c = s[i];
        if ((c == '"' || c == '\'') && (i == 0 || !Word(s[i - 1]))) {  // a quoted value
            const std::size_t e = s.find(c, i + 1);
            if (e != std::string::npos && Private(Before(s, i))) {
                out += c, out += "<hidden>", out += c;
                i = e + 1;
                continue;
            }
        }
        if (!Word(c) || (i > 0 && Word(s[i - 1]))) {
            out += c == '\n' || c == '\r' ? ' ' : c;
            ++i;
            continue;
        }
        std::size_t e = i;  // a word
        while (e < s.size() && Word(s[e])) ++e;
        const std::size_t n = e - i;
        const std::string w = s.substr(i, n);
        if (s.compare(e, 3, "://") == 0) {  // a link, with everything up to the next blank or quote
            while (e < s.size() && !std::isspace(static_cast<unsigned char>(s[e])) && s[e] != '"' && s[e] != '\'' && s[e] != ')') ++e;
            out += "<link>";
            i = e;
            continue;
        }
        std::size_t v4 = i, dots = 0;  // 1.2.3.4, with a port
        while (v4 < s.size() && (Digit(s[v4]) || (s[v4] == '.' && v4 + 1 < s.size() && Digit(s[v4 + 1])))) dots += s[v4++] == '.';
        if (dots == 3 && (i == 0 || s[i - 1] != '.')) {
            if (v4 < s.size() && s[v4] == ':') do ++v4; while (v4 < s.size() && Digit(s[v4]));
            out += "<address>";
            i = v4;
            continue;
        }
        std::size_t v6 = i, colons = 0;  // 2001:db8::1
        while (v6 < s.size() && (Hex(s[v6]) || s[v6] == ':')) colons += s[v6++] == ':';
        if (colons >= 3) {
            out += "<address>";
            i = v6;
            continue;
        }
        std::size_t digits = 0, dashes = 0;
        for (char x : w) digits += Digit(x), dashes += x == '-';
        const bool symbol = n == 18 && w[0] == '0' && w[1] == 'x';  // 0x + 16 digits: one of the game's names, not a person
        const bool number = digits == n;
        const std::string before = Before(s, i);
        const bool assigned = i > 0 && (s[i - 1] == '=' || (i > 1 && s[i - 1] == ' ' && (s[i - 2] == '=' || s[i - 2] == ':')));
        const bool harmless = (number && n <= 5) || symbol || w == "none" || w == "no" || w == "yes" || w == "ok" || w == "off" ||
                              w == "on" || w == "absent" || w == "present" || w == "null" || w == "empty" || w == "set";
        const bool id = (number && n >= 10) || (n >= 20 && digits >= 4 && !symbol) || (n == 36 && dashes == 4) ||
                        w.rfind("OVR-", 0) == 0 || w.rfind("STM-", 0) == 0 || w.rfind("DSC-", 0) == 0 || w.rfind("eyJ", 0) == 0;
        const bool bearer = before == "bearer" || before == "basic";
        if (id) {
            out += "<id>";
        } else if (((assigned && Private(before)) || bearer) && !harmless && !OwnLoginLine(s, i, w)) {
            while (e < s.size() && !std::isspace(static_cast<unsigned char>(s[e])) && s[e] != ',' && s[e] != ')' && s[e] != ';') ++e;
            out += "<hidden>";
        } else {
            out += w;
        }
        i = e;
    }
    return out;
}

}  // namespace evr::log
