// cdn/cdn_content.h: the Quest's content packs, pure logic (docs/QUEST-PARITY.md section 5). `content-<id>.zip` below
// quest/prod/ or quest/dev/, holding
//   pack.json                              what it is, what it was built on, when it is in season, every file's sha256
//   data/rad15/android/manifests/<hash>    changed manifests (named in base_manifest_sha256 or "with") or whole new ones
//   data/rad15/android/packages/<hash>_<n> the packages those bring
//   lib/arm64-v8a/lib<hash>.so             scripts
//   afk/<name>                             side files of the combat layer
// PC ignores these names (cdn_manifest.h KindOf). Tests: tests/cdn/test_cdn_content.cpp.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "cdn/cdn_index.h"
#include "cdn/cdn_manifest.h"
#include "cdn/cdn_pack.h"

namespace evr_cdn {

inline constexpr const char* kContentIndex = "pack.json";
inline constexpr const char* kAndroidData = "data/rad15/android/";
inline constexpr const char* kContentLib = "lib/arm64-v8a/";

/// "xmas" for "content-xmas.zip" (the path below the channel folder); empty when it is not a content pack.
inline std::string ContentId(const std::string& relative) {
  const std::string p = Lower(relative), head = "content-", tail = ".zip";
  if (p.size() <= head.size() + tail.size() || p.rfind(head, 0) != 0 || p.compare(p.size() - tail.size(), tail.size(), tail) != 0) return {};
  const std::string id = p.substr(head.size(), p.size() - head.size() - tail.size());
  for (char c : id)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return {};
  return id;
}

/// "manifests/<hash>" or "packages/<hash>_<n>" for a set's member; empty for any other.
inline std::string SetMember(const std::string& name) {
  const std::string head = kAndroidData;
  return name.rfind(head, 0) == 0 && IsPackMember(name) ? name.substr(head.size()) : std::string();
}

/// Splits "packages/<hash>_<n>".
inline bool PackageName(const std::string& member, std::string* hash, std::uint32_t* n) {
  if (member.rfind("packages/", 0) != 0 || member.size() < 27 || member.size() > 30) return false;
  *hash = member.substr(9, 16);
  *n = 0;
  for (std::size_t i = 26; i < member.size(); ++i) *n = *n * 10 + static_cast<std::uint32_t>(member[i] - '0');
  return member == "packages/" + *hash + "_" + std::to_string(*n);
}

inline bool IsLibName(const std::string& file) {  // "lib<16 hex>.so", or the Quest's VrApi layer
  std::uint64_t h = 0;
  if (file == "libvrapi.so") return true;
  return file.size() == 22 && file.rfind("lib", 0) == 0 && file.compare(19, 3, ".so") == 0 && ParseHex64(file.substr(3, 16), &h);
}

inline bool IsContentMember(const std::string& name) {
  if (name == kContentIndex || !SetMember(name).empty()) return true;
  if (name.rfind(kContentLib, 0) == 0) return IsLibName(name.substr(std::string(kContentLib).size()));
  return name.rfind("afk/", 0) == 0 && SafePath(name);
}

struct Season {
  int from = 0, to = 0;  // month * 100 + day, both included; 0: always
};

/// Whether `month`-`day` is in the season; one that passes the new year ("12-01" to "01-07") works too.
inline bool InSeason(const Season& s, int month, int day) {
  if (s.from == 0) return true;
  const int d = month * 100 + day;
  return s.from <= s.to ? d >= s.from && d <= s.to : d >= s.from || d <= s.to;
}

struct ContentFile {
  std::string sha256;
  std::uint64_t size = 0;
};

struct Content {
  std::string id, version;
  int order = 0;                            // packs are laid from the lowest to the highest (then by path)
  std::map<std::string, std::string> base;  // manifest hash -> sha256 of the installed manifest it was built on
  Season season;
  // "with": a pack id -> manifests of this pack that are laid over the stock set, after its own, only while that other
  // pack is in use too (the combat wing's Christmas needs the combat pack).
  std::map<std::string, std::set<std::string>> with;
  std::map<std::string, ContentFile> files;  // member -> what it must be

