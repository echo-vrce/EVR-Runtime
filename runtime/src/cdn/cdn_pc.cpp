// Posters and cosmetics from the CDN's packs (PC): files on disk -> served through the resource hook.
//
// cdn_store_pc.cpp has downloaded and checked the packs in an earlier run (plugins\cdn\packs\<sha256>). Start reads
// them before the engine does anything: each entry's bytes (checked again) are served from the first frame, a names set
// (plugins\cdn\set) lists every new texture name they have plus evr_lobby_poster so the game can load them, and their
// cosmetic items are appended to the item list when the game reads it (cdn_catalog.h). A pack's package sets (models)
// are mounted by content_pc.cpp.
#include "cdn/cdn.h"

#include <windows.h>
#include <bcrypt.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "cdn/cdn_catalog.h"
#include "cosmetics/cosmetics.h"
#include "cdn/cdn_index.h"
#include "cdn/cdn_pack.h"
#include "cdn/cdn_store.h"
#include "evr/core.h"
#include "evr/packages.h"
#include "evr/resources.h"
#include "maps/lobby_ask.h"

namespace evr_cdn {
namespace {

using evr::Log;
using evr::LogLevel;

using Key = std::pair<std::uint64_t, std::uint64_t>;  // (type, name)
using Blob = std::shared_ptr<const std::string>;

std::mutex g_mutex;
std::map<Key, Blob> g_serving;     // under g_mutex
std::map<Key, Blob> g_christmas;   // "when": "christmas_lobby" entries, served in place of g_serving's in that lobby; under g_mutex
std::vector<Blob> g_retired;       // bytes the game may still point at after a swap; kept for the process
std::set<Key> g_registered;        // transforms registered; under g_mutex
std::vector<CosmeticItem> g_items;  // cosmetic items to append to the item list; under g_mutex
std::vector<StockFix> g_fixes;      // stock items to rename; under g_mutex
Blob g_itemList;                    // the last patched item list served; under g_mutex
Blob g_posterDefault[2];            // evr_lobby_poster's built-in default [0]=descriptor [1]=payload; under g_mutex
std::string g_setRoot;

std::string ReadFile(const std::string& path) {
  std::string text;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[65536];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
  }
  return text;
}

bool WriteFileAtomic(const std::string& path, const std::string& bytes) {
  const std::string tmp = path + ".tmp";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (f == nullptr) return false;
  const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
  std::fclose(f);
  return ok && MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::string Sha256Hex(const std::string& bytes) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return "";
  std::uint8_t digest[32] = {};
  BCRYPT_HASH_HANDLE h = nullptr;
  bool ok = BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0;
  ok = ok && BCryptHashData(h, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                            static_cast<ULONG>(bytes.size()), 0) == 0;
  ok = ok && BCryptFinishHash(h, digest, sizeof(digest), 0) == 0;
  if (h) BCryptDestroyHash(h);
  BCryptCloseAlgorithmProvider(alg, 0);
  if (!ok) return "";
  static const char* hex = "0123456789abcdef";
  std::string out;
  for (std::uint8_t b : digest) {
    out += hex[b >> 4];
    out += hex[b & 15];
  }
  return out;
}

std::string Dir() { return evr::PluginsDir() + "\\cdn"; }

// The game reads (type, name): the CDN bytes when an entry holds it, else the stock bytes. In the Christmas lobby a
// "when": "christmas_lobby" entry wins (the lobby is decided before its levels load, so their textures follow it).
bool Serve(const void*, std::uint64_t, const void** out, std::uint64_t* outSize, void* user) {
  const Key key = *static_cast<const Key*>(user);
  std::lock_guard<std::mutex> lock(g_mutex);
  const Blob* blob = nullptr;
  if (evr_maps::LobbyToReport() == 1)
    if (const auto x = g_christmas.find(key); x != g_christmas.end()) blob = &x->second;
  if (blob == nullptr)
    if (const auto x = g_serving.find(key); x != g_serving.end()) blob = &x->second;
  if (blob == nullptr) return false;
  *out = (*blob)->data();
  *outSize = (*blob)->size();
  return true;
}

// ---- the source line ("Unhandled item assignment") ----
// The line under a CDN item's name in the booth is its spec's "source". cosmetics_pc.cpp owns the hook on the game's
// AssignmentStr (it also writes the Story rarity's line); the CDN hands it the lines.

void Apply(std::map<Key, Blob> next, std::map<Key, Blob> christmas, const std::map<Key, std::string>& ids) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (auto& kv : g_serving) g_retired.push_back(kv.second);
  for (auto& kv : g_christmas) g_retired.push_back(kv.second);
  g_serving = std::move(next);
  g_christmas = std::move(christmas);
  std::map<Key, Blob> all = g_christmas;
  all.insert(g_serving.begin(), g_serving.end());
  for (const auto& kv : all) {
    if (kv.first.first == kCosmeticItemType || kv.first.first == kStockFixType) continue;  // specs, not game resources
    if (!g_registered.insert(kv.first).second) continue;
    auto* user = new Key(kv.first);  // lives as long as the registration (the process)
    const auto id = ids.find(kv.first);
    const std::string label = "cdn " + (id != ids.end() ? id->second : std::string("?"));
    evr::RegisterResourceTransform(kv.first.first, kv.first.second, &Serve, user, label.c_str());
  }
  g_items.clear();
  g_fixes.clear();
  for (const auto& kv : g_serving) {
    if (kv.first.first != kStockFixType) continue;
    StockFix f;
    std::string error;
    if (ParseStockFix(*kv.second, &f, &error)) {
      g_fixes.push_back(std::move(f));
    } else {
      Log(LogLevel::Warning, "[EVR.CDN] stock fix %016llx refused: %s", (unsigned long long)kv.first.second, error.c_str());
    }
  }
  for (const auto& kv : g_serving) {
    if (kv.first.first != kCosmeticItemType) continue;
    CosmeticItem it;
    std::string error;
    if (ParseCosmeticItem(*kv.second, &it, &error)) {
      g_items.push_back(std::move(it));
    } else {
      Log(LogLevel::Warning, "[EVR.CDN] cosmetic item %016llx refused: %s", (unsigned long long)kv.first.second,
          error.c_str());
    }
  }
  {
    std::map<std::uint64_t, std::string> sources;
    for (const CosmeticItem& it : g_items) sources[evr::Symbol64(it.internalName)] = it.source;
    evr_cosmetics::SetSourceLines(std::move(sources));
  }
  Log(LogLevel::Info,
      "[EVR.CDN] serving %zu resources, %zu cosmetic items and %zu stock fixes",
      g_serving.size() - g_items.size() - g_fixes.size(), g_items.size(), g_fixes.size());
}

