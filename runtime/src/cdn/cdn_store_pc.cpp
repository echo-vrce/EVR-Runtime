// cdn/cdn_store_pc.cpp: see cdn_store.h.
//
// config.json (dev): "cdn": false turns it off; "cdn_channel" picks "stable" or "beta" whatever the loader says;
// "cdn_manifest" and "cdn_url" point it at another manifest and file server (a local test); "cdn_kbps" sets another
// speed cap in KB/s (a slow download to watch the lobby terminals, cdn_progress.h); "cdn_free_mb" plays a disk with so
// much free space.
#include "cdn/cdn_store.h"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include <nlohmann/json.hpp>

#include "cdn/cdn_fetch.h"
#include "cdn/cdn_manifest.h"
#include "cdn/cdn_pack.h"
#include "cdn/cdn_progress.h"
#include "cdn/cdn_room.h"
#include "cdn/cdn_sig.h"
#include "cdn/zip_read.h"
#include "cdn_pinned_keys.h"
#include "evr/core.h"
#include "login/login.h"

namespace evr_cdn {
namespace {

using evr::Log;
using evr::LogLevel;

constexpr DWORD kRetryMs = 60 * 1000;
constexpr DWORD kChannelWaitMs = 3 * 60 * 1000;
constexpr int kServerTries = 4;  // a server waits for its downloads, but not for a CDN that is down
constexpr DWORD kServerRetryMs = 5 * 1000;
constexpr const wchar_t* kRestarted = L"EVR_CDN_RESTARTED";  // set for the start after a server's downloads
constexpr std::uint64_t kBytesPerSecond = 6ull << 20;  // a download must not starve the match being played
constexpr std::uint64_t kSpare = 512ull << 20;         // disk space left alone

std::string Dir() { return evr::PluginsDir() + "\\cdn"; }
std::string StorePath(const std::string& sha) { return Dir() + "\\store\\" + sha; }
std::string SigPath(const std::string& sha) { return Dir() + "\\sigs\\" + sha + ".sig"; }
std::string PackPath(const std::string& sha) { return Dir() + "\\packs\\" + sha; }
std::string PackSigPath(const std::string& sha) { return PackPath(sha) + "\\pack.sig"; }
std::string MapsRoot() { return evr::PluginsDir() + "\\echomaps"; }
std::string MapPath(const std::string& name) { return MapsRoot() + "\\maps\\" + name + ".kfclvl"; }

const std::vector<PinnedKey>& CdnKeys() {
  static const std::vector<PinnedKey> keys = ParsePinned(kCdnPackagesPinnedText);
  return keys;
}

/// Where the map loader keeps a map's members, unpacked.
std::string MapCache(const std::string& name) { return MapsRoot() + "\\cache\\" + name; }

std::string ReadText(const std::string& path) {
  std::string text;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[65536];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
    std::fclose(f);
  }
  return text;
}

bool WriteText(const std::string& path, const std::string& text) {
  const std::string tmp = path + ".tmp";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (f == nullptr) return false;
  const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
  return std::fclose(f) == 0 && ok && MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

bool IsDir(const std::string& path) {
  const DWORD a = GetFileAttributesA(path.c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

void MakeDirs(const std::string& path) {
  for (std::size_t at = path.find('\\', 3); at != std::string::npos; at = path.find('\\', at + 1))
    CreateDirectoryA(path.substr(0, at).c_str(), nullptr);
  CreateDirectoryA(path.c_str(), nullptr);
}

std::vector<std::string> Names(const std::string& dir) {
  std::vector<std::string> names;
  WIN32_FIND_DATAA fd;
  const HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return names;
  do {
    const std::string n = fd.cFileName;
    if (n != "." && n != "..") names.push_back(n);
  } while (FindNextFileA(h, &fd));
  FindClose(h);
  return names;
}

void RemoveTree(const std::string& path) {
  const DWORD a = GetFileAttributesA(path.c_str());
  if (a == INVALID_FILE_ATTRIBUTES) return;
  if ((a & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    DeleteFileA(path.c_str());
    return;
  }
  if ((a & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
    for (const std::string& n : Names(path)) RemoveTree(path + "\\" + n);
  RemoveDirectoryA(path.c_str());
}

/// A file as it was when its hash was checked: "<size> <write time> ". The map loader's own stamp starts the same way.
std::string Stamp(const std::string& path) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &d) || (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return {};
  return std::to_string(std::uint64_t{d.nFileSizeHigh} << 32 | d.nFileSizeLow) + " " +
         std::to_string(std::uint64_t{d.ftLastWriteTime.dwHighDateTime} << 32 | d.ftLastWriteTime.dwLowDateTime) + " ";
}

std::string HashFile(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) return {};
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE h = nullptr;
  std::uint8_t digest[32] = {};
  bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
            BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0;
  std::vector<std::uint8_t> buf(1 << 20);
  std::size_t n;
  while (ok && (n = std::fread(buf.data(), 1, buf.size(), f)) > 0) ok = BCryptHashData(h, buf.data(), static_cast<ULONG>(n), 0) == 0;
  ok = ok && std::ferror(f) == 0 && BCryptFinishHash(h, digest, sizeof digest, 0) == 0;
  if (h != nullptr) BCryptDestroyHash(h);
  if (alg != nullptr) BCryptCloseAlgorithmProvider(alg, 0);
  std::fclose(f);
  if (!ok) return {};
  std::string hex;
  for (std::uint8_t b : digest) {
    hex += "0123456789abcdef"[b >> 4];
    hex += "0123456789abcdef"[b & 15];
  }
  return hex;
}

std::string Sha256Bytes(const std::string& bytes) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE h = nullptr;
  std::uint8_t digest[32] = {};
  bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
            BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0 &&
            BCryptHashData(h, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())), static_cast<ULONG>(bytes.size()), 0) == 0 &&
            BCryptFinishHash(h, digest, sizeof digest, 0) == 0;
  if (h != nullptr) BCryptDestroyHash(h);
  if (alg != nullptr) BCryptCloseAlgorithmProvider(alg, 0);
  if (!ok) return {};
  std::string hex;
  hex.reserve(64);
  for (std::uint8_t b : digest) {
    hex += "0123456789abcdef"[b >> 4];
    hex += "0123456789abcdef"[b & 15];
  }
  return hex;
}

void CollectDataFiles(const std::string& packRoot, const std::string& relDir, std::vector<std::string>* out) {
  std::string winDir = packRoot + "\\" + relDir;
  std::replace(winDir.begin(), winDir.end(), '/', '\\');
  for (const std::string& name : Names(winDir)) {
    const std::string rel = relDir + "/" + name;
    const std::string full = winDir + "\\" + name;
    if (IsDir(full)) CollectDataFiles(packRoot, rel, out);
    else out->push_back(rel);
  }
}

std::vector<std::string> ListDataFiles(const std::string& packDir) {
  std::vector<std::string> out;
  if (IsDir(packDir + "\\data\\rad15")) CollectDataFiles(packDir, "data/rad15", &out);
  return out;
}

bool VerifyUnpackedOnDisk(const std::string& packDir, const PackageSig& pkg, std::string* error) {
  auto hasher = [&](const std::string& rel) {
    std::string full = packDir + "\\" + rel;
    std::replace(full.begin(), full.end(), '/', '\\');
    return HashFile(full);
  };
  return VerifyUnpackedPack(pkg, kPackIndex, ListDataFiles(packDir), hasher, error);
}

bool FileExists(const std::string& path) {
  const DWORD a = GetFileAttributesA(path.c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

/// Verifies a pack directory on disk against its saved `pack.sig`.
/// Under Option 4A (`kAllowLegacyUnsignedLocal`), if `pack.sig` is absent and `manifestSerial == 0`
/// (first upgrade launch before the first signed sync completes), allows the pre-existing pack once.
bool CheckLocalPackSig(const std::string& path, const std::string& sha, std::uint64_t manifestSerial, std::string* error) {
  const std::string sigFile = PackSigPath(sha);
  if (!FileExists(sigFile)) {
    if (kAllowLegacyUnsignedLocal && manifestSerial == 0) return true;
    if (error != nullptr) *error = "missing pack.sig";
    return false;
  }
  PackageSig pkg;
  if (!VerifyPackageSig(ReadText(sigFile), path, sha, CdnKeys(), 1, &evr::Ed25519, &pkg, error)) return false;
  return VerifyUnpackedOnDisk(PackPath(sha), pkg, error);
}

bool CheckLocalMapSig(const std::string& path, const std::string& sha, std::uint64_t manifestSerial, std::string* error) {
  const std::string sigFile = SigPath(sha);
  if (!FileExists(sigFile)) {
    if (kAllowLegacyUnsignedLocal && manifestSerial == 0) return true;
    if (error != nullptr) *error = "missing map .sig";
    return false;
  }
  PackageSig pkg;
  return VerifyPackageSig(ReadText(sigFile), path, sha, CdnKeys(), 1, &evr::Ed25519, &pkg, error);
}

struct InstalledMap {
  std::string path, sha256, stamp;  // its CDN path, and the file as we left it
};

struct State {
  std::uint64_t manifestSerial = 0;               // highest verified manifest.json.sig serial (anti-rollback)
  std::map<std::string, std::string> wanted;      // CDN path -> sha256, as the last manifest read had it
  std::map<std::string, std::string> stamps;      // store\<sha256> -> its stamp when it was checked
  std::map<std::string, InstalledMap> maps;       // map name -> the file we installed
  std::map<std::string, std::string> packs;       // CDN path -> sha256 of the pack in use
  FetchMemory memory;                             // what the servers had (cdn_fetch.h)
};

std::string StatePath() { return Dir() + "\\cdn.json"; }

std::map<std::string, std::string> Strings(const nlohmann::json& j, const char* key) {
  std::map<std::string, std::string> out;
  if (j.contains(key) && j[key].is_object())
    for (const auto& [k, v] : j[key].items())
      if (v.is_string()) out[k] = v.get<std::string>();
  return out;
}

State LoadState() {
  State s;
  const nlohmann::json j = nlohmann::json::parse(ReadText(StatePath()), nullptr, false);
  if (!j.is_object()) return s;
  if (j.contains("manifest_serial") && j["manifest_serial"].is_number_unsigned())
    s.manifestSerial = j["manifest_serial"].get<std::uint64_t>();
  s.wanted = Strings(j, "wanted");
  s.stamps = Strings(j, "stamps");
  s.packs = Strings(j, "packs");
  s.memory = ReadFetchMemory(j);
  if (j.contains("maps") && j["maps"].is_object())
    for (const auto& [name, m] : j["maps"].items())
      if (m.is_object()) s.maps[name] = {Text(m, "path"), Text(m, "sha256"), Text(m, "stamp")};
  return s;
}

void SaveState(const State& s) {
  nlohmann::json j{{"manifest_serial", s.manifestSerial}, {"wanted", s.wanted}, {"stamps", s.stamps}, {"packs", s.packs},
                   {"maps", nlohmann::json::object()}, {"seen", SeenJson(s.memory)}, {"parts", PartsJson(s.memory)}};
  for (const auto& [name, m] : s.maps) j["maps"][name] = {{"path", m.path}, {"sha256", m.sha256}, {"stamp", m.stamp}};
  if (!WriteText(StatePath(), j.dump(1))) Log(LogLevel::Warning, "[EVR.CDN] cdn.json not written");
}

struct Settings {
  bool on = true;
  std::string channel, manifest = kManifestUrl, url = kCdnUrl, backup = kBackupCdnUrl;
  std::uint64_t bytesPerSecond = kBytesPerSecond;
  std::uint64_t freeBytes = 0;  // instead of what Windows says; 0: ask it
};

Settings ReadSettings() {
  Settings s;
  const nlohmann::json j = nlohmann::json::parse(ReadText(evr::PluginsDir() + "\\config.json"), nullptr, false);
  if (!j.is_object()) return s;
  if (j.contains("cdn") && j["cdn"].is_boolean()) s.on = j["cdn"].get<bool>();
  s.channel = Text(j, "cdn_channel");
  if (const std::string m = Text(j, "cdn_manifest"); !m.empty()) s.manifest = m;
  if (const std::string u = Text(j, "cdn_url"); !u.empty()) s.url = u.back() == '/' ? u : u + "/", s.backup.clear();
  if (j.contains("cdn_kbps") && j["cdn_kbps"].is_number_unsigned() && j["cdn_kbps"].get<std::uint64_t>() > 0)
    s.bytesPerSecond = j["cdn_kbps"].get<std::uint64_t>() << 10;
  if (j.contains("cdn_free_mb") && j["cdn_free_mb"].is_number_unsigned()) s.freeBytes = j["cdn_free_mb"].get<std::uint64_t>() << 20;
  return s;
}

/// This install's own name for a lock shared by its game processes.
std::string LockName(const char* what) {
  std::uint64_t id = 14695981039346656037ull;
  for (char c : Lower(Dir())) id = (id ^ static_cast<std::uint8_t>(c)) * 1099511628211ull;
  char name[64];
  std::snprintf(name, sizeof name, "Local\\%s-%016llx", what, static_cast<unsigned long long>(id));
  return name;
}

// One game process at a time works on the folder: a second one started beside it only reads what is in use.
HANDLE g_owner = nullptr;
bool Own() {
  const HANDLE h = CreateMutexA(nullptr, FALSE, LockName("evr-cdn").c_str());
  if (h != nullptr && GetLastError() == ERROR_ALREADY_EXISTS) {
    CloseHandle(h);
    return false;
  }
  g_owner = h;  // held by its existence, for the whole process (a server: until its downloads are done)
  return h != nullptr;
}

std::vector<std::string> g_packDirs;

// ---- progress (cdn_progress.h): what the lobby terminals show ----

std::mutex g_progressMutex;
Progress g_progress;                 // under g_progressMutex
std::vector<std::uint64_t> g_sizes;  // this pass's file sizes, 0 = not known yet; under g_progressMutex
std::uint64_t g_passBase = 0;        // bytes of the pass's files before the current one; under g_progressMutex
std::uint64_t g_passGot = 0;         // bytes received in this pass (not resumed ones); under g_progressMutex
ULONGLONG g_passStart = 0;

void Recount() {  // under g_progressMutex
  g_progress.total = 0;
  for (std::uint64_t n : g_sizes) g_progress.total += n;
  const ULONGLONG spent = GetTickCount64() - g_passStart;
  g_progress.rate = spent >= 1000 ? g_passGot * 1000 / spent : 0;
}

void StartPass(const std::vector<std::uint64_t>& sizes) {
  std::lock_guard<std::mutex> lock(g_progressMutex);
  g_sizes = sizes;
  g_passBase = g_passGot = 0;
  g_passStart = GetTickCount64();
  g_progress = {};
  g_progress.phase = Phase::Downloading;
  g_progress.files = static_cast<int>(sizes.size());
  Recount();
}

/// File `index` (0-based) starts; the ones before it are behind us, whatever became of them.
void StartFile(std::size_t index) {
  std::lock_guard<std::mutex> lock(g_progressMutex);
  g_passBase = 0;
  for (std::size_t i = 0; i < index && i < g_sizes.size(); ++i) g_passBase += g_sizes[i];
  g_progress.phase = Phase::Downloading;
  g_progress.file = static_cast<int>(index) + 1;
  g_progress.done = g_passBase;
  Recount();
}

/// The current file has `onDisk` bytes, `size` in all when known (0: not known); `got` more arrived just now.
void FileMoved(std::uint64_t onDisk, std::uint64_t size, std::uint64_t got) {
  std::lock_guard<std::mutex> lock(g_progressMutex);
  const std::size_t i = static_cast<std::size_t>(g_progress.file - 1);
  if (size > 0 && i < g_sizes.size()) g_sizes[i] = size;
  g_passGot += got;
  g_progress.done = g_passBase + onDisk;
  Recount();
}

void SetPhase(Phase phase) {
  std::lock_guard<std::mutex> lock(g_progressMutex);
  g_progress.phase = phase;
}

/// Nothing is worked on: matchmaking goes, and the terminals say so when the disk is `shortBytes` too full.
void GoIdle(std::uint64_t shortBytes) {
  std::lock_guard<std::mutex> lock(g_progressMutex);
  g_progress.phase = Phase::Idle;
  g_progress.shortBytes = shortBytes;
}

// ---- the start after a download ----

std::string MapName(ZipFile* zip) {
  std::string manifest;
  const ZipMember* m = zip->ok() ? zip->Find("manifest.json") : nullptr;
  if (m == nullptr || m->size > (64u << 20) || !zip->ReadAll(*m, &manifest)) return {};
  return MapNameFromManifest(manifest);
}

void InstallMap(State* s, const std::string& path, const std::string& sha) {
  const std::string from = StorePath(sha);
  const auto stamp = s->stamps.find(sha);
  if (stamp == s->stamps.end() || stamp->second != Stamp(from)) return;  // not downloaded, or not the file we checked
  std::string sigErr;
  if (!CheckLocalMapSig(path, sha, s->manifestSerial, &sigErr)) {
    Log(LogLevel::Warning, "[EVR.CDN] %s not installed: signature check failed (%s)", path.c_str(), sigErr.c_str());
    return;
  }
  std::string name;
  {
    ZipFile zip(from);
    name = MapName(&zip);
  }
  // Without its unpacked copy the loader would unpack it now, and the game's watchdog ends a game that waits 10 s.
  if (name.empty() || !IsDir(MapCache(name) + "\\" + sha)) {
    Log(LogLevel::Warning, "[EVR.CDN] %s not installed: its unpacked copy is gone, made again first", path.c_str());
    s->stamps.erase(stamp);
    return;
  }
  const std::string to = MapPath(name);
  const auto mine = s->maps.find(name);
  if (const std::string there = Stamp(to); !there.empty() && (mine == s->maps.end() || mine->second.stamp != there)) {
    Log(LogLevel::Warning, "[EVR.CDN] %s not installed: maps\\%s.kfclvl is a map of the player's own (remove it to get the CDN's)",
        path.c_str(), name.c_str());
    return;
  }
  MakeDirs(MapsRoot() + "\\maps");
  if (!MoveFileExA(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    Log(LogLevel::Warning, "[EVR.CDN] %s not installed (Windows error %lu): next start", path.c_str(), GetLastError());
    return;
  }
  s->maps[name] = {path, sha, Stamp(to)};
  s->stamps.erase(sha);
  // The map loader would hash the whole file again on the way into the lobby: it takes this stamp instead.
  WriteText(MapCache(name) + "\\stamp.txt", Stamp(to) + sha);
  Log(LogLevel::Info, "[EVR.CDN] map %s installed from %s", name.c_str(), path.c_str());
}

void PutInUse(State* s) {
  const State before = *s;
  for (const auto& [path, sha] : s->wanted)
    if (KindOf(path.substr(path.find('/', path.find('/') + 1) + 1)) == FileKind::Map) InstallMap(s, path, sha);
  for (auto it = s->maps.begin(); it != s->maps.end();) {
    const std::string to = MapPath(it->first), there = Stamp(to);
    const auto want = s->wanted.find(it->second.path);
    // Gone from the manifest, or its path now holds a map for another level that is already in place.
    const bool replaced = want != s->wanted.end() && want->second != it->second.sha256 &&
                          std::any_of(s->maps.begin(), s->maps.end(), [&](const auto& o) { return o.second.sha256 == want->second; });
    const bool ours = there == it->second.stamp;
    if (!there.empty() && ours && want != s->wanted.end() && !replaced) {
      ++it;
      continue;
    }
    if (!there.empty() && ours && !DeleteFileA(to.c_str())) {
      ++it;  // in use: next start
      continue;
    }
    Log(LogLevel::Info, "[EVR.CDN] map %s %s", it->first.c_str(),
        there.empty() ? "was removed by the player" : ours ? "taken out: the CDN no longer lists it" : "was changed by the player: left to them");
    it = s->maps.erase(it);
  }
  for (auto it = s->packs.begin(); it != s->packs.end();) {
    if (s->wanted.count(it->first) != 0) {
      ++it;
      continue;
    }
    Log(LogLevel::Info, "[EVR.CDN] pack %s taken out: the CDN no longer lists it", it->first.c_str());
    it = s->packs.erase(it);
  }
  for (const auto& [path, sha] : s->wanted) {
    if (!IsDir(PackPath(sha))) continue;
    std::string sigErr;
    if (!CheckLocalPackSig(path, sha, s->manifestSerial, &sigErr)) {
      Log(LogLevel::Warning, "[EVR.CDN] pack %s refused: %s", path.c_str(), sigErr.c_str());
      continue;
    }
    s->packs[path] = sha;
  }
  if (before.maps.size() != s->maps.size() || before.packs != s->packs || before.stamps != s->stamps) SaveState(*s);
}

// ---- the worker ----

/// A response header, "" when it is not there. `name` as WinHttpQueryHeaders takes it with WINHTTP_QUERY_CUSTOM.
std::string Header(HINTERNET r, const wchar_t* name) {
  wchar_t text[256]{};
  DWORD len = sizeof text - sizeof(wchar_t);
  if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_CUSTOM, name, text, &len, WINHTTP_NO_HEADER_INDEX)) return {};
  std::string out;
  for (const wchar_t* c = text; *c != 0; ++c) out += *c < 128 ? static_cast<char>(*c) : '?';
  return out;
}

/// What the server says about its file (a HEAD request).
Remote AskAbout(const std::string& url) {
  std::wstring wide(url.begin(), url.end());  // SafePath: ASCII
  URL_COMPONENTS uc{};
  uc.dwStructSize = sizeof uc;
  wchar_t host[256]{}, path[1024]{};
  uc.lpszHostName = host;
  uc.dwHostNameLength = 256;
  uc.lpszUrlPath = path;
  uc.dwUrlPathLength = 1024;
  if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &uc)) return {};
  Remote remote;
  const HINTERNET s = WinHttpOpen(L"evr-runtime", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
  if (s != nullptr) WinHttpSetTimeouts(s, 5000, 5000, 10000, 10000);
  const HINTERNET c = s != nullptr ? WinHttpConnect(s, host, uc.nPort, 0) : nullptr;
  const HINTERNET r = c != nullptr ? WinHttpOpenRequest(c, L"HEAD", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                        uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                                   : nullptr;
  if (r != nullptr && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
      WinHttpReceiveResponse(r, nullptr)) {
    DWORD status = 0, len = sizeof status;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                        WINHTTP_NO_HEADER_INDEX);
    wchar_t length[32]{};
    len = sizeof length;
    if (status == 200 && WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, length, &len,
                                             WINHTTP_NO_HEADER_INDEX)) {
      const std::string tag = Header(r, L"ETag");
      remote = MakeRemote(_wcstoui64(length, nullptr, 10), tag.empty() ? Header(r, L"Last-Modified") : tag, Header(r, L"X-Sha256"));
    }
  }
  if (r != nullptr) WinHttpCloseHandle(r);
  if (c != nullptr) WinHttpCloseHandle(c);
  if (s != nullptr) WinHttpCloseHandle(s);
  return remote;
}

/// Free bytes for this player where the CDN's files go; all there is when Windows does not say.
std::uint64_t Room(const Settings& settings) {
  if (settings.freeBytes != 0) return settings.freeBytes;
  ULARGE_INTEGER room{};
  return GetDiskFreeSpaceExA(Dir().c_str(), &room, nullptr, nullptr) ? room.QuadPart : ~std::uint64_t{0};
}

std::uint64_t FileSize(const std::string& path) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  return GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &d) ? std::uint64_t{d.nFileSizeHigh} << 32 | d.nFileSizeLow : 0;
}

