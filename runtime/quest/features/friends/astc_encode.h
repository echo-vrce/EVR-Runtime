// A small ASTC encoder for the friends' avatars: RGBA in, 8x8 LDR blocks out, the format every texture of the Quest's
// data has (friends_package.h). The PC serves the same pictures uncompressed.
//
// One block shape only (the "ASTC specification", Khronos Data Format 1.3, chapter 23): one partition, endpoint mode 8
// (two opaque RGB colours), a 5 x 5 grid of 3-bit weights. That leaves 36 bits for six endpoint values, so each is 6 bits:
// all fields are plain bits, no trits or quints. A block of one colour is a void-extent block. Checked against Arm's
// astcenc: its decoder reads these blocks as the decoder in the test does. Pure, no platform headers.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "friends/friends_package.h"

namespace evr::quest::friends::astc {

inline constexpr int kSide = 8, kGrid = 5, kTexels = kSide * kSide, kWeights = kGrid * kGrid;
inline constexpr std::uint32_t kMode = 0x0F3;  // 5 x 5 weights of 3 bits, one plane

using Block = std::array<std::uint8_t, 16>;
using Colour = std::array<float, 3>;

inline int Weight64(int v) {  // a 3-bit weight as the decoder expands it, 0..64
    const int w = (v << 3) | v;
    return w > 32 ? w + 1 : w;
}
inline int Endpoint8(int v) { return (v << 2) | (v >> 4); }

/// How much each grid weight counts in each texel, in sixteenths (the specification's bilinear infill).
struct Infill {
    std::array<std::array<std::uint8_t, kWeights>, kTexels> at{};
    Infill() {
        constexpr int d = (1024 + kSide / 2) / (kSide - 1);
        for (int y = 0; y < kSide; ++y)
            for (int x = 0; x < kSide; ++x) {
                const int gx = (d * x * (kGrid - 1) + 32) >> 6, gy = (d * y * (kGrid - 1) + 32) >> 6;
                const int jx = gx >> 4, fx = gx & 15, jy = gy >> 4, fy = gy & 15;
                const int w11 = (fx * fy + 8) >> 4, w10 = fy - w11, w01 = fx - w11, w00 = 16 - fx - fy + w11;
                auto& t = at[static_cast<std::size_t>(y * kSide + x)];
                const auto put = [&](int cx, int cy, int w) {
                    if (w != 0) t[static_cast<std::size_t>(cy * kGrid + cx)] = static_cast<std::uint8_t>(w);
                };
                put(jx, jy, w00);
                put(jx + 1, jy, w01);
                put(jx, jy + 1, w10);
                put(jx + 1, jy + 1, w11);
            }
    }
};
inline const Infill& Fill() {
    static const Infill f;
    return f;
}

struct Coded {
    std::array<int, 6> ends{};  // r0 r1 g0 g1 b0 b1, 6 bits each
    std::array<int, kWeights> weights{};
};

inline std::array<int, kTexels> TexelWeights(const std::array<int, kWeights>& grid) {
    std::array<int, kTexels> out{};
    for (int t = 0; t < kTexels; ++t) {
        int sum = 8;
        for (int g = 0; g < kWeights; ++g) sum += Fill().at[t][g] * Weight64(grid[g]);
        out[t] = sum >> 4;
    }
    return out;
}

inline Block Pack(const Coded& c) {
    Block b{};
    const auto set = [&b](int bit) { b[static_cast<std::size_t>(bit >> 3)] |= static_cast<std::uint8_t>(1u << (bit & 7)); };
    const std::uint32_t head = kMode | (0u << 11) | (8u << 13);  // block mode, one partition, endpoint mode 8
    for (int i = 0; i < 17; ++i)
        if ((head >> i) & 1u) set(i);
    for (int v = 0; v < 6; ++v)
        for (int i = 0; i < 6; ++i)
            if ((c.ends[v] >> i) & 1) set(17 + 6 * v + i);
    for (int w = 0; w < kWeights; ++w)  // the weights run down from the block's last bit
        for (int i = 0; i < 3; ++i)
            if ((c.weights[w] >> i) & 1) set(127 - (3 * w + i));
    return b;
}

/// One 8x8 block of opaque colours (0..255).
inline Block EncodeBlock(const std::array<Colour, kTexels>& px) {
    Colour mean{}, lo = px[0], hi = px[0];
    for (const Colour& p : px)
        for (int k = 0; k < 3; ++k) {
            mean[k] += p[k] / kTexels;
            lo[k] = std::min(lo[k], p[k]);
            hi[k] = std::max(hi[k], p[k]);
        }
    if (hi[0] - lo[0] < 1 && hi[1] - lo[1] < 1 && hi[2] - lo[2] < 1) {
        const auto u = [&](int k) { return static_cast<std::uint8_t>(std::lround(mean[k])); };
        return nevr_friends_package::AstcSolidBlock(u(0), u(1), u(2), 255);
    }
    // The colours' main axis (power iteration on their covariance).
    float cov[3][3] = {};
    for (const Colour& p : px)
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) cov[i][j] += (p[i] - mean[i]) * (p[j] - mean[j]);
    Colour axis{hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
    for (int n = 0; n < 8; ++n) {
        Colour next{};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) next[i] += cov[i][j] * axis[j];
        const float len = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
        if (len < 1e-6f) break;
        for (int i = 0; i < 3; ++i) axis[i] = next[i] / len;
    }
    const float unit = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    for (float& a : axis) a /= unit;
    float tmin = 1e9f, tmax = -1e9f;
    for (const Colour& p : px) {
        float t = 0;
        for (int k = 0; k < 3; ++k) t += (p[k] - mean[k]) * axis[k];
        tmin = std::min(tmin, t);
        tmax = std::max(tmax, t);
    }
    Colour e0, e1;
    for (int k = 0; k < 3; ++k) {
        e0[k] = mean[k] + axis[k] * tmin;
        e1[k] = mean[k] + axis[k] * tmax;
    }