// Adds a pack's entries for this platform to `idx` and their bytes to `next` ("when" entries to `christmas`). The first
// pack that has a resource wins.
void ReadPack(const std::string& dir, Index* idx, std::map<Key, Blob>* next, std::map<Key, Blob>* christmas,
              std::map<Key, std::string>* ids) {
  const nlohmann::json j = nlohmann::json::parse(ReadFile(dir + "\\" + kPackIndex), nullptr, false);
  Index pack;
  std::string error;
  // Schema 2: the pack has "when" entries (0.10.8 on). Builds before that refuse it whole, rather than serving its
  // Christmas-lobby-only textures everywhere.
  if (!j.is_object() || !j.contains("schema") || (j["schema"] != 1 && j["schema"] != 2) || !ParseEntries(j, &pack, &error)) {
    Log(LogLevel::Warning, "[EVR.CDN] %s not used: %s", dir.c_str(), error.empty() ? "schema" : error.c_str());
    return;
  }
  for (Entry& e : pack.entries) {
    const Key key{e.type, e.name};
    std::map<Key, Blob>* into = e.when.empty() ? next : christmas;
    if ((!e.platform.empty() && e.platform != "pc") || into->count(key) != 0) continue;
    std::string bytes = ReadFile(dir + "\\files\\" + e.sha256);
    if (bytes.size() != e.size || Sha256Hex(bytes) != e.sha256) {
      Log(LogLevel::Warning, "[EVR.CDN] %s: its file is missing or damaged", e.id.c_str());
      continue;
    }
    (*into)[key] = std::make_shared<const std::string>(std::move(bytes));
    if (into == next || ids->count(key) == 0) (*ids)[key] = e.id;
    idx->entries.push_back(std::move(e));
  }
}