void LogFull(const std::string& name, std::uint64_t room, std::uint64_t needed) {
  Log(LogLevel::Warning, "[EVR.CDN] %s: not enough free disk space (%llu MB free, %llu MB needed): downloaded once there is",
      name.c_str(), static_cast<unsigned long long>(room >> 20), static_cast<unsigned long long>(needed >> 20));
}

/// GET url into `part`, going on where an earlier try stopped.
Got Download(const Settings& settings, const std::string& url, const std::string& part) {
  std::wstring wide(url.begin(), url.end());  // SafePath: ASCII
  URL_COMPONENTS uc{};
  uc.dwStructSize = sizeof uc;
  wchar_t host[256]{}, path[1024]{};
  uc.lpszHostName = host;
  uc.dwHostNameLength = 256;
  uc.lpszUrlPath = path;
  uc.dwUrlPathLength = 1024;
  if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &uc)) return Got::Never;
  FILE* f = std::fopen(part.c_str(), "ab");
  if (f == nullptr) return Got::Later;
  _fseeki64(f, 0, SEEK_END);
  std::uint64_t have = static_cast<std::uint64_t>(_ftelli64(f));
  Got result = Got::Later;
  const HINTERNET s = WinHttpOpen(L"evr-runtime", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
  if (s != nullptr) WinHttpSetTimeouts(s, 10000, 10000, 30000, 30000);
  const HINTERNET c = s != nullptr ? WinHttpConnect(s, host, uc.nPort, 0) : nullptr;
  const HINTERNET r = c != nullptr ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                        uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                                   : nullptr;
  const std::wstring range = have > 0 ? L"Range: bytes=" + std::to_wstring(have) + L"-" : L"";
  if (r != nullptr && WinHttpSendRequest(r, have > 0 ? range.c_str() : WINHTTP_NO_ADDITIONAL_HEADERS, static_cast<DWORD>(-1),
                                         WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
    DWORD status = 0, len = sizeof status;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                        WINHTTP_NO_HEADER_INDEX);
    wchar_t length[32]{};
    len = sizeof length;
    const bool sized = WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, length, &len,
                                           WINHTTP_NO_HEADER_INDEX) != 0;
    const std::uint64_t coming = sized ? _wcstoui64(length, nullptr, 10) : 0;
    const std::uint64_t room = Room(settings);
    if (status == 200 && have > 0) {  // no resume there: from the start
      have = 0;
      std::fclose(f);
      f = std::fopen(part.c_str(), "wb");
    }
    if (status == 416) {
      result = Got::Yes;  // nothing after what we have; the hash decides
    } else if (status != 200 && status != 206) {
      Log(LogLevel::Warning, "[EVR.CDN] %s: HTTP %lu", url.c_str(), status);
      result = status >= 500 || status == 429 ? Got::Later : Got::Never;
    } else if (const std::uint64_t needed = RoomNeeded(have + coming, have, kSpare); room < needed) {
      LogFull(url, room, needed);
      result = Got::Full;
    } else if (f != nullptr) {
      FileMoved(have, sized ? have + coming : 0, 0);
      std::vector<char> buf(256 << 10);
      std::uint64_t got = 0;
      const ULONGLONG start = GetTickCount64();
      for (;;) {
        DWORD n = 0;
        if (!WinHttpReadData(r, buf.data(), static_cast<DWORD>(buf.size()), &n)) break;
        if (n == 0) {
          result = !sized || got == coming ? Got::Yes : Got::Later;
          break;
        }
        if (std::fwrite(buf.data(), 1, n, f) != n) {
          if (errno == ENOSPC) result = Got::Full;
          break;
        }
        got += n;
        FileMoved(have + got, sized ? have + coming : 0, n);
        const ULONGLONG due = got * 1000 / settings.bytesPerSecond, spent = GetTickCount64() - start;
        if (due > spent) Sleep(static_cast<DWORD>(due - spent));
      }
    }
  }
  if (r != nullptr) WinHttpCloseHandle(r);
  if (c != nullptr) WinHttpCloseHandle(c);
  if (s != nullptr) WinHttpCloseHandle(s);
  if (f != nullptr && std::fclose(f) != 0 && result != Got::Full) result = errno == ENOSPC ? Got::Full : Got::Later;
  return result;
}

