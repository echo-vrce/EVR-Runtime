// Lane U5: a compile check, with the NDK (arm64-v8a, android-29, -Wall -Wextra -Werror), of EVR-Runtime 0.10.7's
// platform-free headers that a Quest side would use. NOT part of evr-runtime.so (no CMake target names this file):
// it only proves the headers build for Android as they are. Nothing here runs.
#include "cdn/cdn_index.h"
#include "cdn/cdn_manifest.h"
#include "cdn/cdn_pack.h"
#include "cdn/zip_read.h"
#include "combat/manifest_merge.h"
#include "maps/lobby_ask_rules.h"

int evr_u5_upstream_parsers_compile_check() {
  std::vector<evr_cdn::WantedFile> files;
  const bool manifest = evr_cdn::ParseManifest("{}", evr_cdn::ChannelFolder("quest", "stable"), &files, nullptr);
  const bool member = evr_cdn::IsPackMember(evr_cdn::kPackIndex);
  const std::string map = evr_cdn::MapNameFromManifest("{}");
  evr_combat::RawManifest raw;
  const bool merge = evr_combat::ReadRawManifest(evr_combat::Bytes(), &raw);
  const evr_maps::AskPacket ask = evr_maps::MakeAsk(1, evr_maps::kWantChristmas);
  evr_maps::JoinTracker joins;
  return static_cast<int>(manifest) + member + static_cast<int>(map.size()) + merge + ask[5] +
         static_cast<int>(joins.Joining(0)) + (evr_maps::ReadAnswer(ask.data(), ask.size(), 1) ? 1 : 0);
}
