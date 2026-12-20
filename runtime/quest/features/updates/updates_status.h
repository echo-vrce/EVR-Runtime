// The loader's update status (EvrUpdateStatus JSON) read into evr_updates_panel::Status without a JSON library.
// Pure logic, header only, no platform headers, no exceptions. The PC reads the same fields with nlohmann::json
// (runtime/src/updates/updates_pc.cpp ReadStatus); the Quest build has no JSON library, so this reads the flat object
// the loader writes: string, unsigned number, bool, and one array of strings ("notes"). Unknown keys are skipped,
// nested objects and arrays included. Any syntax error: false, *out untouched.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "updates/updates_panel.h"

namespace evr::quest::updates {

namespace json_detail {

struct Reader {
  const std::string& s;
  std::size_t i = 0;
  void Ws() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
  }
  bool Eat(char c) {
    Ws();
    if (i < s.size() && s[i] == c) return ++i, true;
    return false;
  }
  bool Str(std::string* out) {
    if (!Eat('"')) return false;
    out->clear();
    while (i < s.size()) {
      char c = s[i++];
      if (c == '"') return true;
      if (static_cast<unsigned char>(c) < 0x20) return false;
      if (c != '\\') {
        out->push_back(c);
        continue;
      }
      if (i >= s.size()) return false;
      c = s[i++];
      switch (c) {
        case '"': case '\\': case '/': out->push_back(c); break;
        case 'n': out->push_back('\n'); break;
        case 't': out->push_back('\t'); break;
        case 'r': case 'b': case 'f': out->push_back(' '); break;
        case 'u':  // the panel draws ASCII only (Clean): a non-ASCII code unit becomes '?'
          if (i + 4 > s.size()) return false;
          for (int k = 0; k < 4; ++k) {
            const char h = s[i + k];
            if (!((h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F'))) return false;
          }
          {
            const unsigned long v = std::stoul(s.substr(i, 4), nullptr, 16);
            out->push_back(v >= 0x20 && v < 0x7F ? static_cast<char>(v) : '?');
          }
          i += 4;
          break;
        default: return false;
      }
    }
    return false;
  }
  bool Num(std::uint64_t* out) {
    Ws();
    const std::size_t b = i;
    std::uint64_t v = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
      const std::uint64_t d = static_cast<std::uint64_t>(s[i] - '0');
      if (v > (UINT64_MAX - d) / 10) return false;
      v = v * 10 + d;
      ++i;
    }
    if (i == b) return false;
    if (i < s.size() && (s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '-')) return false;
    *out = v;
    return true;
  }
  bool Word(const char* w) {
    Ws();
    std::size_t k = 0;
    while (w[k] && i + k < s.size() && s[i + k] == w[k]) ++k;
    if (w[k]) return false;
    i += k;
    return true;
  }
  bool Skip(int depth = 0) {  // any value
    if (depth > 16) return false;
    Ws();
    if (i >= s.size()) return false;
    std::string t;
    std::uint64_t n;
    if (s[i] == '"') return Str(&t);
    if (s[i] == 't') return Word("true");
    if (s[i] == 'f') return Word("false");
    if (s[i] == 'n') return Word("null");
    if (s[i] == '[' || s[i] == '{') {
      const bool obj = s[i] == '{';
      ++i;
      if (Eat(obj ? '}' : ']')) return true;
      do {
        if (obj && (!Str(&t) || !Eat(':'))) return false;
        if (!Skip(depth + 1)) return false;
      } while (Eat(','));
      return Eat(obj ? '}' : ']');
    }
    if (s[i] == '-') ++i;  // a negative or fractional number we do not use
    if (!Num(&n)) {
      while (i < s.size() && (s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '+' || s[i] == '-' ||
                              (s[i] >= '0' && s[i] <= '9')))
        ++i;
    }
    return true;
  }
  bool Bool(bool* out) {
    if (Word("true")) return *out = true, true;
    if (Word("false")) return *out = false, true;
    return false;
  }
};

}  // namespace json_detail

/// Parses the loader's status object. Keys as the PC reads them (updates_pc.cpp:111-121).
inline bool ParseStatus(const std::string& text, evr_updates_panel::Status* out) {
  json_detail::Reader r{text};
  evr_updates_panel::Status st;
  if (!r.Eat('{')) return false;
  if (!r.Eat('}')) {
    do {
      std::string key, sv;
      if (!r.Str(&key) || !r.Eat(':')) return false;
      bool ok = true;
      if (key == "state") ok = r.Str(&sv), st.state = evr_updates_panel::StateFromName(sv);
      else if (key == "version") ok = r.Str(&st.version);
      else if (key == "title") ok = r.Str(&st.title);
      else if (key == "error") ok = r.Str(&st.error);
      else if (key == "files") ok = r.Num(&st.files);
      else if (key == "bytes") ok = r.Num(&st.bytes);
      else if (key == "done") ok = r.Num(&st.done);
      else if (key == "total") ok = r.Num(&st.total);
      else if (key == "relaunch") ok = r.Bool(&st.relaunch);
      else if (key == "skipped") ok = r.Bool(&st.skipped);
      else if (key == "notes") {
        ok = r.Eat('[');
        if (ok && !r.Eat(']')) {
          do {
            std::string n;
            if (!r.Str(&n)) return false;
            st.notes.push_back(n);
          } while (r.Eat(','));
          ok = r.Eat(']');
        }
      } else {
        ok = r.Skip();
      }
      if (!ok) return false;
    } while (r.Eat(','));
    if (!r.Eat('}')) return false;
  }
  r.Ws();
  if (r.i != text.size()) return false;
  *out = std::move(st);
  return true;
}

}  // namespace evr::quest::updates
