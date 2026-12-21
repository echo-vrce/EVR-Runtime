// cdn/cdn.h: maps, posters and cosmetics from cdn.readyatdusk.com. What is there is the manifest of
// github.com/echo-vrce/cdn-manifest (cdn_manifest.h: folders and names); cdn_store.h downloads it for the next start.
#pragma once

namespace evr_cdn {

/// Serves the posters and cosmetics of the packs in use (cdn_store.h Prepare comes first), then starts the downloads.
void Start();

}  // namespace evr_cdn
