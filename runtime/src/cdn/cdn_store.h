// cdn/cdn_store.h: what this install holds of the public CDN (cdn_manifest.h), PC side.
//
// A worker reads the manifest once per game start, downloads what is missing (slowly, resumable), checks it against its
// sha256 from the disk, and leaves it in plugins\cdn. The NEXT start puts it in use, before the game reads anything:
// maps go to plugins\echomaps\maps, packs are read where they are. A file the manifest no longer lists is taken out of
// use the same way. A map the player put there is never replaced or removed.
//
//   plugins\cdn\cdn.json          the state (State)
//   plugins\cdn\store\<sha256>    maps waiting for the next start; <sha256>.part: a download
//   plugins\cdn\packs\<sha256>\   packs, unpacked
#pragma once

#include <string>
#include <vector>

namespace evr_cdn {

/// Puts what the last run downloaded in use. Before the map loader and every package set.
void Prepare();

/// The unpacked folders of the packs in use, in path order. Valid after Prepare.
const std::vector<std::string>& PackDirs();

/// Starts the download worker.
void StartDownloads();

}  // namespace evr_cdn