/// *full: the disk ran out.
bool Extract(ZipFile* zip, const ZipMember& m, std::string to, bool* full) {
  std::replace(to.begin(), to.end(), '/', '\\');
  MakeDirs(to.substr(0, to.find_last_of('\\')));
  FILE* f = std::fopen(to.c_str(), "wb");
  if (f == nullptr) return false;
  const auto done = [&](bool ok) {
    if (!ok && errno == ENOSPC) *full = true;
    return ok;
  };
  errno = 0;
  const bool ok = zip->Read(m, [&](const void* p, std::size_t n) { return done(std::fwrite(p, 1, n, f) == n); });
  return done(std::fclose(f) == 0) && ok;
}

/// Unpacks a map to where the map loader looks for its members, before it is installed (InstallMap).
bool UnpackMap(const std::string& file, const std::string& sha, bool* full) {
  ZipFile zip(file);
  const std::string name = MapName(&zip);
  if (name.empty()) return false;
  const std::string to = MapCache(name) + "\\" + sha, tmp = to + ".tmp";
  if (IsDir(to)) return true;
  RemoveTree(tmp);
  bool ok = true;
  for (const ZipMember& m : zip.members()) {
    if (m.name.rfind("overlay/", 0) != 0) continue;
    ok = ok && SafePath(m.name) && Extract(&zip, m, tmp + "\\" + m.name, full);
  }
  ok = ok && MoveFileExA(tmp.c_str(), to.c_str(), 0) != 0;
  if (!ok) RemoveTree(tmp);
  return ok;
}

