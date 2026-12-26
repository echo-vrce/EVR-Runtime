// The package sets, scripts and side files of the packs in use, laid over the installed game data without touching it.
//
// Everything that needs new keys (content packs, the models of a cosmetics pack, the names set of new textures) is
// merged into ONE manifest, the stock set's (kStockSet), and handed to the game where it opens the installed one
// (cdn_redirect.h). So CResourceManager::AddPackage is neither patched nor called: Ducky's season mount checks that
// function's first words and its import slot and refuses the Christmas lobby when either differs (runtime/quest/README.md).
//
// Order, a later one wins: the installed set, the names of new textures, the model sets of cosmetics packs, the content
// packs by their "order", then path. A content pack is used whole or not at all.
// The Christmas pack comes last whatever its order says: what it replaces keeps pointing at the data below it (maps/
// lobby_swap.h), so every server that does not host the Christmas lobby shows the normal one.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "features/cdn/cdn_store_quest.h"

namespace evr::quest::cdn {

inline constexpr const char* kStockSet = "48037dc70b0ecab2";
/// The installed data, below <media>/files (the same words Ducky's season check uses).
inline constexpr const char* kDataBelowFiles = "/_data/5932408047/rad15/android";

struct UsedPack {
    std::string path, id, sha256, dir;  // id empty: a posters or cosmetics pack
};
/// The Christmas lobby (features/maps): in the merged manifest, but dormant until a server that hosts it is joined.
struct Christmas {
    std::string plan;           // maps::PlanBytes; empty: no Christmas pack in use
    std::string key, from, to;  // the pack's sha256 and its season
};
inline constexpr const char* kChristmasId = "xmas";
struct InUse {
    std::map<std::string, std::string> data;  // "manifests/<hash>" and "packages/<hash>_<n>" -> the file to open instead
    std::map<std::string, std::string> side;  // "decals.bin", "season.xmas" (below afk/) -> file
    std::vector<UsedPack> packs;
    Christmas christmas;
    std::vector<std::uint64_t> names;         // new texture names the merged manifest lists
    bool chassis = false;                     // the light Delta-13 and Jack models are in the merged manifest
    bool friends = false;                     // the FRIENDS panel's pictures are in the merged manifest
    bool ownSight = false;                    // the runtime's own evr_sight tables fit these packs (cdn_sight.h)
};

/// Decides what is used and writes the merged manifest to `servedDir`. `month`, `day`: today. `friends`: with the FRIENDS
/// panel's placeholder pictures (features/friends/panel_quest).
InUse BuildInUse(const std::vector<Pack>& packs, const std::string& dataDir, const std::string& servedDir, int month, int day,
                 bool friends = false);

}  // namespace evr::quest::cdn
