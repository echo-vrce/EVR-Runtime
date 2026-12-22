// Echo's pipeline cache file (pipeline_file.h): the name, the checks and when to save.
#include <gtest/gtest.h>

#include <vector>

#include "features/pipelines/pipeline_file.h"

using namespace evr::pipelines;

static const std::uint8_t kId[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static std::vector<std::uint8_t> Data(std::size_t n) {
    std::vector<std::uint8_t> d(n, 7);
    const std::uint32_t h[4] = {32, 1, 0x5143, 0x43050a01};
    std::memcpy(d.data(), h, 16);
    std::memcpy(d.data() + 16, kId, 16);
    return d;
}

TEST(PipelineFile, NameAsTheGameBuildsIt) {
    EXPECT_EQ(FileName(kId), "vkpipelinecache_0x807060504030201_0x100f0e0d0c0b0a09");
    const std::uint8_t zero[16] = {};
    EXPECT_EQ(FileName(zero), "vkpipelinecache_0x00000000_0x0000000000000000");
}
TEST(PipelineFile, OnlyThisDevicesData) {
    auto d = Data(100);
    EXPECT_TRUE(DataFits(d.data(), d.size(), 0x5143, 0x43050a01, kId));
    EXPECT_FALSE(DataFits(d.data(), d.size(), 0x5144, 0x43050a01, kId));
    EXPECT_FALSE(DataFits(d.data(), d.size(), 0x5143, 1, kId));
    EXPECT_FALSE(DataFits(d.data(), 31, 0x5143, 0x43050a01, kId));
    EXPECT_FALSE(DataFits(d.data(), kMaxData + 1, 0x5143, 0x43050a01, kId));
    d[20] ^= 1;
    EXPECT_FALSE(DataFits(d.data(), d.size(), 0x5143, 0x43050a01, kId));
}
TEST(PipelineFile, HeadPassesTheGamesCheck) {
    std::vector<std::uint8_t> f(8);
    const auto d = Data(64);
    f.insert(f.end(), d.begin(), d.end());
    WriteHead(f.data(), f.size());
    std::uint32_t h[2];
    std::memcpy(h, f.data(), 8);
    EXPECT_EQ(h[0], 0x5e6ade86u);
    EXPECT_EQ(h[1], f.size());                     // 0x188a79c: the block's size == the second word
    EXPECT_EQ(std::memcmp(f.data() + 0x18, kId, 16), 0);  // 0x188a7dc: the UUID at +0x18
}
TEST(PipelineFile, SavesWhenQuietOrAtLast) {
    SaveRule r;
    EXPECT_FALSE(r.Look(1000));
    EXPECT_FALSE(r.Look(1000));
    EXPECT_TRUE(r.Look(1000));  // unchanged twice
    r.Saved(1000);
    for (int i = 0; i < 10; ++i) EXPECT_FALSE(r.Look(1000));
    int looks = 0;
    for (std::size_t n = 1100; !r.Look(n); n += 100) ASSERT_LT(++looks, 10);  // keeps growing: saved all the same
    EXPECT_EQ(looks, 5);
}