bool UnpackPack(const std::string& file, const std::string& sha, bool* full) {
  const std::string tmp = PackPath(sha) + ".tmp";
  RemoveTree(tmp);
  ZipFile zip(file);
  if (!zip.ok() || zip.Find(kPackIndex) == nullptr) return false;
  for (const ZipMember& m : zip.members()) {
    if (!IsPackMember(m.name)) {
      Log(LogLevel::Warning, "[EVR.CDN] pack refused: member %.80s", m.name.c_str());
      return false;
    }
    if (!Extract(&zip, m, tmp + "\\" + m.name, full)) return false;
  }
  return MoveFileExA(tmp.c_str(), PackPath(sha).c_str(), 0) != 0;
}

/// Whether this install holds the file, checked: downloaded and waiting, in use, or put there by the player.
bool Have(State* s, const WantedFile& w) {
  if (w.kind == FileKind::Pack) return IsDir(PackPath(w.sha256));
  if (const auto it = s->stamps.find(w.sha256); it != s->stamps.end() && it->second == Stamp(StorePath(w.sha256))) return true;
  for (const auto& [name, m] : s->maps)
    if (m.sha256 == w.sha256 && m.stamp == Stamp(MapPath(name))) {
      s->maps[name].path = w.path;
      return true;
    }
  for (const std::string& file : Names(MapsRoot() + "\\maps")) {
    if (KindOf(file) != FileKind::Map) continue;
    const std::string name = file.substr(0, file.size() - 7);
    if (s->maps.count(name) != 0 || HashFile(MapPath(name)) != w.sha256) continue;
    Log(LogLevel::Info, "[EVR.CDN] %s: maps\\%s is already this file", w.path.c_str(), file.c_str());
    s->maps[name] = {w.path, w.sha256, Stamp(MapPath(name))};
    return true;
  }
  return false;
}

