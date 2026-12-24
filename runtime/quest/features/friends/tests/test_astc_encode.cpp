// The avatars' ASTC encoder: blocks decoded by the specification's rules come back close to the picture. With
// EVR_ASTC_OUT=<folder> it also writes picture.rgba and picture.astc, for Arm's astcenc to decode.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <fstream>

#include "features/friends/astc_encode.h"

namespace a = evr::quest::friends::astc;

static int Bits(const std::uint8_t* b, int at, int n) {
    int v = 0;
    for (int i = 0; i < n; ++i) v |= ((b[(at + i) >> 3] >> ((at + i) & 7)) & 1) << i;
    return v;
}

static void Decode(const std::uint8_t* b, std::uint8_t (*out)[3]) {
    if (Bits(b, 0, 9) == 0x1FC) {
        for (int t = 0; t < 64; ++t)
            for (int k = 0; k < 3; ++k) out[t][k] = b[9 + 2 * k];
        return;
    }
    ASSERT_EQ(Bits(b, 0, 11), 0x0F3);
    ASSERT_EQ(Bits(b, 11, 2), 0);
    ASSERT_EQ(Bits(b, 13, 4), 8);
    int e[6], sum[2] = {};
    for (int v = 0; v < 6; ++v) sum[v & 1] += e[v] = a::Endpoint8(Bits(b, 17 + 6 * v, 6));
    ASSERT_GE(sum[1], sum[0]);  // else the decoder swaps them and contracts the blue
    std::array<int, a::kWeights> w{};
    for (int i = 0; i < a::kWeights; ++i)
        for (int k = 0; k < 3; ++k) w[i] |= Bits(b, 127 - (3 * i + k), 1) << k;
    const auto t64 = a::TexelWeights(w);
    for (int t = 0; t < 64; ++t)
        for (int k = 0; k < 3; ++k)
            out[t][k] = static_cast<std::uint8_t>((e[2 * k] * 257 * (64 - t64[t]) + e[2 * k + 1] * 257 * t64[t] + 32) / 64 >> 8);
}

static std::vector<std::uint8_t> Picture(int side) {  // a face-like picture: gradient, disc, an edge, a flat corner
    std::vector<std::uint8_t> p(static_cast<std::size_t>(side) * side * 4, 255);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            std::uint8_t* o = &p[(static_cast<std::size_t>(y) * side + x) * 4];
            const double r = std::hypot(x - side / 2.0, y - side / 2.0);
            if (x < 16 && y < 16) o[0] = 0x33, o[1] = 0x3D, o[2] = 0x49;
            else if (r < side / 4.0) o[0] = 230, o[1] = static_cast<std::uint8_t>(180 - r), o[2] = 120;
            else o[0] = static_cast<std::uint8_t>(x * 255 / side), o[1] = static_cast<std::uint8_t>(y * 255 / side), o[2] = 90;
        }
    return p;
}

TEST(AstcEncode, ComesBackCloseToThePicture) {
    constexpr int side = 128;
    const auto rgba = Picture(side);
    const auto blocks = a::Encode(rgba, side);
    ASSERT_EQ(blocks.size(), 4096u);
    double error = 0;
    for (int by = 0; by < 16; ++by)
        for (int bx = 0; bx < 16; ++bx) {
            std::uint8_t px[64][3];
            Decode(&blocks[static_cast<std::size_t>(by * 16 + bx) * 16], px);
            for (int t = 0; t < 64; ++t)
                for (int k = 0; k < 3; ++k) {
                    const int want = rgba[(static_cast<std::size_t>(by * 8 + t / 8) * side + bx * 8 + t % 8) * 4 + k];
                    error += (px[t][k] - want) * (px[t][k] - want);
                }
        }
    const double psnr = 10 * std::log10(255.0 * 255.0 / (error / (side * side * 3)));
    std::printf("psnr %.1f dB\n", psnr);
    EXPECT_GT(psnr, 30.0);
    if (const char* dir = std::getenv("EVR_ASTC_OUT")) {
        std::ofstream(std::string(dir) + "/picture.rgba", std::ios::binary).write(reinterpret_cast<const char*>(rgba.data()), rgba.size());
        const unsigned char head[16] = {0x13, 0xAB, 0xA1, 0x5C, 8, 8, 1, 128, 0, 0, 128, 0, 0, 1, 0, 0};
        std::ofstream f(std::string(dir) + "/picture.astc", std::ios::binary);
        f.write(reinterpret_cast<const char*>(head), 16);
        f.write(reinterpret_cast<const char*>(blocks.data()), blocks.size());
    }
}

TEST(AstcEncode, OneColourIsAVoidExtentBlockAndABadSizeIsRefused) {
    std::vector<std::uint8_t> flat(8 * 8 * 4, 77);
    const auto b = a::Encode(flat, 8);
    ASSERT_EQ(b.size(), 16u);
    EXPECT_EQ(b[0], 0xFC);
    EXPECT_EQ(b[9], 77);
    EXPECT_TRUE(a::Encode(flat, 12).empty());
    EXPECT_TRUE(a::Encode(flat, 16).empty());
}
