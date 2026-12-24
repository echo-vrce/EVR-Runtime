// The Christmas lobby that can be switched per load. Pure logic (tests/test_maps.cpp, also run on the real manifests).
//
// PC replaces a map file as it loads. On Quest the Christmas lobby is a package laid over the installed manifest, so its
// 51 changed entries (the lobby level, its two wings) would hold for every server. Instead the manifest that is mounted
// is the DORMANT one: every package and every new entry of the Christmas pack is there, but the entries it replaces still
// point at the installed ones. Mounted alone, that is the normal lobby. Just before a lobby loads, and only when its
// server hosts the Christmas one, those entries are pointed at the Christmas data in the game's own table (maps_quest.cpp).
//
// For whoever mounts the pack (features/cdn), once `without` (installed + combat) and `with` (Christmas merged over it by
// evr_combat::MergeOwnResources) exist, both in the form the game will be given (the Quest's block layout, not the
// repacked one the merge works in: the block numbers differ): PlanLobby(without, with, &dormant, &plan, &why); mount `dormant` instead of
// `with`, keep PlanBytes(plan) beside it, and call maps::UseChristmas(...) at every start (maps_quest.h).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "combat/manifest_merge.h"

namespace evr::quest::maps {

using evr_combat::Bytes;

constexpr uint64_t kLobbyLowspec = 0x05361c73bb73db19ULL;  // mpl_lobby_b2_lowspec: the lobby level Quest has
constexpr uint64_t kLobbyFull = 0xd09afd15b1c75c04ULL;     // mpl_lobby_b2: its name on PC and on the wire
inline bool IsLobby(uint64_t level) { return level == kLobbyLowspec || level == kLobbyFull; }

// What an entry says: block, offset, size and two u16 (16 bytes), and its info (24 bytes).
struct Entry {
    unsigned char place[16];
    unsigned char info[24];
    bool operator==(const Entry& o) const {
        return std::memcmp(place, o.place, sizeof place) == 0 && std::memcmp(info, o.info, sizeof info) == 0;
    }
};
struct Swap {
    uint64_t type, name;
    Entry stock, christmas;
};
static_assert(sizeof(Swap) == 96, "written to disk as it is");
using Plan = std::vector<Swap>;
constexpr std::size_t kMaxSwaps = 4096;

inline Entry EntryAt(const unsigned char* res, const unsigned char* info) {
    Entry e;
    std::memcpy(e.place, res + 16, sizeof e.place);
    std::memcpy(e.info, info + 16, sizeof e.info);
    return e;
}

inline bool PlanLobby(const Bytes& without, const Bytes& with, Bytes* dormant, Plan* plan, std::string* why) {
    evr_combat::RawManifest a, b;
    if (!evr_combat::ReadRawManifest(without, &a) || !evr_combat::ReadRawManifest(with, &b))
        return *why = "not a manifest", false;
    if (b.packages <= a.packages || b.resources < a.resources)
        return *why = "the Christmas manifest does not add to the other one", false;
    std::map<std::pair<uint64_t, uint64_t>, std::size_t> at;
    for (std::size_t i = 0; i < a.resources; ++i) {
        uint64_t k[2];
        std::memcpy(k, a.res + 32 * i, sizeof k);
        if (!at.emplace(std::make_pair(k[0], k[1]), i).second) return *why = "an entry is there twice", false;
    }
    Bytes out = with;
    Plan p;
    bool lobby = false;
    std::size_t kept = 0;
    const std::size_t res0 = static_cast<std::size_t>(b.res - with.data()), info0 = static_cast<std::size_t>(b.info - with.data());
    for (std::size_t i = 0; i < b.resources; ++i) {
        uint64_t k[2];
        std::memcpy(k, b.res + 32 * i, sizeof k);
        const auto it = at.find({k[0], k[1]});
        if (it == at.end()) continue;  // new: nothing asks for it until the Christmas lobby loads
        ++kept;
        Swap s{k[0], k[1], EntryAt(a.res + 32 * it->second, a.info + 40 * it->second), EntryAt(b.res + 32 * i, b.info + 40 * i)};
        if (s.stock == s.christmas) continue;
        std::memcpy(out.data() + res0 + 32 * i + 16, s.stock.place, sizeof s.stock.place);
        std::memcpy(out.data() + info0 + 40 * i + 16, s.stock.info, sizeof s.stock.info);
        lobby |= k[1] == kLobbyLowspec;
        p.push_back(s);
    }
    if (kept != a.resources) return *why = "the Christmas manifest lost entries of the other one", false;
    if (p.empty() || p.size() > kMaxSwaps || !lobby) return *why = "it does not change the lobby", false;
    // The blocks the untouched entries point at must be the same ones: the merge only appends.
    if (a.blocks < 1 + a.packages || std::memcmp(a.blk, b.blk, 16 * (a.blocks - 1 - a.packages)) != 0)
        return *why = "the installed blocks moved", false;
    *dormant = std::move(out);
    *plan = std::move(p);
    return true;
}

constexpr char kPlanMagic[8] = {'E', 'V', 'R', 'S', 'W', 'A', 'P', '1'};
inline std::string PlanBytes(const Plan& p) {
    std::string s(kPlanMagic, sizeof kPlanMagic);
    if (!p.empty()) s.append(reinterpret_cast<const char*>(p.data()), p.size() * sizeof(Swap));
    return s;
}
inline bool ReadPlan(const std::string& s, Plan* out) {
    const std::size_t body = s.size() - std::min(s.size(), sizeof kPlanMagic);
    if (body == 0 || body % sizeof(Swap) != 0 || body / sizeof(Swap) > kMaxSwaps ||
        std::memcmp(s.data(), kPlanMagic, sizeof kPlanMagic) != 0)
        return false;
    out->resize(body / sizeof(Swap));
    std::memcpy(out->data(), s.data() + sizeof kPlanMagic, body);
    return true;
}

// The game's table holds the same entries with every block number moved by one constant (the blocks of the packages
// added before). What an entry of the file looks like there:
inline Entry InTable(Entry e, uint32_t moved) {
    uint32_t block;
    std::memcpy(&block, e.place, 4);
    block += moved;
    std::memcpy(e.place, &block, 4);
    return e;
}
enum class Side { kNeither, kStock, kChristmas };
// Which side the table is on. `now` = the table's entries in the plan's order. All of one side, or kNeither.
inline Side SideOf(const Plan& p, const std::vector<Entry>& now, uint32_t* moved) {
    if (p.empty() || now.size() != p.size()) return Side::kNeither;
    for (const Side side : {Side::kStock, Side::kChristmas}) {
        const auto want = [&](std::size_t i) -> const Entry& { return side == Side::kStock ? p[i].stock : p[i].christmas; };
        uint32_t have, file;
        std::memcpy(&have, now[0].place, 4);
        std::memcpy(&file, want(0).place, 4);
        bool all = true;
        for (std::size_t i = 0; i < p.size() && all; ++i) all = now[i] == InTable(want(i), have - file);
        if (all) return *moved = have - file, side;
    }
    return Side::kNeither;
}

}  // namespace evr::quest::maps