/// Fetches `<w.path>.sig` from the CDN (failing over to backup if needed) and verifies it against pinned keys.
bool FetchPackageSig(Servers* servers, const WantedFile& w, std::string* outSigJson, PackageSig* outPkg, std::string* error) {
  const auto tryUrl = [&](const std::string& url) {
    const evr::HttpReply r = evr::Http("GET", SigUrl(url), "", "", 64u << 10);
    if (!r.ok || r.status != 200) {
      if (error != nullptr) *error = "HTTP " + std::to_string(r.status);
      return false;
    }
    if (!VerifyPackageSig(r.body, w.path, w.sha256, CdnKeys(), 1, &evr::Ed25519, outPkg, error)) return false;
    *outSigJson = r.body;
    return true;
  };
  if (tryUrl(servers->Url(w.path))) return true;
  if (!servers->backup.empty()) {
    const std::string alt = (servers->onBackup ? servers->main : servers->backup) + w.path;
    if (tryUrl(alt)) return true;
  }
  return false;
}

Got Fetch(State* s, const Settings& settings, Servers* servers, const WantedFile& w, const PackageSig& pkgSig,
          const std::string& sigJson) {
  const std::string file = StorePath(w.sha256), part = file + ".part";
  // Whole, but its unpacked copy is gone (InstallMap): no download when it still is the right file.
  const bool whole = MoveFileExA(file.c_str(), part.c_str(), MOVEFILE_REPLACE_EXISTING) != 0 && HashFile(part) == w.sha256;
  FetchOps ops;
  ops.ask = AskAbout;
  ops.download = [&](const std::string& url) {
    SetPhase(Phase::Downloading);
    Log(LogLevel::Info, "[EVR.CDN] %s: downloading", w.path.c_str());
    return Download(settings, url, part);
  };
  ops.partSize = [&] { return FileSize(part); };
  ops.dropPart = [&] { DeleteFileA(part.c_str()); };
  ops.hashPart = [&] {
    SetPhase(Phase::Installing);  // the hash and the unpacking: the bar stays full meanwhile
    return HashFile(part);
  };
  ops.save = [&] { SaveState(*s); };
  ops.warn = [&](const std::string& what) { Log(LogLevel::Warning, "[EVR.CDN] %s: %s", w.path.c_str(), what.c_str()); };
  if (!whole)
    if (const Got g = FetchChecked(servers, &s->memory, w.path, w.sha256, ops); g != Got::Yes) return g;
  if (pkgSig.size > 0 && FileSize(part) != pkgSig.size) {
    Log(LogLevel::Warning, "[EVR.CDN] %s refused: size %llu does not match signed size %llu", w.path.c_str(),
        static_cast<unsigned long long>(FileSize(part)), static_cast<unsigned long long>(pkgSig.size));
    DeleteFileA(part.c_str());
    return Got::Never;
  }
  bool full = false;
  const auto keep = [&] {  // whole and right, but no room to unpack: the next try does not download it again
    Log(LogLevel::Warning, "[EVR.CDN] %s not unpacked: the disk is full; tried again once there is room", w.path.c_str());
    s->memory.parts[w.sha256] = {"", "", FileSize(part)};
    SaveState(*s);
    return Got::Full;
  };
  if (w.kind == FileKind::Pack) {
    const bool ok = UnpackPack(part, w.sha256, &full);
    RemoveTree(PackPath(w.sha256) + ".tmp");
    if (full) return keep();
    DeleteFileA(part.c_str());
    if (!ok) {
      Log(LogLevel::Warning, "[EVR.CDN] %s refused: not a pack", w.path.c_str());
      return Got::Never;
    }
    std::string vErr;
    if (!VerifyUnpackedOnDisk(PackPath(w.sha256), pkgSig, &vErr) || !WriteText(PackSigPath(w.sha256), sigJson)) {
      Log(LogLevel::Warning, "[EVR.CDN] %s refused after unpack: %s", w.path.c_str(), vErr.c_str());
      RemoveTree(PackPath(w.sha256));
      return Got::Never;
    }
  } else {
    if (!UnpackMap(part, w.sha256, &full)) {
      if (full) return keep();
      Log(LogLevel::Warning, "[EVR.CDN] %s refused: not a map", w.path.c_str());
      DeleteFileA(part.c_str());
      return Got::Never;
    }
    if (!WriteText(SigPath(w.sha256), sigJson)) return Got::Later;
    if (!MoveFileExA(part.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) return Got::Later;
    s->stamps[w.sha256] = Stamp(file);
    SaveState(*s);
  }
  Log(LogLevel::Info, "[EVR.CDN] %s: downloaded, verified and signed, in use from the next start", w.path.c_str());
  return Got::Yes;
}

/// What no path wants and nothing uses.
void Clean(State* s) {
  std::set<std::string> keep;
  for (const auto& [path, sha] : s->wanted) keep.insert(sha);
  for (const auto& [path, sha] : s->packs) keep.insert(sha);  // the previous one, still in use this session
  for (const auto& [name, m] : s->maps) keep.insert(m.sha256);
  for (const std::string& n : Names(Dir() + "\\store"))
    if (keep.count(n.substr(0, 64)) == 0 && DeleteFileA((Dir() + "\\store\\" + n).c_str()))
      Log(LogLevel::Info, "[EVR.CDN] store\\%s removed: the CDN no longer lists it", n.c_str());
  for (const std::string& n : Names(Dir() + "\\sigs"))
    if (keep.count(n.substr(0, 64)) == 0) DeleteFileA((Dir() + "\\sigs\\" + n).c_str());
  for (const std::string& n : Names(Dir() + "\\packs"))
    if (keep.count(n) == 0) {
      RemoveTree(Dir() + "\\packs\\" + n);
      Log(LogLevel::Info, "[EVR.CDN] packs\\%s %s: the CDN no longer lists it", n.c_str(),
          IsDir(Dir() + "\\packs\\" + n) ? "NOT removed (held): next start" : "removed");
    }
  for (auto it = s->stamps.begin(); it != s->stamps.end();) it = keep.count(it->first) != 0 ? std::next(it) : s->stamps.erase(it);
  // The cache of the Atlas CDN, which this replaced.
  for (const char* old : {"\\files", "\\index.signed.json", "\\state.json"}) RemoveTree(Dir() + old);
}

/// Brings the folder up to the manifest; how many files it downloaded. A player's game goes on until it has them all. A
/// server (`server`) waits for this before it starts, so there it gives up after kServerTries.
int Work(const Settings& settings, bool server) {
  std::string channel = settings.channel;
  for (const ULONGLONG start = GetTickCount64(); channel.empty(); Sleep(500)) {
    channel = evr_login::UpdateChannel();
    if (channel.empty() && (server || GetTickCount64() - start > kChannelWaitMs)) {
      Log(LogLevel::Warning, "[EVR.CDN] the update channel is not known%s: nothing checked this time",
          server ? " (hid.dll is from before server downloads: install the new one)" : "");
      return 0;
    }
    if (!channel.empty()) break;
  }
  const std::string folder = ChannelFolder("pc", channel);
  State s = LoadState();
  std::vector<WantedFile> files;
  std::vector<std::string> ignored;
  ManifestSig msig;
  for (int tries = 1;; ++tries, Sleep(server ? kServerRetryMs : kRetryMs)) {
    const evr::HttpReply r = evr::Http("GET", settings.manifest, "", "", 8u << 20);
    const evr::HttpReply rsig = r.ok && r.status == 200 ? evr::Http("GET", SigUrl(settings.manifest), "", "", 64u << 10) : evr::HttpReply{};
    std::string sigErr;
    const bool sigOk = r.ok && r.status == 200 && rsig.ok && rsig.status == 200 &&
                       VerifyManifestSig(Sha256Bytes(r.body), rsig.body, CdnKeys(), 1, s.manifestSerial, &evr::Ed25519, &msig, &sigErr);
    if (sigOk && ParseManifest(r.body, folder, &files, &ignored)) break;
    const bool last = server && tries >= kServerTries;
    Log(LogLevel::Warning, "[EVR.CDN] signed manifest rejected (HTTP %ld/%ld, sig=%s): %s", r.status, rsig.status,
        sigErr.empty() ? "http/parse" : sigErr.c_str(),
        last ? "the server starts with what is here" : server ? "again in a moment" : "again in a minute");
    if (last) return 0;
  }
  for (const std::string& path : ignored) Log(LogLevel::Info, "[EVR.CDN] %s ignored: not a name this build knows", path.c_str());
  for (const char* d : {"\\store", "\\packs", "\\sigs"}) MakeDirs(Dir() + d);
  // As on Quest: a folder without files (pc/prod/ until the first stable content) never takes anything away.
  if (files.empty()) {
    Log(LogLevel::Info, "[EVR.CDN] %s lists no files: the %zu here stay", folder.c_str(), s.wanted.size());
    return 0;
  }
  if (msig.serial > s.manifestSerial) s.manifestSerial = msig.serial;
  s.wanted.clear();
  for (const WantedFile& w : files) s.wanted[w.path] = w.sha256;
  Forget(&s.memory, s.wanted);
  Clean(&s);

  // Zero-redownload in-place migration + pre-download signature check:
  // For files already on disk, fetch only the tiny `.sig`, verify in place, and cache it locally (0 bytes redownloaded).
  Servers sigServers{settings.url, settings.backup};
  std::map<std::string, std::pair<PackageSig, std::string>> verifiedSigs;
  std::vector<WantedFile> missing;
  for (const WantedFile& w : files) {
    const std::string localSigPath = w.kind == FileKind::Pack ? PackSigPath(w.sha256) : SigPath(w.sha256);
    PackageSig pkgSig;
    std::string sigJson, sigErr;
    bool haveSig = false;
    if (FileExists(localSigPath)) {
      sigJson = ReadText(localSigPath);
      haveSig = VerifyPackageSig(sigJson, w.path, w.sha256, CdnKeys(), 1, &evr::Ed25519, &pkgSig, &sigErr);
    }
    if (!haveSig) {
      haveSig = FetchPackageSig(&sigServers, w, &sigJson, &pkgSig, &sigErr);
    }
    if (!haveSig) {
      Log(LogLevel::Warning, "[EVR.CDN] %s: valid package signature not available (%s): will retry", w.path.c_str(), sigErr.c_str());
      missing.push_back(w);
      continue;
    }
    verifiedSigs[w.path] = {pkgSig, sigJson};

    if (!Have(&s, w)) {
      missing.push_back(w);
      continue;
    }
    if (w.kind == FileKind::Pack) {
      std::string vErr;
      if (VerifyUnpackedOnDisk(PackPath(w.sha256), pkgSig, &vErr)) {
        if (!FileExists(localSigPath) || ReadText(localSigPath) != sigJson) {
          WriteText(localSigPath, sigJson);
          Log(LogLevel::Info, "[EVR.CDN] %s: existing pack verified in place (0 bytes redownloaded)", w.path.c_str());
        }
      } else {
        Log(LogLevel::Warning, "[EVR.CDN] %s: local pack failed signed verification (%s): redownloading", w.path.c_str(), vErr.c_str());
        RemoveTree(PackPath(w.sha256));
        missing.push_back(w);
      }
    } else if (!FileExists(localSigPath) || ReadText(localSigPath) != sigJson) {
      WriteText(localSigPath, sigJson);
      Log(LogLevel::Info, "[EVR.CDN] %s: existing map verified in place (0 bytes redownloaded)", w.path.c_str());
    }
  }
  SaveState(s);
  Log(LogLevel::Info, "[EVR.CDN] %s (serial %llu): %zu files, %zu to download", folder.c_str(),
      static_cast<unsigned long long>(s.manifestSerial), files.size(), missing.size());
  std::set<std::string> told;
  Shortage shortage;  // cdn_room.h
  int downloaded = 0, passes = 0;
  for (unsigned waits = 0; !missing.empty(); Sleep(missing.empty() ? 0 : server ? kServerRetryMs : kRetryMs << waits)) {
    Servers servers{settings.url, settings.backup};  // each pass asks the main one first
    std::vector<WantedFile> later, ready;
    std::vector<std::uint64_t> sizes;
    const auto old = [&](const WantedFile& w) {
      later.push_back(w);
      if (told.insert(w.path).second)
        Log(LogLevel::Warning, "[EVR.CDN] %s: the server has another file than the manifest lists: not downloaded, asked again later; "
            "what is here stays in use", w.path.c_str());
    };
    const std::uint64_t room = Room(settings);
    const auto full = [&](const WantedFile& w) {
      if (!server) later.push_back(w);  // a server starts without it
    };
    const auto here = [&](const WantedFile& w, const Source& from) {  // what a download does not have to get again
      const std::string file = StorePath(w.sha256);
      if (const std::uint64_t whole = FileSize(file); whole != 0) return whole;
      return MayGoOn(s.memory, w.sha256, from.url, from.remote) ? FileSize(file + ".part") : 0;
    };
    for (const WantedFile& w : missing) {
      if (verifiedSigs.count(w.path) == 0) {
        PackageSig pkgSig;
        std::string sigJson, sigErr;
        if (!FetchPackageSig(&servers, w, &sigJson, &pkgSig, &sigErr)) {
          later.push_back(w);
          continue;
        }
        verifiedSigs[w.path] = {pkgSig, sigJson};
      }
      if (shortage.Still(w.sha256, room)) {
        full(w);
        continue;
      }
      const Source from = Pick(&servers, s.memory, w.path, w.sha256, AskAbout);
      const std::uint64_t needed = from.remote.size == 0 ? 0 : RoomNeeded(from.remote.size, here(w, from), kSpare);
      if (from.wrong) old(w);
      else if (!shortage.Fits(w.sha256, needed, room)) LogFull(w.path, room, needed), full(w);
      else ready.push_back(w), sizes.push_back(from.remote.size);
    }
    if (servers.onBackup) Log(LogLevel::Warning, "[EVR.CDN] the main server does not answer: this pass uses the backup");
    if (!ready.empty()) {
      StartPass(sizes);  // matchmaking waits from here (cdn_progress.h)
      const ULONGLONG start = GetTickCount64();
      int got = 0, refused = 0;
      for (std::size_t i = 0; i < ready.size(); ++i) {
        StartFile(i);
        const WantedFile& w = ready[i];
        const auto& [pkgSig, sigJson] = verifiedSigs.at(w.path);
        const Got g = Fetch(&s, settings, &servers, w, pkgSig, sigJson);
        if (g == Got::Later) later.push_back(ready[i]);
        if (g == Got::Old) old(ready[i]);
        if (g == Got::Yes) ++got, ++downloaded;
        if (g == Got::Never) ++refused;
        if (g == Got::Full) {
          const std::uint64_t size = sizes[i];
          shortage.RanFull(w.sha256, RoomNeeded(size, FileSize(StorePath(w.sha256) + ".part"), kSpare), Room(settings), size);
          full(w), ++refused;
        }
      }
      const Progress end = CurrentProgress();
      GoIdle(shortage.Bytes(Room(settings)));  // matchmaking goes again, also when something failed
      Log(later.empty() && refused == 0 ? LogLevel::Info : LogLevel::Warning,
          "[EVR.CDN] pass done in %llu s: %d of %zu files downloaded and checked, %d refused, %zu to try again (%llu of %llu bytes)",
          static_cast<unsigned long long>((GetTickCount64() - start) / 1000), got, ready.size(), refused, later.size(),
          static_cast<unsigned long long>(end.done), static_cast<unsigned long long>(end.total));
    }
    const std::uint64_t tooFull = shortage.Bytes(Room(settings));
    GoIdle(tooFull);
    waits = ready.empty() && tooFull == 0 ? (std::min)(waits + 1, 4u) : 0;  // only files the servers do not have yet: up to 16 minutes
    missing = std::move(later);
    if (server && !missing.empty() && (ready.empty() || ++passes >= kServerTries)) {
      Log(LogLevel::Warning, "[EVR.CDN] %zu files could not be had now: the server starts without them", missing.size());
      break;
    }
  }
  return downloaded;
}

}  // namespace

