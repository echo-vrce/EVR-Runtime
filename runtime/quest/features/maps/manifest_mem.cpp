#include "features/maps/manifest_mem.h"

#include <atomic>
#include <cstring>

#include "crash/guard.h"

namespace evr::quest::maps {
namespace {

constexpr uint64_t kPackagesVaddr = 0x376ed60;
std::atomic<uint64_t> g_bias{0};
guard::Site s_table("maps.manifest");

struct Table {
    uint64_t at = 0, count = 0;
    uint32_t stride = 0;
};

bool Tables(Table* res, Table* info) {
    const uint64_t bias = g_bias.load();
    uint64_t packages = 0, m = 0, w[14 + 1] = {};
    if (bias == 0 || !guard::Read(s_table, bias + kPackagesVaddr, &packages, 8) || packages == 0 ||
        !guard::Read(s_table, packages + 8, &m, 8) || m == 0 || !guard::Read(s_table, m, w, sizeof w))
        return false;
    *res = {w[0], w[6], 32};
    *info = {w[8], w[14], 40};
    const bool sorted = (w[7] & 1) == 0;
    return res->at != 0 && info->at != 0 && res->count != 0 && res->count == info->count && res->count < (1u << 24) && sorted;
}

// The entry's address, 0 when it is not there. *ok false: the table could not be read.
uint64_t Find(const Table& t, uint64_t type, uint64_t name, bool* ok) {
    const int64_t want[2] = {static_cast<int64_t>(type), static_cast<int64_t>(name)};
    uint64_t lo = 0, hi = t.count;
    *ok = true;
    while (lo < hi) {
        const uint64_t mid = lo + (hi - lo) / 2, at = t.at + mid * t.stride;
        int64_t k[2];
        if (!guard::Read(s_table, at, k, sizeof k)) return *ok = false, 0;
        if (k[0] == want[0] && k[1] == want[1]) return at;
        if (k[0] < want[0] || (k[0] == want[0] && k[1] < want[1])) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

struct Place {
    uint64_t res, info;
};
bool Places(const Plan& p, std::vector<Place>* out) {
    Table res, info;
    if (!Tables(&res, &info)) return false;
    out->clear();
    for (const Swap& s : p) {
        bool okR = false, okI = false;
        const Place at{Find(res, s.type, s.name, &okR), Find(info, s.type, s.name, &okI)};
        if (!okR || !okI || at.res == 0 || at.info == 0) return false;
        out->push_back(at);
    }
    return true;
}
bool ReadAt(const std::vector<Place>& at, std::vector<Entry>* out) {
    out->resize(at.size());
    for (std::size_t i = 0; i < at.size(); ++i)
        if (!guard::Read(s_table, at[i].res + 16, (*out)[i].place, sizeof(Entry::place)) ||
            !guard::Read(s_table, at[i].info + 16, (*out)[i].info, sizeof(Entry::info)))
            return false;
    return true;
}

}  // namespace

void SetLibR15(uint64_t bias) { g_bias.store(bias); }

Presence InManifest(uint64_t type, uint64_t name) {
    Table res, info;
    if (!Tables(&res, &info)) return Presence::kUnknown;
    bool ok = false;
    const uint64_t at = Find(res, type, name, &ok);
    return !ok ? Presence::kUnknown : at != 0 ? Presence::kYes : Presence::kNo;
}

bool ReadEntries(const Plan& p, std::vector<Entry>* out) {
    std::vector<Place> at;
    return Places(p, &at) && ReadAt(at, out);
}

bool PointAt(const Plan& p, Side side, const char** why) {
    std::vector<Place> at;
    std::vector<Entry> now;
    if (!Places(p, &at) || !ReadAt(at, &now)) return *why = "an entry is missing from the game's table", false;
    uint32_t moved = 0;
    const Side is = SideOf(p, now, &moved);
    if (is == Side::kNeither) return *why = "the game's table does not hold the entries that were mounted", false;
    if (is == side) return true;
    // The table is the game's heap, written by the game itself when it adds a package; read just now through the guard.
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Entry e = InTable(side == Side::kChristmas ? p[i].christmas : p[i].stock, moved);
        std::memcpy(reinterpret_cast<void*>(at[i].res + 16), e.place, sizeof e.place);
        std::memcpy(reinterpret_cast<void*>(at[i].info + 16), e.info, sizeof e.info);
    }
    std::atomic_thread_fence(std::memory_order_seq_cst);
    return true;
}

}  // namespace evr::quest::maps