// The item list as the game reads it: the stock list (stock fixes applied) plus the CDN's cosmetic items.
bool PatchItemList(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_items.empty() && g_fixes.empty()) return false;
  std::string patched;
  std::vector<std::string> skipped;
  if (!AppendCosmeticItems(std::string(static_cast<const char*>(original), size), g_items, &patched, &skipped)) {
    Log(LogLevel::Warning, "[EVR.CDN] item list not patched: unexpected layout (%llu bytes)", (unsigned long long)size);
    return false;
  }
  for (const std::string& n : skipped)
    Log(LogLevel::Warning, "[EVR.CDN] cosmetic item %s skipped (name exists or template missing)", n.c_str());
  const std::size_t renamed = ApplyStockFixes(&patched, g_fixes);
  if (g_itemList) g_retired.push_back(g_itemList);
  g_itemList = std::make_shared<const std::string>(std::move(patched));
  *out = g_itemList->data();
  *outSize = g_itemList->size();
  Log(LogLevel::Info, "[EVR.CDN] item list: %zu cosmetic items added, %zu stock items renamed",
      g_items.size() - skipped.size(), renamed);
  return true;
}

// A neutral default lobby poster, built here from nothing (no game art is read), served for evr_lobby_poster until the
// CDN's poster replaces it. It is fully independent of the menu's UPDATE card (ui_mnu_news_latest), which
// keeps its own texture: with no poster pack this plain tile shows, not the update art.
void BuildDefaultPoster() {
  namespace fp = nevr_friends_package;
  constexpr std::uint32_t w = 512, h = 256;  // 2:1, the poster's aspect; a solid fill needs no more
  fp::Bytes pixels(static_cast<std::size_t>(w) * h * 4);
  const std::uint8_t bgra[4] = {0x24, 0x1C, 0x14, 0xFF};  // a dark neutral (B, G, R, A)
  for (std::size_t i = 0; i < pixels.size(); i += 4) std::memcpy(pixels.data() + i, bgra, 4);
  fp::Bytes payload = fp::Dds(w, h, pixels);
  fp::Bytes descriptor = fp::TextureDescriptor(w, h, static_cast<std::uint32_t>(payload.size()));
  std::lock_guard<std::mutex> lock(g_mutex);
  g_posterDefault[0] = std::make_shared<const std::string>(reinterpret_cast<const char*>(descriptor.data()), descriptor.size());
  g_posterDefault[1] = std::make_shared<const std::string>(reinterpret_cast<const char*>(payload.data()), payload.size());
}

// evr_lobby_poster: the built-in default until the CDN serves a poster (its transform runs after this one).
bool PosterDefault(const void*, std::uint64_t, const void** out, std::uint64_t* outSize, void* user) {
  const auto slot = reinterpret_cast<std::uintptr_t>(user);
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_posterDefault[slot]) return false;  // not built: the names set's placeholder shows
  *out = g_posterDefault[slot]->data();
  *outSize = g_posterDefault[slot]->size();
  return true;
}

void MountNames(void* manager, const char* when) {
  const std::uint32_t r = evr::AddPackage(manager, kNamesSetId, g_setRoot.c_str());
  Log(r == 0 ? LogLevel::Info : LogLevel::Warning, "[EVR.CDN] names set %s when=%s result=%u",
      r == 0 ? "added" : "NOT added", when, r);
}