void Prepare() {
  const Settings settings = ReadSettings();
  if (!settings.on) return;
  State s = LoadState();
  if (Own()) PutInUse(&s);
  for (const auto& [path, sha] : s.packs) {
    if (!IsDir(PackPath(sha))) continue;
    std::string sigErr;
    if (!CheckLocalPackSig(path, sha, s.manifestSerial, &sigErr)) {
      Log(LogLevel::Warning, "[EVR.CDN] pack %s not mounted: %s", path.c_str(), sigErr.c_str());
      continue;
    }
    g_packDirs.push_back(PackPath(sha));
    Log(LogLevel::Info, "[EVR.CDN] pack %s in use", path.c_str());
  }
}

void PrepareServer() {
  const Settings settings = ReadSettings();
  if (!settings.on) return;
  const bool restarted = GetEnvironmentVariableW(kRestarted, nullptr, 0) != 0;
  SetEnvironmentVariableW(kRestarted, nullptr);
  // Several servers of one install start together: one downloads, the others wait for it and find everything there.
  const HANDLE turn = CreateMutexA(nullptr, FALSE, LockName("evr-cdn-server").c_str());
  if (turn != nullptr) WaitForSingleObject(turn, INFINITE);
  bool restart = false;
  if (Own()) {
    try {
      State s = LoadState();
      PutInUse(&s);
      if (Work(settings, true) > 0) {
        restart = !restarted;  // once: whatever a second start still downloads is put in use right here
        if (restarted) s = LoadState(), PutInUse(&s);
      }
    } catch (const std::exception& e) {
      Log(LogLevel::Warning, "[EVR.CDN] downloads stopped: %s", e.what());
    }
    CloseHandle(g_owner);  // free for the next server, and for a player's game on this machine
    g_owner = nullptr;
  } else {
    Log(LogLevel::Warning, "[EVR.CDN] a running game has the folder: the server starts with what is here");
  }
  if (turn != nullptr) {
    ReleaseMutex(turn);
    CloseHandle(turn);
  }
  if (!restart) return;
  Log(LogLevel::Info, "[EVR.CDN] downloads done: the server restarts with them");
  SetEnvironmentVariableW(kRestarted, L"1");
  if (evr::RestartGame()) return;
  SetEnvironmentVariableW(kRestarted, nullptr);
  if (Own()) {  // no restart: the game has not begun, so they can still be put in use
    State s = LoadState();
    PutInUse(&s);
    CloseHandle(g_owner);
    g_owner = nullptr;
  }
}

const std::vector<std::string>& PackDirs() { return g_packDirs; }

Progress CurrentProgress() {
  std::lock_guard<std::mutex> lock(g_progressMutex);
  return g_progress;
}

void StartDownloads() {
  const Settings settings = ReadSettings();
  if (!settings.on || g_owner == nullptr) {
    Log(LogLevel::Info, "[EVR.CDN] no downloads: %s", settings.on ? "another game process has the folder" : "config.json \"cdn\": false");
    return;
  }
  std::thread([settings] {
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);  // disk and CPU after the game
    try {
      Work(settings, false);
    } catch (const std::exception& e) {
      Log(LogLevel::Warning, "[EVR.CDN] downloads stopped: %s", e.what());
    }
  }).detach();
}

}  // namespace evr_cdn
