#include "friends/friends_panel_resources.h"

#include <windows.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "friends/friends_canvas.h"
#include "friends/friends_edits.h"
#include "friends/friends_package.h"
#include "friends/evr_compat.h"

namespace nevr_friends_panel_resources {
namespace {

namespace fc = nevr_friends_canvas;
namespace fp = nevr_friends_package;
using Bytes = std::vector<std::uint8_t>;

// ---- the pictures set ----

bool ReadFile(const std::string& path, Bytes* out) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) return false;
  Bytes b;
  std::uint8_t chunk[65536];
  for (std::size_t n; (n = std::fread(chunk, 1, sizeof(chunk), f)) > 0;) b.insert(b.end(), chunk, chunk + n);
  std::fclose(f);
  *out = std::move(b);
  return true;
}

bool WriteFile(const std::string& path, const Bytes& bytes) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) return false;
  const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
  return std::fclose(f) == 0 && ok;
}

// Creates every directory of `dir` that is missing.
void MakeDirectories(const std::string& dir) {
  for (std::size_t at = dir.find('\\', 3); at != std::string::npos; at = dir.find('\\', at + 1))
    CreateDirectoryA(dir.substr(0, at).c_str(), nullptr);
  CreateDirectoryA(dir.c_str(), nullptr);
}

nevr_friends_edits::Edits& Edits() {
  static nevr_friends_edits::Edits edits(nevr_friends_level::kLevel);
  return edits;
}

}  // namespace

bool WritePicturesSet(const std::string& data_root) {
  fp::PackageSet set;
  if (!fp::BuildFriendsPictures(fp::kWin10, fc::kPictureRows, fc::kSlots, &set)) {
    Log(EchoVR::LogLevel::Warning, "[NEVR.MENU] friends panel pictures set NOT written reason=build_failed");
    return false;
  }
  char id[17];
  std::snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(fp::kSetId));
  const std::string manifests = data_root + "\\rad15\\win10\\manifests", packages = data_root + "\\rad15\\win10\\packages";
  const std::array<std::pair<std::string, const Bytes*>, 2> files = {
      {{manifests + "\\" + id, &set.manifest}, {packages + "\\" + id + "_0", &set.package}}};
  int written = 0;
  for (const auto& f : files) {
    Bytes there;
    if (ReadFile(f.first, &there) && there == *f.second) continue;
    MakeDirectories(f.first.substr(0, f.first.rfind('\\')));
    if (!WriteFile(f.first, *f.second)) {
      Log(EchoVR::LogLevel::Warning, "[NEVR.MENU] friends panel pictures set NOT written path=%s error=%lu", f.first.c_str(),
          GetLastError());
      return false;
    }
    ++written;
  }
  Log(EchoVR::LogLevel::Info, "[NEVR.MENU] friends panel pictures set ready root=%s files_written=%d manifest_bytes=%zu package_bytes=%zu",
      data_root.c_str(), written, set.manifest.size(), set.package.size());
  return true;
}

int RegisterTransforms() {
  int registered = 0;
  auto& edits = Edits().list;
  for (auto& e : edits)
    registered += RegisterResourceTransform(e.type, e.name, &nevr_friends_edits::Serve, &e, e.label) ? 1 : 0;
  Log(registered == static_cast<int>(edits.size()) ? EchoVR::LogLevel::Info : EchoVR::LogLevel::Warning,
      "[NEVR.MENU] friends panel transforms registered=%d of %zu", registered, edits.size());
  return registered;
}

}  // namespace nevr_friends_panel_resources