  bool Conditional(const std::string& hash) const {
    for (const auto& [other, hashes] : with)
      if (hashes.count(hash) != 0) return true;
    return false;
  }
};

inline bool ParseContent(const std::string& text, Content* out, std::string* error) {
  const auto day = [](const nlohmann::json& j, const char* key) {
    const std::string s = Text(j, key);
    if (s.size() != 5 || s[2] != '-') return 0;
    for (int i : {0, 1, 3, 4})
      if (s[i] < '0' || s[i] > '9') return 0;
    const int m = (s[0] - '0') * 10 + s[1] - '0', d = (s[3] - '0') * 10 + s[4] - '0';
    return m >= 1 && m <= 12 && d >= 1 && d <= 31 ? m * 100 + d : 0;
  };
  const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
  if (!j.is_object() || !j.contains("format") || j["format"] != 1) return *error = "format", false;
  Content c;
  c.id = Text(j, "id");
  c.version = Text(j, "version");
  if (ContentId("content-" + c.id + ".zip") != c.id || c.id.empty()) return *error = "id", false;
  std::uint64_t h = 0;
  if (j.contains("order")) {
    if (!j["order"].is_number_unsigned() || j["order"] > 1000000) return *error = "order", false;
    c.order = j["order"].get<int>();
  }
  if (j.contains("with") && !j["with"].is_null()) {
    if (!j["with"].is_object()) return *error = "with", false;
    for (const auto& [other, hashes] : j["with"].items()) {
      if (ContentId("content-" + other + ".zip") != other || other.empty() || !hashes.is_array()) return *error = "with", false;
      for (const auto& hash : hashes) {
        if (!hash.is_string() || !ParseHex64(hash.get<std::string>(), &h)) return *error = "with", false;
        c.with[other].insert(hash.get<std::string>());
      }
    }
  }
  if (j.contains("base_manifest_sha256")) {
    if (!j["base_manifest_sha256"].is_object()) return *error = "base_manifest_sha256", false;
    for (const auto& [hash, sha] : j["base_manifest_sha256"].items()) {
      if (!ParseHex64(hash, &h) || !sha.is_string() || !IsSha256Hex(Lower(sha.get<std::string>())))
        return *error = "base_manifest_sha256", false;
      c.base[hash] = Lower(sha.get<std::string>());
    }
  }
  if (j.contains("season") && !j["season"].is_null()) {
    if (!j["season"].is_object()) return *error = "season", false;
    c.season = {day(j["season"], "from"), day(j["season"], "to")};
    if (c.season.from == 0 || c.season.to == 0) return *error = "season", false;
  }
  if (!j.contains("files") || !j["files"].is_object() || j["files"].empty() || j["files"].size() > kMaxEntries) return *error = "files", false;
  std::map<std::string, std::set<std::uint32_t>> packages;
  std::set<std::string> manifests;
  for (const auto& [name, f] : j["files"].items()) {
    ContentFile file;
    if (!f.is_object() || !f.contains("size") || !f["size"].is_number_unsigned() || name == kContentIndex || !IsContentMember(name))
      return *error = "file " + name.substr(0, 80), false;
    file.sha256 = Lower(Text(f, "sha256"));
    file.size = f["size"].get<std::uint64_t>();
    if (!IsSha256Hex(file.sha256)) return *error = "file " + name.substr(0, 80), false;
    c.files[name] = file;
    const std::string member = SetMember(name);
    std::string hash;
    std::uint32_t n = 0;
    if (member.rfind("manifests/", 0) == 0) manifests.insert(member.substr(10));
    else if (PackageName(member, &hash, &n)) packages[hash].insert(n);
    else if (!member.empty()) return *error = "file " + name.substr(0, 80), false;
  }
  for (const auto& [hash, sha] : c.base)
    if (manifests.count(hash) == 0) return *error = "no manifest " + hash, false;
  for (const auto& [other, hashes] : c.with)
    for (const std::string& hash : hashes)
      if (manifests.count(hash) == 0 || c.base.count(hash) != 0) return *error = "with " + hash, false;
  for (const std::string& hash : manifests)
    if (packages.count(hash) == 0) return *error = "no package of " + hash, false;
  for (const auto& [hash, numbers] : packages) {
    if (manifests.count(hash) == 0) return *error = "no manifest " + hash, false;
    if (c.base.count(hash) == 0 && !c.Conditional(hash) && *numbers.begin() != 0) return *error = "packages of " + hash + " start above 0", false;
  }
  *out = std::move(c);
  return true;
}

/// A set's own files in a folder tree: hash -> (package number -> member).
inline std::map<std::string, std::map<std::uint32_t, std::string>> PackagesOf(const std::vector<std::string>& members) {
  std::map<std::string, std::map<std::uint32_t, std::string>> out;
  std::string hash;
  std::uint32_t n = 0;
  for (const std::string& name : members)
    if (PackageName(SetMember(name), &hash, &n)) out[hash][n] = name;
  return out;
}

struct QuestFile {
  std::string path, sha256;
  std::string content;  // the content pack's id; empty: a posters or cosmetics pack
};

/// ParseManifest for a Quest: the posters and cosmetics packs it finds, plus the content packs PC does not know. Maps
/// (.kfclvl) are PC files and are named in `ignored`.
inline bool ParseQuestManifest(const std::string& text, const std::string& folder, std::vector<QuestFile>* out,
                               std::vector<std::string>* ignored) {
  std::vector<WantedFile> known;
  std::vector<std::string> unknown;
  if (!ParseManifest(text, folder, &known, &unknown)) return false;
  std::map<std::string, QuestFile> files;
  for (const WantedFile& f : known) {
    if (f.kind == FileKind::Pack) files[f.path] = {f.path, f.sha256, {}};
    else if (ignored != nullptr) ignored->push_back(f.path);
  }
  const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
  for (const std::string& path : unknown) {
    const std::string id = ContentId(path.substr(folder.size()));
    const auto& e = j["files"][path];
    const std::string sha = e.is_object() ? Lower(Text(e, "sha256")) : std::string();
    if (!id.empty() && SafePath(path) && IsSha256Hex(sha)) files[path] = {path, sha, id};
    else if (ignored != nullptr) ignored->push_back(path);
  }
  out->clear();
  for (auto& [path, f] : files) out->push_back(std::move(f));
  return true;
}

}  // namespace evr_cdn