bool WriteNamesSetAt(const std::string& root, const nevr_friends_package::PackageSet& set) {
  char id[17];
  std::snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(kNamesSetId));
  const std::string win10 = root + "\\rad15\\win10";
  for (const std::string& d : {Dir(), root, root + "\\rad15", win10, win10 + "\\manifests", win10 + "\\packages"})
    CreateDirectoryA(d.c_str(), nullptr);
  return WriteFileAtomic(win10 + "\\manifests\\" + id, std::string(set.manifest.begin(), set.manifest.end())) &&
         WriteFileAtomic(win10 + "\\packages\\" + id + "_0", std::string(set.package.begin(), set.package.end()));
}

// Removes a folder and what is in it; what a running game holds stays (and goes at a later start).
void RemoveTreeQuietly(const std::string& dir) {
  WIN32_FIND_DATAA f;
  const HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &f);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      const std::string name = f.cFileName;
      if (name == "." || name == "..") continue;
      if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveTreeQuietly(dir + "\\" + name);
      else DeleteFileA((dir + "\\" + name).c_str());
    } while (FindNextFileA(h, &f));
    FindClose(h);
  }
  RemoveDirectoryA(dir.c_str());
}

// cdn\set; while another game still holds it (a restart before the last game has closed), cdn\set-<pid> for this run.
// Earlier runs' set-<pid> folders go once no game holds them.
bool WriteNamesSet(const std::vector<std::uint64_t>& names) {
  namespace fp = nevr_friends_package;
  fp::PackageSet set;
  if (!BuildNamesSet(names, fp::kWin10, &set)) return false;
  WIN32_FIND_DATAA f;
  const HANDLE h = FindFirstFileA((Dir() + "\\set-*").c_str(), &f);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveTreeQuietly(Dir() + "\\" + f.cFileName);
    } while (FindNextFileA(h, &f));
    FindClose(h);
  }
  g_setRoot = Dir() + "\\set";
  if (WriteNamesSetAt(g_setRoot, set)) return true;
  g_setRoot = Dir() + "\\set-" + std::to_string(GetCurrentProcessId());
  Log(LogLevel::Warning, "[EVR.CDN] cdn\\set is held (an earlier game still closing?): the names set goes in %s",
      g_setRoot.c_str());
  return WriteNamesSetAt(g_setRoot, set);
}

}  // namespace

void Start() {
  namespace fp = nevr_friends_package;
  void* const descriptor = reinterpret_cast<void*>(std::uintptr_t{0});
  void* const payload = reinterpret_cast<void*>(std::uintptr_t{1});
  BuildDefaultPoster();  // the neutral default evr_lobby_poster shows, decoupled from the UPDATE card
  evr::RegisterResourceTransform(fp::kTextureDescriptorType, kLobbyPoster, &PosterDefault, descriptor, "cdn poster default");
  evr::RegisterResourceTransform(fp::kTexturePayloadType, kLobbyPoster, &PosterDefault, payload, "cdn poster default");
  evr::RegisterResourceTransform(kRewardItemType, kRewardItemName, &PatchItemList, nullptr, "cdn items");
  Index idx;
  std::map<Key, Blob> next, christmas;
  std::map<Key, std::string> ids;
  for (const std::string& dir : PackDirs()) ReadPack(dir, &idx, &next, &christmas, &ids);
  const std::vector<std::uint64_t> names = TextureNames(idx, fp::kWin10, "pc");
  if (!WriteNamesSet(names)) {
    Log(LogLevel::Warning, "[EVR.CDN] names set NOT written");
  } else if (!evr::OnStockPackagesAdded(&MountNames)) {
    Log(LogLevel::Warning, "[EVR.CDN] AddPackage unavailable: names set not mounted");
  } else {
    Log(LogLevel::Info, "[EVR.CDN] names set: %zu texture names (evr_lobby_poster included)", names.size());
  }
  if (!christmas.empty()) Log(LogLevel::Info, "[EVR.CDN] %zu resources only for the Christmas lobby", christmas.size());
  if (!next.empty() || !christmas.empty()) Apply(std::move(next), std::move(christmas), ids);
  StartDownloads();
}

}  // namespace evr_cdn
