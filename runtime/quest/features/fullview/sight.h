// Which of a level's pieces can be seen from where: a table made on a PC by ray casting (runtime/tools/quest_packs/sight/).
// Pure: PC and Quest tests run it. Everything it does not know counts as seen.
//
// The file, little endian: "EVRV", u32 1, float lo[3], float cell, u32 nx, ny, nz, u32 pieces, u32 rows; a box per piece
// (float min[3], max[3], level space); u16 row per cell (x first, then y, then z), 0xffff: none; the rows, one bit per piece,
// 1 = seen from somewhere in that cell.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "features/fullview/view_math.h"

namespace evr::quest::fullview {

struct Point {
    float x = 0, y = 0, z = 0;
};

/// Where a view-projection looks from: the point with clip x = y = w = 0. False: there is none.
inline bool EyeOf(const Matrix& m, Point* eye) {
    const double a[3][4] = {{m.m[0], m.m[4], m.m[8], -m.m[12]}, {m.m[1], m.m[5], m.m[9], -m.m[13]}, {m.m[3], m.m[7], m.m[11], -m.m[15]}};
    const auto det = [&](int i, int j, int k) {
        return a[0][i] * (a[1][j] * a[2][k] - a[1][k] * a[2][j]) - a[0][j] * (a[1][i] * a[2][k] - a[1][k] * a[2][i]) +
               a[0][k] * (a[1][i] * a[2][j] - a[1][j] * a[2][i]);
    };
    const double d = det(0, 1, 2);
    if (!(std::fabs(d) > 1e-9)) return false;
    *eye = {float(det(3, 1, 2) / d), float(det(0, 3, 2) / d), float(det(0, 1, 3) / d)};
    return std::isfinite(eye->x) && std::isfinite(eye->y) && std::isfinite(eye->z);
}

class Sight {
public:
    /// Metres around the eye whose cells count too: both eyes, and a frame of movement. Less for a table made by drawing (see.py),
    /// whose cells were looked at from their corners.
    static constexpr float kNear = 0.35f, kNearDrawn = 0.12f;
    void SetNear(float metres) { near_ = metres; }

    bool Read(std::string bytes) {
        pieces_ = 0;
        struct Head {
            char magic[4];
            std::uint32_t version;
            float lo[3], cell;
            std::uint32_t nx, ny, nz, pieces, rows;
        } h;
        if (bytes.size() < sizeof h) return false;
        std::memcpy(&h, bytes.data(), sizeof h);
        if (std::memcmp(h.magic, "EVRV", 4) != 0 || h.version != 1 || !(h.cell >= 0.5f && h.cell <= 16) || h.nx == 0 || h.nx > 512 ||
            h.ny == 0 || h.ny > 512 || h.nz == 0 || h.nz > 512 || h.pieces == 0 || h.pieces > 0x4000 || h.rows > 0xffff)
            return false;
        for (float v : h.lo)
            if (!(std::fabs(v) < 10000)) return false;
        const std::size_t cells = std::size_t{h.nx} * h.ny * h.nz, stride = (h.pieces + 7) / 8;
        if (bytes.size() != sizeof h + h.pieces * 24 + cells * 2 + h.rows * stride) return false;
        const std::size_t index = sizeof h + h.pieces * 24;
        for (std::size_t i = 0; i < cells; ++i) {
            std::uint16_t r;
            std::memcpy(&r, bytes.data() + index + i * 2, 2);
            if (r != 0xffff && r >= h.rows) return false;
        }
        bytes_ = std::move(bytes);
        std::memcpy(lo_, h.lo, sizeof lo_);
        cell_ = h.cell;
        n_[0] = h.nx, n_[1] = h.ny, n_[2] = h.nz;
        boxes_ = sizeof h;
        index_ = index;
        rows_ = index + cells * 2;
        stride_ = stride;
        pieces_ = h.pieces;
        return true;
    }

    std::uint32_t Pieces() const { return pieces_; }

    /// Adds what is seen from around `eye` to `seen`. False: the table does not know this place.
    bool AddSeen(Point eye, std::vector<std::uint8_t>* seen) const {
        if (pieces_ == 0) return false;
        const int at = Row(eye);
        if (at < 0) return false;
        seen->resize(stride_);
        int done[8], n = 0;
        for (int k = 0; k < 8; ++k) {
            const int r = Row({eye.x + (k & 1 ? near_ : -near_), eye.y + (k & 2 ? near_ : -near_), eye.z + (k & 4 ? near_ : -near_)});
            bool had = r < 0;
            for (int i = 0; i < n; ++i) had |= done[i] == r;
            if (had) continue;
            done[n++] = r;
            const char* row = bytes_.data() + rows_ + std::size_t(r) * stride_;
            for (std::size_t b = 0; b < stride_; ++b) (*seen)[b] |= std::uint8_t(row[b]);
        }
        return true;
    }

    bool Box(std::uint32_t piece, float box[6]) const {
        if (piece >= pieces_) return false;
        std::memcpy(box, bytes_.data() + boxes_ + piece * 24, 24);
        return true;
    }

    /// Whether what the game holds at place `piece` of its list is the piece the table means.
    bool Is(std::uint32_t piece, const float sphere[4]) const {
        if (piece >= pieces_) return false;
        float b[6];
        std::memcpy(b, bytes_.data() + boxes_ + piece * 24, sizeof b);
        float half = 0;
        for (int k = 0; k < 3; ++k) {
            if (!(sphere[k] >= b[k] - 0.1f && sphere[k] <= b[k + 3] + 0.1f)) return false;
            half += (b[k + 3] - b[k]) * (b[k + 3] - b[k]) / 4;
        }
        return sphere[3] > 0 && sphere[3] <= std::sqrt(half) * 1.5f + 0.2f;
    }

private:
    int Row(Point p) const {
        const float v[3] = {p.x, p.y, p.z};
        std::size_t c[3];
        for (int k = 0; k < 3; ++k) {
            const float f = (v[k] - lo_[k]) / cell_;
            if (!(f >= 0 && f < float(n_[k]))) return -1;
            c[k] = std::size_t(f);
        }
        std::uint16_t r;
        std::memcpy(&r, bytes_.data() + index_ + (c[0] + n_[0] * (c[1] + n_[1] * c[2])) * 2, 2);
        return r == 0xffff ? -1 : r;
    }

    std::string bytes_;
    float lo_[3] = {}, cell_ = 1, near_ = kNear;
    std::size_t n_[3] = {}, boxes_ = 0, index_ = 0, rows_ = 0, stride_ = 0;
    std::uint32_t pieces_ = 0;
};

}  // namespace evr::quest::fullview
