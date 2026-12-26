// Lobby-wide models, drawn block by block: runtime/tools/quest_packs/blocks.py puts their triangles in an order in which each
// block lies together, and this says which stretches of a draw's index list any view can see. Pure: tests/test_fullview.cpp.
// Whatever is not known is drawn whole. A block whose whole surface covers fewer than kFewPixels from here is left out too.
//
// The file: "EVRB", u32 draws, u32 blocks; per draw u64 mesh name, u32 first index, u32 indices, u32 first block, u32 blocks;
// per block u32 indices, f32 its surface in m2; then a table of sight.h with a piece per block.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "features/fullview/movers.h"

namespace evr::quest::fullview {

struct Run {
    std::uint32_t first = 0, count = 0;  // indices
};
constexpr std::size_t kMostRuns = 12;
constexpr float kPixel = 0.00075f;   // m per m of distance: finer than any resolution the game offers
constexpr float kFewPixels = 10;     // of the 5 million of an eye
constexpr std::uint32_t kSmallGap = 3 * 96;  // indices nobody sees that cost less than a draw of their own

class Blocks {
public:
    struct Draw {
        std::uint64_t mesh;
        std::uint32_t first, count, block, blocks;
    };

    bool Read(std::string bytes) {
        draws_.clear();
        std::uint32_t n = 0, m = 0;
        if (bytes.size() < 12 || std::memcmp(bytes.data(), "EVRB", 4) != 0) return false;
        std::memcpy(&n, bytes.data() + 4, 4), std::memcpy(&m, bytes.data() + 8, 4);
        const std::size_t table = 12 + std::size_t{n} * sizeof(Draw) + std::size_t{m} * 8;
        if (n == 0 || n > 4096 || m > 65536 || bytes.size() < table) return false;
        std::vector<Draw> draws(n);
        std::vector<std::uint32_t> sizes(m);
        std::memcpy(draws.data(), bytes.data() + 12, n * sizeof(Draw));
        few_.assign(m, 0);
        for (std::uint32_t i = 0; i < m; ++i) {
            float area = 0;
            std::memcpy(&sizes[i], bytes.data() + 12 + n * sizeof(Draw) + i * 8, 4);
            std::memcpy(&area, bytes.data() + 12 + n * sizeof(Draw) + i * 8 + 4, 4);
            if (!(area >= 0)) return false;
            few_[i] = area / (kFewPixels * kPixel * kPixel);  // the square of the distance from which it is that small, all of it facing us
        }
        for (const Draw& d : draws) {
            std::uint64_t sum = 0;
            if (d.blocks == 0 || d.block > m || d.blocks > m - d.block) return false;
            for (std::uint32_t i = 0; i < d.blocks; ++i) sum += sizes[d.block + i];
            if (sum != d.count) return false;
        }
        if (!sight_.Read(bytes.substr(table)) || sight_.Pieces() != m) return false;
        boxes_.resize(std::size_t{m} * 6);
        for (std::uint32_t i = 0; i < m; ++i) {
            float b[6];
            sight_.Box(i, b);
            for (int k = 0; k < 3; ++k) boxes_[i * 6 + k] = (b[k] + b[k + 3]) / 2, boxes_[i * 6 + 3 + k] = (b[k + 3] - b[k]) / 2;
        }
        std::sort(draws.begin(), draws.end(), Before);
        draws_ = std::move(draws), sizes_ = std::move(sizes);
        return true;
    }
    void SetNear(float metres) { sight_.SetNear(metres); }
    std::size_t Draws() const { return draws_.size(); }
    std::size_t Count() const { return sizes_.size(); }

    /// A bit per block: in this view, and seen from the eye's cell. known: whether the place of the eye is.
    void See(const Matrix& view, Point eye, bool known, std::vector<std::uint8_t>* out) const {
        std::vector<std::uint8_t> seen;
        const bool walls = known && sight_.AddSeen(eye, &seen);
        out->assign((sizes_.size() + 7) / 8, 0);
        float plane[5][4];  // inside: x a + y b + z c + d >= 0
        for (int k = 0; k < 4; ++k) {
            const float x = view.m[k * 4], y = view.m[k * 4 + 1], w = view.m[k * 4 + 3];
            plane[0][k] = w + x, plane[1][k] = w - x, plane[2][k] = w + y, plane[3][k] = w - y, plane[4][k] = w;
        }
        for (std::size_t i = 0; i < sizes_.size(); ++i) {
            if (walls && (seen[i / 8] >> (i % 8) & 1) == 0) continue;
            const float *c = &boxes_[i * 6], *h = c + 3;
            bool in = true;
            for (const auto& p : plane)
                in &= p[0] * c[0] + p[1] * c[1] + p[2] * c[2] + p[3] + std::fabs(p[0]) * h[0] + std::fabs(p[1]) * h[1] + std::fabs(p[2]) * h[2] >= 0;
            if (known) {
                const float e[3] = {eye.x, eye.y, eye.z};
                float far = 0;
                for (int k = 0; k < 3; ++k) {
                    const float gap = std::max(0.f, std::fabs(e[k] - c[k]) - h[k]);
                    far += gap * gap;
                }
                in &= far <= few_[i];
            }
            if (in) (*out)[i / 8] |= std::uint8_t(1u << (i % 8));
        }
    }

    bool Has(std::uint64_t mesh) const {
        const auto it = std::lower_bound(draws_.begin(), draws_.end(), Draw{mesh, 0, 0, 0, 0}, Before);
        return it != draws_.end() && it->mesh == mesh;
    }
    const Draw* Find(std::uint64_t mesh, std::uint32_t first, std::uint32_t count) const {
        const Draw key{mesh, first, 0, 0, 0};
        const auto it = std::lower_bound(draws_.begin(), draws_.end(), key, Before);
        return it != draws_.end() && it->mesh == mesh && it->first == first && it->count == count ? &*it : nullptr;
    }

    /// The stretches of this draw to draw; how many. seen: a bit per block. All of it in one stretch when there would be too many.
    std::size_t Runs(const Draw& d, const std::vector<std::uint8_t>& seen, Run out[kMostRuns]) const {
        std::size_t n = 0;
        std::uint32_t at = d.first;
        for (std::uint32_t i = d.block; i < d.block + d.blocks; at += sizes_[i++]) {
            if (i / 8 < seen.size() && (seen[i / 8] >> (i % 8) & 1) == 0) continue;
            if (n != 0 && at - (out[n - 1].first + out[n - 1].count) <= kSmallGap) {
                out[n - 1].count = at + sizes_[i] - out[n - 1].first;
            } else if (n == kMostRuns) {
                out[n - 1].count = at + sizes_[i] - out[n - 1].first;  // the last one goes on
            } else {
                out[n++] = {at, sizes_[i]};
            }
        }
        return n;
    }

private:
    static_assert(sizeof(Draw) == 24);
    static bool Before(const Draw& a, const Draw& b) { return a.mesh != b.mesh ? a.mesh < b.mesh : a.first < b.first; }
    std::vector<Draw> draws_;
    std::vector<std::uint32_t> sizes_;
    std::vector<float> boxes_;  // middle, half size
    std::vector<float> few_;
    Sight sight_;
};

}  // namespace evr::quest::fullview
