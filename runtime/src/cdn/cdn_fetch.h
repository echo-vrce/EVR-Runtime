// cdn/cdn_fetch.h: getting one file of the CDN, pure logic shared by PC and Quest.
//
// The manifest (GitHub) and the files (two servers) are changed one after the other, and a server's copy can fail: for a while a
// server may still give the file from before. So every download asks the server about its file first (HEAD), and:
//   - a server that says the file's sha256 itself (header "X-Sha256") is believed when it is another one: nothing is downloaded;
//   - otherwise its version tag (ETag, else Last-Modified) is compared with what the same upload turned out to be the last time:
//     a file we know to be another one is not downloaded again. Only an upload never seen before has to be downloaded to know;
//   - a download that was broken off goes on only while the server still has the same upload. On 2026-12-23 a player's
//     Combat pack was half the old file and half the new one, and refused;
//   - when one server has the wrong file, the other one is asked.
// The sha256 of the manifest still decides about every file, whatever a server says.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>

#include <nlohmann/json.hpp>

#include "cdn/cdn_manifest.h"

namespace evr_cdn {

/// What a server says about a file (HEAD). size 0: no answer, or it does not say.
struct Remote {
  std::uint64_t size = 0;
  std::string tag;     // the upload's version, "" when it does not say
  std::string sha256;  // "X-Sha256", lowercase; "" when it does not say
};

/// From the headers' values as they came ("" for a missing one).
inline Remote MakeRemote(std::uint64_t size, const std::string& tag, const std::string& sha256) {
  Remote r{size, tag.size() <= 200 ? tag : std::string(), Lower(sha256)};
  if (!IsSha256Hex(r.sha256)) r.sha256.clear();
  return r;
}

struct Seen {
  std::string tag, sha256;
};
struct PartOf {
  std::string url, tag;
  std::uint64_t size = 0;
};

/// Kept in cdn.json.
struct FetchMemory {
  std::map<std::string, Seen> seen;     // url -> the last upload downloaded from there, and the sha256 it had
  std::map<std::string, PartOf> parts;  // wanted sha256 -> the upload its unfinished download came from
};

inline nlohmann::json SeenJson(const FetchMemory& m) {
  nlohmann::json j = nlohmann::json::object();
  for (const auto& [url, s] : m.seen) j[url] = {{"tag", s.tag}, {"sha256", s.sha256}};
  return j;
}
inline nlohmann::json PartsJson(const FetchMemory& m) {
  nlohmann::json j = nlohmann::json::object();
  for (const auto& [sha, p] : m.parts) j[sha] = {{"url", p.url}, {"tag", p.tag}, {"size", p.size}};
  return j;
}
/// From cdn.json, which anything may have written: what is not as we write it is left out.
inline FetchMemory ReadFetchMemory(const nlohmann::json& j) {
  FetchMemory m;
  const auto text = [](const nlohmann::json& o, const char* key) {
    return o.contains(key) && o[key].is_string() ? o[key].get<std::string>() : std::string();
  };
  if (!j.is_object()) return m;
  if (j.contains("seen") && j["seen"].is_object())
    for (const auto& [url, s] : j["seen"].items())
      if (s.is_object() && !text(s, "tag").empty() && IsSha256Hex(text(s, "sha256"))) m.seen[url] = {text(s, "tag"), text(s, "sha256")};
  if (j.contains("parts") && j["parts"].is_object())
    for (const auto& [sha, p] : j["parts"].items())
      if (p.is_object() && p.contains("size") && p["size"].is_number_unsigned())
        m.parts[sha] = {text(p, "url"), text(p, "tag"), p["size"].get<std::uint64_t>()};
  return m;
}
/// Forgets the files `wanted` (path -> sha256) no longer names.
inline void Forget(FetchMemory* m, const std::map<std::string, std::string>& wanted) {
  for (auto it = m->seen.begin(); it != m->seen.end();) {
    bool named = false;
    for (const auto& [path, sha] : wanted)
      named = named || (it->first.size() > path.size() && it->first.compare(it->first.size() - path.size(), path.size(), path) == 0);
    it = named ? std::next(it) : m->seen.erase(it);
  }
  for (auto it = m->parts.begin(); it != m->parts.end();) {
    bool named = false;
    for (const auto& [path, sha] : wanted) named = named || sha == it->first;
    it = named ? std::next(it) : m->parts.erase(it);
  }
}

/// Whether what the server has at `url` is known to be another file than `wanted`.
inline bool KnownWrong(const FetchMemory& m, const std::string& url, const Remote& r, const std::string& wanted) {
  if (!r.sha256.empty()) return r.sha256 != wanted;
  const auto it = m.seen.find(url);
  return it != m.seen.end() && !r.tag.empty() && it->second.tag == r.tag && it->second.sha256 != wanted;
}

/// Whether an unfinished download of `wanted` may go on with what the server has at `url` now.
inline bool MayGoOn(const FetchMemory& m, const std::string& wanted, const std::string& url, const Remote& r) {
  const auto it = m.parts.find(wanted);
  if (it == m.parts.end()) return false;
  const PartOf& p = it->second;
  if (p.url != url) return p.size != 0 && p.size == r.size;  // the other server: its tags are its own, the hash decides
  return (p.size == 0 || r.size == 0 || p.size == r.size) && (p.tag.empty() || r.tag.empty() || p.tag == r.tag);
}

struct Source {
  std::string url;
  Remote remote;
  bool wrong = false;  // every server that answers is known to have another file
};

/// Where to get `path` from. `ask(url)` is a HEAD request.
template <typename Ask>
Source Pick(Servers* servers, const FetchMemory& m, const std::string& path, const std::string& wanted, Ask&& ask) {
  Source s{servers->Url(path), ask(servers->Url(path)), false};
  if (s.remote.size == 0 && !servers->onBackup && !servers->backup.empty()) {
    const Remote other = ask(servers->backup + path);
    if (other.size != 0) {
      servers->onBackup = true;
      s = {servers->Url(path), other, false};
    }
  }
  s.wrong = KnownWrong(m, s.url, s.remote, wanted);
  if (s.wrong && !servers->backup.empty()) {  // this file only: the server works
    const std::string url = (servers->onBackup ? servers->main : servers->backup) + path;
    const Remote other = ask(url);
    if (other.size != 0 && !KnownWrong(m, url, other, wanted)) s = {url, other, false};
  }
  return s;
}

/// Yes: whole and right. Later: broken off. Old: no server has the file the manifest lists yet. Never: not in this run.
/// Full: the disk has no room for it.
enum class Got { Yes, Later, Old, Never, Full };

struct FetchOps {
  std::function<Remote(const std::string& url)> ask;
  std::function<Got(const std::string& url)> download;  // goes on at the end of the part file: Yes, Later, Never or Full
  std::function<std::uint64_t()> partSize;              // 0: there is none
  std::function<void()> dropPart;
  std::function<std::string()> hashPart;
  std::function<void()> save;                           // the memory changed
  std::function<void(const std::string& what)> warn;
};

/// Downloads `path` into its part file. Yes: the part file has the sha256 `wanted`.
inline Got FetchChecked(Servers* servers, FetchMemory* m, const std::string& path, const std::string& wanted, const FetchOps& ops) {
  for (int tries = 0; tries < 5; ++tries) {
    const Source s = Pick(servers, *m, path, wanted, ops.ask);
    if (s.wrong) return Got::Old;
    if (ops.partSize() != 0 && !MayGoOn(*m, wanted, s.url, s.remote)) {
      ops.warn("the unfinished download is not of the file the server has now: from the start");
      ops.dropPart();
    }
    const bool goesOn = ops.partSize() != 0;
    m->parts[wanted] = {s.url, s.remote.tag, s.remote.size};
    ops.save();
    const Got g = ops.download(s.url);
    if (g == Got::Later && s.url == servers->Url(path) && servers->Failed()) {
      ops.warn("the backup server is asked");
      continue;
    }
    if (g != Got::Yes) return g;
    const std::string sha = ops.hashPart();
    if (!goesOn && !s.remote.tag.empty() && !sha.empty()) m->seen[s.url] = {s.remote.tag, sha};
    if (sha == wanted) {
      m->parts.erase(wanted);
      ops.save();
      return Got::Yes;
    }
    ops.warn("refused: its sha256 is " + sha + ", the manifest says " + wanted);
    ops.dropPart();
    m->parts.erase(wanted);
    ops.save();
    if (!goesOn && s.remote.tag.empty()) return Got::Never;  // nothing would tell a new file from this one
  }
  return Got::Later;
}

}  // namespace evr_cdn