    Coded best;
    float bestError = 1e30f;
    for (int round = 0; round < 3; ++round) {
        Coded c;
        const auto six = [](float v) { return std::clamp(static_cast<int>(std::lround(v * 63.0f / 255.0f)), 0, 63); };
        for (int k = 0; k < 3; ++k) {
            c.ends[2 * k] = six(e0[k]);
            c.ends[2 * k + 1] = six(e1[k]);
        }
        // The decoder reads the pair the other way round when the second is the darker one.
        const int s0 = Endpoint8(c.ends[0]) + Endpoint8(c.ends[2]) + Endpoint8(c.ends[4]);
        const int s1 = Endpoint8(c.ends[1]) + Endpoint8(c.ends[3]) + Endpoint8(c.ends[5]);
        if (s1 < s0)
            for (int k = 0; k < 3; ++k) std::swap(c.ends[2 * k], c.ends[2 * k + 1]);
        Colour q0, d;
        float dd = 0;
        for (int k = 0; k < 3; ++k) {
            q0[k] = static_cast<float>(Endpoint8(c.ends[2 * k]));
            d[k] = static_cast<float>(Endpoint8(c.ends[2 * k + 1])) - q0[k];
            dd += d[k] * d[k];
        }
        // The weight each texel wants, then the grid that comes closest to them (a few steps of simultaneous correction).
        std::array<float, kTexels> want{};
        for (int t = 0; t < kTexels; ++t) {
            float dot = 0;
            for (int k = 0; k < 3; ++k) dot += (px[t][k] - q0[k]) * d[k];
            want[t] = dd > 0 ? std::clamp(dot / dd, 0.0f, 1.0f) : 0.0f;
        }
        std::array<float, kWeights> grid{};
        for (int step = 0; step < 6; ++step) {
            std::array<float, kWeights> sum{}, count{};
            for (int t = 0; t < kTexels; ++t) {
                float have = 0;
                for (int g = 0; g < kWeights; ++g) have += grid[g] * Fill().at[t][g] / 16.0f;
                for (int g = 0; g < kWeights; ++g) {
                    const float f = Fill().at[t][g] / 16.0f;
                    sum[g] += f * (want[t] - have);
                    count[g] += f;
                }
            }
            for (int g = 0; g < kWeights; ++g)
                if (count[g] > 0) grid[g] = std::clamp(grid[g] + sum[g] / count[g], 0.0f, 1.0f);
        }
        for (int g = 0; g < kWeights; ++g) c.weights[g] = std::clamp(static_cast<int>(std::lround(grid[g] * 7.0f)), 0, 7);

        const auto w = TexelWeights(c.weights);
        float error = 0, aa = 0, ab = 0, bb = 0;
        Colour pa{}, pb{};
        for (int t = 0; t < kTexels; ++t) {
            const float b = w[t] / 64.0f, a = 1.0f - b;
            aa += a * a, ab += a * b, bb += b * b;
            for (int k = 0; k < 3; ++k) {
                const float v = q0[k] + d[k] * b - px[t][k];
                error += v * v;
                pa[k] += a * px[t][k];
                pb[k] += b * px[t][k];
            }
        }
        if (error < bestError) {
            bestError = error;
            best = c;
        }
        const float det = aa * bb - ab * ab;  // the endpoints that suit these weights best, for the next round
        if (det < 1e-3f) break;
        for (int k = 0; k < 3; ++k) {
            e0[k] = std::clamp((pa[k] * bb - pb[k] * ab) / det, 0.0f, 255.0f);
            e1[k] = std::clamp((pb[k] * aa - pa[k] * ab) / det, 0.0f, 255.0f);
        }
    }
    return Pack(best);
}

/// `rgba`: side x side opaque pixels, row by row; `side` a multiple of 8. Empty when the size does not fit.
inline std::vector<std::uint8_t> Encode(const std::vector<std::uint8_t>& rgba, int side) {
    std::vector<std::uint8_t> out;
    if (side <= 0 || side % kSide != 0 || rgba.size() != static_cast<std::size_t>(side) * side * 4) return out;
    out.reserve(static_cast<std::size_t>(side / kSide) * (side / kSide) * 16);
    for (int by = 0; by < side; by += kSide)
        for (int bx = 0; bx < side; bx += kSide) {
            std::array<Colour, kTexels> px;
            for (int y = 0; y < kSide; ++y)
                for (int x = 0; x < kSide; ++x) {
                    const std::uint8_t* s = &rgba[(static_cast<std::size_t>(by + y) * side + bx + x) * 4];
                    px[static_cast<std::size_t>(y * kSide + x)] = {float(s[0]), float(s[1]), float(s[2])};
                }
            const Block b = EncodeBlock(px);
            out.insert(out.end(), b.begin(), b.end());
        }
    return out;
}

}  // namespace evr::quest::friends::astc
