#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include "features/gameheap/gameheap_quest.h"
#include "features/gameheap/heap_rules.h"

namespace H = evr::quest::gameheap;
using u64 = std::uint64_t;
using u32 = std::uint32_t;

namespace {
struct Pool {
    alignas(8) std::uint8_t raw[0x90] = {};
    std::vector<u32> list = std::vector<u32>(1024, 0xffffffff);
    Pool(u64 room, u32 capacity) {
        u32* p = list.data();
        std::memcpy(raw + 0x28, &p, 8);
        std::memcpy(raw + 0x38, &room, 8);
        std::memcpy(raw + 0x84, &capacity, 4);
    }
    u64 Count() const {
        u64 n = 0;
        std::memcpy(&n, raw + 0x30, 8);
        return n;
    }
    void GameFills() {  // InitCommon: 511 to 0 behind what is there
        u64 n = Count();
        for (u32 i = 0; i < 512; ++i) list[n + i] = 511 - i;
        n += 512;
        std::memcpy(raw + 0x30, &n, 8);
    }
};
}  // namespace

TEST(GameHeap, SizePerHeadset) {
    EXPECT_EQ(H::SystemSize("hollywood"), 512ull << 20);
    EXPECT_EQ(H::SystemSize("eureka"), 640ull << 20);
    EXPECT_EQ(H::SystemSize(nullptr), 640ull << 20);
}

TEST(GameHeap, EveryLayoutNumberIsFreeOnce) {
    Pool p(1024, 1024);
    ASSERT_TRUE(H::AddUpperLayouts(p.raw));
    p.GameFills();
    EXPECT_EQ(p.Count(), 1024u);
    std::vector<int> seen(1024);
    for (u32 v : p.list) {
        ASSERT_LT(v, 1024u);
        ++seen[v];
    }
    for (int n : seen) EXPECT_EQ(n, 1);
    EXPECT_EQ(p.list.back(), 0u);  // the first one handed out, as without this
}

TEST(GameHeap, AnUnexpectedPoolKeepsTheGames512) {
    Pool small(512, 512), used(1024, 1024);
    EXPECT_FALSE(H::AddUpperLayouts(small.raw));
    EXPECT_EQ(small.Count(), 0u);
    ASSERT_TRUE(H::AddUpperLayouts(used.raw));
    EXPECT_FALSE(H::AddUpperLayouts(used.raw));
    EXPECT_EQ(used.Count(), 512u);
}

TEST(GameHeap, FreeReadsThePoolsAndNeverFaults) {
    EXPECT_EQ(H::Free(0), "");
    std::vector<std::uint8_t> heap(0x60), pools(7 * 0x70);
    const u64 size = 640ull << 20, usedBytes = (440ull << 20) - 32 * 1000, at = reinterpret_cast<u64>(heap.data()), wild = 0x1000;
    const u32 blocks = 1000;
    std::memcpy(&heap[0x30], &size, 8);
    std::memcpy(&heap[0x48], &usedBytes, 8);
    std::memcpy(&heap[0x50], &blocks, 4);
    std::memcpy(&pools[0x38], &at, 8);
    std::memcpy(&pools[0x70 + 0x38], &wild, 8);
    EXPECT_EQ(H::Free(reinterpret_cast<u64>(pools.data()) - 0x3761400), "System=200/640");
}
