// cdn/cdn_manifest.h: the public CDN's manifest, pure logic shared by PC and Quest.
//
//   https://raw.githubusercontent.com/echo-vrce/cdn-manifest/main/manifest.json
//     {"version": 1, "files": {"<path>": {"sha256": "<64 hex>", ...}}}
//   https://cdn.readyatdusk.com/<path>, and the same files at https://cdn2.readyatdusk.com/<path> (Servers)
//
// Folders: <pc|quest>/<prod|dev|base>/. Stable players take prod, beta players take dev; base holds the game itself
// (the installers read it, the runtime does not). Inside prod or dev the name says what a file is:
//   *.kfclvl                                a map, whatever it is called (the level it replaces is written inside)
//   posters*.zip   or  posters/<any>.zip    lobby posters         } the same pack format (cdn_pack.h); the two words
//   cosmetics*.zip or  cosmetics/<any>.zip  items, models, fixes  } only keep the folder readable
// Anything else is left alone, so new kinds never confuse a build that does not know them.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "cdn/cdn_index.h"

namespace evr_cdn {

inline constexpr const char* kManifestUrl = "https://raw.githubusercontent.com/echo-vrce/cdn-manifest/main/manifest.json";
inline constexpr const char* kCdnUrl = "https://cdn.readyatdusk.com/";
inline constexpr const char* kBackupCdnUrl = "https://cdn2.readyatdusk.com/";

/// The file servers of one download pass. The first that gives no answer (or breaks off) is left for the other one until
/// the pass ends, so that a dead server costs one wait and not one per file. The sha256 of the manifest decides about a
/// file whichever server it came from, so a download may also go on at the other one.
struct Servers {
  std::string main, backup;  // each ends in '/'; backup empty: there is none
  bool onBackup = false;
  std::string Url(const std::string& path) const { return (onBackup ? backup : main) + path; }
  /// The server in use failed. True: try again, the other one is in use now.
  bool Failed() {
    if (onBackup || backup.empty()) return false;
    return onBackup = true;
  }
  /// A file's size, 0 when no server says. `size(url)` asks one.
  template <typename Size>
  std::uint64_t SizeOf(const std::string& path, Size&& size) {
    std::uint64_t n = size(Url(path));
    if (n != 0 || onBackup || backup.empty()) return n;
    n = size(backup + path);
    if (n != 0) onBackup = true;
    return n;
  }
};

enum class FileKind { Unknown, Map, Pack };

struct WantedFile {
  std::string path;    // in the manifest, e.g. "pc/dev/xmas.kfclvl"
  std::string sha256;  // lowercase
  FileKind kind = FileKind::Unknown;
};

/// "pc/prod/" for the stable channel, "pc/dev/" for any other.
inline std::string ChannelFolder(const std::string& platform, const std::string& channel) {
  return platform + (channel == "stable" ? "/prod/" : "/dev/");
}

inline std::string Lower(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return s;
}

/// Letters, digits, '.', '-', '_' in non-empty parts, none of them "." or "..": safe in a URL as it is.
inline bool SafePath(const std::string& path) {
  if (path.empty() || path.size() > 200) return false;
  std::string part;
  for (std::size_t i = 0; i <= path.size(); ++i) {
    const char c = i < path.size() ? path[i] : '/';
    if (c == '/') {
      if (part.empty() || part == "." || part == "..") return false;
      part.clear();
    } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') {
      part += c;
    } else {
      return false;
    }
  }
  return true;
}

/// What the file is, from its path below the channel folder ("xmas.kfclvl", "posters/winter.zip").
inline FileKind KindOf(const std::string& relative) {
  const std::string p = Lower(relative);
  const auto ends = [&](const std::string& e) { return p.size() > e.size() && p.compare(p.size() - e.size(), e.size(), e) == 0; };
  if (ends(".kfclvl")) return FileKind::Map;
  if (ends(".zip") && (p.rfind("poster", 0) == 0 || p.rfind("cosmetic", 0) == 0)) return FileKind::Pack;
  return FileKind::Unknown;
}

/// The files of `folder` ("pc/dev/"), sorted by path. False when the manifest cannot be read as a whole: nothing may be
/// removed on its word. An entry this build cannot use (unsafe name, bad hash, unknown kind) is named in `ignored`.
inline bool ParseManifest(const std::string& text, const std::string& folder, std::vector<WantedFile>* out,
                          std::vector<std::string>* ignored) {
  const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
  if (!j.is_object() || !j.contains("version") || !j["version"].is_number_integer() || j["version"].get<long long>() != 1 ||
      !j.contains("files") || !j["files"].is_object())
    return false;
  out->clear();
  for (const auto& [path, entry] : j["files"].items()) {
    if (path.rfind(folder, 0) != 0) continue;
    WantedFile f;
    f.path = path;
    f.kind = KindOf(path.substr(folder.size()));
    if (entry.is_object() && entry.contains("sha256") && entry["sha256"].is_string())
      f.sha256 = Lower(entry["sha256"].get<std::string>());
    if (!SafePath(path) || !IsSha256Hex(f.sha256) || f.kind == FileKind::Unknown) {
      if (ignored != nullptr) ignored->push_back(path);
      continue;
    }
    out->push_back(std::move(f));
  }
  return true;
}

}  // namespace evr_cdn
