// Models the game draws whole or not at all, though most of them is behind the player or a wall: a string of lights across the
// Christmas lobby, the hologram of the arena in combat's part of it. A table (runtime/tools/quest_packs/sight.py, `movers`)
// says which of their parts can be seen from where. Pure: tests/test_fullview.cpp. Whatever is not known is drawn.
//
// The file: "EVRM", u32 n; n rows (u64 model, float place[3], u32 mesh, 0xffffffff: all of them); then a table of sight.h with
// a piece per row.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "features/fullview/sight.h"

namespace evr::quest::fullview {

struct Part {
    std::uint64_t model = 0;
    float place[3] = {};
    std::uint32_t mesh = 0;
};
constexpr std::uint32_t kWholeModel = 0xffffffff;

/// Where the game looks from and what it takes to be in view; `seen`: a bit per row of the table, empty: not known here.
struct Look {
    std::uint64_t at = 0;  // ns
    Matrix view;
    std::vector<std::uint8_t> seen;
    std::vector<std::uint8_t> blocks;  // blocks.h: a bit per block in view and in sight
};

/// Whether a box may be in view: no side of the view has all of it outside.
inline bool InView(const Matrix& vp, const float box[6]) {
    int out[5] = {};
    for (int i = 0; i < 8; ++i) {
        const float x = box[i & 1 ? 3 : 0], y = box[i & 2 ? 4 : 1], z = box[i & 4 ? 5 : 2];
        const auto row = [&](int k) { return x * vp.m[k] + y * vp.m[4 + k] + z * vp.m[8 + k] + vp.m[12 + k]; };
        const float cx = row(0), cy = row(1), cw = row(3);
        out[0] += cx < -cw, out[1] += cx > cw, out[2] += cy < -cw, out[3] += cy > cw, out[4] += cw <= 0;
    }
    for (int n : out)
        if (n == 8) return false;
    return true;
}

class Movers {
public:
    bool Read(std::string bytes) {
        parts_.clear();
        std::uint32_t n = 0;
        if (bytes.size() < 8 || std::memcmp(bytes.data(), "EVRM", 4) != 0) return false;
        std::memcpy(&n, bytes.data() + 4, 4);
        if (n == 0 || n > 4096 || bytes.size() < 8 + std::size_t{n} * kRow) return false;
        std::vector<Part> parts(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            const char* r = bytes.data() + 8 + i * kRow;
            std::memcpy(&parts[i].model, r, 8), std::memcpy(parts[i].place, r + 8, 12), std::memcpy(&parts[i].mesh, r + 20, 4);
        }
        if (!sight_.Read(bytes.substr(8 + n * kRow)) || sight_.Pieces() != n) return false;
        parts_ = std::move(parts);
        return true;
    }
    void SetNear(float metres) { sight_.SetNear(metres); }
    std::size_t Parts() const { return parts_.size(); }

    /// Fills look->seen for this eye; empty when the table does not know the place.
    void From(Point eye, Look* look) const {
        look->seen.clear();
        if (!sight_.AddSeen(eye, &look->seen)) look->seen.clear();
    }

    bool AnyAt(const float place[3]) const {
        for (const Part& p : parts_)
            if (Same(p, p.model, place)) return true;
        return false;
    }

    /// The rows of a model that stands here: [first, last). None: the table does not have it.
    std::pair<std::size_t, std::size_t> Rows(std::uint64_t model, const float place[3]) const {
        std::size_t a = 0;
        for (; a < parts_.size() && !Same(parts_[a], model, place); ++a) {}
        std::size_t b = a;
        for (; b < parts_.size() && Same(parts_[b], model, place); ++b) {}
        return {a, b};
    }

    /// Whether a row can be seen by one of the looks.
    bool Seen(std::size_t row, const Look* looks, std::size_t n) const {
        float box[6];
        if (n == 0 || !sight_.Box(std::uint32_t(row), box)) return true;
        for (std::size_t i = 0; i < n; ++i) {
            const Look& l = looks[i];
            if (InView(l.view, box) && (row / 8 >= l.seen.size() || (l.seen[row / 8] >> (row % 8) & 1) != 0)) return true;
        }
        return false;
    }
    std::uint32_t Mesh(std::size_t row) const { return parts_[row].mesh; }

private:
    static constexpr std::size_t kRow = 24;
    static bool Same(const Part& p, std::uint64_t model, const float at[3]) {
        return p.model == model && std::fabs(p.place[0] - at[0]) < 0.05f && std::fabs(p.place[1] - at[1]) < 0.05f && std::fabs(p.place[2] - at[2]) < 0.05f;
    }
    std::vector<Part> parts_;
    Sight sight_;
};

}  // namespace evr::quest::fullview
